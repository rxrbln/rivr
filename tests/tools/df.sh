#!/bin/sh
# rivr - the cases of tests/tools/df.rv (PROG=df tests/tools/df.sh DIR > tests/tools/df.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d" || exit 1
export LC_ALL=C
unset BLOCKSIZE BLOCK_SIZE DF_BLOCK_SIZE POSIXLY_CORRECT

# validate df output format deterministically (values fluctuate on a live host)
check_df() {
	$PROG "$@" > "$d/out" 2> "$d/err"
	rc=$?
	echo "-- exit $rc"
	awk '
	NR == 1 {
		gsub(/[ \t]+/, " ")
		print "H:", $0
	}
	NR > 1 {
		ok_nf = (NF >= 5 && NF <= 6) ? "ok" : "bad:" NF
		ok_pct = ($(NF - 1) ~ /^([0-9]+%|-)$/) ? "ok" : "bad:" $(NF - 1)
		ok_mnt = ($NF ~ /^\//) ? "ok" : "bad:" $NF
		print "R:", ok_nf, ok_pct, ok_mnt
	}
	' "$d/out"
}

echo "== -k /"
check_df -k /

echo "== -P /"
check_df -P /

echo "== -h /"
check_df -h /

echo "== -i /"
check_df -i /

echo "== missing fails"
$PROG "$d/no_such_mount" > /dev/null 2>&1
echo "-- exit $?"

rm -rf "$d"
