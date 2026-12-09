#!/bin/sh
# rivr - the cases of tests/tools/basename.rv (PROG=basename tests/tools/basename.sh DIR > tests/tools/basename.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

run() {
	printf '== %s\n' "$*"
	$PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	cat $d/out
	sed 's/^/E: /' $d/err
}

run_z() {
	printf '== %s\n' "$*"
	$PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	tr '\0' '@' < $d/out
	echo
	sed 's/^/E: /' $d/err
}

run /usr/bin/sort
run /usr/bin/sort/
run /usr/bin/sort///
run include/stdio.h .h
run foo.h foo.h
run foo.h .c
run /
run ///
run ''
run plain
run -a /a/b /c/d.txt
run -s .h include/stdio.h /usr/include/stdlib.h .h
run_z -z /a/b
run_z -a -z /a/b /c/d
run
run a b c
run -x foo
rm -rf $d
