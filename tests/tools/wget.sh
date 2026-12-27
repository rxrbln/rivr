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
url="http://127.0.0.1:$(cat "$d/port")"
"$PROG" -qO - "$url/redir"
(cd "$d" && "$PROG" -q "$url/chunked" && cat chunked)
if "$PROG" -qO - "$url/missing" 2>/dev/null; then exit 1; fi
echo ok
