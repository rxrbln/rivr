#!/bin/sh
# rivr - the cases of tests/tools/readlink.rv (PROG=readlink tests/tools/readlink.sh DIR > tests/tools/readlink.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d/sub/deep" || exit 1
: > "$d/sub/deep/file.txt"
ln -s sub/deep/file.txt "$d/l1"
ln -s l1 "$d/l2"
ln -s sub/deep "$d/ldir"
abs=$(cd "$d" && /bin/pwd -P)
export LC_ALL=C

echo "== direct symlink"
$PROG "$d/l1"
echo "-- exit $?"

echo "== chained symlink (direct)"
$PROG "$d/l2"
echo "-- exit $?"

echo "== -n no newline"
printf '[%s]\n' "$($PROG -n "$d/l1")"

echo "== non-symlink fails silently"
out=$($PROG "$d/sub/deep/file.txt" 2>&1)
echo "-- exit $? out=[$out]"

echo "== -f canonicalize chain"
$PROG -f "$d/l2" | sed "s|$abs|DIR|g"
echo "-- exit $?"

echo "== -f with .. and dir symlink"
$PROG -f "$d/ldir/../deep/./file.txt" | sed "s|$abs|DIR|g"
echo "-- exit $?"

echo "== -f missing leaf allowed"
$PROG -f "$d/ldir/newfile.txt" | sed "s|$abs|DIR|g"
echo "-- exit $?"

echo "== -f missing intermediate fails"
$PROG -f "$d/no_such_dir/newfile.txt"
echo "-- exit $?"

rm -rf "$d"
