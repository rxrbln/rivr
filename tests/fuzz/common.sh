# rivr - what the scripts of tests/fuzz share (sourced)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

# the command that runs a program of target $1 compiled with the options $2:
# nothing on its host, tests/'s simulator where the target has one, else
# qemu user mode emulation with the CPU of the target's baseline (as tests/run.sh)
runner() {
	[ $1 = bfin ] && { echo "build/bfinrun -t ${RUN_TIMEOUT:-120}"; return; }
	case $1 in
	x86-64) m=x86_64 ;; arm64) m=aarch64 ;; rv64) m=riscv64 ;; ppc64) m=ppc64le ;; ppc64be) m=ppc64 ;; *) m=$1 ;;
	esac
	[ "$(uname -m)" = $m ] && return
	# on REMOTE (tests/fuzz/run.sh), 32-bit ppc programs on 64-bit big-endian kernels too
	rm=$REMOTE_M
	[ $m = ppc ] && [ "$rm" = ppc64 ] && rm=ppc
	[ -n "$REMOTE" ] && [ "$rm" = $m ] && { echo tests/remote.sh; return; }
	# with --cpu the emulator's CPU that has the extensions (as tests/run.sh's);
	# scalable vectors of FUZZ_VLEN bits (RISC-V V) or FUZZ_SVE bytes (SVE)
	case "$2" in *--cpu*)
		case $1 in
		ppc) echo "qemu-ppc -cpu 7400"; return ;; ppc64|ppc64be) echo "qemu-$m -cpu power10"; return ;;
		arm) echo "qemu-arm -cpu max"; return ;; i386) echo "qemu-i386 -cpu Haswell-noTSX"; return ;;
		arm64) echo "qemu-aarch64 -cpu max${FUZZ_SVE:+,sve-default-vector-length=$FUZZ_SVE}"; return ;;
		rv64) echo "qemu-riscv64 -cpu max${FUZZ_VLEN:+,vlen=$FUZZ_VLEN}"; return ;;
		alpha) echo "qemu-alpha -cpu ev67"; return ;; mips64|mips64el) echo "qemu-$1 -cpu MIPS64R2-generic"; return ;;
		sparc64) echo "qemu-sparc64 -cpu Sun-UltraSparc-T2,+vis3,+fmaf"; return ;;
		esac ;;
	esac
	case $1 in
	ppc) echo "qemu-ppc -cpu g3" ;; ppc64be) echo "qemu-ppc64 -cpu e5500" ;; ppc64) echo "qemu-ppc64le -cpu power7" ;;
	arm) echo "qemu-arm -cpu cortex-a8" ;; i386) echo "qemu-i386 -cpu 486" ;; alpha) echo "qemu-alpha -cpu ev56" ;;
	mips|mipsel) echo "qemu-$1 -cpu 24Kf" ;; mips64|mips64el) echo "qemu-$1 -cpu 5Kf" ;;
	m68k) echo "qemu-m68k -cpu m68020" ;; sh4) echo "qemu-sh4 -cpu sh7750r" ;;
	*) echo "qemu-$m" ;;
	esac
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
	case " $1" in *" bfin/"*)
		[ build/bfinrun -nt tests/bfinrun.cc ] || ${CXX:-g++} -O2 -std=c++17 -Wall -o build/bfinrun tests/bfinrun.cc || exit 1 ;;
	esac
}
