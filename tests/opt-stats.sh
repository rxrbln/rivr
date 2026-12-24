#!/bin/sh
# rivr - statistics on the fused and batch paths, without changing the object
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
mkdir -p tmp
d=$(mktemp -d tmp/opt-stats.XXXXXX)
trap 'rm -rf "$d"' EXIT

compile() {
	timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" -O2 -c "$@"
}

check() {
	compile "$@" -o "$d/plain.o" > "$d/plain.out" 2> "$d/plain.err" || { cat "$d/plain.err"; exit 1; }
	compile "$@" --opt-stats -o "$d/stats.o" > "$d/stats.out" 2> "$d/stats" || { cat "$d/stats"; exit 1; }
	test ! -s "$d/plain.err"
	cmp "$d/plain.o" "$d/stats.o"
	cmp "$d/plain.out" "$d/stats.out"
}

check --target arm64 -S tests/sched/half53.rv
ops=$(awk '/^\t/ { n++ } END { print n }' "$d/plain.out")
grep -Eq "^opt-stats k ops=$ops branches=0 spills=0 reloads=0 frame=0 bytes=[1-9][0-9]* folded=0 " "$d/stats"
if command -v readelf >/dev/null; then
	size=$(readelf -s "$d/stats.o" | awk '$4 == "FUNC" && $NF == "k" { print $3 }')
	grep -q " bytes=$size " "$d/stats"
fi
grep '^opt-stats' "$d/stats" > "$d/scalar"
check --target arm64 --dump-ir -g tests/sched/half53.rv
grep '^opt-stats' "$d/stats" | cmp "$d/scalar" -

check --target arm64 tests/opt/armisa64.rv
grep -Eq '^opt-stats average .* branches=[1-9][0-9]* .* vectors=[1-9][0-9]* ' "$d/stats"
check --target i386 lib/sys/i386.rv lib/std.rv tests/opt/spillfold_i386.rv
grep -Eq '^opt-stats rounds .* spills=[1-9][0-9]* reloads=[1-9][0-9]* .* folded=[1-9][0-9]* ' "$d/stats"
# a pass is counted, left out by name, and an unknown name is an error
grep -Eq '^opt-pass simplify calls=[1-9][0-9]* changed=[1-9][0-9]*$' "$d/stats"
compile --target arm64 --no-pass simplify,cse --opt-stats tests/sched/half53.rv -o "$d/off.o" 2> "$d/stats" > /dev/null
! grep -Eq '^opt-pass (simplify|cse) ' "$d/stats"
! compile --no-pass nosuchpass tests/sched/half53.rv -o "$d/off.o" 2> /dev/null
echo "opt-stats passed"
