#!/bin/sh
# rivr - the cases of tests/tools/join.rv: runs the program (the command words in
# $PROG) on inputs written into the directory $1 and prints each case's
# output, messages and exit status; tests/tools/join.expect is this output of GNU
# join (PROG=join tests/tools/join.sh DIR > tests/tools/join.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf 'a 1\nb 2\nb 3\nd 4\n' > $d/f1
printf 'b x\nb y\nc z\nd\n' > $d/f2
printf 'a:1:\nb::2\nd:4\n' > $d/c1
printf 'a:x\nb:y:z\nc:w\n' > $d/c2
printf 'x k1 y\nz k2 w\n' > $d/k1
printf 'p k1 q\nr k3 s\n' > $d/k2
printf 'Apple 1\nBANANA 2\ncherry 3\n' > $d/i1
printf 'apple x\nbanana y\ndate z\n' > $d/i2
printf '  a   1   2\n' > $d/b1
printf '\ta\tx\n' > $d/b2
: > $d/empty

run() {
	: > $d/out
	case_run "$@"
}
show() { cat $d/out; sed "s|$d/||g; s/^/E: /" $d/err; }
case_() { run "$@"; show; }

case_ empty @f1 @f2
case_ empty -a 1 @f1 @f2
case_ empty -a 2 @f1 @f2
case_ empty -a 1 -a 2 @f1 @f2
case_ empty -v 1 @f1 @f2
case_ empty -v 2 @f1 @f2
case_ empty -v 1 -v 2 @f1 @f2
case_ empty -a 1 -v 2 @f1 @f2
case_ empty -o 0,1.2,2.2 -e NA -a 1 -a 2 @f1 @f2
case_ empty -o '1.1 2.2' -o 1.2 @f1 @f2
case_ empty -e NA -a 1 -a 2 @f1 @f2
case_ empty -t : @c1 @c2
case_ empty -t : -a 1 -a 2 @c1 @c2
case_ empty -t : -o 1.1,1.3,2.3 -e - @c1 @c2
case_ empty -1 2 -2 2 @k1 @k2
case_ empty -j 2 @k1 @k2
case_ empty -i @i1 @i2
case_ empty -i -a 1 -a 2 @i1 @i2
case_ empty @b1 @b2
case_ empty @f1 @empty
case_ empty @empty @f2
case_ f1 - @f2
case_ f2 @f1 -
case_ empty @missing @f2
case_ empty
case_ empty @f1
case_ empty @f1 @f2 @f1
case_ empty -x @f1 @f2
rm -rf $d
