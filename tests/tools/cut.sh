#!/bin/sh
# rivr - the cases of tests/tools/cut.rv: runs the program (the command words in
# $PROG) on inputs written into the directory $1 and prints each case's
# output, messages and exit status; tests/tools/cut.expect is this output of GNU
# cut (PROG=cut tests/tools/cut.sh DIR > tests/tools/cut.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf 'one\ttwo\tthree\nfour\tfive\n\nno tab here\n\t\tx\t\n' > $d/tabs
printf 'a:b:c:d:e\n:x::y:\nnone\n::\nabcdef\n' > $d/colon
printf 'last:line:without:newline' > $d/nonl
printf '\001\377\000:\200x:\n\377::\000\n\000\n' > $d/bin
printf 'a\0b:c\0d\0' > $d/nul
printf 'x\ny\nz\n' > $d/lines
: > $d/empty
mkdir -p $d/dir
printf '\n' > $d/newline
# a line longer than the reader's block (64 KB): 15000 numbers and commas
awk 'BEGIN { for (i = 1; i <= 15000; i++) printf "%d,", i; print "end"; print "short,line" }' > $d/long

# the input file, then the arguments (@name: the file name in $d); the
# output into $d/out, or into the file $to
run() {
	: > $d/out
	case_run "$@"
}
show() { cat $d/out; sed "s|$d/||; s/^/E: /" $d/err; }
case_() { run "$@"; show; }
# binary output as od shows it, long output as its size and checksum
case_od() { run "$@"; od -An -c $d/out; sed 's/^/E: /' $d/err; }
case_sum() { run "$@"; cksum < $d/out; sed 's/^/E: /' $d/err; }

case_ colon -d: -f1
case_ colon -d : -f 2
case_ colon -d: -f3-
case_ colon -d: -f-2
case_ colon -d: -f2-3,1
case_ colon -d: -f5,1-2,2,4-
case_ colon -d: -f '1 3'
case_ colon -d: -f2 -s
case_ colon -s -d: -f1-2 --output-delimiter=" | "
case_ colon -d: --complement -f2
case_ colon -d: --complement -f1,3- -s
case_ colon -d: -f6
case_ colon -sd: -f9
case_ colon -d, -f1
case_ colon -d, -f2 -s
case_ colon --delimiter=: --fields=1,3 --output-delimiter=
case_ colon --delim : --field 2 --only
case_ colon -d: -nf2
case_ tabs -f2
case_ tabs -f1,3
case_ tabs -s -f2-
case_ tabs -f2 --output-delimiter=::
case_ tabs --complement -f1
case_ colon -b1
case_ colon -c1-3
case_ colon -b3-,1
case_ colon -b-2,4-
case_ colon -b2,1,2,1-1
case_ colon -b1,3 --output-delimiter=:
case_ colon -b1-2,3 --output-delimiter=:
case_ colon -b2-3,3-4 --output-delimiter=-
case_ colon --complement -b2 --output-delimiter=:
case_ colon --complement -b1-3
case_ colon --complement -b1-
case_ colon -b 4-,2-3 --compl
case_ nonl -d: -f2
case_ nonl -d: -f9
case_ nonl -s -d, -f1
case_ nonl -b1,5-
case_ empty -f1
case_ empty -b1
case_ newline -f1
case_ newline -s -f1
case_ newline -b1
case_ lines -d '
' -f2
case_ lines -d '
' -f1,3 --output-delimiter=,
case_od bin -d: -f2
case_od bin -d: -f1,3 --output-delimiter=
case_od bin -b2-3
case_od bin -s -d: --complement -f2
case_od nul -z -d: -f2
case_od nul -z -b1
case_od colon -d '' -f1
case_sum long -d, -f1-29999
case_ long -d, -f1,15000,30001
case_ long -d, -s --complement -f2-30000
case_sum long -b 2-
case_ long -b 100000-100010,1-3 --output-delimiter=.
case_ colon -d: -f1 @nonl - @tabs
case_ colon -b1 - @lines -
case_ colon -d: -f2 -- @nonl
case_ colon -d: -f1 @missing @nonl
case_ colon -d: -f1 @dir
case_ colon
case_ colon -f0
case_ colon -b0
case_ colon -f 1,0
case_ colon -f 0-2
case_ colon -f 3-2
case_ colon -f -
case_ colon -f 1-2-3
case_ colon -b 1-2-3
case_ colon -f ''
case_ colon -f 1,
case_ colon -f x1
case_ colon -b 1x
case_ colon -f 99999999999999999999
case_ colon -b 18446744073709551615
case_ colon -f 18446744073709551614
case_ colon -f1 -b2
case_ colon -d: -b1
case_ colon -s -c1
case_ colon -d ab -f1
case_ colon -x
case_ colon -f
case_ colon --fields
case_ colon --foo=1
case_ colon --c
case_ colon --complement=3 -f1
to=/dev/full
case_ colon -d: -f1
to=
# characters of UTF-8 (GNU cut counts bytes)
printf 'Grüße aus Köln\n日本語 text\nabc äöü xyz\ne\314\201tude\n' > $d/utf8
case_ utf8 -c 2-4
case_ utf8 -c 1,3-4,8-
case_ utf8 -c 2-3,5 --output-delimiter=–
case_ utf8 -b 1-2
case_ utf8 -d ü -f 2
case_ utf8 -d 本 -f 2 -s
rm -rf $d
