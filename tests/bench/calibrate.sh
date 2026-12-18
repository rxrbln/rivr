#!/bin/sh
# rivr - check model bounds without accessing hardware counters
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
tool=${1:-build/calibrate}
model() {
	timeout "${RIVR_TIMEOUT:-30}" "$tool" --model "$1"
}

# Check every probe and distinguish latency, occupancy and transfer width.
check() {
	out=$(model "$1")
	printf '%s\n' "$out" | awk -F '\t' -v cpu="$1" -v add="$2" -v lat="$3" -v occ="$4" -v ld="$5" -v st="$6" '
		function require_ops(kind, names,    a,n,i) {
			n = split(names, a, " ")
			for (i = 1; i <= n; i++) want[a[i],kind] = 1
		}
		BEGIN {
			both = "add mul.w mul.x fadd.d fmul.d add.4s mul.4s ldr.x"
			require_ops("latency", both " fmadd.acc fcvt.sd.ds")
			require_ops("throughput", both " fmadd.d fcvt.sd ldr.q str.q")
		}
		NR == 1 { if (index($0, "# target=arm64 model=" cpu " ") != 1) bad = 1; next }
		NR == 2 { if ($0 != "probe\tkind\tmodel_cycles/op") bad = 1; next }
		NF != 3 || !$3 || $3 !~ /^[0-9]+[.][0-9]+$/ || !want[$1,$2] { bad = 1 }
		{ delete want[$1,$2]; cost[$1,$2] = $3 }
		END {
			for (k in want) bad = 1
			exit bad || cost["add","throughput"] != add ||
				cost["mul.x","latency"] != lat || cost["mul.x","throughput"] != occ ||
				cost["ldr.q","throughput"] != ld || cost["str.q","throughput"] != st
		}' || { echo "unexpected calibration for $1"; echo "$out"; exit 1; }
}
check cortex-a53 0.5 4 2 1 1
check cortex-a55 0.5 5 3 2 1
check armv8.2 0.333 5 4 0.5 0.5
check armv9 0.333 5 4 0.5 0.5
if model i486 >/dev/null 2>&1; then
	echo "accepted i486 for arm64"; exit 1
else
	[ "$?" -eq 1 ]
fi
echo "calibration models passed"
