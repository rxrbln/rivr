#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
"$PROG" -i A=1 B=two A=3
A=one "$PROG" -u A sh -c 'test -z "$A"'
"$PROG" -i PATH=/bin sh -c 'echo child'
if "$PROG" -i /missing-rivr 2>/dev/null; then exit 1; else test "$?" = 127; fi
echo ok
