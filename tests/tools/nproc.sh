#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
test "$("$PROG")" -ge 1
test "$("$PROG" --all)" -ge "$("$PROG")"
"$PROG" --ignore=9999999
echo ok
