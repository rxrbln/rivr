#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -e
d=$1
mkdir -p "$d"
"$PROG" -n -o TARGET,FSTYPE -T /proc/self/status
"$PROG" -n -o TARGET -T /
"$PROG" -t no-such-filesystem -n || echo "missing=$?"
