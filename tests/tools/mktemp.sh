#!/bin/sh
# rivr - the cases of tests/tools/mktemp.rv (PROG=mktemp tests/tools/mktemp.sh DIR > tests/tools/mktemp.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d" || exit 1
export LC_ALL=C

echo "== file in -p DIR"
p=$($PROG -p "$d")
echo "-- exit $? file=$(test -f "$p" && echo yes) mode=$(stat -c %a "$p") base=$(basename "$p" | sed 's/^tmp\..*/tmp.OK/')"

echo "== -d dir with template"
p=$($PROG -d "$d/my.XXXXXX")
echo "-- exit $? dir=$(test -d "$p" && echo yes) mode=$(stat -c %a "$p") len=$(basename "$p" | wc -c | tr -d ' ')"

echo "== -u dry run"
p=$($PROG -u "$d/dry.XXXXXX")
echo "-- exit $? exists=$(test -e "$p" && echo yes || echo no) len=$(basename "$p" | wc -c | tr -d ' ')"

echo "== missing parent fails quietly (-q)"
out=$($PROG -q "$d/nope/bad.XXXXXX" 2>&1)
echo "-- exit $? out=[$out]"

echo "== too few X fails"
$PROG "$d/bad.XX" 2>/dev/null
echo "-- exit $?"

rm -rf "$d"
