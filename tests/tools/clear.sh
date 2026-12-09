#!/bin/sh
# rivr - the cases of tests/tools/clear.rv (PROG=clear tests/tools/clear.sh DIR > tests/tools/clear.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

TERM=xterm $PROG > $d/out 2> $d/err
echo "-- exit $?"
od -An -tx1 $d/out
sed 's/^/E: /' $d/err
rm -rf $d
