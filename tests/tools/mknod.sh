#!/bin/sh
# rivr - the cases of tests/tools/mknod.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf '== fifo\n'
$PROG $d/p1 p > $d/out 2> $d/err
echo "-- exit $?"
[ -p $d/p1 ] && echo "is_fifo"
sed 's/^/E: /' $d/err

printf '== fifo -m 600\n'
$PROG -m 600 $d/p2 p > $d/out 2> $d/err
echo "-- exit $?"
[ -p $d/p2 ] && echo "is_fifo"
stat -c '%a' $d/p2
sed 's/^/E: /' $d/err

printf '== exists\n'
$PROG $d/p1 p > $d/out 2> $d/err
echo "-- exit $?"
sed "s|$d|DIR|g; s/^/E: /" $d/err

printf '== fifo extra\n'
$PROG $d/p3 p 1 2 > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== blk missing maj/min\n'
$PROG $d/b1 b > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== bad type\n'
$PROG $d/x1 q > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== bad mode\n'
$PROG -m 999 $d/p4 p > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== missing\n'
$PROG > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== -x\n'
$PROG -x > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err
rm -rf $d
