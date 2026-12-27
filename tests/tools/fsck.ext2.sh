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

inspect() {
    LC_ALL=C /sbin/debugfs -R "$1" "$v" 2>"$d/debug"
}

damage() {
    /sbin/debugfs -w -f - "$v" >"$d/debug" 2>&1
}

verify_repair() {
    cp "$v" "$d/damaged"
    check_status 4 -n
    cmp "$v" "$d/damaged"
    check_status 1 -y
    check_status 0 -n
    /sbin/e2fsck -fn "$v" >"$d/verify" 2>&1 || { cat "$d/verify" >&2; exit 1; }
}

# A 1 KiB block size reaches double indirection after 12 + 256 data blocks.
mkdir -p "$d/tree/parent/leaf"
awk 'BEGIN {for (i = 0; i < 16384; i++) print "payload block " i}' >"$d/tree/file"
echo "nested contents" >"$d/tree/parent/leaf/child"
truncate -s 16M "$v"
/sbin/mke2fs -q -t ext2 -b 1024 -F -d "$d/tree" "$v"
check_status 0 -n
cp "$v" "$d/clean"
file=$(inspect "stat /file" | awk '/^Inode:/ {print $2}')
leaf=$(inspect "stat /parent/leaf" | awk '/^Inode:/ {print $2}')
dir=$(inspect "bmap /parent/leaf 0")
direct=$(inspect "bmap /file 0")
indirect=$(inspect "blocks /file" | awk 'NR == 1 {print $13}')

damage <<EOF
set_inode_field /file links_count 9
set_inode_field /file blocks 0
freeb $direct
freeb $indirect
freeb $(inspect "bmap /file 12")
freeb $(inspect "bmap /file 268")
freei /file
EOF
# Point both dot entries at the root instead of the leaf and its parent.
for off in 0 12; do
    printf '\002\000\000\000' | dd of="$v" bs=1 seek=$((dir * 1024 + off)) conv=notrunc status=none
done
verify_repair
inspect "cat /file" | cmp - "$d/tree/file"
inspect "cat /parent/leaf/child" | cmp - "$d/tree/parent/leaf/child"
echo "inode trees and directory entries repaired"

cp "$d/clean" "$v"
damage <<EOF
unlink /file
unlink /parent/leaf
EOF
verify_repair
inspect "cat /lost+found/#$file" | cmp - "$d/tree/file"
inspect "cat /lost+found/#$leaf/child" | cmp - "$d/tree/parent/leaf/child"
echo "lost file and subtree recovered"

cp "$d/clean" "$v"
damage <<EOF
set_inode_field /file links_count 9
set_inode_field /parent/leaf/child block[0] $direct
EOF
cp "$v" "$d/damaged"
check_status 4 -y
cmp "$v" "$d/damaged"
echo "duplicate block unchanged"

cp "$d/clean" "$v"
damage <<EOF
rmdir /lost+found
unlink /file
EOF
verify_repair
inspect "cat /lost+found/#$file" | cmp - "$d/tree/file"
echo "missing recovery directory created"

# Disconnect a subtree and create a parent cycle. No arbitrary edge may be cut.
cp "$d/clean" "$v"
parent=$(inspect "stat /parent" | awk '/^Inode:/ {print $2}')
damage <<EOF
cd /parent/leaf
unlink /parent
link <$parent> cycle
EOF
cp "$v" "$d/damaged"
check_status 4 -y
cmp "$v" "$d/damaged"
echo "directory cycle unchanged"

# The first triply indirect data block follows 12 + 256 + 256^2 blocks.
mkdir -p "$d/sparse"
printf 'last block' | dd of="$d/sparse/data" bs=1024 seek=65804 status=none
ln -f "$d/sparse/data" "$d/sparse/alias"
ln -sf data "$d/sparse/link"
/sbin/mke2fs -q -t ext2 -b 1024 -F -d "$d/sparse" "$v"
check_status 0 -n
triple=$(inspect "blocks /data" | awk 'NR == 1 {print $1}')
data=$(inspect "bmap /data 65804")
damage <<EOF
freeb $triple
set_inode_field /data links_count 0
set_inode_field /data blocks 0
EOF
verify_repair
test "$data" = "$(inspect 'bmap /alias 65804')"
test "$(inspect 'stat /data' | awk '/^Links:/ {print $2}')" = 2
echo "triple indirection and hard links repaired"
