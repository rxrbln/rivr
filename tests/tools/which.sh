#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
mkdir "$d/a" "$d/b"
touch "$d/a/cmd" "$d/b/cmd"
chmod +x "$d/b/cmd"
PATH="$d/a:$d/b" "$PROG" cmd | sed "s|$d/||"
chmod +x "$d/a/cmd"
PATH="$d/a:$d/b" "$PROG" -a cmd | sed "s|$d/||"
if PATH="$d" "$PROG" missing; then exit 1; fi
echo ok
