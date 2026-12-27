#!/bin/sh
# Run in a disposable krnl guest with the rivr tools and krnl_io on PATH.
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
# checks: mkfifo ss lsof
set -eu
test -e /dev/net/sockets
ls /proc/0 | grep -q "^fdinfo$"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT

mkfifo -m 640 "$d/pipe"
test -p "$d/pipe"
ls -l "$d/pipe" | grep -q '^prw-r-----'
if mkfifo "$d/pipe" 2>/dev/null; then exit 1; fi
if timeout 1 cat "$d/pipe"; then exit 1; else test "$?" = 124; fi
sh -c 'cat "$1/pipe" > "$1/result" & echo first > "$1/pipe"; wait' sh "$d"
test "$(cat "$d/result")" = first
ln "$d/pipe" "$d/alias"
mv "$d/pipe" "$d/moved"
sh -c 'seq 1 12000 > "$1/alias" & cat "$1/moved" > "$1/result"; wait' sh "$d"
seq 1 12000 | cmp - "$d/result"

echo data > "$d/with spaces"
sh -c 'lsof -p $$ "$1"' sh "$d/with spaces" < "$d/with spaces" > "$d/list"
grep -q " 0 $d/with spaces$" "$d/list"
sh -c 'cd "$1" && lsof -p $$ "./with spaces"' sh "$d" < "$d/with spaces" > "$d/list"
grep -q " 0 $d/with spaces$" "$d/list"

krnl_io "$d/another" > "$d/sockets"
grep -q '^tcp LISTEN 127.0.0.1:32109 ' "$d/sockets"
grep -q '^tcp ESTAB 127.0.0.1:32109 ' "$d/sockets"
grep -q '^udp UNCONN 127.0.0.1:32109 ' "$d/sockets"
grep -q '^ok$' "$d/sockets"
echo ok
