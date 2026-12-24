#!/bin/sh
# rivr - the cases of tests/tools/wc.rv: runs the program (the command words in
# $PROG) on inputs written into the directory $1 and prints each case's
# output, messages and exit status; tests/tools/wc.expect is this output of GNU
# wc (PROG=wc tests/tools/wc.sh DIR > tests/tools/wc.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf 'hello world\nfoo\tbar\n' > $d/text
printf 'one\ntwo\nthree\nfour\n' > $d/lines
printf 'last line without newline' > $d/nonl
printf 'a\tb\n\tx\n\r123\n\f99\n\001ab\n\377cd\n' > $d/ctrl
printf 'a\vb c\fd\re\tf\ng' > $d/ws
: > $d/empty
mkdir -p $d/dir
awk 'BEGIN { for (i = 1; i <= 15000; i++) printf "%d ", i; print "end" }' > $d/long

run() {
	: > $d/out
	case_run "$@"
}
show() { sed "s|$d/||g" $d/out; sed "s|$d/||g; s/^/E: /" $d/err; }
case_() { run "$@"; show; }

case_ text
case_ text -l
case_ text -w
case_ text -c
case_ text -m
case_ text -L
case_ text -lw
case_ text -cm
case_ text -lwmcL
case_ text --lines --words --bytes
case_ text @text
case_ text -l @text
case_ text -L @text
case_ text @text @lines
case_ text -l @text @lines
case_ text -w @text @lines
case_ text -c @text @lines
case_ text -L @text @lines
case_ text - @text
case_ text @text - @nonl
case_ nonl
case_ nonl -l
case_ nonl -L
case_ ctrl -lwcL
case_ ws -lwcL
case_ empty
case_ empty @empty
case_ empty @empty @empty
case_ long
case_ long -L
case_ text @missing @text
case_ text @dir
case_ text -x
# characters of UTF-8, as GNU's in a UTF-8 locale
export LC_ALL=C.UTF-8
printf 'Grüße aus Köln\n日本語 text\nabc äöü xyz\ne\314\201tude\n' > $d/utf8
case_ utf8 -m
case_ utf8 -L
case_ utf8 -lwmcL
rm -rf $d
