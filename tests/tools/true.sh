#!/bin/sh
# rivr - the cases of tests/tools/true.rv (PROG=/bin/true tests/tools/true.sh DIR > tests/tools/true.expect)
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

run
run a b c
run --ignored
rm -rf $d
