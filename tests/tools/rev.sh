#!/bin/sh
# rivr - the cases of tests/tools/rev.rv (PROG=rev tests/tools/rev.sh DIR > tests/tools/rev.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf 'hello\nworld\n12345\n' > $d/a
printf 'no-newline' > $d/nonl
printf 'caf\303\251\n\342\230\203snow\n' > $d/utf8
: > $d/empty

run() {
	case_run "$@"
	sed "s|$d/||g" $d/out
	printf '\n'
	sed "s|$d/||g; s/^/E: /" $d/err
}

run a
run nonl
run empty
run a @a @nonl
LC_ALL=C.UTF-8 run utf8
run a @missing
rm -rf $d
