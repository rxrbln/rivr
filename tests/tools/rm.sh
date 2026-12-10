#!/bin/sh
# rivr - the cases of tests/tools/rm.rv (PROG=rm tests/tools/rm.sh DIR > tests/tools/rm.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d/tree/sub/deep" "$d/keep" || exit 1
echo hi > "$d/f1"
echo hi > "$d/f2"
echo hi > "$d/tree/a"
echo hi > "$d/tree/sub/deep/b"
echo stay > "$d/keep/orig"
ln -s "$d/keep" "$d/tree/symdir"
export LC_ALL=C

echo "== files"
$PROG "$d/f1" "$d/f2"
echo "-- exit $? f1=$(test -e "$d/f1" && echo yes || echo no)"

echo "== missing without -f"
$PROG "$d/nope" 2>/dev/null
echo "-- exit $?"

echo "== missing with -f"
$PROG -f "$d/nope"
echo "-- exit $?"

echo "== -f no args"
$PROG -f
echo "-- exit $?"

echo "== dir without -r"
$PROG "$d/tree" 2>/dev/null
echo "-- exit $? exists=$(test -d "$d/tree" && echo yes || echo no)"

echo "== -r recursive (does not follow symlinked dir)"
$PROG -r "$d/tree"
echo "-- exit $? tree=$(test -e "$d/tree" && echo yes || echo no) keep=$(test -f "$d/keep/orig" && echo yes || echo no)"

echo "== -Rf missing"
$PROG -Rf "$d/nope"
echo "-- exit $?"

echo "== -v verbose"
mkdir -p "$d/vdir"
echo x > "$d/vdir/f"
$PROG -rv "$d/vdir" | sed "s|$d|DIR|g"
echo "-- exit $?"

rm -rf "$d"
