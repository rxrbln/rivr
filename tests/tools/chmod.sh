#!/bin/sh
# rivr - the cases of tests/tools/chmod.rv (PROG=chmod tests/tools/chmod.sh DIR > tests/tools/chmod.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d/tree/sub" || exit 1
: > "$d/f"
: > "$d/tree/a"
: > "$d/tree/sub/b"
ln -s a "$d/tree/sym"
export LC_ALL=C

echo "== octal 0755"
$PROG 0755 "$d/f"
echo "-- exit $? mode=$(stat -c %a "$d/f")"

echo "== octal 640"
$PROG 640 "$d/f"
echo "-- exit $? mode=$(stat -c %a "$d/f")"

echo "== symbolic u+x,g+w,o=r"
$PROG u+x,g+w,o=r "$d/f"
echo "-- exit $? mode=$(stat -c %a "$d/f")"

echo "== symbolic a-w"
$PROG a-w "$d/f"
echo "-- exit $? mode=$(stat -c %a "$d/f")"

echo "== bare -x"
$PROG -x "$d/f"
echo "-- exit $? mode=$(stat -c %a "$d/f")"

echo "== -R recursive with u+X"
chmod 700 "$d/tree" "$d/tree/sub"
chmod 600 "$d/tree/a" "$d/tree/sub/b"
$PROG -R g+rX "$d/tree"
echo "-- exit $? tree=$(stat -c %a "$d/tree") sub=$(stat -c %a "$d/tree/sub") a=$(stat -c %a "$d/tree/a") b=$(stat -c %a "$d/tree/sub/b")"

echo "== invalid mode fails"
$PROG xyz "$d/f" 2>/dev/null
echo "-- exit $?"

echo "== missing file fails"
$PROG 644 "$d/nope" 2>/dev/null
echo "-- exit $?"

rm -rf "$d"
