#!/bin/sh
# rivr - the cases of tests/tools/pgrep.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

tag="rivr_pgrep_tag_$$"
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

echo "== match -f count"
$PROG -f -c "$tag"
echo "-- exit $?"

echo "== match -f -i case-insensitive"
$PROG -f -i -c "RIVR_PGREP_TAG_$$"
echo "-- exit $?"

echo "== match -f -o oldest and -n newest"
old=$($PROG -f -o "$tag")
new=$($PROG -f -n "$tag")
[ "$old" = "$p1" ] && echo "oldest=ok" || echo "oldest=bad($old!=$p1)"
[ "$new" = "$p2" ] && echo "newest=ok" || echo "newest=bad($new!=$p2)"

echo "== list -l and -a"
$PROG -f -o -l "$tag" | awk -v p="$p1" '{ print ($1 == p && $2 != "" ? "list_l=ok" : "list_l=bad") }'
$PROG -f -o -a "$tag" | grep -q "$tag one" && echo "list_a=ok"

echo "== uid -u and -x"
myuid=$(id -u)
$PROG -f -u "$myuid" -c "$tag"
echo "-- exit $?"

echo "== no match"
$PROG -c "definitely_no_such_proc_xyz_999"
echo "-- exit $?"

echo "== errors"
$PROG -n -o foo 2> "$d/err"
echo "-- exit $?"
grep -q "mutually exclusive" "$d/err" && echo "err_no=ok"
$PROG -u 4294967296 x 2> "$d/err"
echo "-- exit $?"
grep -q "invalid user ID" "$d/err" && echo "err_uid=ok"
