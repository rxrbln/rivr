#!/bin/sh
# rivr - the cases of tests/tools/tsort.rv (PROG=tsort tests/tools/tsort.sh DIR > tests/tools/tsort.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf 'a b\nb c\nc d\n' > $d/chain
printf 'a b\na c\nb d\nc d\ne e\n' > $d/dag
printf 'a b\nb c\nc a\nc d\n' > $d/loop
printf 'a b c\n' > $d/odd
: > $d/empty

run() {
	case_run "$@"
	show
}

run chain
run dag
run dag @dag
run loop
run odd
run empty
run empty @missing
rm -rf $d
