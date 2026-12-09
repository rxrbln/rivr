#!/bin/sh
# rivr - the cases of tests/tools/wc.rv: runs the program (the command words in
# $PROG) on inputs written into the directory $1 and prints each case's
# output, messages and exit status; tests/tools/wc.expect is this output of GNU
# wc (PROG=wc tests/tools/wc.sh DIR > tests/tools/wc.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf 'hello world\nfoo\tbar\n' > $d/text
printf 'one\ntwo\nthree\nfour\n' > $d/lines
printf 'last line without newline' > $d/nonl
printf 'a\tb\n\tx\n\r123\n\f99\n\001ab\n\377cd\n' > $d/ctrl
printf 'a\vb c\fd\re\tf\ng' > $d/ws
: > $d/empty
mkdir -p $d/dir
awk 'BEGIN { for (i = 1; i <= 15000; i++) printf "%d ", i; print "end" }' > $d/long

run() {
	in=$1
	shift
	printf '== %s <%s\n' "$*" "$in"
	n=$#
	for a; do
		case $a in @*) a=$d/${a#@} ;; esac
		set -- "$@" "$a"
	done
	shift $n
	: > $d/out
	$PROG "$@" < $d/$in > ${to:-$d/out} 2> $d/err
	echo "-- exit $?"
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
rm -rf $d
