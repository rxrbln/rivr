#!/bin/sh
# rivr - the cases of tests/tools/fold.rv (PROG=fold tests/tools/fold.sh DIR > tests/tools/fold.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf 'The quick brown fox jumps over the lazy dog.\n' > $d/a
printf '1234567890123456789012345\n' > $d/num
printf 'a\tb\tc\td\n' > $d/tab
printf 'short' > $d/nonl

run() {
	case_run "$@"
	sed "s|$d/||g" $d/out
	printf '\n'
	sed "s|$d/||g; s/^/E: /" $d/err
}

run a -w 15
run a -s -w 15
run num -w 10
run tab -w 10
run tab -b -w 4
run nonl -w 3
run a -w 20 @a @num
run a @missing
# columns of UTF-8 text
printf 'Grüße aus Köln\n日本語 text\nabc äöü xyz\ne\314\201tude\n' > $d/utf8
run utf8 -w 5
run utf8 -s -w 8
run utf8 -b -w 7
rm -rf $d
