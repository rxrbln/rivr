#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
"$PROG" -n > "$d/out"
test "$(wc -l < "$d/out")" -eq "$(tail -n +2 /proc/net/route | wc -l)"
if "$PROG" bad; then exit 1; fi
echo ok
