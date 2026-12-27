#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -e
d=$1
mkdir -p "$d"
truncate -s 8M "$d/volume"
/sbin/mke2fs -q -t ext2 -F -L 'test disk' -U 12345678-1234-1234-1234-123456789abc "$d/volume"
"$PROG" -o value -s TYPE "$d/volume"
"$PROG" -o value -s LABEL "$d/volume"
"$PROG" -o value -s UUID "$d/volume"
: > "$d/empty"
"$PROG" "$d/empty" || echo "empty=$?"
