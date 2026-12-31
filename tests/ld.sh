#!/bin/sh
# rivr - x86-64 COFF objects and archives into EFI and native images
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
for tool in clang llvm-ar llvm-readobj; do
	command -v "$tool" >/dev/null || { echo "ld: skipped, no $tool"; exit 0; }
done
mkdir -p tmp
d=$(mktemp -d tmp/ld.XXXXXX)
trap 'rm -rf "$d"' EXIT

assemble() {
	timeout "${RIVR_TIMEOUT:-300}" clang --target=x86_64-pc-windows-msvc -c -x assembler - -o "$d/$1.o"
}
link() {
	timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" ld /nodefaultlib /entry:efi_main "/out:$d/image" "$@"
}

assemble main <<'ASM'
.section .text$a,"xr"
.byte 0xcc
.globl efi_main
efi_main:
  call archive_fn
  leaq table(%rip), %rax
  retq
.data
table:
  .quad efi_main+5
  .rva archive_fn
  .secrel32 archive_fn
  .secidx archive_fn
  .quad __ImageBase
  .quad buffer
.bss
buffer:
  .zero 260
.section .text$dead,"xr",discard,unused
.globl unused
unused:
  call absent
ASM
assemble archive <<'ASM'
.section .text$b,"xr"
.p2align 4
.globl archive_fn
archive_fn:
  jmp nested_fn
ASM
assemble shared <<'ASM'
.section .text$d,"xr",discard,shared_fn
.p2align 4
.globl shared_fn
shared_fn:
  movl $42, %eax
  retq
ASM
echo 'int efi_main(void) { return 1; }' > "$d/duplicate.c"
timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" -c --target x86-64-windows "$d/duplicate.c" -o "$d/duplicate.o"
# The second archive member depends on the first. Extracting the third
# would duplicate the entry symbol. Only one shared_fn COMDAT can survive.
assemble first_archive_member <<'ASM'
.section .text$c,"xr"
.p2align 4
.globl nested_fn
nested_fn:
  jmp shared_fn
ASM
timeout "${RIVR_TIMEOUT:-300}" llvm-ar rcs "$d/lib.a" "$d/first_archive_member.o" "$d/archive.o" "$d/duplicate.o"

field() {
	awk -v k="$1:" -v s="${2:-}" '$1 == "Number:" { number = $2 }
		$1 == "Name:" { section = $2; if (section == s && k == "Number:") { print number; exit } }
		$1 == k && (!s || section == s) { print $2; exit }' "$d/headers"
}
check() {
	[ "$1" = "$2" ] && return
	echo "FAIL ld $kind $3: got $1, expected $2" >&2
	exit 1
}
word() {
	got=$(od -An --endian=little -tu"$2" -j "$1" -N "$2" "$d/image" | tr -d ' ')
	check "$got" "$3" "$4"
}

for kind in efi_application native; do
	base=0x140000000
	set --
	if [ "$kind" = native ]; then
		base=0x100000
		set -- "/base:$base" /fixed:no
	fi
	link "/subsystem:$kind" "$@" /opt:ref "$d/main.o" "$d/shared.o" "$d/shared.o" "$d/lib.a"
	llvm-readobj --file-headers --sections --coff-basereloc "$d/image" > "$d/headers"
	check "$(field Subsystem)" "IMAGE_SUBSYSTEM_$(echo "$kind" | tr '[:lower:]' '[:upper:]')" subsystem
	check "$(( $(field ImageBase) ))" "$((base))" base
	text=$(field VirtualAddress .text)
	data=$(field VirtualAddress .data)
	t=$(field PointerToRawData .text)
	p=$(field PointerToRawData .data)
	check "$(( $(field AddressOfEntryPoint) ))" "$((text+1))" entry
	check "$(( $(field VirtualSize .text) ))" 54 COMDAT
	word "$((t+2))" 4 "$((16-6))" call
	word "$((t+9))" 4 "$((data-text-13))" lea
	word "$((t+17))" 4 "$((32-21))" jmp
	word "$((t+33))" 4 "$((48-37))" nested
	word "$((t+49))" 4 42 mov
	word "$((p))" 8 "$((base+text+1+5))" ADDR64
	word "$((p+8))" 4 "$((text+16))" ADDR32NB
	word "$((p+12))" 4 16 SECREL
	word "$((p+16))" 2 "$(( $(field Number .text) ))" SECTION
	word "$((p+18))" 8 "$((base))" __ImageBase
	word "$((p+26))" 8 "$((base+$(field VirtualAddress .bss)))" buffer
	check "$(( $(field VirtualSize .bss) ))" 260 BSS
	check "$(( $(field RawDataSize .bss) ))" 0 BSS-file-size
	reloc=$(awk '/Type: DIR64/ { found=1 } found && /Address:/ { print $2; exit }' "$d/headers")
	check "$((reloc))" "$((data))" DIR64
done

# A 32-bit absolute address fits the low native image but not the EFI base.
assemble low <<'ASM'
.data
  .long efi_main
ASM
link /subsystem:native /base:0x100000 /fixed:no "$d/duplicate.o" "$d/low.o"
llvm-readobj --file-headers --sections --coff-basereloc "$d/image" > "$d/headers"
word "$(( $(field PointerToRawData .data) ))" 4 "$((0x100000+$(field AddressOfEntryPoint)))" ADDR32
grep -q 'Type: HIGHLOW' "$d/headers"

reject() {
	rm -f "$d/image"
	status=0
	link /subsystem:efi_application "$@" > "$d/log" 2>&1 || status=$?
	if [ "$status" != 1 ] || [ ! -s "$d/log" ] || [ -e "$d/image" ]; then
		echo "FAIL ld: expected a diagnostic for $* (exit $status)" >&2
		cat "$d/log" >&2
		exit 1
	fi
}
reject /base:0x100001 "$d/duplicate.o"
reject /subsystem:windows "$d/duplicate.o"
reject "$d/duplicate.o" "$d/low.o"
reject /opt:ref "$d/main.o"
reject "$d/main.o" "$d/shared.o" "$d/lib.a"
reject /opt:ref "$d/duplicate.o" "$d/duplicate.o"
reject /opt:ref "$d/shared.o"
head -c 19 "$d/main.o" > "$d/bad.o"
reject /opt:ref "$d/duplicate.o" "$d/bad.o"
# An inline function in two translation units. Its split prologue emits
# chained .xdata records that must be discarded with the redundant copy.
cat >"$d/chain.cc" <<'CPP'
extern "C" int other(int);
inline __attribute__((noinline)) int branch(int x) {
  if (x < 0) return 0;
  if (!x) return 7;
  if (x == 5) return other(x) + 1;
  int a = other(x);
  if (a) return a + other(a);
  return 3;
}
#ifdef SECOND
extern "C" int other(int x) { return x + 1; }
extern "C" int wrap(int x) { return branch(x); }
#else
extern "C" int wrap(int);
extern "C" int start() { return branch(3) + wrap(4); }
#endif
CPP
timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" -ffreestanding -O2 -c --target x86-64-windows "$d/chain.cc" -o "$d/first.o"
timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" -ffreestanding -O2 -c --target x86-64-windows -DSECOND "$d/chain.cc" -o "$d/second.o"
timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" ld /entry:start /subsystem:native /nodefaultlib /opt:ref /out:"$d/chain.exe" "$d/second.o" "$d/first.o"

echo "ld: x86-64 COFF linking passed"
