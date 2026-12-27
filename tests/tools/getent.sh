#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
"$PROG" passwd 0 | cut -d: -f1
"$PROG" group root | cut -d: -f3
"$PROG" hosts localhost | grep -q localhost
if "$PROG" passwd no-such-rivr-user; then exit 1; else test "$?" = 2; fi
echo ok
