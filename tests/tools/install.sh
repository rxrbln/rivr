#!/bin/sh
# rivr - the cases of tests/tools/install.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
umask 022
mkdir -p "$d/src" "$d/target" || exit 1
printf 'payload one\n' > "$d/src/a.txt"
printf 'payload two\n' > "$d/src/b.txt"
touch -d @1700000000 "$d/src/a.txt"
export LC_ALL=C

echo "== default install (mode 755)"
$PROG "$d/src/a.txt" "$d/a_inst"
echo "-- exit $? mode=$(stat -c %a "$d/a_inst") content=$(cat "$d/a_inst")"

echo "== -m octal and -p preserve"
$PROG -m 640 -p "$d/src/a.txt" "$d/a_640"
echo "-- exit $? mode=$(stat -c %a "$d/a_640") mtime=$(stat -c %Y "$d/a_640")"

echo "== -m symbolic"
$PROG -m u=rw,g=r,o= "$d/src/b.txt" "$d/b_sym"
echo "-- exit $? mode=$(stat -c %a "$d/b_sym") content=$(cat "$d/b_sym")"

echo "== -d create directories"
$PROG -d -m 750 "$d/newdir/sub/leaf"
echo "-- exit $? isdir=$(test -d "$d/newdir/sub/leaf" && echo yes || echo no) mode=$(stat -c %a "$d/newdir/sub/leaf")"

echo "== -D create leading dirs and -v"
(cd "$d" && $PROG -D -v -m 644 src/a.txt deep/path/out.txt)
echo "-- exit $? mode=$(stat -c %a "$d/deep/path/out.txt") content=$(cat "$d/deep/path/out.txt")"

echo "== -t target directory"
$PROG -t "$d/target" -m 600 "$d/src/a.txt" "$d/src/b.txt"
echo "-- exit $? a=$(cat "$d/target/a.txt") b=$(cat "$d/target/b.txt") mode=$(stat -c %a "$d/target/a.txt")"

echo "== -o/-g current uid/gid"
uid=$(id -u)
gid=$(id -g)
$PROG -o "$uid" -g "$gid" -m 644 "$d/src/a.txt" "$d/own.txt"
echo "-- exit $? content=$(cat "$d/own.txt")"

echo "== missing source fails"
$PROG "$d/nope" "$d/fail.txt" 2>/dev/null
echo "-- exit $?"

rm -rf "$d"
