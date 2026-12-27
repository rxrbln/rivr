#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
for flags in -u -g -un -gn -G; do
 test "$("$PROG" "$flags")" = "$(id "$flags")"
done
"$PROG" -u root
"$PROG" -gn root
echo ok
