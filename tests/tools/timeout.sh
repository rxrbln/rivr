#!/bin/sh
# rivr - the cases of tests/tools/timeout.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

echo "== finishes before timeout"
$PROG 5 sh -c 'echo ok; exit 7'
echo "-- exit $?"

echo "== times out with exit 124"
$PROG 0.05 sleep 5
echo "-- exit $?"

echo "== preserve status on timeout"
$PROG --preserve-status -s KILL 0.05 sleep 5
echo "-- exit $?"

echo "== kill-after on ignored TERM"
$PROG -k 0.05 0.05 sh -c 'trap "" TERM; sleep 5'
echo "-- exit $?"

echo "== zero disables timeout"
$PROG 0 echo no-limit
echo "-- exit $?"

echo "== errors"
$PROG 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
$PROG bad echo hi 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
rm -rf "$d"
