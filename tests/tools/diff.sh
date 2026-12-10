#!/bin/sh
# rivr - the cases of tests/tools/diff.rv: runs the program (the command words in
# $PROG) on inputs written into the directory $1 and prints each case's
# output, messages and exit status; tests/tools/diff.expect is this output of GNU
# diff (PROG=diff tests/tools/diff.sh DIR > tests/tools/diff.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf 'alpha\nbeta\ngamma\ndelta\nepsilon\n' > $d/a
printf 'alpha\nBETA\ngamma\nzeta\nepsilon\neta\n' > $d/b
printf 'one\ntwo\nthree\nfour\nfive\nsix\nseven\neight\nnine\nten\n' > $d/m1
printf 'one\nTWO\nthree\nfour\nfive\nsix\nseven\neight\nNINE\nten\n' > $d/m2
printf 'foo  bar \nhello\tworld\n' > $d/sp1
printf 'foo\tbar\nhello   world  \n' > $d/sp2
printf 'foobar\nhelloworld\n' > $d/sp3
printf 'line1\nline2' > $d/nonl1
printf 'line1\nline2\n' > $d/nonl2
printf 'x\n' > $d/one
printf 'y\n' > $d/two
: > $d/empty
mkdir -p $d/d1/sub $d/d2/sub $d/d3/sub
printf 'same\n' > $d/d1/same
printf 'same\n' > $d/d2/same
printf 'same\n' > $d/d3/same
printf 'old\n' > $d/d1/chg
printf 'new\n' > $d/d2/chg
printf 'old\n' > $d/d3/chg
printf 'left only\n' > $d/d1/only1
printf 'right only\n' > $d/d2/only2
printf 'sub a\n' > $d/d1/sub/f
printf 'sub b\n' > $d/d2/sub/f
printf 'sub a\n' > $d/d3/sub/f
printf 'left only\n' > $d/d3/only1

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
	$PROG "$@" < $d/$in > $d/out 2> $d/err
	echo "-- exit $?"
}
show() {
	sed "s|$d/||g; s/^\(--- \|+++ \)\([^	]*\)	.*/\1\2/" $d/out
	sed "s|$d/||g; s/^diff: Try /Try /; s/^/E: /" $d/err
}
case_() { run "$@"; show; }

case_ empty @a @a
case_ empty @a @b
case_ empty -u @a @b
case_ empty -U 1 @m1 @m2
case_ empty -U 0 @m1 @m2
case_ empty -u @m1 @m2
case_ empty -u @empty @a
case_ empty -u @a @empty
case_ empty @empty @a
case_ empty @a @empty
case_ empty @empty @empty
case_ empty -u @one @two
case_ empty @nonl1 @nonl2
case_ empty -u @nonl1 @nonl2
case_ empty -q @a @b
case_ empty -q @a @a
case_ empty -s @a @a
case_ empty -s @a @b
case_ empty -q -s @a @a
case_ empty -i @m1 @m2
case_ empty -i @a @b
case_ empty -b @sp1 @sp2
case_ empty -b @sp2 @sp3
case_ empty -w @sp1 @sp3
case_ empty -ib @sp1 @sp2
case_ a - @b
case_ b -u @a -
case_ empty - -
case_ empty @missing @a
case_ empty -r @d1 @d2
case_ empty -r -u @d1 @d2
case_ empty -r -N @d1 @d2
case_ empty -ruN @d1 @d2
case_ empty -r -q @d1 @d2
case_ empty -r @d1 @d3
rm -rf $d
