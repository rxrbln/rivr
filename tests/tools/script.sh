#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
"$PROG" -qec 'echo hello' "$d/log" </dev/null > "$d/out"
cmp "$d/log" "$d/out"
tr -d '\r' < "$d/log"
if "$PROG" -qec 'exit 7' "$d/log" </dev/null; then exit 1; else test "$?" = 7; fi
echo ok
