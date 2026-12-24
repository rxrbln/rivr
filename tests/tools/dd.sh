#!/bin/sh
# rivr - the cases of tests/tools/dd.rv (PROG=dd tests/tools/dd.sh DIR > tests/tools/dd.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf '0123456789abcdefghij' > $d/in
printf 'AAAAAAAAAA' > $d/base

printf '== copy stdin status=noxfer\n'
$PROG bs=4 count=3 status=noxfer < $d/in > $d/out 2> $d/err
echo "-- exit $?"
cat $d/out; echo
cat $d/err

printf '== if/of skip/count status=noxfer\n'
$PROG if=$d/in of=$d/o1 bs=4 skip=1 count=2 status=noxfer 2> $d/err
echo "-- exit $?"
cat $d/o1; echo
cat $d/err

printf '== status=none\n'
$PROG if=$d/in of=$d/o2 bs=5 count=2 status=none 2> $d/err
echo "-- exit $?"
cat $d/o2; echo
cat $d/err

printf '== ibs/obs reblock\n'
$PROG if=$d/in ibs=4 obs=3 status=noxfer > $d/out 2> $d/err
echo "-- exit $?"
cat $d/out; echo
cat $d/err

printf '== conv=sync\n'
$PROG bs=6 count=4 conv=sync status=noxfer < $d/in > $d/out 2> $d/err
echo "-- exit $?"
od -An -tx1 $d/out
cat $d/err

printf '== seek conv=notrunc\n'
cp $d/base $d/o3
$PROG if=$d/in of=$d/o3 bs=2 count=2 seek=2 conv=notrunc status=noxfer 2> $d/err
echo "-- exit $?"
cat $d/o3; echo
cat $d/err

printf '== seek truncate\n'
$PROG if=$d/in of=$d/o4 bs=2 count=2 seek=1 status=noxfer 2> $d/err
echo "-- exit $?"
od -An -tx1 $d/o4
cat $d/err

printf '== size suffixes\n'
$PROG if=$d/in bs=1w count=3c status=noxfer > $d/out 2> $d/err
echo "-- exit $?"
cat $d/out; echo
cat $d/err

printf '== status=progress\n'
$PROG if=$d/in of=$d/o5 bs=4 count=3 status=progress 2> $d/err
echo "-- exit $?"
cat $d/o5; echo
sed 's/copied, .*$/copied/' $d/err

printf '== conv=fsync\n'
$PROG if=$d/in of=$d/o6 bs=4 count=3 conv=fsync status=noxfer 2> $d/err
echo "-- exit $?"
cat $d/o6; echo
cat $d/err

printf '== conv=fdatasync to a pipe\n'
$PROG if=$d/in bs=4 count=3 conv=fdatasync status=noxfer 2> $d/err | cat
cat $d/err; echo

rm -rf $d
