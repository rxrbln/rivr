#!/bin/sh
# rivr - the cases of tests/tools/file.rv (PROG=file tests/tools/file.sh DIR > tests/tools/file.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d/sub || exit 1
export LC_ALL=C

: > $d/empty
printf 'hello world\n' > $d/ascii.txt
printf 'héllo wörld\n' > $d/utf8.txt
printf '#!/bin/sh\necho hi\n' > $d/sh.script
printf '#!/usr/bin/env python3\nprint("hi")\n' > $d/py.script
printf '\000\001\002\003\377\376\375\374' > $d/raw.bin
ln -s ascii.txt $d/link
mkfifo $d/pipe

# ELF headers (20 bytes each)
# 64-bit LSB executable x86-64 (type=2, machine=62=0x3e)
printf '\177ELF\002\001\001\000\000\000\000\000\000\000\000\000\002\000\076\000' > $d/elf64_x86
# 32-bit MSB relocatable PowerPC (type=1, machine=20=0x14)
printf '\177ELF\001\002\001\000\000\000\000\000\000\000\000\000\000\001\000\024' > $d/elf32_ppc
# 64-bit LSB shared object AArch64 (type=3, machine=183=0xb7)
printf '\177ELF\002\001\001\000\000\000\000\000\000\000\000\000\003\000\267\000' > $d/elf64_arm64
# 64-bit LSB executable RISC-V (type=2, machine=243=0xf3)
printf '\177ELF\002\001\001\000\000\000\000\000\000\000\000\000\002\000\363\000' > $d/elf64_rv

# Archives & compression
printf '\037\213\010\000\000\000\000\000' > $d/test.gz
printf 'PK\003\004\024\000\000\000' > $d/test.zip
dd if=/dev/zero bs=257 count=1 2>/dev/null > $d/test.tar
printf 'ustar\00000' >> $d/test.tar
printf '07070100000000' > $d/test.cpio
printf 'BZh91AY&SY' > $d/test.bz2
printf '\3757zXZ\000\000\001' > $d/test.xz
printf '(\265/\375\000\000\000\000' > $d/test.zst
printf '!<arch>\n' > $d/test.a

# Images & docs
# PNG 320 (0x0140) x 240 (0x00f0)
printf '\211PNG\r\n\032\n\000\000\000\015IHDR\000\000\001\100\000\000\000\360' > $d/test.png
printf '\377\330\377\340\000\020JFIF' > $d/test.jpg
printf 'GIF89a\020\000\020\000' > $d/test.gif
printf 'BM\000\000\000\000\000\000\000\000\066\000\000\000\050\000\000\000\010\000\000\000\010\000\000\000' > $d/test.bmp
printf 'RIFF\000\000\000\000WEBP' > $d/test.webp
printf '%%PDF-1.7\n' > $d/test.pdf
printf 'SQLite format 3\000' > $d/test.sqlite
printf '\000asm\001\000\000\000' > $d/test.wasm
printf '\312\376\272\276\000\000\000\064' > $d/test.class
printf '\317\372\355\376\007\000\000\001' > $d/test.macho
printf 'MZ\220\000\003\000' > $d/test.exe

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

run @sub @empty @ascii.txt @utf8.txt @sh.script @py.script @raw.bin @link @pipe
run -L @link
run -b @elf64_x86 @elf32_ppc @elf64_arm64 @elf64_rv
run -b @test.gz @test.zip @test.tar @test.cpio @test.bz2 @test.xz @test.zst @test.a
run -b @test.png @test.jpg @test.gif @test.bmp @test.webp @test.pdf @test.sqlite @test.wasm @test.class @test.macho @test.exe
run -i @sub @empty @ascii.txt @sh.script @raw.bin @link @elf64_x86 @test.png @test.gz @test.pdf
run -b /dev/null
printf 'hello stdin\n' | $PROG -b -
run @missing
rm -rf $d
