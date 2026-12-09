#!/bin/sh
# rivr - the cases of tests/tools/nice.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

echo "== print current niceness"
base=$($PROG)
echo "-- exit $?"
echo "$base" | grep -qE '^-?[0-9]+$' && echo "base=ok"

echo "== default +10 adjustment"
n1=$($PROG $PROG)
echo "-- exit $?"
expected=$((base + 10))
[ "$expected" -gt 19 ] && expected=19
[ "$n1" = "$expected" ] && echo "adj10=ok" || echo "adj10=bad($n1!=$expected)"

echo "== explicit -n 5 adjustment"
n2=$($PROG -n 5 $PROG)
echo "-- exit $?"
expected=$((base + 5))
[ "$expected" -gt 19 ] && expected=19
[ "$n2" = "$expected" ] && echo "adj5=ok" || echo "adj5=bad($n2!=$expected)"

echo "== errors"
$PROG -n 5 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
$PROG -n bogus echo hi 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
rm -rf "$d"
