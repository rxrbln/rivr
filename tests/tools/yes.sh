#!/bin/sh
# rivr - the cases of tests/tools/yes.rv (PROG=yes tests/tools/yes.sh DIR > tests/tools/yes.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

run() {
	n=$1
	shift
	printf '== -n %s %s\n' "$n" "$*"
	$PROG "$@" 2> /dev/null | head -n "$n"
	echo "-- exit $?"
}

run 5
run 3 hello
run 2 a b c
run 2 -- -n
rm -rf $d
