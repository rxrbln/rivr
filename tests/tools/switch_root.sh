#!/bin/sh
# rivr - the cases of tests/tools/switch_root.rv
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

printf '== bad console\n'
$PROG -c $d/no_con $d /sbin/init > $d/out 2> $d/err
echo "-- exit $?"
sed "s|$d|DIR|g; s/^/E: /" $d/err

printf '== bad newroot\n'
$PROG $d/no_root /sbin/init > $d/out 2> $d/err
echo "-- exit $?"
sed "s|$d|DIR|g; s/^/E: /" $d/err

printf '== unpriv move\n'
$PROG $d /sbin/init --flag > $d/out 2> $d/err
echo "-- exit $?"
grep -q '^switch_root: cannot move ' $d/err && echo "err_ok"

printf '== -x\n'
$PROG -x > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err
rm -rf $d
