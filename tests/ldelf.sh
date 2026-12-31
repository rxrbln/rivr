#!/bin/sh
# rivr - freestanding x86-64 ELF links, archive selection and live sections
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
for tool in clang llvm-ar llvm-readobj; do
	command -v "$tool" >/dev/null || { echo "ld: skipped, no $tool"; exit 0; }
done
mkdir -p tmp
d=$(mktemp -d tmp/ldelf.XXXXXX)
trap 'rm -rf "$d"' EXIT

assemble() {
	timeout "${RIVR_TIMEOUT:-300}" clang --target=x86_64-unknown-none-elf -c -x assembler - -o "$d/$1.o"
}
link() {
	timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" ld -o "$d/image" "$@"
}

assemble start <<'ASM'
.section .text.user_entry,"ax"
.globl _start
_start:
  call answer
  movl %eax, %edi
  movl $60, %eax
  syscall
.section .text.dead,"ax"
  jmp missing
ASM
assemble answer <<'ASM'
.text
.globl answer
answer:
  movq pointer(%rip), %rax
  movl (%rax), %eax
  addl scratch(%rip), %eax
  retq
.data
pointer:
  .quad numbers+4
.bss
scratch:
  .zero 4
ASM
assemble numbers <<'ASM'
.section .rodata,"a"
.globl numbers
numbers:
  .long 19, 42
ASM
# The first member is needed by the second. Unconditionally loading the third
# would define _start twice.
timeout "${RIVR_TIMEOUT:-300}" llvm-ar rcs "$d/lib.a" "$d/numbers.o" "$d/answer.o" "$d/start.o"
cat > "$d/app.ld" <<'SCRIPT'
ENTRY(_start)
SECTIONS {
  . = 0x1000000000;
  .text : ALIGN(4096) { *(.text.user_entry) *(.text .text.*) }
  .rodata : ALIGN(4096) { *(.rodata .rodata.*) }
  .data : ALIGN(4096) { *(.data .data.*) }
  .bss : ALIGN(4096) { *(.bss .bss.* COMMON) }
}
SCRIPT
check() {
	link "$@" --gc-sections "$d/start.o" "$d/lib.a"
	llvm-readobj --file-headers --sections --program-headers "$d/image" > "$d/out"
	grep -q 'Type: Executable' "$d/out"
	grep -q 'Type: SHT_NOBITS' "$d/out"
	grep -q 'Type: PT_LOAD' "$d/out"
	if [ "$(uname -sm)" = "Linux x86_64" ]; then
		status=0
		timeout 5 "$d/image" || status=$?
		if [ "$status" != 42 ]; then
			echo "FAIL ld ELF: expected exit 42, got $status" >&2
			exit 1
		fi
	fi
}
check
check -T "$d/app.ld" -z max-page-size=4096 -nostdlib
grep -q 'Entry: 0x1000000000$' "$d/out"

reject() {
	rm -f "$d/image"
	status=0
	link "$@" > "$d/log" 2>&1 || status=$?
	if [ "$status" != 1 ] || [ ! -s "$d/log" ] || [ -e "$d/image" ]; then
		echo "FAIL ld ELF: expected a diagnostic for $* (exit $status)" >&2
		cat "$d/log" >&2
		exit 1
	fi
}
reject --gc-sections "$d/start.o"
reject "$d/start.o" "$d/lib.a"
reject --gc-sections "$d/start.o" "$d/start.o" "$d/lib.a"
head -c 64 "$d/answer.o" > "$d/bad.o"
reject --gc-sections "$d/start.o" "$d/bad.o" "$d/lib.a"
assemble narrow <<'ASM'
.text
.globl _start
_start:
  .long _start
ASM
reject -T "$d/app.ld" "$d/narrow.o"
printf 'SECTIONS { .text : ALIGN(3) { *(.text) } }\n' > "$d/bad.ld"
reject -T "$d/bad.ld" --gc-sections "$d/start.o" "$d/lib.a"
# KEEP retains unreferenced initializers, ordered by numeric priority.
assemble init <<'ASM'
.section .init_array.100,"aw",@init_array
  .quad 100
.section .init_array.20,"aw",@init_array
  .quad 20
.section .tdata,"awT",@progbits
  .p2align 7
  .quad 1
