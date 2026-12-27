#!/bin/sh
# Disposable krnl guest, with the DNS fixture from host.sh on the host.
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
# checks: nice host nslookup chroot switch_root pivot_root swapon mkswap
set -eu
test -e /dev/net/ip
test "$#" = 2
test "$(nice -n 5 nice)" = 5
test "$(nice -n -7 nice)" = -7
host -p "$2" example.test "$1" | grep -q 'has address 93.184.216.34'
nslookup -port="$2" -type=AAAA example.test "$1" | grep -q 'Address: 2001:db8:'
if host -p "$2" missing.test "$1" 2>/dev/null; then exit 1; fi

d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
mkdir -p "$d/new/old"
cp /ext2/bin/cat "$d/new/cat" 2>/dev/null || cp /bin/cat "$d/new/cat"
echo rooted > "$d/new/msg"
echo outside > "$d/msg"
test "$(chroot "$d/new" /cat /../msg)" = rooted
test "$(switch_root "$d/new" /cat /msg)" = rooted
touch "$d/console"
switch_root -c "$d/console" "$d/new" /cat /msg
test "$(cat "$d/console")" = rooted
test "$(pivot_root "$d/new" "$d/new/old" -- /cat "/old$d/msg")" = outside
ln -s new "$d/alias"
ln -s old "$d/new/place"
ln -s .. "$d/new/parent"
test "$(pivot_root "$d/alias" "$d/alias/old" -- /cat "/old$d/msg")" = outside
test "$(pivot_root "$d/alias" "$d/new/old" -- /cat "/old$d/msg")" = outside
test "$(pivot_root "$d/new" "$d/alias/old" -- /cat "/old$d/msg")" = outside
test "$(pivot_root "$d/new" "$d/new/place" -- /cat "/old$d/msg")" = outside
if pivot_root "$d/new" "$d/new/parent" 2>/dev/null; then exit 1; fi
if pivot_root "$d/new" "$d/new/msg" 2>/dev/null; then exit 1; fi
if pivot_root "$d/new" "$d/alias" 2>/dev/null; then exit 1; fi
if pivot_root "$d/new" "$d" 2>/dev/null; then exit 1; fi
test "$(cat "$d/msg")" = outside

dd if=/dev/zero of="$d/swap" bs=4096 count=32
if swapon "$d/swap" 2>/dev/null; then exit 1; fi
mkswap "$d/swap"
if swapon -p 3 "$d/swap" 2>"$d/error"; then exit 1; fi
grep -q "unsupported" "$d/error"
swapon "$d/swap"
trap 'swapoff "$d/swap" && rm -rf "$d"' EXIT
swapon -s | grep -q "$d/swap.*active"
swapoff "$d/swap"
trap 'rm -rf "$d"' EXIT
echo ok
