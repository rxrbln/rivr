#!/bin/sh
# rivr - the cases of tests/tools/uname.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

cmp_gnu() {
	printf '== %s\n' "$*"
	uname "$@" > $d/gnu 2>/dev/null
	$PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	if cmp -s $d/gnu $d/out; then
		echo "match"
	else
		diff -u $d/gnu $d/out
	fi
	sed 's/^/E: /' $d/err
}

run_err() {
	printf '== %s\n' "$*"
	$PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	cat $d/out
	sed 's/^/E: /' $d/err
}

cmp_gnu
cmp_gnu -s
cmp_gnu -n
cmp_gnu -r
cmp_gnu -v
cmp_gnu -m
cmp_gnu -o
cmp_gnu -a
cmp_gnu -srm
run_err extra
run_err -x
rm -rf $d
