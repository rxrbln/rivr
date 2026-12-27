#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
printf 'abc\000\001\t\n' > "$d/data"
head -c 64 /dev/zero >> "$d/data"
for opts in '-An -c' '-An -tx1 -v' '-An -to1' '-Ax -tx4 -j 2 -N 11' '-b' '-x'; do
 od $opts "$d/data" > "$d/ref"
 "$PROG" $opts "$d/data" > "$d/out"
 cmp "$d/ref" "$d/out"
done
echo ok
