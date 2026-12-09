#!/bin/sh
# rivr - the cases of tests/tools/nohup.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

echo "== basic command"
$PROG echo hello nohup
echo "-- exit $?"

echo "== ignores SIGHUP"
$PROG sh -c 'kill -HUP $$; echo survived'
echo "-- exit $?"

echo "== preserves exit status"
$PROG sh -c 'exit 42'
echo "-- exit $?"

echo "== errors"
$PROG 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
$PROG /nonexistent/rivr_nohup_cmd 2> "$d/err"
echo "-- exit $?"
grep -q "failed to run command" "$d/err" && echo "err_exec=ok"
rm -rf "$d"
