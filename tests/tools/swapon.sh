#!/bin/sh
# rivr - the cases of tests/tools/swapon.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf '== -s\n'
$PROG -s > $d/out 2> $d/err
echo "-- exit $?"
# procfs reports a zero file size even when a read returns data.
diff -u /proc/swaps "$d/out" && echo "match"
sed 's/^/E: /' $d/err

printf '== --help\n'
$PROG --help > $d/out 2> $d/err
echo "-- exit $?"
head -1 $d/out
sed 's/^/E: /' $d/err

printf '== nonroot/enoent\n'
$PROG -p 10 -d $d/no_swap > $d/out 2> $d/err
echo "-- exit $?"
grep -q '^swapon: .*no_swap: ' $d/err && echo "err_ok"

printf '== -x\n'
$PROG -x > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err
rm -rf $d
