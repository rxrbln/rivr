#!/bin/sh
# rivr - the cases of tests/tools/less.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

printf 'one\n\n\ntwo\nThree\nfour\n' > "$d/a"
printf 'alpha\nbeta\n' > "$d/b"
printf '01234567890123456789012345678901234567890123456789012345678901234567890123456789EXTRA\n' > "$d/long"

echo "== stdin"
printf 'hello\nworld\n' | $PROG
echo "-- exit $?"

echo "== line numbers and squeeze -N -s"
$PROG -N -s "$d/a"
echo "-- exit $?"

echo "== start +4"
$PROG +4 "$d/a"
echo "-- exit $?"

echo "== search -i -p three"
$PROG -i -p three "$d/a"
echo "-- exit $?"

echo "== chop -S"
$PROG -S "$d/long"
echo "-- exit $?"

echo "== multiple files"
$PROG "$d/a" "$d/b"
echo "-- exit $?"

echo "== missing file"
$PROG "$d/nope" > /dev/null 2> "$d/err"
echo "-- exit $?"
sed "s|$d/||g" "$d/err"

echo "== help"
$PROG --help | head -n 1
echo "-- exit $?"

echo "== columns of UTF-8 text"
i=0
while [ $i -lt 30 ]; do printf 'äö日'; i=$((i+1)); done > "$d/wide"
$PROG -S "$d/wide"
echo "-- exit $?"

rm -rf "$d"
