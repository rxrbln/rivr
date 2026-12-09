#!/bin/sh
# rivr - the cases of tests/tools/losetup.rv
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

printf '== -d missing\n'
$PROG -d > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== -d enoent\n'
$PROG -d $d/no_loop > $d/out 2> $d/err
echo "-- exit $?"
sed "s|$d|DIR|g; s/^/E: /" $d/err

printf '== one arg\n'
$PROG /dev/loop0 > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== attach enoent\n'
$PROG -r -o 512 /dev/loop0 $d/no_file > $d/out 2> $d/err
echo "-- exit $?"
sed "s|$d|DIR|g; s/^/E: /" $d/err

printf '== -x\n'
$PROG -x > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err
rm -rf $d
