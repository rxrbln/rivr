#!/bin/sh
# rivr - the cases of tests/tools/xargs.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d" || exit 1
export LC_ALL=C

echo "== default echo"
printf 'one two\nthree\n' | $PROG
echo "-- exit $?"

echo "== -n 2 batching"
printf 'a b c d e\n' | $PROG -n 2
echo "-- exit $?"

echo "== -0 nul-delimited"
printf 'hello world\0foo bar\0baz\0' | $PROG -0 -n 1 printf '[%s]\n'
echo "-- exit $?"

echo "== -d custom delimiter"
printf 'red:green:blue' | $PROG -d : -n 2
echo "-- exit $?"

echo "== -I replace"
printf 'alpha\nbeta\n' | $PROG -I {} echo 'item={} done={}'
echo "-- exit $?"

echo "== -r no-run-if-empty"
printf '   \n' | $PROG -r echo SHOULD_NOT_PRINT
echo "-- exit $?"

echo "== empty without -r runs once"
printf '' | $PROG echo RAN_ONCE
echo "-- exit $?"

echo "== -t trace to stderr"
printf 'x y\n' | $PROG -t -n 1 echo 2>&1
echo "-- exit $?"

echo "== quotes and escapes in default mode"
printf '"hello world" '\''single quoted'\'' back\\ space\n' | $PROG -n 1 printf '<%s>\n'
echo "-- exit $?"

echo "== logical EOF"
printf 'one "STOP" two\n' | $PROG -E STOP printf '[%s]\n'
printf 'one two\nSTOP\nlast\n' | $PROG -ESTOP -I {} printf '[%s]\n' {}
printf 'one "" two\n' | $PROG -E '' printf '[%s]\n'

rm -rf "$d"
