#!/bin/sh
# rivr - functions with one value used tens of thousands of times compile in
# linear time: a limit of processor time that quadratic scans of users exceed
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
mkdir -p tmp
d=$(mktemp -d tmp/scaling.XXXXXX)
trap 'rm -rf "$d"' EXIT
fails=0

# TARGET COUNT PARAMETERS STATEMENT: a function of COUNT statements
check() {
	awk -v n=$2 -v p="$3" -v s="$4" 'BEGIN {
		print "void g(void);\nlong f(" p ") {\n  long s = 0, v = x * y;"
		for (i = 0; i < n; i++) print "  " s
		print "  return s;\n}" }' > "$d/k.c"
	(ulimit -t 6; "${RIVR:-build/rivr}" -O2 -c --target $1 "$d/k.c" -o "$d/k.o") 2> "$d/err" && return
	echo "FAIL scaling $1: $4"
	fails=1
}

# a product and its sums
check arm64 60000 "long x, long y, long z" "s = (s ^ (v + z)) + (s >> 3); z += s;"
# accesses at one address, no update forms
check ppc 40000 "long x, long y, int *p, int *q" "*p += x; *q = *p ^ y;"
# compares of one value that are no carries
check ppc 60000 "unsigned long x, unsigned long y" "s = (s ^ (x < (s ^ y))) * 3;"
[ $fails = 0 ] && echo "scaling passed"
exit $fails
