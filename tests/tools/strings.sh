#!/bin/sh
# rivr - the cases of tests/tools/strings.rv (PROG=strings tests/tools/strings.sh DIR > tests/tools/strings.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf '\000\001ab\000hello world\000\002\003foo\000bar\tbaz\000\377test1234' > $d/bin
printf 'abc\000defg\000hi\n' > $d/small

run() {
	case_run "$@"
	show
}

run bin
run bin -n 3
run bin -t d @bin
run bin -t o @bin
run bin -t x @bin
run bin -f @bin @small
run bin -f
run bin @missing
rm -rf $d
