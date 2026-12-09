#!/bin/sh
# rivr - the cases of tests/tools/realpath.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d/a/b" || exit 1
printf 'hi\n' > "$d/a/b/file.txt"
ln -s a/b/file.txt "$d/link1"
ln -s link1 "$d/link2"
ln -s nonexistent "$d/dangling"
export LC_ALL=C

base=$(cd "$d" && pwd -P)
norm() { sed "s|$base|BASE|g"; }

echo "== dot and dotdot"
$PROG "$d/a/./b/../b/file.txt" | norm
echo "-- exit $?"

echo "== symlink chain"
$PROG "$d/link2" | norm
echo "-- exit $?"

echo "== -s no-symlinks"
$PROG -s "$d/a/../link2" | norm
echo "-- exit $?"

echo "== default missing final component ok"
$PROG "$d/a/b/newfile" | norm
echo "-- exit $?"

echo "== -e missing fails"
$PROG -e "$d/a/b/newfile" 2>/dev/null
echo "-- exit $?"

echo "== -e existing succeeds"
$PROG -e "$d/link1" | norm
echo "-- exit $?"

echo "== -m missing intermediate ok"
$PROG -m "$d/no/such/../dir/file" | norm
echo "-- exit $?"

echo "== -z zero delimiter"
$PROG -z "$d/a/b/file.txt" "$d/link1" | tr '\0' '|' | norm
echo
echo "-- exit $?"

echo "== dangling symlink with -e fails"
$PROG -e "$d/dangling" 2>/dev/null
echo "-- exit $?"

rm -rf "$d"
