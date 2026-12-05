#!/bin/sh
# rivr - the cases of tests/tools/tr.rv: runs the program (the command words in
# $PROG) on inputs written into the directory $1 and prints each case's
# output, messages and exit status; tests/tools/tr.expect is this output of GNU tr
# (PROG=tr tests/tools/tr.sh DIR > tests/tools/tr.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

printf 'Hello, World!\n  aaa   bbb\tccc\n\nThe 42 quick foxes.\n' > $d/text
printf 'aaabbbcccaaa\nxxyyzz\n' > $d/runs
awk 'BEGIN { for (i = 0; i < 256; i++) printf "%c", i }' > $d/bytes
: > $d/empty
# more than the read buffer (64 KB): about 90 KB
awk 'BEGIN { for (i = 0; i < 6000; i++) print "line " i " AbC" }' > $d/long

# the input file, then the arguments
run() {
	in=$1
	shift
	printf '== %s <%s\n' "$*" "$in"
	$PROG "$@" < $d/$in > $d/out 2> $d/err
	echo "-- exit $?"
}
case_() { run "$@"; cat $d/out; sed 's/^/E: /' $d/err; }
case_od() { run "$@"; od -An -c $d/out; sed 's/^/E: /' $d/err; }
case_sum() { run "$@"; cksum < $d/out; sed 's/^/E: /' $d/err; }

case_ text a-z A-Z
case_ text '[:lower:]' '[:upper:]'
case_ text '[:upper:]' '[:lower:]'
case_ text abc xy
case_ text -t abc xy
case_ text lo 0
case_ text -d lo
case_ text -d '[:space:]'
case_ text -d '[:digit:][:punct:]'
case_ text -s ' '
case_ text -s ' ' _
case_ text -s '[:blank:]'
case_ text -c a-zA-Z '\n'
case_ text -cs a-zA-Z '\n'
case_ text -cd 'a-z\n'
case_ text -ds l ' '
case_ text '\n\t' '#@'
case_ text '\101-\132' '\141-\172'
case_ text 'a\-z' '+'
case_ runs -s abc
case_ runs -s a-c x
case_ runs abc a
case_ runs -sc 'a\n' -
case_od bytes '\000-\037' '[*]'
case_od bytes -d '\040-\377'
case_od bytes -cd '\001\002\377'
case_ empty a b
case_ empty -d a
case_sum long a-z A-Z
case_sum long -d 0-9
case_sum long -s 'l'
case_ text
case_ text a
case_ text -d
case_ text -ds a
case_ text a b c
case_ text -d a b
case_ text z-a x
case_ text a ''
case_ text '[:foo:]' x
