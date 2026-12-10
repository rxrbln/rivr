#!/bin/sh
# rivr - the cases of tests/tools/du.rv (PROG=du tests/tools/du.sh DIR > tests/tools/du.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d/tree/sub" || exit 1
: > "$d/tree/empty"
printf 'hello world\n' > "$d/tree/small"
dd if=/dev/zero of="$d/tree/sub/eightk" bs=1024 count=8 2>/dev/null
export LC_ALL=C
unset BLOCKSIZE BLOCK_SIZE DU_BLOCK_SIZE POSIXLY_CORRECT

echo "== -b files"
$PROG -b "$d/tree/empty" "$d/tree/small" "$d/tree/sub/eightk" | sed "s|$d|DIR|g"

echo "== -b -c files"
$PROG -b -c "$d/tree/small" "$d/tree/sub/eightk" | sed "s|$d|DIR|g"

echo "== -k files"
$PROG -k "$d/tree/empty" "$d/tree/small" "$d/tree/sub/eightk" | sed "s|$d|DIR|g"

echo "== -h files"
$PROG -h "$d/tree/empty" "$d/tree/small" "$d/tree/sub/eightk" | sed "s|$d|DIR|g"

echo "== -s dir"
$PROG -s "$d/tree" | sed "s|$d|DIR|g"

echo "== -a dir (sorted)"
$PROG -a "$d/tree" | sed "s|$d|DIR|g" | sort

echo "== -d / --max-depth"
mkdir -p "$d/depth/a/b" || exit 1
printf 'x\n' > "$d/depth/a/b/f"
$PROG -b -d 0 "$d/depth" | awk '{print $2}' | sed "s|$d|DIR|g"
$PROG -b -d 1 "$d/depth" | awk '{print $2}' | sed "s|$d|DIR|g" | sort
$PROG -b --max-depth=2 "$d/depth" | awk '{print $2}' | sed "s|$d|DIR|g" | sort

echo "== missing fails"
$PROG "$d/nope" 2>/dev/null
echo "-- exit $?"

rm -rf "$d"
