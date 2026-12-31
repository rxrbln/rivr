#!/bin/sh
# rivr - real-mode setup code and i386 REL fixups in flat binary images
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
for tool in clang ld.lld; do
	command -v "$tool" >/dev/null || { echo "ld: skipped, no $tool"; exit 0; }
done
mkdir -p tmp
d=$(mktemp -d tmp/ldstub.XXXXXX)
trap 'rm -rf "$d"' EXIT

assemble() {
	timeout "${RIVR_TIMEOUT:-300}" clang --target=i686-unknown-none-elf -c -x assembler - -o "$d/$1.o"
}
assemble boot <<'ASM'
.text
.code16
.globl start
start:
  .word tail
  .long start+3
  .byte tail
  .reloc ., R_386_PC32, start
  .long -4
  .reloc ., R_386_PC16, start
  .word -2
  .reloc ., R_386_PC8, start
  .byte -1
tail:
  nop
  .org 510
  .word 0xaa55
ASM
stub() {
	timeout "${RIVR_TIMEOUT:-300}" "$@" -m elf_i386 --image-base=0x0 --oformat binary -Ttext "$base" -o "$out" "$obj"
}
obj=$d/boot.o
for base in 0x0 0x40; do
	out=$d/ref
	stub ld.lld
	out=$d/image
	stub "${RIVR:-build/rivr}" ld
	cmp "$d/ref" "$out"
done

reject() {
	rm -f "$out"
	obj=$d/$1.o
	status=0
	stub "${RIVR:-build/rivr}" ld > "$d/log" 2>&1 || status=$?
	if [ "$status" != 1 ] || [ ! -s "$d/log" ] || [ -e "$out" ]; then
		echo "FAIL ld i386: expected a diagnostic for $1 (exit $status)" >&2
		cat "$d/log" >&2
		exit 1
	fi
}
base=0x100
reject boot
base=0x0
echo '.long missing' | assemble undefined
reject undefined
printf 'nop\n.data\n.long 1\n' | assemble extra
reject extra
head -c 52 "$d/boot.o" > "$d/truncated.o"
reject truncated
echo "ld: i386 flat images passed"
