#!/bin/sh
# rivr - the cases of tests/tools/touch.rv (PROG=touch tests/tools/touch.sh DIR > tests/tools/touch.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d" || exit 1
export LC_ALL=C TZ=UTC

echo "== create new file"
$PROG "$d/new"
echo "-- exit $? exists=$(test -f "$d/new" && echo yes || echo no)"

echo "== -c does not create"
$PROG -c "$d/missing"
echo "-- exit $? exists=$(test -e "$d/missing" && echo yes || echo no)"

echo "== -d @epoch"
$PROG -d @1700000000 "$d/ref"
echo "-- exit $? mtime=$(stat -c %Y "$d/ref")"

echo "== -r reference"
$PROG -r "$d/ref" "$d/copy"
echo "-- exit $? mtime=$(stat -c %Y "$d/copy")"

echo "== -t stamp"
$PROG -t 202401020304.05 "$d/stamped"
echo "-- exit $? mtime=$(stat -c %Y "$d/stamped")"

echo "== missing operand"
$PROG 2>/dev/null
echo "-- exit $?"

rm -rf "$d"
