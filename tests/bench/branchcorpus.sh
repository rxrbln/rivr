#!/bin/sh
# rivr - a corpus of profiled branches for tests/bench/branchfit.cc: each tool port
# (tests/tools) is built with -fprofile-generate and run by its driver, each benchmark
# test run once; every run's profile becomes "bh" and "lp" lines of DIR/NAME.bh
# (--branch-stats). usage: branchcorpus.sh DIR; JOBS in parallel, RUNS profiles per tool at most
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
RIVR=${RIVR:-build/rivr}
BENCH=${BENCH:-sha256 dhrystone coremark richards linpack scimark image utf8 adler32 vector mul32}
ulimit -c 0
ulimit -d ${RIVR_MEMLIMIT:-2097152}
if [ "$1" = one ]; then
	D=$2 t=$3 n=$(basename $3 .rv) w=$2/w/$(basename $3 .rv)
	rm -rf $w
	mkdir -p $w
	f=$(sed -n 's,^// flags: *,,p' $t)
	drv=$(sed -n 's,^// driver: *,,p' $t)
	[ -n "$drv" ] || f="-I . -I lib lib/sys/$($RIVR --host-target).rv lib/std.rv $f"
	timeout ${RIVR_TIMEOUT:-300} $RIVR -O2 $f -fprofile-generate=$PWD/$w/prof $t -o $w/prog || { echo "FAIL $n (compile)"; exit 0; }
	# the driver's program: each run keeps its own profile
	printf '#!/bin/sh\n%s "$@"\nr=$?\n[ -s %s ] && mv %s %s.$$\nexit $r\n' $PWD/$w/prog $PWD/$w/prof $PWD/$w/prof $PWD/$w/prof > $w/run
	chmod +x $w/run
	if [ -n "$drv" ]; then PROG=$PWD/$w/run timeout ${RIVR_TIMEOUT:-300} sh $drv $w/d > /dev/null 2>&1
	else timeout ${RIVR_TIMEOUT:-300} $w/run > /dev/null 2>&1; fi
	: > $D/$n.bh
	for p in $(ls -S $w/prof.* 2> /dev/null | head -${RUNS:-32}); do
		timeout ${RIVR_TIMEOUT:-300} $RIVR -O2 $f -fprofile-use=$p --branch-stats $t -o $w/use 2>&1 | grep -E '^(bh|lp) ' >> $D/$n.bh
	done
	echo "$n: $(ls $w/prof.* 2> /dev/null | wc -l) profiles, $(grep -c '^bh' $D/$n.bh) branches"
	rm -rf $w
	exit 0
fi
D=${1:?usage: branchcorpus.sh DIR}
mkdir -p $D
{ ls tests/tools/*.rv; for t in $BENCH; do echo tests/$t.rv; done; } | xargs -P ${JOBS:-4} -n 1 sh $0 one $D
rmdir $D/w 2> /dev/null
