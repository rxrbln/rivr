#!/bin/sh
# rivr - the cases of tests/tools/ln.rv (PROG=ln tests/tools/ln.sh DIR > tests/tools/ln.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d/dir" || exit 1
printf 'hello\n' > "$d/a.txt"
printf 'world\n' > "$d/b.txt"
export LC_ALL=C

echo "== hard link"
$PROG "$d/a.txt" "$d/hard.txt"
echo "-- exit $? same=$(test "$d/a.txt" -ef "$d/hard.txt" && echo yes || echo no)"

echo "== symlink"
$PROG -s a.txt "$d/sym.txt"
echo "-- exit $? target=$(readlink "$d/sym.txt")"

echo "== existing fails without -f"
$PROG -s b.txt "$d/sym.txt" 2>/dev/null
echo "-- exit $? target=$(readlink "$d/sym.txt")"

echo "== -sf replaces existing"
$PROG -sf b.txt "$d/sym.txt"
echo "-- exit $? target=$(readlink "$d/sym.txt")"

echo "== multiple into dir"
$PROG "$d/a.txt" "$d/b.txt" "$d/dir"
echo "-- exit $? a=$(test "$d/a.txt" -ef "$d/dir/a.txt" && echo yes) b=$(test "$d/b.txt" -ef "$d/dir/b.txt" && echo yes)"

echo "== missing operand"
$PROG 2>/dev/null
echo "-- exit $?"

echo "== -sfn replaces symlink to dir"
mkdir -p "$d/d1" "$d/d2"
$PROG -s "$d/d1" "$d/dlink"
$PROG -sfn "$d/d2" "$d/dlink"
echo "-- exit $? target=$(readlink "$d/dlink" | sed "s|$d|DIR|g") inside_d1=$(test -e "$d/d1/d2" && echo yes || echo no)"

rm -rf "$d"
