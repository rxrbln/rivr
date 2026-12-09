#!/bin/sh
# rivr - the cases of tests/tools/time.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

echo "== default format"
$PROG echo hello > "$d/out" 2> "$d/err"
echo "-- exit $?"
cat "$d/out"
grep -cE '^real	[0-9]+m[0-9]+\.[0-9]{3}s$' "$d/err"
grep -cE '^user	[0-9]+m[0-9]+\.[0-9]{3}s$' "$d/err"
grep -cE '^sys	[0-9]+m[0-9]+\.[0-9]{3}s$' "$d/err"

echo "== posix -p format and exit status"
$PROG -p sh -c 'exit 13' > "$d/out" 2> "$d/err"
echo "-- exit $?"
grep -cE '^real [0-9]+\.[0-9]{2}$' "$d/err"
grep -cE '^user [0-9]+\.[0-9]{2}$' "$d/err"
grep -cE '^sys [0-9]+\.[0-9]{2}$' "$d/err"

echo "== errors"
$PROG 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
rm -rf "$d"
