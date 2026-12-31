#!/bin/sh
# rivr - assemble boot, user and EFI objects without a system assembler
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
mkdir -p tmp
d=$(mktemp -d tmp/as.XXXXXX)
trap 'rm -rf "$d"' EXIT
rivr() {
	timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" "$@"
}

# Numeric labels, a 32-bit operand in real mode, and a relocated word.
printf '#define VALUE 42\n' >"$d/value.h"
printf '\125\252' >"$d/signature"
cat >"$d/setup.S" <<'ASM'
#include "value.h"
.code16
.globl start
start:
  cli
  movl $VALUE, %eax
  jmp 1f
  .word start+3
1:
  .incbin "signature"
ASM
rivr as --target=i686-unknown-none-elf -c -MMD -MP -I"$d" "$d/setup.S" -o "$d/setup.o"
grep -F "$d/value.h:" "$d/setup.d" >/dev/null
grep -F "$d/signature" "$d/setup.d" >/dev/null
ld.lld -m elf_i386 --oformat binary -Ttext 0x40 -o "$d/setup" "$d/setup.o"
printf '\372\146\270\052\000\000\000\353\002\103\000\125\252' >"$d/ref"
cmp "$d/setup" "$d/ref"

# An external jump requires a near relocation. The jump over .space also
# grows after layout, shifting the following numeric label.
cat >"$d/start.S" <<'ASM'
.globl _start
_start:
  call answer
  movl %eax, %edi
  movl $60, %eax
  syscall
answer:
  jmp helper
ASM
cat >"$d/helper.S" <<'ASM'
.globl helper
.type helper,@function
helper:
  jmp 1f
  .space 130
1:
  movl $42, result(%rip)
  movl result(%rip), %eax
  ret
.size helper, . - helper
.data
result:
  .long 0
ASM
for name in start helper; do
	rivr as --target x86-64 -c "$d/$name.S" -o "$d/$name.o"
done
ld.lld -o "$d/app" "$d/start.o" "$d/helper.o"
if [ "$(uname -sm)" = "Linux x86_64" ]; then
	status=0
	timeout "${RIVR_TIMEOUT:-300}" "$d/app" || status=$?
	[ "$status" = 42 ] || { echo "as: expected exit 42, got $status"; exit 1; }
fi

cat >"$d/trap.S" <<'ASM'
.macro vector num
  pushq $\num
  jmp common
.endm
.globl efi_main
efi_main:
.set n,0
.rept 4
  .balign 16
  .if n != 2
    pushq $0
  .endif
  vector n
  .set n, n+1
.endr
common:
  cmpl $0, flag(%rip)
  retq
.data
flag:
  .long 1
  .quad efi_main
ASM
rivr as --target=x86_64-unknown-windows -c "$d/trap.S" -o "$d/trap.o"
lld-link /nodefaultlib /entry:efi_main /subsystem:efi_application "/out:$d/image" "$d/trap.o"
test -s "$d/image"

for invalid in 'jmp 1f' 'movl %rax, %eax' '.rept 1' 'movl (%rax), (%rax)'; do
	echo "$invalid" >"$d/bad.S"
	status=0
	rivr as -c "$d/bad.S" -o "$d/bad.o" >"$d/log" 2>&1 || status=$?
	[ "$status" = 1 ] && [ -s "$d/log" ] && [ ! -e "$d/bad.o" ] || {
		echo "as: expected a diagnostic for $invalid, got status $status"
		exit 1
	}
done
echo "as: x86-64 ELF and COFF, i386 boot assembly passed"
