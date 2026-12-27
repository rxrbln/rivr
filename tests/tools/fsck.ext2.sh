#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -e
d=$1
mkdir -p "$d"
truncate -s 16M "$d/volume"
/sbin/mke2fs -q -t ext2 -b 1024 -F "$d/volume"
"$PROG" -n "$d/volume" > "$d/out"
sed 's/.*: //' "$d/out"
printf '\000\000\000\000' | dd of="$d/volume" bs=1 seek=1036 conv=notrunc status=none
"$PROG" -n "$d/volume" 2>/dev/null || echo "mismatch=$?"
truncate -s 0 "$d/volume"
"$PROG" -n "$d/volume" 2>/dev/null || echo "truncated=$?"
