#!/bin/sh
# rivr - the cases of tests/tools/kill.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

pids=""
cleanup() {
	for p in $pids; do
		kill -9 "$p" 2>/dev/null
	done
	rm -rf "$d"
}
trap cleanup EXIT

echo "== list signals"
$PROG -l > "$d/list" 2> "$d/err"
echo "-- exit $?"
grep -q 'HUP' "$d/list" && grep -q 'TERM' "$d/list" && grep -q 'KILL' "$d/list" && echo "list=ok"

echo "== lookup by number and name"
$PROG -l 9 15 143 TERM SIGKILL hup
echo "-- exit $?"

echo "== signal 0 on self"
$PROG -0 $$
echo "-- exit $?"

echo "== terminate child with default SIGTERM"
sh -c 'trap "exit 42" TERM; while true; do sleep 1; done' &
p1=$!
pids="$pids $p1"
sleep 0.05
$PROG "$p1"
echo "-- exit $?"
wait "$p1"
echo "-- killed=$?"

echo "== terminate multiple with -s KILL"
sleep 30 &
p2=$!
sleep 30 &
p3=$!
pids="$pids $p2 $p3"
sleep 0.05
$PROG -s KILL "$p2" "$p3"
echo "-- exit $?"
sleep 0.05
$PROG -0 "$p2" 2>/dev/null && echo "p2=alive" || echo "p2=dead"
$PROG -0 "$p3" 2>/dev/null && echo "p3=alive" || echo "p3=dead"

echo "== errors"
$PROG 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
$PROG -BOGUS 1 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
$PROG notapid 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
