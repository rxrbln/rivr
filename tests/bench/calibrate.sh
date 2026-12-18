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
	printf '%s\n' "$out" | awk -F '\t' -v target="$1" -v cpu="$2" -v mode="$3" '
		function require_ops(kind, names,    a,n,i) {
			n = split(names, a, " ")
			for (i = 1; i <= n; i++) want[a[i],kind] = 1
		}
		NR == 1 {
			if (index($0, "# target=" target " model=" cpu " ") != 1 ||
			    $0 !~ (" width=[1-9][0-9]* mode=" mode " groups=base(,[a-z0-9]+)*( vl_bytes=[1-9][0-9]*)?$")) bad = 1
			sub(/^.* groups=/, ""); sub(/ .*/, "")
			n = split($0, list, ",")
			for (i = 1; i <= n; ++i) group[list[i]] = 1
			if (target == "x86-64") {
				both = "addq imull imulq addsd mulsd paddd pmullw movq.load addps mulps pshufd"
				if (group["ssse3"]) both = both " phaddw"
				if (group["avx"]) {
					both = both " vaddps.256 vmulps.256"
					require_ops("throughput", "vmovaps.load.256 vmovaps.store.256")
				}
				if (group["fma"]) both = both " vfmadd231ps.256"
				if (group["avx2"]) both = both " vpaddd.256 vpmulld.256 vpermq.256 vpmovzxwd.256"
				if (group["avx512"]) {
					both = both " vaddps.512 vmulps.512 vfmadd231ps.512 vpaddd.512 vpmulld.512 vpermq.512 vpmovzxwd.512"
					require_ops("throughput", "vmovaps.load.512 vmovaps.store.512")
				}
				require_ops("throughput", "movdqa.load movdqa.store")
			} else {
				require_ops("latency", "fmadd.acc fcvt.sd.ds")
				if (target == "arm64") {
					both = "add mul.w mul.x fadd.d fmul.d add.4s mul.4s ldr.x zip1.4s uaddl.4h umull.4h addv.4s uaddlv.8h"
					both = both " fadd.4s fmul.4s fmla.4s faddp.4s"
					if (group["sve"]) {
						both = both " sve.add sve.mul sve.fadd sve.fmul sve.fmla sve.faddv sve.zip1"
						require_ops("throughput", "sve.ldr sve.str")
					}
					require_ops("throughput", "fmadd.d fcvt.sd ldr.q str.q")
				} else {
					both = "add mulw mul fadd.d fmul.d ld"
					if (group["rvv"]) {
						both = both " vadd.vv vmul.vv vfadd.vv vfmul.vv vfmacc.vv vredsum.vs vfredusum.vs"
						require_ops("throughput", "vle32.v vse32.v vrgather.vv vwmulu.vv")
					}
					require_ops("throughput", "fmadd.d fcvt.s.d fld sd")
				}
			}
			require_ops("latency", both)
			require_ops("throughput", both)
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

# Check ISA boundaries separately from the current costs and host features.
groups() {
	out=$(model "$1" "$2")
	[ "$(printf '%s\n' "$out" | sed -n '1s/.* groups=//p')" = "$3" ] ||
		{ echo "unexpected probe groups for $2"; exit 1; }
}
groups x86-64 atom base,ssse3
groups x86-64 bulldozer base,ssse3,avx
groups x86-64 x86-64-v3 base,ssse3,avx,avx2,fma
groups x86-64 x86-64-v4 base,ssse3,avx,avx2,fma,avx512
groups arm64 cortex-a53 base
groups arm64 armv9 base,sve
groups rv64 c906 base
groups rv64 rva23 base,rvv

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
		out=$(model "$target" "$cpu")
		check "$target" "$cpu" model
		if [ "$target" = "$host" ]; then
			expected=$out
			out=$(timeout "${RIVR_TIMEOUT:-30}" "$tool" --check "$target" "$cpu")
			check "$target" "$cpu" check
			printf '%s\n' "$expected" "$out" | awk '
				/^#/ { ++report; next }
				report == 1 { cost[$0] = 1; next }
				!cost[$0] { exit 1 }' || { echo "unexpected native cost for $cpu"; exit 1; }
		fi
	done
done
echo "calibration models passed"
