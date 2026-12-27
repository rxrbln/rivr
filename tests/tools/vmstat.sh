#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
"$PROG" | grep -q 'MemFree=[0-9][0-9]*KiB' && echo snapshot
"$PROG" 0 >/dev/null 2>&1
echo "invalid $?"
