#!/bin/sh
# rivr - the cases of tests/tools/readelf.rv (PROG=readelf tests/tools/readelf.sh DIR > tests/tools/readelf.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

b() {
	for v in "$@"; do
		printf "\\$(printf '%03o' "$((v & 255))")"
	done
}

le16() { b "$1" "$(($1 >> 8))"; }
le32() { b "$1" "$(($1 >> 8))" "$(($1 >> 16))" "$(($1 >> 24))"; }
le64() { le32 "$1"; le32 "$2"; }

be16() { b "$(($1 >> 8))" "$1"; }
be32() { b "$(($1 >> 24))" "$(($1 >> 16))" "$(($1 >> 8))" "$1"; }

zeros() {
	i=$1
	while [ "$i" -gt 0 ]; do
		printf '\000'
		i=$((i - 1))
	done
}

# --- Synthesize ELF64 little-endian (x86-64, ET_EXEC) ---
{
	# ELF64 Header (64 bytes)
	printf '\177ELF'
	b 2 1 1 0 0; zeros 7            # ELF64, LSB, v1, SysV
	le16 2; le16 62; le32 1         # ET_EXEC, EM_X86_64, EV_CURRENT
	le64 0x401000 0                 # e_entry
	le64 64 0                       # e_phoff
	le64 512 0                      # e_shoff
	le32 0                          # e_flags
	le16 64; le16 56; le16 2        # ehsize, phentsize, phnum
	le16 64; le16 7; le16 6         # shentsize, shnum, shstrndx

	# Phdr 0: PT_LOAD (56 bytes, off 64)
	le32 1; le32 5                  # PT_LOAD, PF_R|PF_X
	le64 0 0; le64 0x400000 0; le64 0x400000 0
	le64 0x200 0; le64 0x200 0; le64 0x1000 0

	# Phdr 1: PT_DYNAMIC (56 bytes, off 120)
	le32 2; le32 6                  # PT_DYNAMIC, PF_R|PF_W
	le64 320 0; le64 0x400140 0; le64 0x400140 0
	le64 64 0; le64 64 0; le64 8 0

	# .text (8 bytes, off 176)
	b 0x31 0xc0 0xc3 0x90 0x90 0x90 0x90 0x90

	# .symtab (48 bytes = 2 * 24, off 184)
	zeros 24                        # sym 0: NULL
	le32 1; b 0x12 0; le16 1        # sym 1: "main", GLOBAL FUNC, DEFAULT, shndx=1
	le64 0x401000 0; le64 8 0

	# .strtab (32 bytes, off 232)
	printf '\000main\000libc.so.6\000libfoo.so\000'
	zeros 6

	# .rela.text (24 bytes = 1 * 24, off 264)
	le64 0x401004 0                 # r_offset
	le64 2 1                        # r_info: sym=1, type=2
	le64 0xfffffffc 0xffffffff      # r_addend = -4

	# pad to 320 (32 bytes)
	zeros 32

	# .dynamic (64 bytes = 4 * 16, off 320)
	le64 1 0; le64 6 0              # DT_NEEDED -> "libc.so.6"
	le64 14 0; le64 16 0            # DT_SONAME -> "libfoo.so"
	le64 5 0; le64 0x4000e8 0       # DT_STRTAB
	le64 0 0; le64 0 0              # DT_NULL

	# .shstrtab (64 bytes, off 384)
	# 0:"" 1:".text" 7:".symtab" 15:".strtab" 23:".rela.text" 34:".dynamic" 43:".shstrtab"
	printf '\000.text\000.symtab\000.strtab\000.rela.text\000.dynamic\000.shstrtab\000'
	zeros 11

	# pad to 512 (64 bytes)
	zeros 64

	# Shdr 0: NULL (64 bytes)
	zeros 64
	# Shdr 1: .text (PROGBITS, AX)
	le32 1; le32 1; le64 6 0; le64 0x401000 0; le64 176 0; le64 8 0
	le32 0; le32 0; le64 16 0; le64 0 0
	# Shdr 2: .symtab (SYMTAB, link=3, info=1)
	le32 7; le32 2; le64 0 0; le64 0 0; le64 184 0; le64 48 0
	le32 3; le32 1; le64 8 0; le64 24 0
	# Shdr 3: .strtab (STRTAB)
	le32 15; le32 3; le64 0 0; le64 0 0; le64 232 0; le64 32 0
	le32 0; le32 0; le64 1 0; le64 0 0
	# Shdr 4: .rela.text (RELA, link=2, info=1)
	le32 23; le32 4; le64 0x40 0; le64 0 0; le64 264 0; le64 24 0
	le32 2; le32 1; le64 8 0; le64 24 0
	# Shdr 5: .dynamic (DYNAMIC, WA, link=3)
	le32 34; le32 6; le64 3 0; le64 0x400140 0; le64 320 0; le64 64 0
	le32 3; le32 0; le64 8 0; le64 16 0
	# Shdr 6: .shstrtab (STRTAB)
	le32 43; le32 3; le64 0 0; le64 0 0; le64 384 0; le64 64 0
	le32 0; le32 0; le64 1 0; le64 0 0
} > $d/elf64_le.elf

