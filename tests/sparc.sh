#!/bin/sh
# rivr - V8's Y-write and floating-compare hazards in emitted objects
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
command -v llvm-objdump > /dev/null || { echo "sparc: skipped, no llvm-objdump"; exit 0; }
mkdir -p tmp
d=$(mktemp -d tmp/sparc.XXXXXX)
trap 'rm -rf "$d"' EXIT

cat > "$d/t.c" <<'C'
int sdiv(int a, int b) { return a / b; }
unsigned udiv(unsigned a, unsigned b) { return a / b; }
int sdivmany(int a, int b, int c, int d, int e) { return a / b + c * 3 + d * 5 + e * 7; }
unsigned udivmany(unsigned a, unsigned b, unsigned c, unsigned d, unsigned e) { return a / b + c * 3 + d * 5 + e * 7; }
int fcmp(float a, float b) { return a < b; }
C

fails=0
listing=
check_div() {
	got=$(awk -v f="<$1>:" -v div="$2" '
		$2 == f { on = 1; next }
		on && /^[0-9a-f]+ </ { exit }
		on && NF {
			if ($2 == "wr") { seen = 1; n = useful = 0; next }
			if (seen && $2 == div) { print n, useful; found = 1; exit }
			if (seen) { n++; if ($2 != "nop") useful = 1 }
		}
		END { if (!found && !seen) print "missing" }' "$listing")
	[ "${got%% *}" = 3 ] || { echo "FAIL sparc $opts $1: $got instructions after wr, not 3"; fails=1; }
	[ "$3" = 0 ] || [ "$got" = "3 1" ] || { echo "FAIL sparc $opts $1: no scheduled instruction in the Y delay"; fails=1; }
}

for opts in -O0 -O2; do
	timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" "$opts" -c --target sparc --cpu +v8 "$d/t.c" -o "$d/o"
	llvm-objdump -d --no-show-raw-insn "$d/o" > "$d/s"
	listing=$d/s
	check_div sdiv sdiv 0
	check_div udiv udiv 0
	check_div sdivmany sdiv "$([ "$opts" = -O2 ] && echo 1 || echo 0)"
	check_div udivmany udiv "$([ "$opts" = -O2 ] && echo 1 || echo 0)"
	got=$(awk '$2 == "<fcmp>:" { on = 1; next } on && $2 ~ /^fcmp/ { getline; print $2; exit }' "$d/s")
	[ "$got" = nop ] || { echo "FAIL sparc $opts fcmp: next instruction is $got, not nop"; fails=1; }
done
[ $fails = 0 ] && echo "sparc hazards passed"
exit $fails
