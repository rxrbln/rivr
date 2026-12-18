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

# Probe coverage is fixed by the instruction streams, costs by the selected model.
check() {
	out=$(model "$1" "$2")
	printf '%s\n' "$out" | awk -F '\t' -v target="$1" -v cpu="$2" '
		function require_ops(kind, names,    a,n,i) {
			n = split(names, a, " ")
			for (i = 1; i <= n; i++) want[a[i],kind] = 1
		}
		BEGIN {
			if (target == "x86-64") {
				both = "addq imull imulq addsd mulsd paddd pmullw movq.load"
				require_ops("throughput", "movdqa.load movdqa.store")
			} else {
				require_ops("latency", "fmadd.acc fcvt.sd.ds")
				if (target == "arm64") {
					both = "add mul.w mul.x fadd.d fmul.d add.4s mul.4s ldr.x"
					require_ops("throughput", "fmadd.d fcvt.sd ldr.q str.q")
				} else {
					both = "add mulw mul fadd.d fmul.d ld"
					require_ops("throughput", "fmadd.d fcvt.s.d fld sd")
				}
			}
			require_ops("latency", both)
			require_ops("throughput", both)
		}
		NR == 1 {
			if (index($0, "# target=" target " model=" cpu " ") != 1 || $0 !~ / width=[1-9][0-9]* mode=model$/) bad = 1
			next
		}
		NR == 2 { if ($0 != "probe\tkind\tmodel_cycles/op") bad = 1; next }
		NF != 3 || $3 !~ /^[0-9]+[.][0-9][0-9][0-9]$/ || $3+0 <= 0 || !want[$1,$2] { bad = 1 }
		{ delete want[$1,$2]; cost[$1,$2] = $3+0 }
		END {
			for (k in want) bad = 1
			n = split(both, ops, " ")
			for (i = 1; i <= n; i++)
				if (cost[ops[i],"latency"] < cost[ops[i],"throughput"]) bad = 1
			exit bad
		}' || { echo "unexpected calibration for $1 $2"; echo "$out"; exit 1; }
}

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
reject --list-cpus i386
reject --list-cpus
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
	Linux-x86_64) host=x86-64 ;;
	Linux-aarch64) host=arm64 ;;
	Linux-riscv64) host=rv64 ;;
	*) host= ;;
esac
for target in arm64 x86-64 rv64; do
	cpus=$(timeout "${RIVR_TIMEOUT:-30}" "$tool" --list-cpus "$target")
	printf '%s\n' "$cpus" | awk 'NF != 1 || seen[$1]++ { exit 1 }' ||
		{ echo "invalid CPU list for $target"; exit 1; }
	for cpu in $cpus; do
		check "$target" "$cpu"
		if [ "$target" = "$host" ]; then
			native "$target" "$cpu"
		fi
	done
done
echo "calibration models passed"
