#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
d=$1
mkdir -p "$d"
v="$d/volume"

check_status() {
    want=$1
    shift
    result=0
    "$PROG" "$@" "$v" >"$d/out" 2>"$d/err" || result=$?
    if [ "$result" != "$want" ]; then
        cat "$d/out" "$d/err" >&2
        exit 1
    fi
}

clear_bytes() {
    dd if=/dev/zero of="$v" bs=1 seek="$1" count="$2" conv=notrunc status=none
}

# Read the little-endian group layout independently of host byte order.
block_number() {
    od -An -tu1 -j "$1" -N4 "$v" | awk '{print $1 + 256 * ($2 + 256 * ($3 + 256 * $4))}'
}

for bs in 1024 2048 4096; do
    rm -f "$v"
    truncate -s 36M "$v"
    if [ "$bs" = 1024 ]; then
        # Force a second group descriptor block.
        /sbin/mke2fs -q -t ext2 -b "$bs" -g 1024 -F "$v"
    else
        /sbin/mke2fs -q -t ext2 -b "$bs" -F "$v"
    fi
    check_status 0 -n
    cp "$v" "$d/clean"
    gdt=$bs
    if [ "$bs" = 1024 ]; then gdt=2048; fi
    blocks=$(block_number "$gdt")
    inodes=$(block_number "$((gdt + 4))")
    clear_bytes 1036 8
    clear_bytes "$((gdt + 12))" 4
    if [ "$bs" = 1024 ]; then clear_bytes "$((gdt + bs + 12))" 4; fi
    clear_bytes "$((blocks * bs))" 1
    clear_bytes "$((inodes * bs))" 1
    clear_bytes "$(((inodes + 1) * bs - 1))" 1
    cp "$v" "$d/damaged"
    check_status 4
    check_status 4 -n
    check_status 16 -n -y
    cmp "$v" "$d/damaged"
    check_status 1 -y
    cmp "$v" "$d/clean"
    check_status 0 -y
    cmp "$v" "$d/clean"
    /sbin/e2fsck -fn "$v" >"$d/verify" 2>&1
    echo "repair $bs verified"
done

# A later invalid group must prevent every earlier repair.
rm -f "$v"
truncate -s 16M "$v"
/sbin/mke2fs -q -t ext2 -b 1024 -F "$v"
clear_bytes 2060 4
clear_bytes 2080 4
cp "$v" "$d/damaged"
check_status 4 -y
cmp "$v" "$d/damaged"
echo "invalid layout unchanged"
truncate -s 0 "$v"
check_status 8 -y
echo "truncated image refused"