ASM
cat > "$d/init.ld" <<'SCRIPT'
ENTRY(_start)
SECTIONS {
  . = 0x400000;
  .text : ALIGN(4096) { *(.text) }
  .data : ALIGN(4096) {
    PROVIDE_HIDDEN(__init_array_start = .);
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
    PROVIDE_HIDDEN(__init_array_end = .);
  }
  .tdata : ALIGN(128) { KEEP(*(.tdata)) }
  .tbss : ALIGN(64) { *(.tbss) }
  ASSERT(MAX(ALIGNOF(.tdata), ALIGNOF(.tbss)) <= 128, "TLS exceeds limit")
}
SCRIPT
link -T "$d/init.ld" --gc-sections "$d/narrow.o" "$d/init.o"
llvm-readobj --hex-dump=.data --program-headers "$d/image" > "$d/out"
grep -q '14000000 00000000 64000000 00000000' "$d/out"
grep -q 'Type: PT_TLS' "$d/out"
sed 's/<= 128/<= 64/' "$d/init.ld" > "$d/strict.ld"
reject -T "$d/strict.ld" --gc-sections "$d/narrow.o" "$d/init.o"

# A weak reference seen first must become live when a later strong
# reference extracts the same archive member. Its BSS has no file bytes.
assemble weak <<'ASM'
.text
.globl _start
.weak optional
_start:
  call optional
  call required
  movl %eax, %edi
  movl $60, %eax
  syscall
ASM
assemble late <<'ASM'
.section .text.optional,"ax"
.globl optional
optional:
  movl $42, slot(%rip)
  retq
.section .text.required,"ax"
.globl required
required:
  movl slot(%rip), %eax
  retq
.bss
slot:
  .zero 4
ASM
timeout 10 llvm-ar rcs "$d/late.a" "$d/late.o"
link --gc-sections "$d/weak.o" "$d/late.a"
if command -v llvm-strip >/dev/null; then
	timeout 10 llvm-strip "$d/image"
fi
if [ "$(uname -sm)" = "Linux x86_64" ]; then
	status=0
	timeout 5 "$d/image" || status=$?
	[ "$status" = 42 ] || { echo "FAIL ld: late archive member (exit $status)" >&2; exit 1; }
fi

# Resolve one call through a shared object with a DT_SONAME.
assemble library <<'ASM'
.text
.globl answer
.type answer, @function
answer:
  movl $42, %eax
  retq
ASM
assemble client <<'ASM'
.text
.globl _start
_start:
  call answer@PLT
  movl %eax, %edi
  movl $60, %eax
  syscall
ASM
link -shared -z now --soname=libldtest.so "$d/library.o"
mv "$d/image" "$d/libldtest.so"
loader=/lib64/ld-linux-x86-64.so.2
link -pie -z now --dynamic-linker="$loader" "$d/client.o" "$d/libldtest.so"
llvm-readobj --program-headers --needed-libs "$d/image" > "$d/out"
grep -q 'Type: PT_INTERP' "$d/out"
grep -q '^  libldtest.so$' "$d/out"
if [ "$(uname -sm)" = "Linux x86_64" ] && [ -x "$loader" ]; then
	status=0
	LD_LIBRARY_PATH="$d" timeout 5 "$d/image" || status=$?
	if [ "$status" != 42 ]; then
		echo "FAIL ld PIE: expected exit 42, got $status" >&2
		exit 1
	fi
fi
# glibc's old realpath symbol rejects a null destination. The default
# version allocates one, as required by rivr's source loader.
libc=/lib/x86_64-linux-gnu/libc.so.6
if [ "$(uname -sm)" = "Linux x86_64" ] && [ -x "$loader" ] && [ -r "$libc" ]; then
	assemble versioned <<'ASM'
.text
.globl _start
_start:
  leaq path(%rip), %rdi
  xorl %esi, %esi
  call realpath@PLT
  xorl %edi, %edi
  testq %rax, %rax
  sete %dil
  movl $60, %eax
  syscall
.section .rodata
path: .asciz "."
ASM
	link -pie --dynamic-linker="$loader" "$d/versioned.o" "$libc"
	timeout 5 "$d/image"
fi
echo "ld: x86-64 ELF linking passed"
