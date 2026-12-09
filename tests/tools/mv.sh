#!/bin/sh
# rivr - the cases of tests/tools/mv.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
umask 022
mkdir -p "$d/dir" "$d/sub/nested" || exit 1
printf 'alpha\n' > "$d/a.txt"
printf 'beta\n' > "$d/b.txt"
printf 'gamma\n' > "$d/c.txt"
printf 'existing\n' > "$d/exist.txt"
printf 'keep\n' > "$d/keep.txt"
printf 'deep\n' > "$d/sub/nested/f.txt"
export LC_ALL=C

echo "== simple rename"
$PROG "$d/a.txt" "$d/a2.txt"
echo "-- exit $? old=$(test -e "$d/a.txt" && echo yes || echo no) new=$(cat "$d/a2.txt")"

echo "== -v verbose"
(cd "$d" && $PROG -v a2.txt a3.txt)
echo "-- exit $? content=$(cat "$d/a3.txt")"

echo "== -n no-clobber"
$PROG -n "$d/b.txt" "$d/exist.txt"
echo "-- exit $? src=$(test -e "$d/b.txt" && echo yes || echo no) dst=$(cat "$d/exist.txt")"

echo "== -f overwrite"
$PROG -f "$d/b.txt" "$d/exist.txt"
echo "-- exit $? src=$(test -e "$d/b.txt" && echo yes || echo no) dst=$(cat "$d/exist.txt")"

echo "== multiple into directory"
$PROG "$d/a3.txt" "$d/c.txt" "$d/dir"
echo "-- exit $? a3=$(cat "$d/dir/a3.txt") c=$(cat "$d/dir/c.txt")"

echo "== -t target directory"
$PROG -t "$d/dir" "$d/exist.txt" "$d/keep.txt"
echo "-- exit $? exist=$(cat "$d/dir/exist.txt") keep=$(cat "$d/dir/keep.txt")"

echo "== rename directory"
$PROG "$d/sub" "$d/sub2"
echo "-- exit $? old=$(test -e "$d/sub" && echo yes || echo no) deep=$(cat "$d/sub2/nested/f.txt")"

echo "== missing source fails"
$PROG "$d/nope" "$d/out" 2>/dev/null
echo "-- exit $?"

rm -rf "$d"
