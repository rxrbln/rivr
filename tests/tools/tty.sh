#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
"$PROG" </dev/null
echo "redirect $?"
printf x | "$PROG" -s
echo "pipe $?"
