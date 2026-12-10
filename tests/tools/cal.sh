#!/bin/sh
# rivr - the cases of tests/tools/cal.rv (PROG=cal tests/tools/cal.sh DIR > tests/tools/cal.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

run() {
	printf '== %s\n' "$*"
	$PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	cat $d/out
	sed 's/^/E: /' $d/err
}

# leap year 2024, Sunday-first vs Monday-first
run 2 2024
run -m 2 2024
# leap century 2000 vs non-leap century 1900
run 2 2000
run 2 1900
# Julian day-of-year (regular and leap year)
run -j 3 2024
run -j -m 3 2023
# -3 across year boundary (Dec -> Jan -> Feb)
run -3 1 2024
run -3 -m 12 2024
# -y full year
run -y 2024
# invalid month and year
run 0 2024
run 13 2024
run 2 0
run 2 10000
run foo 2024
rm -rf $d
