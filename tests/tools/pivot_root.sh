#!/bin/sh
# rivr - the cases of tests/tools/pivot_root.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf '== --help\n'
$PROG --help > $d/out 2> $d/err
echo "-- exit $?"
head -1 $d/out
sed 's/^/E: /' $d/err

printf '== missing 0\n'
$PROG > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== missing 1\n'
$PROG $d > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== extra\n'
$PROG a b c > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== unpriv\n'
$PROG $d/a $d/b > $d/out 2> $d/err
echo "-- exit $?"
grep -q '^pivot_root: failed to change root from ' $d/err && echo "err_ok"

printf '== -x\n'
$PROG -x > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err
rm -rf $d
