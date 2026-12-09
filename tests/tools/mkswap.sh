#!/bin/sh
# rivr - the cases of tests/tools/mkswap.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

dd if=/dev/zero of=$d/swap bs=1024 count=64 2>/dev/null
printf '== -L TESTSWAP\n'
$PROG -L TESTSWAP $d/swap > $d/out 2> $d/err
echo "-- exit $?"
cat $d/out
sed 's/^/E: /' $d/err
printf 'hdr: '
od -An -tx4 -j 1024 -N 12 $d/swap | tr -s ' '
printf 'lbl: '
dd if=$d/swap bs=1 skip=1052 count=8 2>/dev/null
echo
printf 'sig: '
dd if=$d/swap bs=1 skip=4086 count=10 2>/dev/null
echo

printf '== explicit blocks 48\n'
$PROG $d/swap 48 > $d/out 2> $d/err
echo "-- exit $?"
cat $d/out
sed 's/^/E: /' $d/err
printf 'hdr: '
od -An -tx4 -j 1024 -N 12 $d/swap | tr -s ' '

dd if=/dev/zero of=$d/small bs=1024 count=16 2>/dev/null
printf '== too small\n'
$PROG $d/small > $d/out 2> $d/err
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
