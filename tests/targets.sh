# rivr - how programs of each target run: natively, on $REMOTE, in tests/'s
# simulators or under qemu user mode emulation with the CPU model of the
# target's baseline (sourced by tests/run.sh, tests/fuzz and tests/bench)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

# the machine name (uname -m) of target $1
target_arch() {
	case $1 in rv64) echo riscv64 ;; rv32) echo riscv32 ;; arm64) echo aarch64 ;; x86-64|x32) echo x86_64 ;; ppc64) echo ppc64le ;; ppc64be) echo ppc64 ;;
	hppa) echo parisc ;; hppa64) echo parisc64 ;; *) echo $1 ;; esac
}

# tests/'s simulators of the targets $1 (or of configurations TARGET/...)
build_sims() {
	for s in avr bfin i860 bpf; do
		case " $1" in *" $s "* | *" $s" | *" $s/"* | *" ${s}el"* | *" ${s}eb"*)
			[ build/${s}run -nt tests/${s}run.cc ] || ${CXX:-g++} -O2 -std=c++17 -Wall -o build/${s}run tests/${s}run.cc || exit 1 ;;
		esac
	done
}

# objs/ with the emulators, in a worktree also the main checkout's
OBJS=objs
[ -d $OBJS ] || OBJS=$(git rev-parse --git-common-dir 2> /dev/null)/../objs

# the qemu user mode emulator of target $1: IA-64's from objs/; VIS 2's
# bshuffle needs a qemu-sparc64 with T2's bshuffle fix (README), fipr a
# qemu-sh4 that takes it with FPSCR.PR 0 (from 11.1), else the system's
qemu_of() {
	case $1 in
	ia64) echo "${QEMU_IA64:-$OBJS/qemu-ia64/build/qemu-ia64}" ;;
	sparc64 | sh4)
		if [ $1 = sparc64 ]; then q=${QEMU_SPARC64:-$OBJS/qemu-sparc64/build/qemu-sparc64}; else q=${QEMU_SH4:-$OBJS/qemu-sh4/build/qemu-sh4}; fi
		[ -x "$q" ] || command -v "$q" > /dev/null || q=qemu-$1
		echo "$q" ;;
	avr32) echo "${QEMU_AVR32:-qemu-avr32}" ;;
	hppa) echo qemu-hppa ;;
	*) echo qemu-$(target_arch $1) ;;
	esac
}

# the command that runs a program of target $1 ("": the host itself, "-":
# compile only, for targets nothing here runs and those in NORUN)
target_runner() {
	case $1 in
	avr) echo "build/avrrun -t 300"; return ;;
	# in a Windows 98 or XP (tests/i386-windows/batch.sh) if there is one
	i386-windows@4.0)
		if [ -f "$WIN98_IMAGE" ]; then echo batch; return; fi ;;
	i386-windows@5.1)
		if [ -f "$WINXP_IMAGE" ]; then echo batch; return; fi ;;
	# in a Mac OS X 10.4 (tests/ppc-macos/batch.sh), else compile only
	ppc-macos)
		if [ -f "$TIGER_IMAGE" ]; then echo batch; else echo -; fi; return ;;
	# in an AmigaOS (tests/m68k-amigaos/batch.sh), else compile only
	m68k-amigaos)
		if [ -f "$AMIGA_ROM" ]; then echo batch; else echo -; fi; return ;;
	m68k-amigaos@*) echo -; return ;;
	# in a qemu with AVR32 user mode emulation, which qemu itself has not, else compile only
	avr32)
		if command -v "$(qemu_of $1)" > /dev/null; then qemu_of $1; else echo -; fi; return ;;
	esac
	case $1 in
	# Windows programs run under Wine, on Windows (MSYS2, Cygwin) by themselves
	*-win*)
		case " $NORUN " in *" $1 "*) echo -; return ;; esac
		case $(uname -s) in MINGW*|MSYS*|CYGWIN*) echo "" ;; *) echo "${WINE:-wine}" ;; esac; return ;;
	i386-dos)
		case " $NORUN " in *" $1 "*) echo -; return ;; esac
		echo tests/dosrun.sh; return ;;
	bfin) echo "build/bfinrun -t 300"; return ;;
	bpf|bpfel|bpfeb) echo "build/bpfrun -t 300"; return ;;
	esac
	case " $NORUN " in *" $1 "*) echo -; return ;; esac
	m=$(target_arch $1)
	# 32-bit ARM machines name their architecture version
	hm=$(uname -m) rm=$REMOTE_M
	case $hm in armv7*|armv8l) hm=arm ;; esac
	case $rm in armv7*|armv8l) rm=arm ;; esac
	# 64-bit SPARC machines run 32-bit SPARC programs (V7, V8 and V8+)
	[ $m = sparc ] && [ "$rm" = sparc64 ] && rm=sparc
	# 64-bit PA-RISC kernels run 32-bit hppa programs
	[ $m = parisc ] && [ "$rm" = parisc64 ] && rm=parisc
	# 64-bit big-endian PowerPC kernels run 32-bit ppc programs (COMPAT)
	[ $m = ppc ] && [ "$rm" = ppc64 ] && rm=ppc
	if [ -n "$REMOTE" ] && [ "$rm" = "$m" ]; then echo tests/remote.sh
	elif [ "$hm" = "$m" ]; then echo ""
	# in a Linux/i860 in MAME (tests/i860/batch.sh), else tests/i860run.cc
	elif [ $m = i860 ] && [ -x "${I860_MAME:-${I860:-$HOME/src/i860}/objs/mame-mame0289/magicst2}" ]; then echo batch
	elif [ $m = i860 ]; then echo "build/i860run -t 300"
	# no host runs PA 2.0 wide mode code: hppa64 as ELF32 in narrow mode
	# (tests/narrow.sh), else compile only
	elif [ $m = parisc64 ] && qemu-hppa -cpu help 2>/dev/null | grep -q pa-8700; then echo tests/narrow.sh
	elif [ $m = parisc64 ]; then echo -
	else qemu_of $1; fi
}

