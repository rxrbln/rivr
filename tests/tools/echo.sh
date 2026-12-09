#!/bin/sh
# rivr - the cases of tests/tools/echo.rv (PROG=/bin/echo tests/tools/echo.sh DIR > tests/tools/echo.expect)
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

run_hex() {
	printf '== hex %s\n' "$*"
	$PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	od -An -tx1 $d/out
	sed 's/^/E: /' $d/err
}

run
run hello
run hello world
run -n hello world
run -n
run -E 'a\nb\tc'
run -e 'a\nb\tc\r\e\\'
run -ne 'one\ntwo'
run -eE 'a\nb'
run -Ee 'a\nb'
run -e 'before\cafter' ignored
run -e '\0101\0102\0103'
run -e '\x41\x42\x61'
run -e '\x4\xzz\q'
run -x hello
run - hello
run -- hello
run -nx hello
run_hex -e '\a\b\f\v\0\0101\x00\x7f'
rm -rf $d
