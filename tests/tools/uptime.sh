#!/bin/sh
# rivr - the cases of tests/tools/uptime.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

echo "== default"
$PROG > "$d/out1" 2> "$d/err"
echo "-- exit $?"
grep -cE '^ [0-9]{2}:[0-9]{2}:[0-9]{2} up .*,  load average: [0-9]+\.[0-9]+, [0-9]+\.[0-9]+, [0-9]+\.[0-9]+$' "$d/out1"

echo "== pretty -p"
$PROG -p > "$d/out2" 2> "$d/err"
echo "-- exit $?"
grep -cE '^up [0-9]+ ' "$d/out2"

echo "== since -s"
$PROG -s > "$d/out3" 2> "$d/err"
echo "-- exit $?"
grep -cE '^[0-9]{4}-[0-9]{2}-[0-9]{2} [0-9]{2}:[0-9]{2}:[0-9]{2}$' "$d/out3"

echo "== errors"
$PROG extra 2> "$d/err"
echo "-- exit $?"
grep -q "extra operand" "$d/err" && echo "err_extra=ok"
rm -rf "$d"
