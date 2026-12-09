#!/bin/sh
# rivr - the cases of tests/tools/watch.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

echo "== single shot with title"
$PROG -n 0.01 -c 1 echo hello watch
echo "-- exit $?"

echo "== two iterations no title"
$PROG -n 0.01 -t -c 2 echo tick
echo "-- exit $?"

echo "== errexit -e"
$PROG -n 0.01 -t -e -c 5 'echo fail; exit 9'
echo "-- exit $?"

echo "== chgexit -g"
echo 0 > "$d/cnt"
$PROG -n 0.01 -t -g -c 5 "c=\$(cat $d/cnt); c=\$((c + 1)); echo \$c > $d/cnt; echo val=\$c"
echo "-- exit $?"

echo "== errors"
$PROG 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
rm -rf "$d"
