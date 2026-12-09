#!/bin/sh
# rivr - the cases of tests/tools/printenv.rv (PROG=printenv tests/tools/printenv.sh DIR > tests/tools/printenv.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

run() {
	printf '== %s\n' "$*"
	env -i FOO=bar BAZ=qux EMPTY= $PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	cat $d/out
	sed 's/^/E: /' $d/err
}

run_z() {
	printf '== %s\n' "$*"
	env -i FOO=bar BAZ=qux $PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	tr '\0' '@' < $d/out
	echo
	sed 's/^/E: /' $d/err
}

run
run FOO
run FOO BAZ
run EMPTY
printf '== MULTI\n'
env -i MULTI=a=b $PROG MULTI > $d/out 2> $d/err
echo "-- exit $?"
cat $d/out
run MISSING
run FOO MISSING BAZ
run FOO=bar
run_z -0
run_z -0 FOO BAZ
rm -rf $d
