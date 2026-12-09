#!/bin/sh
# rivr - the cases of tests/tools/stat.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
umask 022
mkdir -p "$d/sub" || exit 1
printf 'hello world\n' > "$d/a.txt"
: > "$d/empty.txt"
chmod 640 "$d/a.txt"
chmod 755 "$d/sub"
touch -d @1700000000 "$d/a.txt" "$d/empty.txt" "$d/sub"
ln -s a.txt "$d/link.txt"
export LC_ALL=C

echo "== -c format regular file"
(cd "$d" && $PROG -c '%n|%s|%B|%f|%a|%A|%F|%h|%Y|%y|%N' a.txt)
echo "-- exit $?"

echo "== -c format empty file"
(cd "$d" && $PROG -c '%n|%s|%F' empty.txt)
echo "-- exit $?"

echo "== -c format directory"
(cd "$d" && $PROG -c '%n|%a|%A|%F' sub)
echo "-- exit $?"

echo "== -c format symlink (no -L)"
(cd "$d" && $PROG -c '%n|%F|%N' link.txt)
echo "-- exit $?"

echo "== -L dereference symlink"
(cd "$d" && $PROG -L -c '%n|%s|%a|%F' link.txt)
echo "-- exit $?"

echo "== -c numeric fields non-empty"
out=$(cd "$d" && $PROG -c '%b|%u|%g|%i|%d' a.txt)
echo "$out" | grep -Eq '^[0-9]+\|[0-9]+\|[0-9]+\|[0-9]+\|[0-9]+$' && echo "ok" || echo "bad: $out"

echo "== -t terse field count"
nf=$(cd "$d" && $PROG -t a.txt | awk '{print NF}')
echo "fields=$nf"

echo "== default multi-line output"
(cd "$d" && $PROG a.txt) | grep -E '^(  File:|Access: \(|Modify: )' | sed 's/  Uid:.*//'
echo "-- exit $?"

echo "== missing file fails"
$PROG "$d/missing" 2>/dev/null
echo "-- exit $?"

rm -rf "$d"
