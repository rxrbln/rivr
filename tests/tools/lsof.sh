#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
exec 7>"$d/file"
"$PROG" -p $$ "$PWD/$d/file" | grep -q " 7 $PWD/$d/file"
exec 7>&-
echo ok
