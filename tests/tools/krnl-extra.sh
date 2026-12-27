#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
# checks: od wget nohup
set -eu
test -e /dev/net/ip
test "$#" = 1
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
printf 'abc\n' | od -An -tx1 | grep -q '61 62 63 0a'
nohup echo survived > "$d/out" 2>/dev/null
test "$(cat "$d/out")" = survived
test "$(wget -qO - "$1/redir")" = "hello world"
wget -qO "$d/out" "$1/chunked"
test "$(cat "$d/out")" = "hello chunk"
if wget -qO - "$1/missing" 2>/dev/null; then exit 1; fi
echo ok
