#!/bin/sh
# rivr - the cases of tests/tools/tee.rv (PROG=tee tests/tools/tee.sh DIR > tests/tools/tee.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf 'first\nsecond\n' > $d/in1
printf 'third\n' > $d/in2

printf '== stdout only\n'
$PROG < $d/in1 > $d/out 2> $d/err
echo "-- exit $?"
cat $d/out

printf '== two files\n'
$PROG $d/f1 $d/f2 < $d/in1 > $d/out 2> $d/err
echo "-- exit $?"
echo "OUT:"; cat $d/out
echo "F1:"; cat $d/f1
echo "F2:"; cat $d/f2

printf '== append\n'
$PROG -a $d/f1 < $d/in2 > $d/out 2> $d/err
echo "-- exit $?"
echo "OUT:"; cat $d/out
echo "F1:"; cat $d/f1

printf '== overwrite\n'
$PROG $d/f2 < $d/in2 > $d/out 2> $d/err
echo "-- exit $?"
echo "F2:"; cat $d/f2

printf '== bad file\n'
$PROG $d/nodir/x $d/f3 < $d/in2 > $d/out 2> $d/err
echo "-- exit $?"
echo "OUT:"; cat $d/out
echo "F3:"; cat $d/f3
sed "s|$d/||g; s/^/E: /" $d/err
rm -rf $d
