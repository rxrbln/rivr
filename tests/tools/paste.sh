#!/bin/sh
# rivr - the cases of tests/tools/paste.rv (PROG=paste tests/tools/paste.sh DIR > tests/tools/paste.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf 'a\nb\nc\n' > $d/a
printf '1\n2\n3\n4\n' > $d/b
printf 'x\ny\n' > $d/c
printf '10\n20\n30\n40\n' > $d/in

run() {
	case_run "$@"
	show
}

run in @a @b
run in @a @b @c
run in -d ,: @a @b @c
run in -d '\0' @a @b
run in -s @a @b
run in -s -d ',;' @b
run in - -
run in -d '\n' @a @c
run in @missing
run in -d 'ä–' @a @b @c
rm -rf $d
