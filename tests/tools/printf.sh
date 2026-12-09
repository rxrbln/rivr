#!/bin/sh
# rivr - the cases of tests/tools/printf.rv (PROG=/usr/bin/printf tests/tools/printf.sh DIR > tests/tools/printf.expect)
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
	printf '\n'
	sed 's/^/E: /' $d/err
}

run 'hello %s!\n' world
run '%d %i %u %o %x %X\n' -42 42 42 255 255 255
run '[%10s][%-10s][%.3s][%6.3s]\n' abc abc abcdef abcdef
run '[%05d][%+d][% d][%-5d]\n' 42 42 42 42
run '%.2f %.2e %g %%\n' 3.14159 1234.5 0.00012
run '%c %d\n' X "'A"
run 'a\tb\nc\x41\102\n'
run '%b\n' 'hi\tthere\0101\cIGNORED'
run '%s=%d\n' a 1 b 2 c 3
run '%*.*s\n' 8 3 hello
run -- '-%s-\n' ok
rm -rf $d
