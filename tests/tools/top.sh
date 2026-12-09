#!/bin/sh
# rivr - the cases of tests/tools/top.rv: runs $PROG in batch mode against
# live /proc and normalizes dynamic fields (uptime, PIDs, CPU, memory) for
# deterministic verification.
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

echo "== batch -n 1"
$PROG -b -n 1 > "$d/out1" 2> "$d/err"
echo "-- exit $?"
grep -c '^top - up ' "$d/out1"
grep -c '^Tasks: ' "$d/out1"
grep -c '^%Cpu(s):' "$d/out1"
grep -c '^KiB Mem :' "$d/out1"
grep -c '^KiB Swap:' "$d/out1"
grep -c '^    PID   UID S  %CPU  %MEM   RSS(K)    TIME+ COMMAND$' "$d/out1"
# at least one process row (our own process or shell)
awk 'NR > 7 && NF >= 8 { c++ } END { print (c > 0 ? "rows=ok" : "rows=0") }' "$d/out1"

echo "== filter -p self"
$PROG -b -n 1 -p $$ > "$d/out2" 2> "$d/err"
echo "-- exit $?"
awk -v me="$$" 'NR > 7 && NF >= 8 { n++; if ($1 == me) m++ } END { print "n=" n " self=" m }' "$d/out2"

echo "== two iterations -o pid"
$PROG -b -n 2 -d 0.01 -o pid > "$d/out3" 2> "$d/err"
echo "-- exit $?"
grep -c '^top - up ' "$d/out3"
# verify PIDs in first snapshot are sorted ascending
awk '/^    PID/{ s++; next } s == 1 && /^top - /{ exit } s == 1 && NF >= 8 { if (p && $1 < p) bad=1; p=$1; c++ } END { print (c > 0 && !bad ? "sorted=ok" : "sorted=bad") }' "$d/out3"

echo "== sort -o mem"
$PROG -b -n 1 -o mem > "$d/out4" 2> "$d/err"
echo "-- exit $?"
awk 'NR > 7 && NF >= 8 { if (prev != "" && $6 + 0 > prev + 0) bad=1; prev=$6; c++ } END { print (c > 0 && !bad ? "mem=ok" : "mem=bad") }' "$d/out4"

echo "== errors"
$PROG -o bogus > /dev/null 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
$PROG -d nope > /dev/null 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
$PROG --help > "$d/help" 2>&1
echo "-- exit $?"
head -n 1 "$d/help"
