#!/bin/sh
# rivr - the cases of tests/tools/dirname.rv (PROG=dirname tests/tools/dirname.sh DIR > tests/tools/dirname.expect)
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
run /usr/bin/
run /usr/bin///
run /usr
run /
run ///
run a/b/c
run a///b
run stdio.h
run ''
run /a/b /c/d plain /
run_z -z /a/b /c/d
run
run -x foo
rm -rf $d
