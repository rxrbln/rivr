#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -e
d=$1
mkdir -p "$d"
"$PROG" -bnp > "$d/list"
awk 'NR > 2 { print "/dev/" $4, $3 * 1024 }' /proc/partitions > "$d/reference"
awk '{ print $1, $2 + 0 }' "$d/list" > "$d/actual"
cmp "$d/reference" "$d/actual"
echo matched
"$PROG" -n /dev/not-a-disk 2>/dev/null || echo "missing=$?"
