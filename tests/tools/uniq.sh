#!/bin/sh
# rivr - the cases of tests/tools/uniq.rv: runs the program (the command words in
# $PROG) on inputs written into the directory $1 and prints each case's
# output, messages and exit status; tests/tools/uniq.expect is this output of GNU
# uniq (PROG=uniq tests/tools/uniq.sh DIR > tests/tools/uniq.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf 'a\na\nb\nc\nc\nc\na\n' > $d/basic
printf 'Hello\nhello\nHELLO\nWorld\nworld\nfoo\n' > $d/icase
printf '  one  alpha\n\ttwo  alpha\n  three alpha\n  four  beta\n  five  beta\n' > $d/fields
printf 'xx123\nyy123\nzz456\n' > $d/chars
printf 'a\0a\0b\0c\0c\0' > $d/nul
printf 'same\nsame' > $d/nonl
: > $d/empty
mkdir -p $d/dir
awk 'BEGIN { for (i = 1; i <= 15000; i++) printf "%d,", i; print "x"; for (i = 1; i <= 15000; i++) printf "%d,", i; print "x"; print "tail" }' > $d/long

run() {
	: > $d/out
	case_run "$@"
}
show() { cat $d/out; sed "s|$d/||g; s/^/E: /" $d/err; }
case_() { run "$@"; show; }
case_od() { run "$@"; od -An -c $d/out; sed "s|$d/||g; s/^/E: /" $d/err; }
case_sum() { run "$@"; cksum < $d/out; sed "s|$d/||g; s/^/E: /" $d/err; }

case_ basic
case_ basic -c
awk 'BEGIN { for (i = 0; i < 12; i++) print "same" }' > "$d/dozen"
case_ dozen -c
case_ basic -d
case_ basic -u
case_ basic -cd
case_ basic -cu
case_ basic -du
case_ icase -i
case_ icase -ic
case_ icase -id
case_ icase -iu
case_ fields -f 1
case_ fields -f 1 -c
case_ fields -f 2
case_ chars -s 2
case_ chars -s 2 -c
case_ fields -f 1 -s 2
case_ chars -s 99
case_ nonl -c
case_ empty
case_ empty -c
case_od nul -z
case_od nul -z -c
case_sum long
case_ basic @basic
case_ basic @basic @out2
printf '== out2\n'
cat $d/out2
case_ basic - -
case_ basic @missing
case_ basic @basic @out2 extra
case_ basic -x
# characters of UTF-8 (GNU uniq counts bytes)
printf 'äax\nöax\n日ax\nbbx\n' > $d/utf8
case_ utf8 -s 1 -c
rm -rf $d
