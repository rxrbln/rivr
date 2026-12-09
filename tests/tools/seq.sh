#!/bin/sh
# rivr - the cases of tests/tools/seq.rv (PROG=seq tests/tools/seq.sh DIR > tests/tools/seq.expect)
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

run 5
run 3 7
run 1 2 9
run 5 -1 1
run -3 -1
run -s , 1 5
run -w 8 10
run -w 0 2 10
run 0 0.5 2
run 0.1 0.1 0.5
run -w 0.5 0.5 2.0
run -f 'val=%.2f' 1 0.5 2
run 5 1
run 1 0 5
rm -rf $d
