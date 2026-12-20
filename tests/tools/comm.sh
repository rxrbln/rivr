#!/bin/sh
# rivr - the cases of tests/tools/comm.rv: runs the program (the command words in
# $PROG) on inputs written into the directory $1 and prints each case's
# output, messages and exit status; tests/tools/comm.expect is this output of GNU
# comm (PROG=comm tests/tools/comm.sh DIR > tests/tools/comm.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf 'apple\nbanana\ncherry\ndate\n' > $d/f1
printf 'banana\ncherry\nelderberry\nfig\n' > $d/f2
printf 'a\na\nb\nc\n' > $d/d1
printf 'a\nb\nb\nc\n' > $d/d2
printf 'a\0b\0c\0' > $d/z1
printf 'b\0d\0' > $d/z2
printf 'alpha\nbeta' > $d/nonl1
printf 'beta\ngamma' > $d/nonl2
: > $d/empty

run() {
	: > $d/out
	case_run "$@"
}
show() { cat $d/out; sed "s|$d/||g; s/^/E: /" $d/err; }
case_() { run "$@"; show; }
case_od() { run "$@"; od -An -c $d/out; sed "s|$d/||g; s/^/E: /" $d/err; }

case_ empty @f1 @f2
case_ empty -1 @f1 @f2
case_ empty -2 @f1 @f2
case_ empty -3 @f1 @f2
case_ empty -12 @f1 @f2
case_ empty -13 @f1 @f2
case_ empty -23 @f1 @f2
case_ empty -123 @f1 @f2
case_ empty --output-delimiter=, @f1 @f2
case_ empty --output-delimiter=:: -1 @f1 @f2
case_od empty --output-delimiter= @f1 @f2
case_ empty @d1 @d2
case_ empty @f1 @empty
case_ empty @empty @f2
case_ empty @empty @empty
case_ empty @nonl1 @nonl2
case_ f1 - @f2
case_ f2 @f1 -
case_od empty -z @z1 @z2
case_ empty @missing @f2
case_ empty
case_ empty @f1
case_ empty @f1 @f2 @f1
case_ empty -x @f1 @f2
rm -rf $d
