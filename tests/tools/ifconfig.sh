#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
"$PROG" lo | grep -q '127.0.0.1'
if "$PROG" no-such-device; then exit 1; fi
echo ok
