#!/bin/sh
# rivr - the cases of tests/tools/mkdir.rv (PROG=mkdir tests/tools/mkdir.sh DIR > tests/tools/mkdir.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
umask 022
mkdir -p "$d" || exit 1
export LC_ALL=C

echo "== single"
$PROG "$d/a"
echo "-- exit $? dir=$(test -d "$d/a" && echo yes || echo no)"

echo "== multiple"
$PROG "$d/b" "$d/c"
echo "-- exit $? b=$(test -d "$d/b" && echo yes) c=$(test -d "$d/c" && echo yes)"

echo "== existing fails"
$PROG "$d/a" 2>/dev/null
echo "-- exit $?"

echo "== -p nested and existing"
$PROG -p "$d/p/q/r" "$d/a"
echo "-- exit $? r=$(test -d "$d/p/q/r" && echo yes)"

echo "== -m 0700"
$PROG -m 0700 "$d/priv"
echo "-- exit $? mode=$(stat -c %a "$d/priv")"

echo "== -p -m 0750"
$PROG -p -m 0750 "$d/x/y/z"
echo "-- exit $? y=$(stat -c %a "$d/x/y") z=$(stat -c %a "$d/x/y/z")"

echo "== missing operand"
$PROG 2>/dev/null
echo "-- exit $?"

echo "== -v verbose"
$PROG -v "$d/v1" | sed "s|$d|DIR|g"
$PROG -pv "$d/v1/v2/v3" | sed "s|$d|DIR|g"
echo "-- exit $?"

rm -rf "$d"
