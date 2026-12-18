#!/bin/sh
# rivr - check model bounds without accessing hardware counters
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
tool=${1:-build/calibrate}
model() {
	timeout "${RIVR_TIMEOUT:-30}" "$tool" --model "$@"
}

# Check the complete set and distinguish issue width, latency, occupancy and memory costs.
check() {
	out=$(model "$1" "$2")
	printf '%s\n' "$out" | awk -F '\t' -v target="$1" -v cpu="$2" -v add="$3" -v lat="$4" \
		-v occ="$5" -v chase="$6" -v ld="$7" -v st="$8" '
		function require_ops(kind, names,    a,n,i) {
			n = split(names, a, " ")
			for (i = 1; i <= n; i++) want[a[i],kind] = 1
		}
		BEGIN {
			if (target == "x86-64") {
				alu = "addq"; mul = "imulq"; ptr = "movq.load"
				load = "movdqa.load"; store = "movdqa.store"
				both = "imull addsd mulsd paddd pmullw"
			} else {
				alu = "add"; both = "fadd.d fmul.d"
				require_ops("latency", "fmadd.acc fcvt.sd.ds")
				require_ops("throughput", "fmadd.d")
				if (target == "arm64") {
					mul = "mul.x"; ptr = "ldr.x"; load = "ldr.q"; store = "str.q"
					both = both " mul.w add.4s mul.4s"
					require_ops("throughput", "fcvt.sd")
				} else {
					mul = "mul"; ptr = "ld"; load = "fld"; store = "sd"
					both = both " mulw"
					require_ops("throughput", "fcvt.s.d")
				}
			}
			both = both " " alu " " mul " " ptr
			require_ops("latency", both)
			require_ops("throughput", both " " load " " store)
		}
		NR == 1 { if (index($0, "# target=" target " model=" cpu " ") != 1 || $0 !~ / mode=model$/) bad = 1; next }
		NR == 2 { if ($0 != "probe\tkind\tmodel_cycles/op") bad = 1; next }
		NF != 3 || !$3 || $3 !~ /^[0-9]+[.][0-9]+$/ || !want[$1,$2] { bad = 1 }
		{ delete want[$1,$2]; cost[$1,$2] = $3 }
		END {
			for (k in want) bad = 1
			exit bad || cost[alu,"throughput"] != add ||
				cost[mul,"latency"] != lat || cost[mul,"throughput"] != occ ||
				cost[ptr,"latency"] != chase || cost[load,"throughput"] != ld || cost[store,"throughput"] != st
		}' || { echo "unexpected calibration for $1 $2"; echo "$out"; exit 1; }
}
check arm64 cortex-a53 0.5 4 2 3 1 1
check arm64 cortex-a55 0.5 5 3 3 2 1
check arm64 armv8.2 0.333 5 4 4 0.5 0.5
check arm64 armv9 0.333 5 4 4 0.5 0.5
check x86-64 atom 0.5 13 11 3 1 1
check x86-64 bulldozer 0.5 6 4 4 0.5 1
for cpu in x86-64-v2 x86-64-v3 x86-64-v4; do
	check x86-64 "$cpu" 0.25 3 1 4 0.5 1
done
check rv64 generic 0.5 3 1 4 1 1
check rv64 c906 1 3 1 2 1 1
check rv64 p550 0.333 3 1 4 1 1
check rv64 rva22 0.333 3 1 3 0.5 0.5
check rv64 rva23 0.333 3 1 3 0.5 0.5

reject() {
	if err=$(timeout "${RIVR_TIMEOUT:-30}" "$tool" "$@" 2>&1 >/dev/null); then
		echo "accepted $*"; exit 1
	else
		[ "$?" -eq 1 ]
	fi
}
reject --model arm64 atom
reject --model x86-64 p550
reject --model rv64 cortex-a53
reject --model i386 atom
for mode in --model --check --run; do
	reject "$mode" cortex-a53
	case $err in
		*"TARGET CPU"*arm64*x86-64*rv64*) ;;
		*) echo "missing target list for $mode"; exit 1 ;;
	esac
done

native() {
	actual=$(timeout "${RIVR_TIMEOUT:-30}" "$tool" --check "$1" "$2")
	expected=$(model "$1" "$2")
	[ "$(printf '%s\n' "$actual" | sed '1s/mode=check$/mode=model/')" = "$expected" ] ||
		{ echo "probe and model reports differ for $1"; exit 1; }
}
case $(uname -s)-$(uname -m) in
	Linux-x86_64) native x86-64 x86-64-v2 ;;
	Linux-aarch64) native arm64 cortex-a53 ;;
	Linux-riscv64) native rv64 generic ;;
esac
echo "calibration models passed"
