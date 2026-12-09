#!/bin/sh
# rivr - the cases of tests/tools/shuf.rv (PROG=shuf tests/tools/shuf.sh DIR > tests/tools/shuf.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf 'alpha\nbeta\ngamma\ndelta\nepsilon\n' > $d/a
printf '0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef' > $d/seed

echo "== permute file (sorted)"
$PROG $d/a | sort
echo "-- exit $?"

echo "== -i 1-6 (sorted)"
$PROG -i 1-6 | sort -n
echo "-- exit $?"

echo "== -e a b c d (sorted)"
$PROG -e a b c d | sort
echo "-- exit $?"

echo "== -n 3 count"
$PROG -n 3 $d/a | wc -l | tr -d ' '
echo "-- exit $?"

echo "== -r -n 10 -e x y"
$PROG -r -n 10 -e x y | grep -c '^[xy]$'
echo "-- exit $?"

echo "== -z -e foo bar (tr NUL to NL, sorted)"
$PROG -z -e foo bar | tr '\0' '\n' | sort
echo "-- exit $?"

echo "== --random-source deterministic"
$PROG --random-source=$d/seed -i 1-10 > $d/r1
$PROG --random-source=$d/seed -i 1-10 > $d/r2
cmp -s $d/r1 $d/r2 && echo "deterministic"
echo "-- exit $?"

rm -rf $d
