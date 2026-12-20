#!/bin/sh
# rivr - the cases of tests/tools/cksum.rv (PROG=cksum tests/tools/cksum.sh DIR > tests/tools/cksum.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

: > $d/empty
printf 'hello\n' > $d/a
printf '123456789' > $d/digits
printf 'The quick brown fox jumps over the lazy dog\n' > $d/fox

run() {
	case_run "$@"
	show
}

run empty
run a
run digits
run empty @empty @a @digits @fox
run a - @digits
run empty @missing @a
rm -rf $d
