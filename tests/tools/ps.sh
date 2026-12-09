#!/bin/sh
# rivr - the cases of tests/tools/ps.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

echo "== default"
$PROG > "$d/out1" 2> "$d/err"
echo "-- exit $?"
head -n 1 "$d/out1" | awk '{ print $1, $2, $3, $4 }'

echo "== all -e"
$PROG -e > "$d/out2" 2> "$d/err"
echo "-- exit $?"
awk -v me="$$" 'NR > 1 && $1 == me { found=1 } END { print (found ? "self=ok" : "self=missing") }' "$d/out2"

echo "== full -ef"
$PROG -ef > "$d/out3" 2> "$d/err"
echo "-- exit $?"
head -n 1 "$d/out3" | awk '{ print $1, $2, $3, $4, $5, $6 }'

echo "== bsd aux"
$PROG aux > "$d/out4" 2> "$d/err"
echo "-- exit $?"
head -n 1 "$d/out4" | awk '{ print $1, $2, $3, $4, $5, $6, $7, $8 }'

echo "== custom -o with -p self"
$PROG -p $$ -o pid,ppid,uid,stat,comm,args > "$d/out5" 2> "$d/err"
echo "-- exit $?"
head -n 1 "$d/out5" | awk '{ print $1, $2, $3, $4, $5, $6 }'
awk -v me="$$" 'NR == 2 { print ($1 == me && $2 ~ /^[0-9]+$/ && $3 ~ /^[0-9]+$/ ? "row=ok" : "row=bad") }' "$d/out5"

echo "== errors"
$PROG -o bogus 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
rm -rf "$d"
