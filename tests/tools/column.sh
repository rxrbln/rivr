#!/bin/sh
# rivr - the cases of tests/tools/column.rv (PROG=column tests/tools/column.sh DIR > tests/tools/column.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf 'alpha\nbeta\ngamma\ndelta\nepsilon\nzeta\neta\n' > $d/list
printf 'name age city\nalice 30 berlin\nbob 7 new-york\ncharlie 100 tokyo\n' > $d/tbl
printf 'root:x:0:0::/root:/bin/sh\nbin:x:1:1:bin:/bin:\n' > $d/passwd

run() {
	case_run "$@"
	show
}

run list -c 25
run list -c 18
run tbl -t
run tbl -t -o ' | '
run passwd -t -s :
run passwd -t -s : -n
run passwd -t -s : -n -o '|'
run list @missing
printf 'Köln ab\n日本 cd\nBonn ef\n' > $d/utf8
run utf8 -t
run utf8 -c 30
rm -rf $d
