# rivr - what the scripts of tests/fuzz share (sourced)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

. tests/targets.sh

# the command that runs a program of target $1 compiled with the options $2
# (tests/targets.sh), on qemu with the CPU of the target's baseline or, with
# --cpu, the one that has the extensions; scalable vectors of FUZZ_VLEN bits
# (RISC-V V) or FUZZ_SVE bytes (SVE)
runner() {
	r=$(target_runner $1)
	case $r in
	*qemu-*) ;;
	# the simulators stop by themselves within the run's time
	build/*" -t "*) echo "${r%-t *}-t ${RUN_TIMEOUT:-120}"; return ;;
	-|batch) echo "runner: target $1 cannot run here" >&2; echo false; return ;;
	*) echo "$r"; return ;;
	esac
	case "$2" in
	*--cpu*)
		case $1 in
		arm64) c=max${FUZZ_SVE:+,sve-default-vector-length=$FUZZ_SVE} ;; rv64|rv32) c=max${FUZZ_VLEN:+,vlen=$FUZZ_VLEN} ;;
		*) c=$(qemu_cpu_ext $1) ;;
		esac ;;
	*) c=$(qemu_cpu $1) ;;
	esac
	echo "$r${c:+ -cpu $c}"
}

# the host's own CPU runs the target's programs too, which an emulator runs
# here for its CPU models (i386 on x86-64)
host_runs() {
	[ "$(uname -m)" = x86_64 ] && [ $1 = i386 ]
}

# no core files; a compiler or program that allocates without bound fails
limits() {
	ulimit -c 0
	ulimit -d ${RIVR_MEMLIMIT:-2097152}
}

build_tool() {
	[ build/$1 -nt tests/fuzz/$1.cc ] || ${CXX:-g++} -O2 -std=c++17 -Wall -o build/$1 tests/fuzz/$1.cc || exit 1
}

# tests/'s simulator of a target among the configurations $1
build_sims() {
	for s in bfin i860; do
		case " $1" in *" $s/"*)
			[ build/${s}run -nt tests/${s}run.cc ] || ${CXX:-g++} -O2 -std=c++17 -Wall -o build/${s}run tests/${s}run.cc || exit 1 ;;
		esac
	done
}
