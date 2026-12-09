#!/bin/sh
# rivr - the cases of tests/tools/split.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d/l" "$d/b" "$d/d" "$d/s" || exit 1
printf 'l1\nl2\nl3\nl4\nl5\n' > "$d/lines.txt"
printf 'abcdefghij' > "$d/bytes.txt"
export LC_ALL=C

echo "== -l 2 default prefix"
(cd "$d/l" && $PROG -l 2 "$d/lines.txt")
echo "-- exit $?"
for f in "$d/l"/x*; do
    echo "$(basename "$f"): $(tr '\n' ',' < "$f")"
done

echo "== -b 4 custom prefix"
(cd "$d/b" && $PROG -b 4 "$d/bytes.txt" part_)
echo "-- exit $?"
for f in "$d/b"/part_*; do
    echo "$(basename "$f"): $(cat "$f")"
done

echo "== -d -a 3 numeric suffixes"
(cd "$d/d" && $PROG -d -a 3 -b 3 "$d/bytes.txt" num_)
echo "-- exit $?"
for f in "$d/d"/num_*; do
    echo "$(basename "$f"): $(cat "$f")"
done

echo "== -b 1K from stdin"
(cd "$d/s" && dd if=/dev/zero bs=2500 count=1 2>/dev/null | $PROG -b 1K - chunk_)
echo "-- exit $?"
for f in "$d/s"/chunk_*; do
    echo "$(basename "$f"): $(wc -c < "$f" | tr -d ' ')"
done

rm -rf "$d"
