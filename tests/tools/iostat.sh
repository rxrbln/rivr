#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
"$PROG" | grep -q '^Device reads sectors_read writes sectors_written' && echo snapshot
"$PROG" 0 >/dev/null 2>&1
echo "invalid $?"
