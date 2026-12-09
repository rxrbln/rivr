#!/bin/sh
# rivr - the cases of tests/tools/sync.rv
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
printf '== --help\n'
$PROG --help > $d/out 2> $d/err
echo "-- exit $?"
head -1 $d/out
sed 's/^/E: /' $d/err
run -x
rm -rf $d
