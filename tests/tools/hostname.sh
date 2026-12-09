#!/bin/sh
# rivr - the cases of tests/tools/hostname.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf '== default\n'
hostname > $d/host 2>/dev/null
$PROG > $d/out 2> $d/err
echo "-- exit $?"
if cmp -s $d/host $d/out; then
	echo "match"
else
	diff -u $d/host $d/out
fi
sed 's/^/E: /' $d/err

printf '== --help\n'
$PROG --help > $d/out 2> $d/err
echo "-- exit $?"
head -1 $d/out
sed 's/^/E: /' $d/err

printf '== extra\n'
$PROG a b > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== -x\n'
$PROG -x > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err
rm -rf $d
