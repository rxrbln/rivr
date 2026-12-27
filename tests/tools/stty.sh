#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
script -qec "'$PROG' rows 28 cols 90 && '$PROG' size && '$PROG' -echo && '$PROG' -a" /dev/null </dev/null | tr -d '\r' > "$d/out"
grep '^28 90$' "$d/out"
grep -q -- '-echo' "$d/out"
echo ok
