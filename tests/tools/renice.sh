#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
"$PROG" 19 -p 0 >/dev/null && echo changed
"$PROG" 21 0 >/dev/null 2>&1
echo "priority $?"
"$PROG" -n 19 -p bad >/dev/null 2>&1
echo "pid $?"
