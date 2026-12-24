#!/bin/sh
# rivr - the cases of tests/tools/expr.rv (PROG=expr tests/tools/expr.sh DIR > tests/tools/expr.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

run() {
	printf '== %s\n' "$*"
	$PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	cat $d/out
}

run 2 + 3 \* 4
run \( 2 + 3 \) \* 4
run 17 / 5
run 17 % 5
run 10 - 15
run 5 = 5
run 5 != 5
run 3 \< 10
run 10 \<= 10
run abc \< def
run "" \| fallback
run 0 \| 42
run hello \| fallback
run a \& b
run 0 \& b
run abcdef : 'abc'
run abcdef : 'ab\(.*\)f'
run abcdef : 'xyz'
run abcdef : 'x\(.*\)z'
run substr abcdef 2 3
run substr abcdef 10 3
run index abcdef de
run index abcdef xy
run length "hello world"
run 1 / 0
run a + 1
export LC_ALL=C.UTF-8
run length Grüße
run substr Grüße 3 2
run index Grüße ßü
run Grüße : "Gr.."
run Grüße : "Gr\(.\)"
rm -rf $d
