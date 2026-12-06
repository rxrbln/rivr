#!/bin/sh
# rivr - the Unix tool ports (tests/tools/*.rv): each built for the host and
# run by its driver (// driver:), its output compared with the recorded one
# of the GNU tool (TOOL.expect); not part of make test (make test-tools)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
RIVR="timeout ${RIVR_TIMEOUT:-300} ${RIVR:-build/rivr}"
ulimit -d ${RIVR_MEMLIMIT:-2097152}
OPT=${OPT:--O2}
D=tmp/tools
T=$($RIVR --host-target) || exit 1
rm -rf $D
mkdir -p $D
fail=0
for t in tests/tools/*.rv; do
	n=$(basename $t .rv)
	$RIVR $OPT $(sed -n 's,^// flags: *,,p' $t) lib/sys/$T.rv lib/std.rv $t -o $D/$n || { echo "FAIL $n (compile)"; fail=$((fail+1)); continue; }
	PROG=$D/$n sh $(sed -n 's,^// driver: *,,p' $t) $D/$n.d > $D/$n.out 2>&1
	if cmp -s $D/$n.out tests/tools/$n.expect; then
		echo "pass $n"
	else
		echo "FAIL $n"
		diff tests/tools/$n.expect $D/$n.out | head -20 | sed 's/^/  /'
		fail=$((fail+1))
	fi
done
[ $fail = 0 ]
