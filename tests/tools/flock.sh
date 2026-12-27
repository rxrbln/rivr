#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
"$PROG" "$d/test" "$PROG" -n "$d/test" echo unexpected
echo "exclusive $?"
"$PROG" -s "$d/test" "$PROG" -sn "$d/test" echo shared
"$PROG" "$d/test" sh -c 'exit 42'
echo "status $?"
"$PROG" -n "$d/test" echo released
rm -rf "$d"
