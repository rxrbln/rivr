#!/bin/sh
# rivr - the cases of tests/tools/shred.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d" || exit 1
export LC_ALL=C

echo "== overwrite changes content"
printf 'SECRET_DATA_1234567890_SECRET_DATA\n' > "$d/f1.txt"
cp "$d/f1.txt" "$d/f1.orig"
$PROG -n 2 "$d/f1.txt"
rc=$?
cmp -s "$d/f1.txt" "$d/f1.orig" && same=yes || same=no
echo "-- exit $rc size=$(wc -c < "$d/f1.txt" | tr -d ' ') same=$same"

echo "== -z final zero pass"
printf 'abcdef0123456789' > "$d/f2.txt"
$PROG -n 1 -z "$d/f2.txt"
rc=$?
nz=$(tr -d '\0' < "$d/f2.txt" | wc -c | tr -d ' ')
echo "-- exit $rc size=$(wc -c < "$d/f2.txt" | tr -d ' ') nonzero=$nz"

echo "== -s explicit size with -z"
: > "$d/f3.txt"
$PROG -n 0 -z -s 1K "$d/f3.txt"
rc=$?
nz=$(tr -d '\0' < "$d/f3.txt" | wc -c | tr -d ' ')
echo "-- exit $rc size=$(wc -c < "$d/f3.txt" | tr -d ' ') nonzero=$nz"

echo "== -u -v remove and verbose"
printf 'delete me\n' > "$d/f4.txt"
(cd "$d" && $PROG -n 2 -z -u -v f4.txt 2>&1)
echo "-- exit $? exists=$(test -e "$d/f4.txt" && echo yes || echo no)"

echo "== missing file fails"
$PROG "$d/missing" 2>/dev/null
echo "-- exit $?"

rm -rf "$d"
