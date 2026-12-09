#!/bin/sh
# rivr - the cases of tests/tools/pkill.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

tag="rivr_pkill_tag_$$"
pids=""
cleanup() {
	for p in $pids; do
		kill -9 "$p" 2>/dev/null
	done
	rm -rf "$d"
}
trap cleanup EXIT

sh -c "sleep 30 # $tag one" &
p1=$!
sleep 0.05
sh -c "sleep 30 # $tag two" &
p2=$!
pids="$p1 $p2"
sleep 0.05

echo "== pkill -n -KILL newest"
$PROG -KILL -f -n -c "$tag"
echo "-- exit $?"
sleep 0.05
kill -0 "$p2" 2>/dev/null && echo "p2=alive" || echo "p2=dead"

echo "== pkill -s TERM remaining"
$PROG -s TERM -f -c "$tag"
echo "-- exit $?"
sleep 0.05
kill -0 "$p1" 2>/dev/null && echo "p1=alive" || echo "p1=dead"

echo "== pkill no match"
$PROG -f -c "$tag"
echo "-- exit $?"
