#!/bin/sh
# rivr - the cases of tests/tools/cp.rv (PROG=cp tests/tools/cp.sh DIR > tests/tools/cp.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
umask 022
mkdir -p "$d/src/sub" "$d/dest" || exit 1
printf 'hello world\n' > "$d/src/a.txt"
printf 'second file\n' > "$d/src/b.txt"
printf 'nested data\n' > "$d/src/sub/c.txt"
chmod 750 "$d/src/a.txt"
touch -d @1700000000 "$d/src/a.txt"
ln -s a.txt "$d/src/link.txt"
export LC_ALL=C

echo "== single file"
$PROG "$d/src/a.txt" "$d/copy1.txt"
echo "-- exit $? content=$(cat "$d/copy1.txt")"

echo "== -p preserve mode and mtime"
$PROG -p "$d/src/a.txt" "$d/copy_p.txt"
echo "-- exit $? mode=$(stat -c %a "$d/copy_p.txt") mtime=$(stat -c %Y "$d/copy_p.txt")"

echo "== -f overwrite readonly"
printf 'old\n' > "$d/ro.txt"
chmod 444 "$d/ro.txt"
$PROG -f "$d/src/b.txt" "$d/ro.txt"
echo "-- exit $? content=$(cat "$d/ro.txt")"

echo "== multiple into dir"
$PROG "$d/src/a.txt" "$d/src/b.txt" "$d/dest"
echo "-- exit $? a=$(cat "$d/dest/a.txt") b=$(cat "$d/dest/b.txt")"

echo "== dir without -r fails"
$PROG "$d/src" "$d/nodir" 2>/dev/null
echo "-- exit $?"

echo "== -a archive recursive with symlink"
$PROG -a "$d/src" "$d/arch"
echo "-- exit $? c=$(cat "$d/arch/sub/c.txt") mode=$(stat -c %a "$d/arch/a.txt") mtime=$(stat -c %Y "$d/arch/a.txt") link=$(readlink "$d/arch/link.txt")"

echo "== -rP recursive no-deref"
$PROG -rP "$d/src" "$d/rec"
echo "-- exit $? c=$(cat "$d/rec/sub/c.txt") link=$(readlink "$d/rec/link.txt")"

echo "== --reflink=auto and --reflink=never"
$PROG --reflink=auto "$d/src/a.txt" "$d/ref_auto.txt"
rc1=$?
$PROG --reflink=never "$d/src/b.txt" "$d/ref_never.txt"
rc2=$?
echo "-- exit $rc1,$rc2 auto=$(cat "$d/ref_auto.txt") never=$(cat "$d/ref_never.txt")"

echo "== --reflink=bogus fails"
$PROG --reflink=bogus "$d/src/a.txt" "$d/ref_bad.txt" 2>/dev/null
echo "-- exit $?"

echo "== -v verbose"
$PROG -v "$d/src/a.txt" "$d/verb.txt" | sed "s|$d|DIR|g"
echo "-- exit $?"

echo "== -n no-clobber"
printf 'keepme\n' > "$d/noclob.txt"
$PROG -n "$d/src/a.txt" "$d/noclob.txt"
echo "-- exit $? content=$(cat "$d/noclob.txt")"

echo "== -u update"
printf 'newer\n' > "$d/upd.txt"
touch -d @1800000000 "$d/upd.txt"
$PROG -u "$d/src/a.txt" "$d/upd.txt"
echo "-- skip newer exit $? content=$(cat "$d/upd.txt")"
touch -d @1600000000 "$d/upd.txt"
$PROG -u "$d/src/a.txt" "$d/upd.txt"
echo "-- overwrite older exit $? content=$(cat "$d/upd.txt")"

rm -rf "$d"
