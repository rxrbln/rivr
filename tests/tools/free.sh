#!/bin/sh
# rivr - the cases of tests/tools/free.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

check_mode() {
	printf '== %s\n' "$*"
	$PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	awk '
		NR==1 { print "hdr:", $1, $2, $3, $4, $5, $6 }
		NR==2 { print "mem:", $1, NF, ($2 != "0" && $2 != "0B" ? "nonzero" : "zero") }
		NR==3 { print "swap:", $1, NF }
	' $d/out
	sed 's/^/E: /' $d/err
}

check_mode
check_mode -b
check_mode -k
check_mode -m
check_mode -g
check_mode -h

printf '== extra\n'
$PROG foo > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err

printf '== -x\n'
$PROG -x > $d/out 2> $d/err
echo "-- exit $?"
sed 's/^/E: /' $d/err
rm -rf $d
