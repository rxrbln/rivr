#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
"$PROG" --no-act -s -t probe hello world 2>&1
printf 'first\nsecond' | "$PROG" --no-act -s 2>&1
