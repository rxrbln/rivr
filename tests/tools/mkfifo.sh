#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
"$PROG" -m 640 "$d/p" "$d/q"
test -p "$d/p" && test -p "$d/q"
stat -c %a "$d/p"
if "$PROG" "$d/p" 2>/dev/null; then exit 1; fi
echo ok
