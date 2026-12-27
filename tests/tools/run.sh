#!/bin/sh
# rivr - the Unix tool ports (tests/tools/*.rv): each built for the host and
# run by its driver (// driver:), its output compared with the recorded one
# of the GNU tool (TOOL.expect); not part of make test (make test-tools)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
compiler="timeout -k 5 ${RIVR_TIMEOUT:-300} ${RIVR:-build/rivr}"
ulimit -d ${RIVR_MEMLIMIT:-2097152}
OPT=${OPT:--O2}
D=tmp/tools
if [ -n "$1" ]; then
	D=tmp/tools-self
fi
rm -rf "$D" && mkdir -p "$D" || exit 1
driver_path=$PATH
if [ -n "$1" ]; then
	# Only substitute helpers. Keep reference programs and comparisons on the host.
	mkdir -p "$D/bin" || exit 1
	for helper in env id mkfifo od script stty basename cat chmod cp cut dirname head ln mkdir mv rm rmdir seq sleep tail tr wc; do
		[ -x "$1/$helper" ] && ln -s "$1/$helper" "$D/bin/$helper" || exit 1
	done
	driver_path=$PWD/$D/bin:$PATH
fi
fail=0
for t in tests/tools/*.rv; do
	n=$(basename $t .rv)
	if [ -n "$1" ]; then
		prog=$1/$n
		# A driver can invoke its host counterpart by name.
		if [ -L "$D/bin/$n" ]; then
			mv "$D/bin/$n" "$D/reference" || exit 1
		fi
	else
		prog=$PWD/$D/$n
		if ! $compiler $OPT $(sed -n 's,^// flags: *,,p' "$t") "$t" -o "$prog"; then
			echo "FAIL $n (compile)"
			fail=$((fail+1))
			continue
		fi
	fi
	driver=$(sed -n 's,^// driver: *,,p' "$t")
	PATH="$driver_path" PROG="$prog" timeout -k 5 "${RIVR_TIMEOUT:-300}" sh "$driver" \
		"$D/$n.d" > "$D/$n.out" 2>&1
	status=$?
	if [ -L "$D/reference" ]; then
		mv "$D/reference" "$D/bin/$n" || exit 1
	fi
	if [ "$status" = 124 ] || [ "$status" = 137 ]; then
		echo "FAIL $n (timeout)"
		fail=$((fail+1))
	elif cmp -s "$D/$n.out" "tests/tools/$n.expect"; then
		echo "pass $n"
	else
		echo "FAIL $n"
		diff tests/tools/$n.expect $D/$n.out | head -n 20 | sed 's/^/  /'
		fail=$((fail+1))
	fi
done
[ $fail = 0 ]
