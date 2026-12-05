#!/bin/sh
# rivr - the cases of tests/options.rv: runs the program (the command words
# in $PROG) with each case's arguments and prints its output, messages and
# exit status; tests/options.expect holds this output
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1

case_() {
	printf '== %s\n' "$*"
	$PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	cat $d/out
	sed 's/^/E: /' $d/err
}

case_
case_ -v -o out a b
case_ a -v b -vx c
case_ -vofile
case_ -vo file -n 5
case_ -n5 -j 3
case_ --count=7 --output out
case_ --cou 9 --out=x --verb
case_ -e a --regexp=b --reg c -ed
case_ a -- -v --count -
case_ --colo --colour
case_ --a-very=1
case_ -n -3 -n +4
case_ --co
case_ --col
case_ --colu 80
case_ --ver
case_ --verbose=1
case_ --output
case_ -o
case_ -vq
case_ --nope=1
case_ -n x
case_ --count=
case_ -n 99999999999999999999
case_ --help
case_ --he
case_ --version
case_ -v --version --help
rm -rf $d