# qemu CPU models of the baselines and of the ext mode: the G3 for 32-bit
# PowerPC (classic FPU without fcfid or VSX), the G4 for AltiVec; the
# Cortex-A8 for ARM (ARMv7-A, VFPv3 without idiv and VFPv4), qemu's max CPU
# (ARMv8-A) for idiv, VFPv4, NEON and FP-ARMv8; the EV56 for Alpha (BWX without FIX, CIX and MVI), the
# EV67 for them; for n64 the 5Kf (MIPS64r1: qemu's MIPS IV CPU, the
# VR5432, refuses the COP1X madd.fmt and ldxc1 in user mode, as its XX bit
# stays clear), MIPS64r2 for its extension.
# qemu-mips has no MIPS II CPU with an FPU, o32 runs on the 24Kf (MIPS32r2);
# the 68020 for m68k (qemu's model has the 68881 FPU); the PA-7300LC for
# PA-RISC 1.1, where PA 2.0 instructions fault; the SH7750R for SH-4 (not
# the SH-4A of the SH7785); the 486 for i386 (no cmov, MMX or SSE),
# Haswell without TSX for all its extensions (cmov, SSE2, BMI1, BMI2, LZCNT;
# the first Intel CPU with the three; plain Haswell warns of TSX under TCG);
# the e5500 for 64-bit PowerPC
# big endian (no fsqrt, AltiVec or ISA 2.06 conversions; POWER5+ lacks isel),
# POWER7 for little endian (the first qemu runs little endian), POWER10 for
# their extensions (ISA 3.0); the MB86904 without V8's multiply and divide for 32-bit
# SPARC (V7; qemu has no V7 CPU), with them for +v8; the UltraSPARC II
# without VIS 2 (qemu gives its models VIS 2) for sparc64, the T2 with VIS 3
# (qemu has no T4) for its extensions; the PA-8700 for PA-RISC's (fmpyfadd,
# MAX-1 and MAX-2 in narrow mode: qemu runs MAX-1 on PA 2.0 CPUs only); RV32GC
# alone, then all of qemu's extensions for rv32
qemu_cpu() {
	case $1 in rv32) echo rv32i,m=true,a=true,f=true,d=true,c=true ;; ppc) echo g3 ;; ppc64be) echo e5500 ;; ppc64) echo power7 ;; arm) echo cortex-a8 ;; alpha) echo ev56 ;; mips|mipsel) echo 24Kf ;; mips64|mips64el) echo 5Kf ;; m68k) echo m68020 ;; hppa) echo pa-7300lc ;; sh4) echo sh7750r ;; i386) echo 486 ;; sparc) echo Fujitsu-MB86904,-mul,-div,-fsmuld ;; sparc64) echo TI-UltraSparc-II,-vis2 ;; esac
}
qemu_cpu_ext() {
	case $1 in rv64|rv32) echo max ;; ppc) echo 7400 ;; ppc64|ppc64be) echo power10 ;; arm) echo max ;; alpha) echo ev67 ;; mips|mipsel) echo P5600 ;; mips64|mips64el) echo Loongson-3A4000 ;; i386) echo Haswell-noTSX ;; sparc) echo Fujitsu-MB86904 ;; sparc64) echo Sun-UltraSparc-T2,+vis3,+vis4,+fmaf ;; hppa) echo pa-8700 ;; *) qemu_cpu $1 ;; esac
}
