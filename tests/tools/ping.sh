#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
"$PROG" -q -c 1 -W 2 127.0.0.1 | tail -n 1
if "$PROG" -c 0 127.0.0.1 2>/dev/null; then exit 1; fi
echo ok
