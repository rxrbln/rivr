#!/bin/sh
# rivr - the cases of tests/tools/base64.rv (PROG=base64 tests/tools/base64.sh DIR > tests/tools/base64.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

: > $d/empty
printf 'a' > $d/one
printf 'ab' > $d/two
printf 'abc' > $d/three
printf 'hello world\n' > $d/hello
printf 'The quick brown fox jumps over the lazy dog. 0123456789!@#$%%^&*()_+[]{}|;:,.<>?\n' > $d/long
printf 'aGVsbG8gd29ybGQK\n' > $d/enc
printf 'aGVs\nbG8g\nd29y\nbGQK\n' > $d/enc_wrap
printf 'aG!Vs@bG#8g$d29ybGQK\n' > $d/garbage
printf '!badinput\n' > $d/bad

run() {
	case_run "$@"
	show
}

run empty
run one
run two
run three
run hello
run long
run long -w 0
run long -w 16
run empty @hello
run empty -d @enc
run empty -d @enc_wrap
run empty -di @garbage
run empty -d @bad
run empty @missing
rm -rf $d
