#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
cc -O2 tests/tools/lib/http-server.c -o "$d/srv"
"$d/srv" "$d/port" /dev/null &
pid=$!
trap 'kill "$pid" 2>/dev/null || :; wait "$pid" 2>/dev/null || :; rm -rf "$d"' EXIT
while [ ! -s "$d/port" ]; do kill -0 "$pid"; sleep 0.02; done
"$PROG" -lnt4 > "$d/listen"
grep -q "127.0.0.1:$(cat "$d/port") " "$d/listen"
"$PROG" -ant4 > "$d/out"
head -n 1 "$d/out"
if "$PROG" -46 2>/dev/null; then exit 1; fi
echo ok
