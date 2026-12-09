#!/bin/sh
# rivr - the cases of tests/tools/truncate.rv (PROG=truncate tests/tools/truncate.sh DIR > tests/tools/truncate.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d" || exit 1
printf '0123456789' > "$d/f"
printf 'abcdef' > "$d/ref"
export LC_ALL=C

echo "== shrink to 4"
$PROG -s 4 "$d/f"
echo "-- exit $? size=$(stat -c %s "$d/f") content=$(cat "$d/f")"

echo "== extend +6"
$PROG -s +6 "$d/f"
echo "-- exit $? size=$(stat -c %s "$d/f")"

echo "== shrink -3"
$PROG -s -3 "$d/f"
echo "-- exit $? size=$(stat -c %s "$d/f")"

echo "== suffix 2K"
$PROG -s 2K "$d/kfile"
echo "-- exit $? size=$(stat -c %s "$d/kfile")"

echo "== -c missing"
$PROG -c -s 10 "$d/nope"
echo "-- exit $? exists=$(test -e "$d/nope" && echo yes || echo no)"

echo "== -r reference"
$PROG -r "$d/ref" "$d/rfile"
echo "-- exit $? size=$(stat -c %s "$d/rfile")"

echo "== missing size/ref"
$PROG "$d/f" 2>/dev/null
echo "-- exit $?"

rm -rf "$d"
