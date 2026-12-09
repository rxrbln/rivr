#!/bin/sh
# rivr - the cases of tests/tools/more.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

printf 'one\n\n\ntwo\nthree\nfour\n' > "$d/a"
printf 'alpha\nbeta\n' > "$d/b"

echo "== stdin"
printf 'hello\nworld\n' | $PROG
echo "-- exit $?"

echo "== squeeze -s"
$PROG -s "$d/a"
echo "-- exit $?"

echo "== start +4"
$PROG +4 "$d/a"
echo "-- exit $?"

echo "== multiple files"
(cd "$d" && "$OLDPWD/$PROG" a b)
echo "-- exit $?"

echo "== missing file"
$PROG "$d/nope" > /dev/null 2> "$d/err"
echo "-- exit $?"
sed "s|$d/||g" "$d/err"

echo "== help"
$PROG --help | head -n 1
echo "-- exit $?"

rm -rf "$d"
