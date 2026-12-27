#!/bin/sh
# rivr - the cases of tests/tools/sync.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

run() { run_words "$@"; }

run
printf '== --help\n'
$PROG --help > $d/out 2> $d/err
echo "-- exit $?"
head -n 1 $d/out
sed 's/^/E: /' $d/err
run -x
rm -rf $d