# --- Synthesize ELF32 big-endian (PowerPC, ET_EXEC) ---
{
	# ELF32 Header (52 bytes)
	printf '\177ELF'
	b 1 2 1 3 0; zeros 7            # ELF32, MSB, v1, Linux/GNU
	be16 2; be16 20; be32 1         # ET_EXEC, EM_PPC, EV_CURRENT
	be32 0x10000054                 # e_entry
	be32 52                         # e_phoff
	be32 320                        # e_shoff
	be32 0                          # e_flags
	be16 52; be16 32; be16 1        # ehsize, phentsize, phnum
	be16 40; be16 7; be16 6         # shentsize, shnum, shstrndx

	# Phdr 0: PT_LOAD (32 bytes, off 52)
	be32 1; be32 0; be32 0x10000000; be32 0x10000000
	be32 0x140; be32 0x140; be32 5; be32 0x1000

	# .text (8 bytes, off 84)
	b 0x4e 0x80 0x00 0x20 0x60 0x00 0x00 0x00

	# .symtab (32 bytes = 2 * 16, off 92)
	zeros 16                        # sym 0: NULL
	be32 1; be32 0x10000054; be32 8; b 0x12 0; be16 1

	# .strtab (32 bytes, off 124)
	printf '\000_start\000libm.so.6\000'
	zeros 14

	# .rel.text (8 bytes = 1 * 8, off 156)
	be32 0x10000054; be32 0x0000010a  # sym=1, type=10

	# .dynamic (16 bytes = 2 * 8, off 164)
	be32 1; be32 8                  # DT_NEEDED -> "libm.so.6"
	be32 0; be32 0                  # DT_NULL

	# .shstrtab (64 bytes, off 180)
	# 0:"" 1:".text" 7:".symtab" 15:".strtab" 23:".rel.text" 33:".dynamic" 42:".shstrtab"
	printf '\000.text\000.symtab\000.strtab\000.rel.text\000.dynamic\000.shstrtab\000'
	zeros 12

	# pad to 320 (76 bytes)
	zeros 76

	# Shdr 0: NULL (40 bytes)
	zeros 40
	# Shdr 1: .text
	be32 1; be32 1; be32 6; be32 0x10000054; be32 84; be32 8; be32 0; be32 0; be32 4; be32 0
	# Shdr 2: .symtab (link=3, info=1)
	be32 7; be32 2; be32 0; be32 0; be32 92; be32 32; be32 3; be32 1; be32 4; be32 16
	# Shdr 3: .strtab
	be32 15; be32 3; be32 0; be32 0; be32 124; be32 32; be32 0; be32 0; be32 1; be32 0
	# Shdr 4: .rel.text (SHT_REL=9, link=2, info=1)
	be32 23; be32 9; be32 0x40; be32 0; be32 156; be32 8; be32 2; be32 1; be32 4; be32 8
	# Shdr 5: .dynamic (SHT_DYNAMIC=6, WA, link=3)
	be32 33; be32 6; be32 3; be32 0x100000a4; be32 164; be32 16; be32 3; be32 0; be32 4; be32 8
	# Shdr 6: .shstrtab
	be32 42; be32 3; be32 0; be32 0; be32 180; be32 64; be32 0; be32 0; be32 1; be32 0
} > $d/elf32_be.elf

printf 'not an elf\n' > $d/notelf

run() {
	printf '== %s\n' "$*"
	n=$#
	for a; do
		case $a in @*) a=$d/${a#@} ;; esac
		set -- "$@" "$a"
	done
	shift $n
	$PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	sed "s|$d/||g" $d/out
	sed "s|$d/||g; s/^/E: /" $d/err
}

run -a @elf64_le.elf
run -a @elf32_be.elf
run -h @elf64_le.elf @elf32_be.elf
run -l @elf64_le.elf
run -S @elf32_be.elf
run -s @elf64_le.elf
run -r @elf64_le.elf
run -d @elf64_le.elf
run -h @notelf
run -h @missing
rm -rf $d
