#!/bin/sh
# rivr - test runner: compiles tests/*.rv for each target and optimization
# level and runs them natively or under qemu user mode emulation; also
# linked at a high image base, without target features (generic expansion),
# as objects linked by ld.lld, and in-process with --jit on the host target;
# the modes of every target run as parallel jobs (JOBS); TARGET@VERSION in
# TARGETS is the target with --os-version VERSION (i386-windows@4.0)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

cd "$(dirname "$0")/.." || exit 1
. tests/targets.sh
RIVR_BIN=${RIVR:-build/rivr}
# a compile or program that loops ends after RIVR_TIMEOUT seconds and fails its test
RIVR="timeout ${RIVR_TIMEOUT:-300} $RIVR_BIN"
TARGETS=${TARGETS:-"rv64 rv32 arm64 x86-64 x32 i386 ppc64 ppc64be ppc ia64 arm alpha mips mipsel mips64 mips64el sparc sparc64 m68k hppa hppa64 sh4 i860 avr avr32 bfin"}
# -O2 in every mode; ALL=1 (before releases) adds -O0 in every mode and
# the further levels LEVELS with the programs only (plain mode)
if [ -n "$ALL" ]; then
	OPTS=${OPTS:-"-O0 -O2"}
	LEVELS=${LEVELS-"-O1 -O3"}
fi
OPTS=${OPTS:-"-O2"}
# programs that throw end with SIGABRT: no core files (qemu writes them here)
ulimit -c 0
# a compiler or program that allocates without bound fails at RIVR_MEMLIMIT
# KiB of data (RLIMIT_DATA: qemu's reserved guest space is not counted)
ulimit -d ${RIVR_MEMLIMIT:-2097152}
# one that prints without end at 1 GiB (blocks of 512 bytes)
ulimit -f 2097152

run_program() {
	timeout "${RIVR_TIMEOUT:-300}" "$@"
}

# every "// KIND: text" line of a test must match one reported diagnostic
# of that kind, in order, and no other diagnostics of that kind may appear
expect_diags() {
	sed -n "s,^// $2: *,,p" $1 > $3.want
	grep -E ": $2: " $3 | sed "s,^.*: $2: ,," > $3.got
	[ $(wc -l < $3.want) = $(wc -l < $3.got) ] || return 1
	while IFS= read -r w <&3 && IFS= read -r g <&4; do
		case "$g" in *"$w"*) ;; *) return 1 ;; esac
	done 3< $3.want 4< $3.got
}

# "// ir: text" must appear in the optimized IR, "// ir-not: text" must not,
# "// ir-count: N text" exactly N times, "// ir-next: A | B" a line with A
# directly before one with B; the same for KIND asm (the -S listing) as the
# third argument
expect_ir() {
	k=${3:-ir}
	[ -s "$2" ] || { echo "no test functions in $k output"; return 1; }
	sed -n "s,^// $k: *,,p" $1 | while IFS= read -r w; do
		grep -qF -- "$w" $2 || { echo "  missing: $w"; return 1; }
	done || return 1
	sed -n "s,^// $k-not: *,,p" $1 | while IFS= read -r w; do
		! grep -qF -- "$w" $2 || { echo "  present: $w"; return 1; }
	done || return 1
	sed -n "s,^// $k-next: *,,p" $1 | while IFS= read -r w; do
		awk -v a="${w%%" | "*}" -v b="${w##*" | "}" 'p && index($0, b) { f = 1 } { p = index($0, a) } END { exit !f }' $2 ||
			{ echo "  not in sequence: $w"; return 1; }
	done || return 1
	sed -n "s,^// $k-count: *,,p" $1 | while read -r c w; do
		g=$(grep -cF -- "$w" $2)
		[ "$g" = "$c" ] || { echo "  $g times, expected $c: $w"; return 1; }
	done
}

# a gdb check's output for its FAIL line: the last lines, without gdb's
# auto-load advice
gdb_log() {
	grep -v 'auto-load\|Auto-loading\|^To \|^line to \|^For more \|^	\(info\|set\|add-auto-load\) \|^$' $1 | tail -n 25 | sed 's/^/  /'
}

# gdb_lines TEST OUTPUT: the test's want and not lines hold
gdb_lines() {
	sed -n 's,^// want: ,,p' $1 | while read -r w; do
		grep -qE -- "$w" $2 || { echo "  no line: $w"; exit 1; }
	done && sed -n 's,^// not: ,,p' $1 | while read -r w; do
		! grep -E -- "$w" $2 || { echo "  unwanted: $w"; exit 1; }
	done
}

# image base above 4 GB (2 GB on 32-bit): the code must not depend on
# low absolute addresses, like JIT code in a high mapping; RISC-V below
# 2^38, the end of user space with Sv39 paging (qemu has no such limit),
# RV32 below its end near 0x9c000000 with Sv32;
# MIPS o32 and AVR32 user space ends at 2 GB (AVR32's qemu lies at
# 0x60000000), SuperH's at 0x7c000000; hppa64 1 GB,
# tests/narrow.sh gives it 2 GB of address space
high_base() {
	case $1 in ppc|arm|sparc|m68k|hppa|i860|i386|x32|bfin) echo 0xa0000000 ;; rv64) echo 0x2000000000 ;; rv32) echo 0x90000000 ;; ia64) echo 0x6000000000000000 ;;
	hppa64) echo 0x40000000 ;;
	avr32) echo 0x70000000 ;;
	mips|mipsel|sh4|i386-win*|ppc-macos) echo 0x60000000 ;; *) echo 0x4000000000 ;; esac
}

# rivr built for the target (make cross) may need more: the host's 32-bit
# libraries (glibc, libstdc++) need more than the 486
qemu_cpu_host() {
	case $1 in i386) echo coreduo ;; sparc64) ;; *) qemu_cpu $1 ;; esac
}
# a runner of a third field in cpu_models and vector_variants (32-bit SPARC
# V8+): $QEMU_SPARC32PLUS, by default qemu 11.1.4 with the bshuffle fix and
# its sparc32plus gdb descriptions where it exists (README), else the system's
runner_named() {
	case $1 in
	qemu-sparc32plus)
		q=${QEMU_SPARC32PLUS:-$OBJS/qemu-sparc32plus/qemu-sparc32plus}
		[ -x "$q" ] || command -v "$q" > /dev/null || q=qemu-sparc32plus
		echo "$q" ;;
	*) echo "$1" ;;
	esac
}

# the CPU models of a target (--cpu, scheduled code with the extensions
# they imply), the qemu CPU that has those (none: the target's) and
# optionally the runner if not the target's; qemu
# has no Pentium Pro, the Pentium II has its cmov; Opteron_G4 is Bulldozer
# (with bmi1=on: qemu 11.1 decodes lzcnt only with BMI1, decode_0FBD, though
# the APM ties it to ABM, which the model has; rivr emits no BMI1 for it);
# no Cell either, the 970 has its AltiVec and fsqrt without isel; the
# 32-bit e5500 runs on qemu's e500mc without popcntw (which it lacks), the
# e6500 on the 7400 without popcntw, isel and vabsdub (qemu's e6500 lacks
# vabsdub too); without
# ALL one mainstream model per instruction set (x86-64: the Atom, which
# peels vector loops for alignment); CPUS names them instead (a remote CPU's:
# CPUS="e6500/" on a T4240, whose FPU lacks the 970's fsqrt; m68k's +040 and +060
# leave out tests of the exponent range: qemu 11.1 rounds fsadd, fdmul, ... to
# the format's bits only, the 68040 manual's 9.7.4 and 9.7.5 to its range too)
cpu_models() {
	[ -n "${CPUS+x}" ] && { echo "$CPUS"; return; }
	if [ -z "$ALL" ]; then
		case $1 in
		x86-64|x32) echo "atom/" ;;
		i386) echo "i686/pentium2" ;;
		ppc) echo "7400/7400" ;;
		m68k) echo "-fpu/ -020/m68000 +040/m68040 +060/m68060" ;;
		ppc-macos) echo "7400/" ;;
		ppc64be) echo "970/970" ;;
		arm64) echo "armv8.2/cortex-a76" ;;
		arm) echo "armv7/cortex-a9" ;;
		rv64) echo "+xtheadba+xtheadbb+xtheadcondmov+xtheadmac+xtheadmemidx+xtheadfmemidx/thead-c906" ;;
		rv32) echo "-d-f/rv32i,m=true,a=true,c=true,zicsr=true" ;;
		sparc) echo "ultrasparc3/Sun-UltraSparc-IIIi/qemu-sparc32plus" ;;
		sparc64) echo "ultrasparc3/Sun-UltraSparc-IIIi" ;;
		bfin) echo "-wa245-wa371-wa426-wa506/" ;;
		esac
		return
	fi
	case $1 in
	x86-64|x32) echo "atom/ bulldozer/ x86-64-v2/ x86-64-v3/ x86-64-v4/" ;;
	i386) echo "i486/ i586/pentium i686/pentium2 k6/athlon atom/n270 bulldozer/Opteron_G4,bmi1=on" ;;
	ppc) echo "603/603 7400/7400 e5500-popcntd/e500mc e6500-popcntd-isel-absdu/7400" ;;
	ppc64) echo "power4/ power8/power8 power10/power10" ;;
	ppc64be) echo "power4/power5+ 970/970 power6/power7 e5500/ e6500-absdu/e6500 cell/970 power8/power8 power10/power10" ;;
	mips|mipsel) echo "r4000/ r5000/ mips32/ mips32r2/ r10000/" ;;
	mips64|mips64el) echo "r5000/ r10000/" ;;
	rv64) echo "rva23/ +xtheadba+xtheadbb+xtheadcondmov+xtheadmac+xtheadmemidx+xtheadfmemidx/thead-c906" ;;
	rv32) echo "-d-f/rv32i,m=true,a=true,c=true,zicsr=true -d/rv32i,m=true,a=true,f=true,c=true -c-m/rv32i,a=true,f=true,d=true" ;;
	arm64) echo "cortex-a53/cortex-a53 cortex-a55/cortex-a55 armv8.2/cortex-a76 armv9/neoverse-n2" ;;
	arm) echo "armv6/arm1176 armv7/cortex-a9 cortex-a7/cortex-a7 cortex-a53/max" ;;
	sparc) echo "ultrasparc/TI-UltraSparc-II,-vis2/qemu-sparc32plus ultrasparc3/Sun-UltraSparc-IIIi/qemu-sparc32plus" ;;
	sparc64) echo "ultrasparc3/Sun-UltraSparc-IIIi" ;;
	alpha) echo "ev6/ev6" ;;
	m68k) echo "-fpu/ -020/m68000 +040/m68040 +060/m68060" ;;
	bfin) echo "-wa245-wa371-wa426-wa506/" ;;
	esac
}

# targets with optional ISA extensions (--cpu +EXT), the vector length
# variants of the vector test name them by their last field
# options the tests' semantics need: Alpha's IEEE infinities, NaN and
# subnormals (its default, as GCC's, traps on them), m68k's subnormal
# double products and quotients rounded once; AmigaOS without an FPU
# (AMIGA_FPU=68882: with one; AMIGA_CPU=68000, 68040, 68060: code for these)
target_flags() {
	case $1 in alpha|m68k) echo -mieee ;; m68k-amigaos)
		case ${AMIGA_CPU:-68020}/${AMIGA_FPU:-0} in 68000/*) echo --cpu -020 ;; 680[46]0/*) echo -mieee --cpu +0${AMIGA_CPU#680} ;; */0) echo -mieee --cpu -fpu ;; *) echo -mieee ;; esac ;; esac
}
# m68k-amigaos with FS-UAE's FPU, which makes NaNs of infinities
uae_fpu() {
	case $TARGET-${AMIGA_CPU:-68020}/${AMIGA_FPU:-0} in m68k-amigaos-68000/*|*-68020/0) return 1 ;; m68k-amigaos-*) return 0 ;; *) return 1 ;; esac
}
# targets whose position-independent code (--pic, implied by -shared) differs
has_pic() {
	case $1 in i386|ppc|sparc|sparc64|m68k|sh4|hppa|i860|ia64|mips|mipsel|mips64|mips64el) return 0 ;; *) return 1 ;; esac
}
# the ext mode's extensions: all that qemu runs (sparc64: no CBcond, which
# qemu lacks; niagara4 and +cbcond are only compiled, tests/opt/cbcond.rv;
# sparc: V8 on the MB86904, V8+ in the cpu mode and the vector variants)
# ppc: the 7400's (qemu's e500mc, which has isel, lacks AltiVec and popcntw)
ext_all() { case $1 in ppc|ppc-macos) echo altivec,prefetch ;; sparc) echo v8 ;; sparc64) echo vis3,fmaf ;; *) echo all ;; esac; }
has_ext() {
	case $1 in rv64|rv32|arm64|ppc|ppc-macos|ppc64|ppc64be|x86-64|x32|i386|arm|alpha|mips|mipsel|mips64|mips64el|sparc|sparc64|hppa) return 0 ;; *) return 1 ;; esac
}
# a host that runs the ext mode's programs itself has what "all" enables
# (x86-64: AVX-512 F, BW and DQ, whose CPUs have the rest; AArch64: SVE2 and MOPS); a host that does
# not tell is taken to
host_ext() {
	[ -r /proc/cpuinfo ] || return 0
	case $1 in x86-64|x32) feats="avx512f avx512bw avx512dq" ;; arm64) feats="sve2 mops" ;; *) feats= ;; esac
	for x in $feats; do grep -qw $x /proc/cpuinfo || return 1; done
	return 0
}

# more runs of the vector tests in the ext mode: extensions/qemu CPU, for
# other vector lengths and other vector units
vector_variants() {
	case $1 in
	rv64) echo "all/rv64,v=true,zvbb=true,zicond=true,zfa=true,zicbop=true,zfh=true,zvfh=true,zcb=true,vlen=256 all/rv64,v=true,zvbb=true,zicond=true,zfa=true,zicbop=true,zfh=true,zvfh=true,zcb=true,vlen=1024 zve32f/rv64,v=false,zve32f=true,vlen=128" ;;
	rv32) echo "all/max,vlen=256 all/max,vlen=1024 zve32f/rv32i,m=true,a=true,f=true,d=true,c=true,zve32f=true,vlen=128" ;;
	arm64) echo "all/max,sve-default-vector-length=16 all/max,sve-default-vector-length=256" ;;
	x86-64) echo "avx2/ mmx/ 3dnow/phenom 3dnowext/phenom ssse3/Conroe mmx,sse4.1/Penryn avx/SandyBridge" ;;
	# natively: qemu-x86_64 loads no ELF32
	x32) echo "avx2/ mmx/ ssse3/ sse4.1/ avx/" ;;
	# AltiVec without VSX: the 970, POWER7 for little endian
	ppc64be) echo "altivec/970" ;;
	ppc64) echo "altivec/power7" ;;
	# the CPUs that brought the units: Pentium II (MMX, cmov), Athlon (3DNow!
	# and its extensions), Pentium III (SSE), Core Duo (SSE2; qemu has no Pentium 4)
	i386) echo "mmx/pentium2 3dnow/athlon 3dnowext/athlon sse/pentium3 sse2/coreduo ssse3/Conroe cmov,mmx,sse4.1/Penryn sse4.2/Nehalem" ;;
	# NEON alone on the baseline's Cortex-A8
	arm) echo "neon/cortex-a8" ;;
	# 32-bit SPARC as V8+ (qemu-sparc32plus, a third field: the runner)
	sparc) echo "vis/TI-UltraSparc-II,-vis2/qemu-sparc32plus vis3/Sun-UltraSparc-T2,+vis3/qemu-sparc32plus" ;;
	# MAX-1 alone (qemu runs it on PA 2.0 CPUs only)
	hppa) echo "max1/pa-8700" ;;
	esac
}

# the linker and C compiler of objects: ld.lld and clang, for IA-64 and
# m68k (which they lack) the cross binutils and gcc in $IA64_CROSS and
# $M68K_CROSS, for Alpha $ALPHA_LD and $ALPHA_CC, for 32-bit SPARC (ld.lld
# lacks it) a GNU ld in $SPARC32_LD, for PA-RISC those of $HPPA_CROSS
# (32-bit with libgcc's $$dyncall), for SuperH (neither has it) $SH4_LD and $SH4_CC, for AVR32 $AVR32_LD and $AVR32_CC, for i860 the port's binutils
# and gcc in $I860_CROSS, for Blackfin (neither has it) GNU ld and gcc in
# $BFIN_LD and $BFIN_CC, its C caller with libgcc's soft floats and run by
# the GNU simulator in $BFIN_SIM (rivr's runner decodes only the
# instructions rivr emits); the obj mode is left out where they are missing,
# and for avr, whose objects with main need the startup stub's layout (not
# yet). For RISC-V a GNU ld in $RV64_LD also shortens the accesses of globals
IA64_CROSS=${IA64_CROSS:-/srv/t2/build/ia64-desktop-26.8-desktop-ia64-itanium2-linux/TOOLCHAIN/cross/bin}
M68K_CROSS=${M68K_CROSS:-/srv/t2/build/m68k-desktop-26.9-desktop-m68k-linux/TOOLCHAIN/cross/bin}
HPPA_CROSS=${HPPA_CROSS:-hppa-linux-gnu-} HPPA64_CROSS=${HPPA64_CROSS:-hppa64-linux-gnu-}
ALPHA_LD=${ALPHA_LD:-alpha-linux-gnu-ld} ALPHA_CC=${ALPHA_CC:-alpha-linux-gnu-gcc}
BFIN_LD=${BFIN_LD:-bfin-elf-ld} BFIN_CC=${BFIN_CC:-bfin-elf-gcc} BFIN_SIM=${BFIN_SIM:-bfin-elf-run --environment user}
I860_CROSS=${I860_CROSS:-$HOME/src/i860/objs/install/bin}
obj_ld() {
	case $1 in
	ia64) echo "$IA64_CROSS/ia64-t2-linux-gnu-ld" ;;
	m68k) echo "$M68K_CROSS/m68k-t2-linux-gnu-ld" ;;
	rv64) echo "${RV64_LD:-ld.lld}" ;;
	alpha) echo "$ALPHA_LD" ;;
	sparc) echo "$SPARC32_LD" ;;
	hppa) echo "${HPPA_CROSS}ld" ;;
	sh4) echo "$SH4_LD" ;;
	avr32) echo "$AVR32_LD" ;;
	i860) echo "$I860_CROSS/i860-unknown-linux-gnu-ld" ;;
	hppa64) echo "${HPPA64_CROSS}ld -e _start --no-dynamic-linker" ;;
	bfin) echo "$BFIN_LD" ;;
	avr|bpf|bpfel|bpfeb) ;;
	x32) echo "ld -m elf32_x86_64" ;;
	*-win*) [ -n "$WIN_LIBS" ] && echo winld ;;
	i386-dos|ppc-macos|m68k-amigaos) ;;
	*) echo ld.lld ;;
	esac
}
# Windows objects: lld-link with the DLLs' import libraries of $WIN_LIBS/x64
# and /x86 (the Windows SDK's Lib/VERSION/um), called as the ELF linkers
winld() {
	local a=x64 o=$3
	case $TARGET in i386-*) a=x86 ;; esac
	shift 2
	shift
	lld-link /nologo /subsystem:console /debug:dwarf /libpath:$WIN_LIBS/$a /out:$o $OUT/tlssup.o "$@"
}
# executables of a format llvm-objcopy reads
objcopies() { case $1 in i386-dos|ppc-macos|m68k-amigaos) return 1 ;; *) return 0 ;; esac; }
obj_cc() {
	case $1 in
	ia64) echo "$IA64_CROSS/ia64-t2-linux-gnu-gcc" ;;
	m68k) echo "$M68K_CROSS/m68k-t2-linux-gnu-gcc -m68020" ;;
	alpha) echo "$ALPHA_CC" ;;
	hppa) echo "${HPPA_CROSS}gcc" ;;
	sh4) echo "$SH4_CC" ;;
	avr32) echo "$AVR32_CC" ;;
	i860) echo "$I860_CROSS/i860-unknown-linux-gnu-gcc" ;;
	hppa64) echo "${HPPA64_CROSS}gcc" ;;
	bfin) command -v ${BFIN_SIM%% *} > /dev/null && echo "$BFIN_CC" ;;
	x86-64-windows) echo "clang --target=x86_64-pc-windows-msvc" ;;
	i386-windows) echo "clang --target=i686-pc-windows-msvc -mrtd" ;;
	*-win*|i386-dos|ppc-macos|m68k-amigaos) ;;
	*) echo "clang --target=$(clang_target $1)" ;;
	esac
}
# libraries of the C compiler's code and its runner, where not the target's
obj_libs() { case $1 in bfin) $BFIN_CC -print-libgcc-file-name ;; hppa) ${HPPA_CROSS}gcc -print-libgcc-file-name ;; sh4) $SH4_CC -print-libgcc-file-name ;; *-win*) echo kernel32.lib ;; esac; }
# (clang has no SPARC V7: its code needs a CPU with V8's multiplication)
obj_run() {
	case $1/$RUN in
	bfin/*) echo "$BFIN_SIM" ;;
	sparc/qemu-*) echo "$RUN -cpu $(qemu_cpu_ext sparc)" ;;
	*) echo "$RUN" ;;
	esac
}

# the C compiler of programs using rivr shared objects and the target's
# root with its C library and dynamic linker (qemu's -L): the host's cc for
# x86-64 and i386 (-m32) on an x86-64 host and on a machine of the target
# (on_target), T2's cross toolchains with their sysroots in $T2 for the others
T2=${T2:-/srv/t2/build}
on_target() {
	case $1/$(uname -m) in arm64/aarch64|rv64/riscv64|arm/armv*) return 0 ;; esac
	return 1
}
shared_root() {
	on_target $1 && return
	case $1 in
	arm64) echo $T2/arm64-desktop-26.9-desktop-arm64-linux ;;
	rv64) echo $T2/riscv64-rva23-desktop-26.9-desktop-riscv64-rva23-linux ;;
	arm) echo $T2/armv7-desktop-26.8.15-desktop-arm-gnueabi-armv7-a-linux ;;
	esac
}
shared_cc() {
	on_target $1 && { echo cc; return; }
	case $1 in
	x86-64) [ "$(uname -m)" = x86_64 ] && echo cc ;;
	i386) [ "$(uname -m)" = x86_64 ] && echo "cc -m32" ;;
	arm64) echo "$(shared_root $1)/TOOLCHAIN/cross/bin/aarch64-t2-linux-gnu-gcc" ;;
	rv64) echo "$(shared_root $1)/TOOLCHAIN/cross/bin/riscv64-t2-linux-gnu-gcc" ;;
	arm) echo "$(shared_root $1)/TOOLCHAIN/cross/bin/armv7-t2-linux-gnueabihf-gcc" ;;
	esac
}
# the linker of the link-only check of a shared object where no C library
# is at hand: the objects' linker (GNU ld for sparc, sparc64 too)
shared_ld() {
	case $1 in
	hppa64) echo "${HPPA64_CROSS}ld" ;;
	sparc64) [ -n "$SPARC32_LD" ] && echo "$SPARC32_LD -m elf64_sparc" || echo ld.lld ;;
	*) obj_ld $1 ;;
	esac
}
# non-PIC C code: ld.lld binds sparc64's R_SPARC_WDISP30 calls directly,
# which a protected function in a shared object refuses ("cannot preempt")
shared_cflags() { case $1 in sparc64) [ -n "$SPARC32_LD" ] && echo -fno-pic || echo -fPIC ;; *) echo -fno-pic ;; esac; }
# the relocation type that relocates by the load address: IA-64's
# REL64LSB, hppa's DIR32 without a symbol, MIPS's REL32 likewise, hppa64's
# DIR64 against __text_seg (BFD's convention); no DT_RELCOUNT where the loader takes
# none: hppa64's, and glibc's MIPS one ignores relocations it counts
shared_nocount() { case $1 in hppa64|mips*) return 0 ;; *) return 1 ;; esac; }
shared_relative() { case $1 in ia64) echo R_IA64_REL64LSB ;; hppa) echo R_PARISC_DIR32 ;; hppa64) echo "R_PARISC_DIR64 .* __text_seg" ;; mips*) echo R_MIPS_REL32 ;; *) echo _RELATIVE ;; esac; }

# clang triple of a target, for C code calling rivr objects
clang_target() {
	case $1 in
	rv64) echo riscv64-linux-gnu ;;
	rv32) echo "riscv32-linux-gnu -march=rv32gc -mabi=ilp32d" ;;
	arm64) echo aarch64-linux-gnu ;;
	x86-64) echo x86_64-linux-gnu ;;
	x32) echo x86_64-linux-gnux32 ;;
	i386) echo "i386-linux-gnu -march=i486" ;;
	ppc64) echo "powerpc64le-linux-gnu -mcpu=pwr7" ;;
	ppc64be) echo "powerpc64-linux-gnu -mabi=elfv2 -mcpu=e5500" ;;
	ppc) echo "powerpc-linux-gnu -mcpu=750" ;;
	arm) echo "armv7a-linux-gnueabihf -marm -mfpu=vfpv3-d16" ;;
	mips|mipsel) echo "$1-linux-gnu -march=mips2 -mno-abicalls -G0" ;;
	mips64|mips64el) echo "$1-linux-gnuabi64 -march=mips4 -mno-abicalls -G0" ;;
	sparc) echo "sparc-linux-gnu -mcpu=v8" ;;
	sparc64) echo sparc64-linux-gnu ;;
	esac
}

# compile, run and compare one program; returns non-zero on failure.
# MODE is empty, "base" for a high image base, "soft" without target
# features, "ext" with all optional ISA extensions, "pic" position-independent
# code (i386), "obj" for an object linked by ld.lld or "jit" for in-process
run_test() {
	# every mode builds and runs its own executable
	t=$1 n=$2${MODE:+-$MODE} what="$LANE $OPT${MODE:+ $MODE}"
	exe=$OUT/$n out=$OUT/$n
	[ "$MODE" = obj ] && out=$exe.o
	# "// flags-TARGET: options" only for that target (i386's -mieee), also
	# on another system (i386-windows, i386-dos: flags-i386)
	arch=${TARGET%-win*} arch=${arch%-dos} arch=${arch%-macos} arch=${arch%-amigaos}
	flags="$(sed -n 's,^// flags: *,,p' $t) $(sed -n "s,^// flags-$arch: *,,p" $t) $(target_flags $TARGET) -I ."
	[ $arch = $TARGET ] || flags="$(sed -n "s,^// flags-$TARGET: *,,p" $t) $flags"
	srcs="lib/sys/$TARGET.rv lib/std.rv $t"
	# C/C++: printing through tests/c/rt.rv, "// with: FILE" names a second source
	case $t in *.c|*.cc) srcs="$srcs tests/c/rt.rv $(sed -n 's,^// with: *,,p' $t)" ;; esac
	# "// args: words" are the program's arguments (a batch runner finds them in
	# NAME.args)
	args=$(sed -n 's,^// args: *,,p' $t)
	# "// driver: SCRIPT" runs the program (the words in PROG) on its own
	# cases and inputs (in DIR, its argument), its output the program's
	drv=$(sed -n 's,^// driver: *,,p' $t)
	if [ "$MODE" = jit ] && [ -n "$drv" ]; then
		PROG="${JITRIVR:-$RIVR} --jit --target $TARGET $OPT $flags $srcs --" sh $drv $OUT/$n.d > $OUT/$n.out 2> $OUT/$n.err
		code=$?
	elif [ "$MODE" = jit ]; then
		${JITRIVR:-$RIVR} --jit --target $TARGET $OPT $flags $srcs ${args:+-- $args} > $OUT/$n.out 2> $OUT/$n.err
		code=$?
	else
		[ "$MODE" = base ] && flags="$flags --image-base $(high_base $TARGET)"
		[ "$MODE" = soft ] && flags="$flags --no-feature all"
		[ "$MODE" = pic ] && flags="$flags --pic"
		case $MODE in cpu-*) flags="$flags --cpu ${MODE#cpu-}" ;; esac
		[ "$MODE" = ext ] && flags="$flags --cpu +$(echo ${EXTS:-$(ext_all $TARGET)} | tr , +)"
		[ "$MODE" = obj ] && flags="$flags -c"
		case $MODE/$t in obj/*.cc) flags="$flags -fno-threadsafe-statics" ;; esac  # (linked without a C++ library)
		if ! $RIVR --target $TARGET $OPT $flags $srcs -o $out 2> $OUT/$n.cerr; then
			echo "FAIL $what $n (compile)"; sed 's/^/  /' $OUT/$n.cerr; return 1
		fi
		if [ -s $OUT/$n.cerr ]; then
			echo "FAIL $what $n (unexpected diagnostics)"; sed 's/^/  /' $OUT/$n.cerr; return 1
		fi
		# -g never changes the code; where that can not be compared, it links
		if [ -z "$MODE" ] && ! objcopies $TARGET && ! $RIVR --target $TARGET $OPT -g $flags $srcs -o $OUT/$n.g 2> $OUT/$n.cerr; then
			echo "FAIL $what $n (-g)"; sed 's/^/  /' $OUT/$n.cerr; return 1
		fi
		if { [ -z "$MODE" ] || [ "${MODE#cpu-}" != "$MODE" ]; } && objcopies $TARGET && command -v llvm-objcopy > /dev/null; then
			$RIVR --target $TARGET $OPT -g $flags $srcs -o $OUT/$n.g 2> /dev/null &&
				llvm-objcopy -O binary -j .text $out $OUT/$n.text && llvm-objcopy -O binary -j .text $OUT/$n.g $OUT/$n.g.text
			if ! cmp -s $OUT/$n.text $OUT/$n.g.text; then echo "FAIL $what $n (-g changes the code)"; return 1; fi
			rm -f $OUT/$n.g $OUT/$n.text $OUT/$n.g.text
		fi
		# C++ without its library: landing pads that nothing enters
		cxxsyms=
		case $t/$TARGET in *.cc/x86-64|*.cc/x32|*.cc/i386) cxxsyms="--defsym=_Unwind_Resume=0 --defsym=__gxx_personality_v0=0" ;; esac
		if [ "$MODE" = obj ] && ! $(obj_ld $TARGET) -static $cxxsyms -o $exe $exe.o 2> $OUT/$n.lerr; then
			echo "FAIL $what $n (link)"; sed 's/^/  /' $OUT/$n.lerr | head -5; return 1
		fi
		# "// obj-reloc: TARGET TYPE..." are among the object's relocations
		[ "$MODE" = obj ] && for r in $(sed -n "s,^// obj-reloc: *$TARGET ,,p" $t); do
			llvm-readelf -r $out | grep -q " $r " || { echo "FAIL $what $n (no $r)"; return 1; }
		done
		[ "$RUN" = - ] && return 0
		[ "$RUN" = tests/narrow.sh ] && grep -q "^// narrow: compile only" $t && return 0
		# a driver's cases need the runner here: compile only on batch and remote runners
		if [ -n "$drv" ]; then
			case $RUN in batch|tests/remote.sh|tests/dosrun.sh|build/avrrun*) return 0 ;; esac
			PROG="$RUN $exe" timeout ${RIVR_TIMEOUT:-300} sh $drv $OUT/$n.d > $OUT/$n.out 2> $OUT/$n.err
			code=$?
			check_test $t $n $code
			return
		fi
		# a batch runner runs the programs later, check_test compares them
		if [ "$RUN" = batch ]; then echo "$args" > $exe.args; pending="$pending $t:$n"; return 3; fi
		run_program $RUN $exe $args > $OUT/$n.out 2> $OUT/$n.err
		code=$?
	fi
	check_test $t $n $code
}

# the exit code and output of program n of test t
check_test() {
	t=$1 n=$2 code=$3 what="$LANE $OPT${MODE:+ $MODE}"
	arch=${TARGET%-win*} arch=${arch%-dos} arch=${arch%-macos} arch=${arch%-amigaos}
	want=$(sed -n 's,^// exit: *\([0-9]*\).*,\1,p' $t)
	[ -z "$want" ] && want=0
	if [ "$code" != "$want" ]; then
		echo "FAIL $what $n (exit $code, expected $want)"; sed 's/^/  /' $OUT/$n.err | head -5; return 1
	fi
	exp=${t%.*}.expect
	# a target of its own C layout (m68k) has its own output, also a mode
	# of it (i386's x87 excess precision, not with SSE2 floats in ext)
	names="$arch $TARGET"
	[ $LANE = $TARGET ] || names="$names $LANE"
	[ "$RUN" = batch ] && names="$names $arch-batch"
	case $TARGET in m68k-amigaos) uae_fpu || names="$arch $arch-cpu--fpu $TARGET" ;; esac
	for a in $names; do
		[ -f ${t%.*}.$a.expect ] && exp=${t%.*}.$a.expect
		[ -n "$MODE" ] && [ -f ${t%.*}.$a-$MODE.expect ] && exp=${t%.*}.$a-$MODE.expect
	done
	if [ -f $exp ] && ! cmp -s $OUT/$n.out $exp; then
		echo "FAIL $what $n (output)"; diff $exp $OUT/$n.out | head -20 | sed 's/^/  /'
		return 1
	fi
	# "// stderr: text" lines are in its stderr in this order
	sed -n "s,^// stderr: *,,p" $t > $OUT/$n.want
	if [ -s $OUT/$n.want ] && [ -f $OUT/$n.err ] &&
		! awk 'NR == FNR { w[n++] = $0; next } k < n && index($0, w[k]) { k++ } END { exit k < n }' $OUT/$n.want $OUT/$n.err; then
		echo "FAIL $what $n (stderr)"; sed 's/^/  /' $OUT/$n.err | head -10
		return 1
	fi
	return 0
}

# "// xfail: TARGET -ON" names a target and level where test t is known to
# fail, "// xfail: uae-fpu" the FPU of FS-UAE
xfail() {
	case " $(sed -n 's,^// xfail: *,,p' $1 | tr '\n' ' ') " in *" $LANE $OPT "*) return 0 ;; *" uae-fpu "*) uae_fpu ;; *) return 1 ;; esac
}

# counts "$@", run_test or check_test of the test $2. Where it is known to
# fail, the failure is reported and not counted, and a pass is a failure:
# the xfail line goes when it is no longer true
tally() {
	if xfail $2; then
		"$@" > /dev/null
		case $? in
		0) echo "FAIL $what $3 (passes, its xfail line expects a failure)"; fail=$((fail+1)) ;;
		3) ;;
		*) echo "XFAIL $what $3" ;;
		esac
		return
	fi
	"$@"
	case $? in 0) pass=$((pass+1)) ;; 3) ;; *) fail=$((fail+1)) ;; esac
}

# all run tests in one MODE; a batch runner runs the compiled ones at once;
# a target with a list (tests/TARGET.tests) runs only the programs named there;
# the other modes than plain run the programs naming them in "// modes:"
# (all programs with ALL_MODES=1 or ALL=1)
run_all() {
	pending=
	for t in tests/*.rv tests/opt/*.rv tests/codegen/*.rv $(ls tests/c/*.expect | sed 's/expect$/c/') $(ls tests/cxx/*.expect 2>/dev/null | sed 's/expect$/cc/'); do
		[ -e "$t" ] || continue
		n=$(basename ${t%.*})
		case $t in tests/opt/*) n=opt-$n ;; tests/codegen/*) n=codegen-$n ;; tests/c/*) n=c-$n ;; tests/cxx/*) n=cxx-$n ;; esac
		[ -f tests/$TARGET.tests ] && ! grep -qx "$n" tests/$TARGET.tests && continue
		only=$(sed -n 's,^// only: *,,p' $t)
		[ -n "$only" ] && case " $only " in *" $TARGET "*) ;; *) continue ;; esac
		# "// not-on: TARGET ..." leaves it out there, also a runner (wine)
		case " $(sed -n 's,^// not-on: *,,p' $t) " in *" $TARGET "*|*" $LANE "*|*" ${RUN:-native} "*) continue ;; esac
		[ -n "$MODE" ] && [ -z "$ALL_MODES$ALL" ] && ! sed -n 's,^// modes: *,,p' $t | grep -qw "${MODE%%-*}" && continue
		# "// not-modes: MODE ..." leaves it out of those, also with ALL_MODES
		# (MODE as cpu, or as cpu--fpu, or TARGET/obj)
		case " $(sed -n 's,^// not-modes: *,,p' $t) " in *" ${MODE%%-*} "*|*" ${MODE:--} "*|*" $TARGET/${MODE%%-*} "*) [ -n "$MODE" ] && continue ;; esac
		tally run_test $t $n
	done
	[ -n "$pending" ] && run_batch
}

# the pending programs in one boot of the target system (tests/i860/batch.sh,
# Linux/i860 in MAME); skipped (exit 77) where MAME or the kernel is missing
run_batch() {
	names=
	for p in $pending; do names="$names ${p#*:}"; done
	I860_LOG=$OUT/i860$MODE tests/$TARGET/batch.sh $OUT $names > $OUT/batch$MODE.log 2>&1
	rc=$?
	if [ $rc = 77 ]; then echo "$LANE $OPT${MODE:+ $MODE}: skipped, $(tail -1 $OUT/batch$MODE.log)"; skipped=1; return; fi
	[ $rc = 0 ] || { echo "FAIL $LANE $OPT${MODE:+ $MODE} batch"; tail -5 $OUT/batch$MODE.log | sed 's/^/  /'; }
	for p in $pending; do
		code=missing
		[ -f $OUT/${p#*:}.code ] && code=$(cat $OUT/${p#*:}.code)
		tally check_test ${p%%:*} ${p#*:} $code
	done
}

# a summary line, counted in the totals
summary() {
	echo "$1: $pass passed, $fail failed"
	total_pass=$((total_pass+pass)) total_fail=$((total_fail+fail))
}

# the parts of a target's run at one level, each a job of its own: plain
# (with the error, warning and debug tests), base, soft, pic, cpu, ext,
# obj, shared, jit; level: the programs at a further level
part_plain() {
	pass=0 fail=0
	MODE=
	run_all

	# Compare the verified fused path with the batch path selected by --dump-ir.
	case $TARGET in x86-64|ppc)
		if [ "$RUN" != - ]; then
			for path in fused batch; do
				dump=
				[ "$path" = batch ] && dump=--dump-ir
				p=$OUT/ivs-$path
				if $RIVR --target $TARGET $OPT --verify-ir $dump lib/sys/$TARGET.rv lib/std.rv tests/ivs.rv -o $p > $p.ir &&
					{ [ "$path" = fused ] || [ -s $p.ir ]; } &&
					$RUN $p > $p.out && cmp -s tests/ivs.expect $p.out; then
					pass=$((pass+1))
				else
					echo "FAIL $LANE $OPT ivs ($path --verify-ir)"; fail=$((fail+1))
				fi
			done
		fi ;;
	esac

	# a program without throw has no frame table and no unwinder
	if [ -f $OUT/hello ] && objcopies $TARGET && command -v llvm-readelf > /dev/null; then
		if ! llvm-readelf -s $OUT/hello | grep -q "__rv_eh_frame\|__rv_throw"; then pass=$((pass+1)); else
			echo "FAIL $LANE $OPT hello (a frame table without throw)"; fail=$((fail+1))
		fi
	fi

	for t in tests/err/*.rv tests/c/err/*.c tests/cxx/err/*.cc; do
		[ -f "$t" ] || continue
		[ -e "$t" ] || continue
		n=err-$(basename $t .rv)
		# "// not-on: TARGET ..." leaves it out there, "// only: TARGET ..." elsewhere
		case " $(sed -n 's,^// not-on: *,,p' $t) " in *" $TARGET "*) continue ;; esac
		only=$(sed -n 's,^// only: *,,p' $t)
		case " ${only:-$TARGET} " in *" $TARGET "*) ;; *) continue ;; esac
		flags=$(sed -n 's,^// flags: *,,p' $t)
		# one with a target of its own has no version
		case "$LANE $flags" in *@*--target*) continue ;; esac
		# "// runtime" compiles it with the runtime (lib/std.rv)
		rt=
		grep -q "^// runtime$" $t && rt="lib/sys/$TARGET.rv lib/std.rv"
		# "// stack: KIB" compiles it with so much
		if (ulimit -s $(sed -n 's,^// stack: *,,p' $t | grep . || ulimit -s); $RIVR --target $TARGET $OPT $flags $rt $t -o $OUT/$n) 2> $OUT/$n.cerr; then
			echo "FAIL $LANE $OPT $n (compiled, expected error)"; fail=$((fail+1)); continue
		fi
		if ! expect_diags $t error $OUT/$n.cerr; then
			echo "FAIL $LANE $OPT $n (diagnostics)"; sed 's/^/  /' $OUT/$n.cerr; fail=$((fail+1)); continue
		fi
		pass=$((pass+1))
	done

	for t in tests/warn/*.rv tests/warn/*.c tests/warn/*.cc; do
		[ -e "$t" ] || continue
		n=warn-$(basename ${t%.*})
		case " $(sed -n 's,^// not-on: *,,p' $t) " in *" $TARGET "*) continue ;; esac
		flags=$(sed -n 's,^// flags: *,,p' $t)
		rt=
		grep -q "^// runtime$" $t && rt="lib/sys/$TARGET.rv lib/std.rv"
		if ! $RIVR --target $TARGET $OPT $flags $rt $t -o $OUT/$n 2> $OUT/$n.cerr; then
			echo "FAIL $LANE $OPT $n (compile)"; sed 's/^/  /' $OUT/$n.cerr; fail=$((fail+1)); continue
		fi
		if ! expect_diags $t warning $OUT/$n.cerr; then
			echo "FAIL $LANE $OPT $n (diagnostics)"; sed 's/^/  /' $OUT/$n.cerr; fail=$((fail+1)); continue
		fi
		pass=$((pass+1))
	done

	# debug info: valid DWARF everywhere, the same code as without -g,
	# a source level backtrace with variables natively
	if [ -x $OUT/debug ] && [ $TARGET != m68k-amigaos ] && [ $TARGET != i386-dos ] && command -v llvm-dwarfdump > /dev/null; then
		if llvm-dwarfdump --verify $OUT/debug > $OUT/debug.verify 2>&1; then pass=$((pass+1)); else
			echo "FAIL $LANE $OPT debug (dwarf)"; tail -5 $OUT/debug.verify | sed 's/^/  /'; fail=$((fail+1))
		fi
	fi
	if [ -x $OUT/debug ] && objcopies $TARGET && command -v llvm-objcopy > /dev/null; then
		$RIVR --target $TARGET $OPT lib/sys/$TARGET.rv lib/std.rv tests/debug.rv -o $OUT/nodebug
		llvm-objcopy -O binary -j .text $OUT/debug $OUT/debug.text
		llvm-objcopy -O binary -j .text $OUT/nodebug $OUT/nodebug.text
		if cmp -s $OUT/debug.text $OUT/nodebug.text; then pass=$((pass+1)); else
			echo "FAIL $LANE $OPT debug (-g changes the code)"; fail=$((fail+1))
		fi
	fi
	if [ -x $OUT/debug ] && [ -z "$RUN" ] && command -v gdb > /dev/null; then
		timeout ${RIVR_TIMEOUT:-300} gdb -batch -ex "break debug.rv:5" -ex run -ex bt -ex "info locals" -ex "ptype y" -ex "print STEP" $OUT/debug > $OUT/debug.gdb 2>&1
		# outer's x was in a caller saved register, it must not show inner's value
		if grep -q "#0  inner (x=3) .*debug.rv:5" $OUT/debug.gdb && grep -q "#1 .* outer .*debug.rv:9" $OUT/debug.gdb \
			&& grep -q "#2 .* main .*debug.rv:13" $OUT/debug.gdb && ! grep -q "outer (x=[^3<]" $OUT/debug.gdb \
			&& grep -q "^y = 9$" $OUT/debug.gdb && grep -q "^type = i64$" $OUT/debug.gdb && grep -q '^\$1 = 2$' $OUT/debug.gdb; then
			pass=$((pass+1))
		else
			echo "FAIL $LANE $OPT debug (gdb)"; gdb_log $OUT/debug.gdb; fail=$((fail+1))
		fi
	fi
	# tests/gdb: the "// gdb:" commands run natively, each "// want:" regular
	# expression matches a line of the output and no "// not:" one does
	if [ -z "$RUN" ] && command -v gdb > /dev/null; then
		for t in tests/gdb/*.*; do
			n=gdb-$(basename ${t%.*})
			sed -n 's,^// gdb: ,,p' $t > $OUT/$n.gdb
			if $RIVR --target $TARGET $OPT -g lib/sys/$TARGET.rv lib/std.rv $t -o $OUT/$n 2> $OUT/$n.cerr \
				&& timeout ${RIVR_TIMEOUT:-300} gdb -nx -batch -x $OUT/$n.gdb $OUT/$n > $OUT/$n.out 2>&1 \
				&& gdb_lines $t $OUT/$n.out; then pass=$((pass+1)); else
				echo "FAIL $LANE $OPT $n"; sed 's/^/  /' $OUT/$n.cerr; gdb_log $OUT/$n.out; fail=$((fail+1))
			fi
		done
	fi
	summary "$LANE $OPT$how"
}

# (avr's code starts at the reset vector)
part_base() {
	case $TARGET in avr|i386-dos|m68k-amigaos) return ;; esac
	pass=0 fail=0
	MODE=base
	run_all
	summary "$LANE $OPT base $(high_base $TARGET)$how"
}

# every target feature replaced by the generic expansion
part_soft() {
	pass=0 fail=0
	MODE=soft
	run_all
	summary "$LANE $OPT soft$how"
}

# position-independent code where it is a mode of its own (--pic)
part_pic() {
	has_pic $TARGET || return
	pass=0 fail=0
	MODE=pic
	run_all
	summary "$LANE $OPT pic$how"
}

# scheduled for the CPU models (-O0 schedules nothing)
part_cpu() {
	[ "$OPT" = -O0 ] && return
	for var in $(cpu_models $TARGET); do
		pass=0 fail=0
		MODE=cpu-${var%%/*} cpu=${var#*/} run0=$RUN
		case $cpu in */*) [ "$RUN" = tests/remote.sh ] || RUN=$(runner_named ${cpu#*/}); cpu=${cpu%%/*} ;; esac
		[ -n "$cpu" ] && export QEMU_CPU=$cpu
		run_all
		cpu=$(qemu_cpu $TARGET)
		if [ -n "$cpu" ]; then export QEMU_CPU=$cpu; else unset QEMU_CPU; fi
		summary "$LANE $OPT cpu ${MODE#cpu-}$how"
		RUN=$run0
	done
}

# with all optional ISA extensions (qemu's default CPUs have them; a host
# without them only compiles the programs it would run itself)
part_ext() {
	has_ext $TARGET || return
	[ -n "$REMOTE_NOEXT" ] && [ "$RUN" = tests/remote.sh ] && return
	pass=0 fail=0
	MODE=ext
	cpu=$(qemu_cpu_ext $TARGET)
	[ -n "$cpu" ] && export QEMU_CPU=$cpu
	runall=$RUN exthow=
	[ -z "$RUN" ] && [ -z "$EXTS" ] && ! host_ext $TARGET && RUN=- exthow=" (all: compile only)"
	run_all
	RUN=$runall
	cpu=$(qemu_cpu $TARGET)
	if [ -n "$cpu" ]; then export QEMU_CPU=$cpu; else unset QEMU_CPU; fi
	k=0 exts0=$EXTS
	# the CPU models need qemu
	[ "$RUN" = tests/remote.sh ] || for var in $(vector_variants $TARGET); do
		k=$((k+1))
		EXTS=${var%%/*} cpu=${var#*/} run0=$RUN
		case $cpu in */*) RUN=$(runner_named ${cpu#*/}); cpu=${cpu%%/*} ;; esac
		# a CPU model needs qemu, also for the host
		if [ -n "$cpu" ]; then export QEMU_CPU=$cpu; [ -z "$RUN" ] && RUN=qemu-$(uname -m); fi
		# opt/neon: an f32 scalar live across the vector loop (i386: MMX and x87);
		# realign: AltiVec without VSX in both byte orders; vec16: halfword lanes;
		# opt/vfloat: float compares, min, max, conversions and sums in lanes;
		# opt/vapprox: -ffast-math estimates of division and square root;
		# vecspill: vector values spilled to the stack; opt/vperm: structures
		# permuted (pshufb, vperm); opt/emms: emms after MMX code
		for vt in vector vec16 sum32 vsearch leadin utf8 realign vecspill opt/neon opt/vfloat opt/vapprox opt/vperm opt/emms opt/avx1vec; do
			tally run_test tests/$vt.rv ${vt#opt/}-$k
		done
		# loops around loops, sums of products
		for vt in nests outersum narrowprod; do
			tally run_test tests/c/$vt.c $vt-$k
		done
		case $TARGET in x86-64|x32|i386)
			for vt in intrin mmx sse42sha; do tally run_test tests/c/$vt.c $vt-$k; done ;;
		esac
		[ -n "$cpu" ] && unset QEMU_CPU
		RUN=$run0 EXTS=$exts0
	done
	# Fixed-width dot products need extensions outside the usual vector variants.
	if [ "$TARGET" = arm64 ] && [ "$RUN" != tests/remote.sh ] &&
	    { [ -n "$RUN" ] || grep -qw asimddp /proc/cpuinfo 2>/dev/null; }; then
		EXTS=dotprod tally run_test tests/opt/armisa64.rv armisa64-dotprod
	elif [ "$TARGET" = x86-64 ] && [ -z "$RUN" ] && host_ext "$TARGET" && grep -qw avx512_vnni /proc/cpuinfo 2>/dev/null; then
		EXTS=avx512vnni tally run_test tests/opt/x86isavnni.rv x86isavnni-vnni
	fi
	summary "$LANE $OPT ext$exthow"
}

# FILE.c (cabi) by rivr (r) and the C compiler (c), one as the caller (c-), the
# other as the functions (f-), and both by rivr; with --cpu CPU for rivr and options for the C compiler
obj_cabi() {
	f=${1:-cabi} rcpu=${2:+"--cpu $2"} ccopt=$3
	set -- -ffreestanding -fno-pic -fno-stack-protector $ccopt -c
	if $occ -O2 "$@" -DENTRY tests/obj/check.c -o $OUT/cabi.o 2> $OUT/cabi.cerr \
			&& $occ -O2 "$@" tests/obj/$f.c -o $OUT/cabi-fc.o 2>> $OUT/cabi.cerr \
			&& $occ -O2 "$@" -DCALLER tests/obj/$f.c -o $OUT/cabi-cc.o 2>> $OUT/cabi.cerr \
			&& $RIVR -c --target $TARGET $rcpu $OPT tests/obj/$f.c -o $OUT/cabi-fr.o 2>> $OUT/cabi.cerr \
			&& $RIVR -c --target $TARGET $rcpu $OPT -DCALLER tests/obj/$f.c -o $OUT/cabi-cr.o 2>> $OUT/cabi.cerr; then
		for p in cr-fc cc-fr cr-fr; do
			$(obj_ld $TARGET) -static -o $OUT/cabi-$p $OUT/cabi.o $OUT/cabi-${p%-*}.o $OUT/cabi-${p#*-}.o $(obj_libs $TARGET) 2> $OUT/cabi.cerr \
				&& run_program $(obj_run $TARGET) $OUT/cabi-$p
			code=$?
			if [ $code = 0 ]; then pass=$((pass+1)); else
				echo "FAIL $LANE $OPT obj $f.c $p $rcpu $code"; sed 's/^/  /' $OUT/cabi.cerr | head -5; fail=$((fail+1))
			fi
		done
	else
		echo "FAIL $LANE $OPT obj $f.c (build) $rcpu"; sed 's/^/  /' $OUT/cabi.cerr | head -5; fail=$((fail+1))
	fi
}

# atomic64.c: 64-bit atomics of two objects, of rivr and the C compiler on
# the host; the lock of 32-bit targets is one symbol for the program
obj_atomic64() {
	local a=$OUT/atomic64 ccs="" p
	case $TARGET in x86-64|i386) ccs=$(shared_cc $TARGET) ;; esac
	if $RIVR -c --target $TARGET $OPT -DMAIN tests/obj/atomic64.c -o $a-rm.o \
			&& $RIVR -c --target $TARGET $OPT tests/obj/atomic64.c -o $a-rw.o \
			&& $(obj_ld $TARGET) -r -o $a-r.o $a-rm.o $a-rw.o \
			&& [ $(llvm-nm $a-r.o | grep -c __rv_atomic_lock) -le 1 ]; then pass=$((pass+1)); else
		echo "FAIL $LANE $OPT obj atomic64.c (one lock)"; fail=$((fail+1))
	fi
	[ -n "$ccs" ] && $ccs -O2 -DMAIN -c tests/obj/atomic64.c -o $a-cm.o && $ccs -O2 -c tests/obj/atomic64.c -o $a-cw.o || return
	for p in rm-rw rm-cw cm-rw; do
		if $ccs -pthread -o $a $a-${p%-*}.o $a-${p#*-}.o && run_program $a; then pass=$((pass+1)); else
			echo "FAIL $LANE $OPT obj atomic64.c $p"; fail=$((fail+1))
		fi
	done
}

# unwind.cc: three objects of rivr's, then only the one the exception passes through
obj_unwind() {
	local a=$OUT/unwind k ok=1
	for k in 0 1 2; do
		$RIVR -c --target $TARGET $OPT -DPART=$k tests/obj/unwind.cc -o $a-$k.o && c++ -c -DPART=$k tests/obj/unwind.cc -o $a-c$k.o || ok=0
	done
	for k in "$a-0.o $a-2.o" "$a-c0.o $a-c2.o"; do
		[ $ok = 1 ] && c++ -o $a $a-1.o $k && run_program $a || ok=0
	done
	if [ $ok = 1 ]; then pass=$((pass+1)); else echo "FAIL $LANE $OPT obj unwind.cc"; fail=$((fail+1)); fi
}

# weak.c, weak.cc: weak functions without (1) and with (2) the object that defines
# them, on the host also in a dynamically linked program of its C compiler;
# inst.cc (from 2): instances and specializations that only that object defines
obj_weak() {
	local a=$OUT/weak n=0 p t=tests/obj/$1
	rm -f $a $a-*.o
	$RIVR -c --target $TARGET $OPT lib/sys/$TARGET.rv lib/std.rv $t -o $a-m.o \
		&& $RIVR -c --target $TARGET $OPT -DPROVIDER $t -o $a-p.o
	[ -z "$host" ] && $RIVR -c --target $TARGET $OPT $t -o $a-c.o
	for p in "" $a-p.o; do
		n=$((n+1))
		[ $n -ge ${2:-1} ] || continue
		$(obj_ld $TARGET) -static -o $a $a-m.o $p $(obj_libs $TARGET) && run_program $(obj_run $TARGET) $a
		code=$?
		[ $code = $n ] && [ -z "$host" ] && [ -n "$(shared_cc $TARGET)" ] && { $(shared_cc $TARGET) -o $a $a-c.o $p && run_program $a; code=$?; }
		if [ $code = $n ]; then pass=$((pass+1)); else echo "FAIL $LANE $OPT obj $1 ($code, not $n)"; fail=$((fail+1)); fi
	done
}

# the section attribute: a table of one object and of two
obj_section() {
	local s=$OUT/section n second t=tests/obj/section.c
	[ "$RUN" = batch ] && return
	$RIVR -c --target $TARGET $OPT -DSECOND $t -o $s-2.o
	for n in 3 5; do
		second=
		[ $n = 5 ] && second=$s-2.o
		if $RIVR -c --target $TARGET $OPT -DEXPECT=$n lib/sys/$TARGET.rv lib/std.rv $t -o $s-1.o \
			&& $(obj_ld $TARGET) -static -o $s $s-1.o $second $(obj_libs $TARGET) \
			&& { [ "$RUN" = - ] || run_program $(obj_run $TARGET) $s; }; then pass=$((pass+1)); else
			echo "FAIL $LANE $OPT obj section.c ($n)"; fail=$((fail+1))
		fi
	done
}

# relocatable objects: the programs through ld.lld, C calling a rivr
# library on every target, gcc and libc natively, and debug info
part_obj() {
	old=$(obj_ld $TARGET)
	[ -n "$old" ] && command -v ${old%% *} > /dev/null || return
	pass=0 fail=0
	MODE=obj
	case $TARGET in *-win*)
		if ! $(obj_cc $TARGET) -O2 -c tests/obj/tlssup.c -o $OUT/tlssup.o; then
			echo "FAIL $LANE $OPT obj tlssup.c (build)"; fail=$((fail+1))
		fi ;;
	esac
	run_all
	# the host's C compiler and gdb are not for Windows objects, x32 has no C library
	host=$RUN
	case $TARGET in *-win*|x32) host=- ;; esac
	occ=$(obj_cc $TARGET)
	if [ -n "$occ" ] && command -v ${occ%% *} > /dev/null; then
		if $occ -O2 -ffreestanding -fno-pic -fno-stack-protector \
				-c tests/obj/check.c -o $OUT/check.o 2> $OUT/check.cerr \
			&& $RIVR -c --target $TARGET $OPT tests/obj/lib.rv -o $OUT/lib.o 2>> $OUT/check.cerr \
			&& $(obj_ld $TARGET) -static -o $OUT/check $OUT/check.o $OUT/lib.o $(obj_libs $TARGET) 2>> $OUT/check.cerr; then
			if [ "$RUN" = batch ]; then
				tests/$TARGET/batch.sh $OUT check > $OUT/batch-check.log 2>&1
				code=$(cat $OUT/check.code 2> /dev/null || echo missing)
			elif [ "$RUN" = - ]; then
				code=0
			else
				run_program $(obj_run $TARGET) $OUT/check
				code=$?
			fi
			for r in $(sed -n "s,^// obj-reloc: *$TARGET ,,p" tests/obj/lib.rv); do
				llvm-readelf -r $OUT/lib.o | grep -q " $r " || code="(no $r)"
			done
			if [ "$code" = 0 ]; then pass=$((pass+1)); else
				echo "FAIL $LANE $OPT obj C ABI check $code"; fail=$((fail+1))
			fi
		else
			echo "FAIL $LANE $OPT obj C ABI (build)"; sed 's/^/  /' $OUT/check.cerr | head -5; fail=$((fail+1))
		fi
		case $RUN in -|batch) ;; *)
			obj_cabi
			# the float ABIs ILP32D, ILP32F and ILP32
			if [ $TARGET = rv32 ]; then
				obj_cabi rv32abi
				obj_cabi rv32abi -d "-march=rv32imafc -mabi=ilp32f"
				obj_cabi rv32abi -d-f "-march=rv32imac -mabi=ilp32"
			fi
			case $TARGET in
			x86-64)
				obj_cabi vecabi
				grep -qw avx2 /proc/cpuinfo && obj_cabi vecabi x86-64-v3 -march=x86-64-v3 ;;
			x86-64-windows|arm64|rv64|rv32) obj_cabi vecabi ;;
			arm) obj_cabi vecabi +neon -mfpu=neon ;;
			ppc64|ppc64be)
				cpu=$(qemu_cpu $TARGET)
				export QEMU_CPU=$(qemu_cpu_ext $TARGET)
				obj_cabi vecabi power8 -mcpu=pwr8
				if [ -n "$cpu" ]; then export QEMU_CPU=$cpu; else unset QEMU_CPU; fi ;;
			i386)  # (clang does not align vectors in structures)
				if [ -z "$host" ] && [ -n "$(shared_cc i386)" ]; then
					occ=$(shared_cc i386)
					obj_cabi vecabi +sse2 "-msse2 -mno-mmx"
				fi ;;
			esac ;;
		esac
	fi
	case $TARGET in *-windows|avr|bfin|i860|bpf*) ;; *) obj_atomic64; obj_weak weak.c; obj_weak weak.cc; obj_weak inst.cc 2 ;; esac
	case $TARGET in avr|avr32|bfin|i860|hppa64|bpf*) ;; *) obj_weak tlsextern.cc 2 ;; esac
	case $TARGET in avr|bfin|i860|bpf*) ;; *) obj_section ;; esac
	case $TARGET in x86-64|i386) [ -z "$host" ] && command -v c++ > /dev/null && obj_unwind ;; esac
	if [ $TARGET = x86-64 ] && [ -z "$host" ] && command -v c++ > /dev/null; then
		$RIVR -c $OPT tests/obj/priority.cc -o $OUT/prio-1.o && $RIVR -c $OPT -DSECOND tests/obj/priority.cc -o $OUT/prio-2.o \
			&& c++ -o $OUT/prio $OUT/prio-2.o $OUT/prio-1.o && run_program $OUT/prio
		if [ $? = 3 ]; then pass=$((pass+1)); else echo "FAIL $LANE $OPT obj priorities"; fail=$((fail+1)); fi
	fi
	if [ -z "$host" ] && command -v cc > /dev/null; then
		$RIVR -c --target $TARGET $OPT tests/obj/lib.rv -o $OUT/libc.o \
			&& cc -o $OUT/cmain tests/obj/main.c $OUT/libc.o && run_program $OUT/cmain > $OUT/cmain.out
		if cmp -s $OUT/cmain.out tests/obj/main.expect; then pass=$((pass+1)); else
			echo "FAIL $LANE $OPT obj C with libc"; diff tests/obj/main.expect $OUT/cmain.out | sed 's/^/  /'; fail=$((fail+1))
		fi
		# C with the system's headers, as the system's compiler has it
		local obj_def=""
		[ "$TARGET" = x86-64 ] && obj_def="-DTEST_ELF_OBJECT"
		$RIVR -c --target $TARGET $OPT $obj_def tests/c/libc.c -o $OUT/libc-c.o \
			&& cc -o $OUT/libc-c $OUT/libc-c.o -lm && run_program $OUT/libc-c a > $OUT/libc-c.out
		cc -w $obj_def -o $OUT/libc-cc tests/c/libc.c -lm && run_program $OUT/libc-cc a > $OUT/libc-c.want
		if cmp -s $OUT/libc-c.out $OUT/libc-c.want; then pass=$((pass+1)); else
			echo "FAIL $LANE $OPT C with the system's headers"; diff $OUT/libc-c.want $OUT/libc-c.out | sed 's/^/  /'; fail=$((fail+1))
		fi
		# C from stdin (-x c -)
		if printf '_Float16 x;\nint f(void) { return 42; }\n' | $RIVR -c --target $TARGET $OPT -x c - -o $OUT/stdin.o; then pass=$((pass+1)); else
			echo "FAIL $LANE $OPT C from stdin"; fail=$((fail+1))
		fi
	fi
	$RIVR -c -g --target $TARGET $OPT lib/sys/$TARGET.rv lib/std.rv tests/debug.rv -o $OUT/debug-obj.o \
		&& $(obj_ld $TARGET) -static -o $OUT/debug-obj $OUT/debug-obj.o
	if llvm-dwarfdump --verify $OUT/debug-obj > $OUT/debug-obj.verify 2>&1; then pass=$((pass+1)); else
		echo "FAIL $LANE $OPT obj debug (dwarf)"; tail -5 $OUT/debug-obj.verify | sed 's/^/  /'; fail=$((fail+1))
	fi
	if [ -z "$host" ] && command -v gdb > /dev/null && command -v ld > /dev/null; then
		ld -static -o $OUT/debug-bfd $OUT/debug-obj.o
		timeout ${RIVR_TIMEOUT:-300} gdb -batch -ex "break debug.rv:5" -ex run -ex bt -ex "info locals" $OUT/debug-bfd > $OUT/debug-obj.gdb 2>&1
		if grep -q "#0  inner (x=3) .*debug.rv:5" $OUT/debug-obj.gdb && grep -q "#2 .* main () .*debug.rv:13" $OUT/debug-obj.gdb \
			&& grep -q "^y = 9$" $OUT/debug-obj.gdb; then pass=$((pass+1)); else
			echo "FAIL $LANE $OPT obj debug (gdb)"; gdb_log $OUT/debug-obj.gdb; fail=$((fail+1))
		fi
		local t=tests/obj/threadvar.c
		sed -n 's,^// gdb: ,,p' $t > $OUT/threadvar.gdb
		if $RIVR -c -g --target $TARGET $OPT $t -o $OUT/threadvar.o && cc -o $OUT/threadvar $OUT/threadvar.o && run_program $OUT/threadvar \
			&& timeout ${RIVR_TIMEOUT:-300} gdb -nx -batch -x $OUT/threadvar.gdb $OUT/threadvar > $OUT/threadvar.out 2>&1 \
			&& gdb_lines $t $OUT/threadvar.out; then pass=$((pass+1)); else
			echo "FAIL $LANE $OPT obj thread-local variables (gdb)"; gdb_log $OUT/threadvar.out; fail=$((fail+1))
		fi
	fi
	summary "$LANE $OPT obj$how"
}

# shared objects: C programs linked with a rivr library (as PIE too)
# and loading it by dlopen, natively or under qemu with the target's
# C library, else linked by ld.lld only; no text relocations, the
# same code with -g, valid DWARF, gdb in the library on the host
# fnaddr.c: libraries of the C compiler and rivr, the program by rivr's own
# dynamic link (executable, PIE, JIT) and as an object by the C compiler's
shared_fnaddr() {
	local f=tests/shared/fnaddr.c d=$OUT/fnaddr v libs="-lfa -lfb -lc"
	mkdir -p $d
	if ! $scc -O2 -fPIC -shared -DLIB $f -o $d/libfa.so || ! $RIVR --target $TARGET $OPT -shared -DLIB2 $f -lfa -o $d/libfb.so; then
		echo "FAIL $LANE $OPT shared function addresses (build)"; fail=$((fail+1)); return
	fi
	for v in exe pie jit obj-no-pie obj-pie; do
		rm -f $d/main
		case $v in
		exe) $RIVR --target $TARGET $OPT $f $libs -o $d/main ;;
		pie) $RIVR --target $TARGET $OPT -pie $f $libs -o $d/main ;;
		jit) [ -z "$RUN" ] || continue; LD_LIBRARY_PATH=$d $RIVR --jit $OPT $f $libs ;;
		obj-*) $RIVR --target $TARGET $OPT -c $f -o $d/main.o && $scc -${v#obj-} $d/main.o $d/libfb.so $d/libfa.so -o $d/main ;;
		esac && { [ $v = jit ] || run_program env LD_LIBRARY_PATH=$d $srun $d/main; } && pass=$((pass+1)) && continue
		echo "FAIL $LANE $OPT shared function addresses ($v)"; fail=$((fail+1))
	done
}

part_shared() {
	# Windows: a DLL, which a rivr program loads by its path
	case $TARGET in *-win*)
		pass=0 fail=0
		# (a batch runner has no other files)
		[ "$RUN" = batch ] && RUN=-
		if $RIVR --target $TARGET $OPT -shared tests/shared/lib.rv -o $OUT/shared.dll 2> $OUT/shared.cerr \
			&& $RIVR --target $TARGET $OPT lib/sys/$TARGET.rv lib/std.rv tests/shared/win.rv -o $OUT/shared-win 2>> $OUT/shared.cerr; then
			[ "$RUN" = - ] || run_program $RUN $OUT/shared-win $OUT/shared.dll > $OUT/shared-win.out 2> $OUT/shared-win.err
			if [ "$RUN" = - ] || cmp -s $OUT/shared-win.out tests/shared/win.expect; then pass=$((pass+1)); else
				echo "FAIL $LANE $OPT shared DLL"; diff tests/shared/win.expect $OUT/shared-win.out | head -5 | sed 's/^/  /'; fail=$((fail+1))
			fi
		else
			echo "FAIL $LANE $OPT shared (compile)"; sed 's/^/  /' $OUT/shared.cerr; fail=$((fail+1))
		fi
		if $RIVR --target $TARGET $OPT -shared lib/sys/$TARGET.rv lib/std.rv tests/shared/puts.rv tests/shared/hooks.cc -o $OUT/hooks.dll 2> $OUT/shared-hooks.err \
			&& $RIVR --target $TARGET $OPT lib/sys/$TARGET.rv lib/std.rv tests/shared/hooks_win.rv -o $OUT/shared-hooks 2>> $OUT/shared-hooks.err \
			&& { [ "$RUN" = - ] || { run_program $RUN $OUT/shared-hooks $OUT/hooks.dll 2>> $OUT/shared-hooks.err > $OUT/shared-hooks.out && cmp -s $OUT/shared-hooks.out tests/shared/hooks.expect; }; }; then pass=$((pass+1)); else
			echo "FAIL $LANE $OPT shared hooks"; head -5 $OUT/shared-hooks.err | sed 's/^/  /'; fail=$((fail+1))
		fi
		summary "$LANE $OPT shared"
		return ;;
	esac
	if ! $RIVR --target $TARGET $OPT -shared tests/shared/lib.rv -o $OUT/libshared.so 2> $OUT/shared.cerr; then
		if grep -q "freestanding, its ABI has no dynamic loader\|no position-independent code yet" $OUT/shared.cerr; then
			echo "$LANE $OPT shared: not supported"
		else
			echo "FAIL $LANE $OPT shared (compile)"; sed 's/^/  /' $OUT/shared.cerr; total_fail=$((total_fail+1))
		fi
		return
	fi
	pass=0 fail=0 lonly=
	if [ -s $OUT/shared.cerr ]; then
		echo "FAIL $LANE $OPT shared (unexpected diagnostics)"; sed 's/^/  /' $OUT/shared.cerr; fail=$((fail+1))
	fi
	# readelf of binutils knows every target's relocations (llvm-readelf not all)
	re=readelf; command -v $re > /dev/null || re=llvm-readelf
	$re -W -h -l -d -r --dyn-syms $OUT/libshared.so > $OUT/shared.dyn 2>&1
	if grep -q "DYN (Shared object" $OUT/shared.dyn && ! grep -q "TEXTREL\|[Ww]arning\|[Ee]rror" $OUT/shared.dyn \
		&& { grep -q "REL[A]*COUNT" $OUT/shared.dyn || shared_nocount $TARGET; } && grep -q "$(shared_relative $TARGET)" $OUT/shared.dyn; then pass=$((pass+1)); else
		echo "FAIL $LANE $OPT shared (dynamic section, relocations)"; grep "Type:\|TEXTREL\|COUNT" $OUT/shared.dyn | sed 's/^/  /'; fail=$((fail+1))
	fi
	mkdir -p $OUT/g
	$RIVR --target $TARGET $OPT -g -shared tests/shared/lib.rv -o $OUT/g/libshared.so
	llvm-objcopy -O binary -j .text $OUT/libshared.so $OUT/shared.text
	llvm-objcopy -O binary -j .text $OUT/g/libshared.so $OUT/shared-g.text
	if cmp -s $OUT/shared.text $OUT/shared-g.text && llvm-dwarfdump --verify $OUT/g/libshared.so > $OUT/shared.verify 2>&1; then
		pass=$((pass+1))
	else
		echo "FAIL $LANE $OPT shared (-g: code or DWARF)"; tail -3 $OUT/shared.verify | sed 's/^/  /'; fail=$((fail+1))
	fi
	scc=$(shared_cc $TARGET) root=$(shared_root $TARGET) srun=
	[ -n "$root" ] && srun="$RUN -L $root"
	case $RUN in tests/*|-|batch) scc= ;; esac
	[ -z "$root" ] || [ -d "$root" ] || scc=
	command -v ${scc%% *} > /dev/null || scc=
	# an object for a shared library: what it exports may be another module's
	# (ld.lld has no relocation by a symbol in the data of sparc64)
	sld=$(shared_ld $TARGET)
	command -v ${sld%% *} > /dev/null || sld=
	case $TARGET:$scc:$sld in ia64:*|m68k:*|mips*|*::|sparc64::ld.lld) ;; *)
		if $RIVR --target "$TARGET" "$OPT" --pic -c tests/shared/interpose.c -o "$OUT/interpose.o" &&
			if [ -n "$scc" ]; then
				$scc -shared -o "$OUT/libinterpose.so" "$OUT/interpose.o" &&
				$scc -DDRIVER tests/shared/interpose.c -L"$OUT" -linterpose -Wl,-rpath,"$PWD/$OUT" -o "$OUT/interpose" &&
				run_program $srun "$OUT/interpose"
			else
				$sld -shared -o "$OUT/libinterpose.so" "$OUT/interpose.o"
			fi; then
			pass=$((pass+1))
		else
			echo "FAIL $LANE $OPT shared (ELF interposition)"; fail=$((fail+1))
		fi ;;
	esac
	# a position-independent executable, run by the system's loader where there is one
	pie="$RIVR --target $TARGET $OPT -pie lib/sys/$TARGET.rv lib/std.rv tests/hello.rv -o $OUT/hello-pie"
	[ $TARGET != i860 ] || pie="$pie --dynamic-linker /lib/ld.so"  # no path of its own
	if $pie 2> $OUT/pie.err && $re -W -h -d $OUT/hello-pie 2>&1 | grep -q "DYN (" \
		&& { [ -z "$scc" ] || { run_program $srun $OUT/hello-pie > $OUT/pie.out 2>> $OUT/pie.err && cmp -s $OUT/pie.out tests/hello.expect; }; }; then pass=$((pass+1)); else
		echo "FAIL $LANE $OPT -pie"; head -5 $OUT/pie.err | sed 's/^/  /'; fail=$((fail+1))
	fi
	if [ -n "$scc" ]; then
		if [ "$TARGET" = x86-64 ]; then
			shared_fnaddr
		fi
		for v in main pie dl; do
			case $v in
			main) $scc -O2 -o $OUT/shared-$v tests/shared/main.c -L$OUT -lshared -Wl,-rpath,$PWD/$OUT ;;
			pie) $scc -O2 -fPIE -pie -o $OUT/shared-$v tests/shared/main.c -L$OUT -lshared -Wl,-rpath,$PWD/$OUT ;;
			dl) $scc -O2 -DDL -o $OUT/shared-$v tests/shared/main.c -ldl ;;
			esac > $OUT/shared-$v.lerr 2>&1
			if ! [ -x $OUT/shared-$v ]; then
				echo "FAIL $LANE $OPT shared C $v (build)"; head -5 $OUT/shared-$v.lerr | sed 's/^/  /'; fail=$((fail+1)); continue
			fi
			run_program $srun $OUT/shared-$v $PWD/$OUT/libshared.so > $OUT/shared-$v.out 2> $OUT/shared-$v.err
			if cmp -s $OUT/shared-$v.out tests/shared/main.expect; then pass=$((pass+1)); else
				echo "FAIL $LANE $OPT shared C $v"; diff tests/shared/main.expect $OUT/shared-$v.out | head -5 | sed 's/^/  /'; fail=$((fail+1))
			fi
		done
		# (i386 has no calls of the C library from shared objects yet)
		if [ $TARGET != i386 ]; then if $RIVR --target $TARGET $OPT -shared tests/shared/hooks.cc -o $OUT/libhooks.so 2> $OUT/shared-hooks.err \
			&& $scc -O2 -o $OUT/shared-hooks tests/shared/hooks_main.c -ldl 2>> $OUT/shared-hooks.err \
			&& run_program $srun $OUT/shared-hooks $PWD/$OUT/libhooks.so 2>> $OUT/shared-hooks.err > $OUT/shared-hooks.out \
			&& cmp -s $OUT/shared-hooks.out tests/shared/hooks.expect; then pass=$((pass+1)); else
			echo "FAIL $LANE $OPT shared hooks"; head -5 $OUT/shared-hooks.err | sed 's/^/  /'; fail=$((fail+1))
		fi; fi
		# C++ exceptions: objects linked with the host's libstdc++, -g the same code
		case $TARGET in x86-64|i386)
			for t in tests/shared/eh/*.cc; do
				command -v ${CXX:-g++} > /dev/null || break
				only=$(sed -n 's,^// only: *,,p' $t)
				case " ${only:-$TARGET} " in *" $TARGET "*) ;; *) continue ;; esac
				n=eh-$(basename $t .cc)
				if $RIVR --target $TARGET $OPT --verify-ir -c $t -o $OUT/$n.o 2> $OUT/$n.err && $RIVR --target $TARGET $OPT -g -c $t -o $OUT/$n.g.o 2>> $OUT/$n.err \
					&& llvm-objcopy -O binary -j .text $OUT/$n.o $OUT/$n.text && llvm-objcopy -O binary -j .text $OUT/$n.g.o $OUT/$n.g.text \
					&& cmp $OUT/$n.text $OUT/$n.g.text >> $OUT/$n.err && ${CXX:-g++} ${scc#cc} $OUT/$n.o -o $OUT/$n 2>> $OUT/$n.err \
					&& run_program $srun $OUT/$n > $OUT/$n.out 2>> $OUT/$n.err && cmp -s $OUT/$n.out ${t%.cc}.expect; then pass=$((pass+1)); else
					echo "FAIL $LANE $OPT $n"; head -5 $OUT/$n.err | sed 's/^/  /'; fail=$((fail+1))
				fi
			done ;;
		esac
		# C++ exceptions with the host's libstdc++: a program, the JIT, a library and an object
		if [ $TARGET = x86-64 ] && [ -z "$RUN" ] && [ "$($RIVR --host-target)" = $TARGET ] && command -v ${CXX:-g++} > /dev/null; then
			libs="-l:libstdc++.so.6 -l:libgcc_s.so.1 -lc" t=tests/shared/unwind
			$RIVR $OPT $t.cc $libs -o $OUT/unwind-exe 2> $OUT/unwind.err && run_program $OUT/unwind-exe > $OUT/unwind-exe.out 2>> $OUT/unwind.err
			$RIVR $OPT --jit $t.cc $libs > $OUT/unwind-jit.out 2>> $OUT/unwind.err
			$RIVR $OPT -shared $t.cc $libs -o $OUT/libunwind.so 2>> $OUT/unwind.err \
				&& ${CXX:-g++} -O2 -o $OUT/unwind-so ${t}_main.cc -ldl 2>> $OUT/unwind.err \
				&& run_program $OUT/unwind-so $PWD/$OUT/libunwind.so > $OUT/unwind-so.out 2>> $OUT/unwind.err
			$RIVR $OPT -c $t.cc -o $OUT/unwind.o 2>> $OUT/unwind.err && ${CXX:-g++} -o $OUT/unwind-obj $OUT/unwind.o 2>> $OUT/unwind.err \
				&& run_program $OUT/unwind-obj > $OUT/unwind-obj.out 2>> $OUT/unwind.err
			for v in exe jit so obj; do
				if cmp -s $OUT/unwind-$v.out $t.expect; then pass=$((pass+1)); else
					echo "FAIL $LANE $OPT unwind $v"; head -5 $OUT/unwind.err | sed 's/^/  /'; fail=$((fail+1))
				fi
			done
			# local statics many threads reach, by our lock and the library's
			t=tests/shared/statics
			for v in own ownjit lib libjit obj; do
				case $v in own*) l=-lc ;; *) l="-DTHROWS $libs" ;; esac
				case $v in
				*jit) timeout 60 $RIVR $OPT -std=c++17 --jit $t.cc $l ;;
				obj) $RIVR $OPT -std=c++17 -DTHROWS -c $t.cc -o $OUT/statics.o && ${CXX:-g++} -o $OUT/statics $OUT/statics.o -lpthread && timeout 60 $OUT/statics ;;
				*) $RIVR $OPT -std=c++17 $t.cc $l -o $OUT/statics && timeout 60 $OUT/statics ;;
				esac > $OUT/statics.out 2> $OUT/statics.err
				if cmp -s $OUT/statics.out $t.expect; then pass=$((pass+1)); else
					echo "FAIL $LANE $OPT local statics of threads ($v)"; head -5 $OUT/statics.err | sed 's/^/  /'; fail=$((fail+1))
				fi
			done
			# objects of rivr (r) and the host's compiler (h) in one program
			for f in abi abi_main; do
				$RIVR $OPT -c tests/shared/$f.cc -o $OUT/$f-r.o && ${CXX:-g++} -O2 -c tests/shared/$f.cc -o $OUT/$f-h.o
			done 2> $OUT/abi.err
			for v in r-h h-r r-r; do
				if ${CXX:-g++} $OUT/abi-${v%-*}.o $OUT/abi_main-${v#*-}.o -o $OUT/abi-$v 2>> $OUT/abi.err && run_program $OUT/abi-$v > $OUT/abi-$v.out \
					&& cmp -s $OUT/abi-$v.out tests/shared/abi.expect; then pass=$((pass+1)); else
					echo "FAIL $LANE $OPT C++ ABI $v"; head -5 $OUT/abi.err | sed 's/^/  /'; fail=$((fail+1))
				fi
			done
		fi
	elif sld=$(shared_ld $TARGET) && [ -n "$sld" ] && command -v ${sld%% *} > /dev/null \
		&& scc=$(obj_cc $TARGET) && [ -n "$scc" ] && command -v ${scc%% *} > /dev/null; then
		lonly=" (linked only)" scc=
		if $(obj_cc $TARGET) -O2 -ffreestanding $(shared_cflags $TARGET) -c tests/shared/link.c -o $OUT/shared-link.o 2> $OUT/shared-link.err \
			&& $sld -e use -o $OUT/shared-link $OUT/shared-link.o $OUT/libshared.so 2>> $OUT/shared-link.err; then
			pass=$((pass+1))
		else
			echo "FAIL $LANE $OPT shared (link)"; head -5 $OUT/shared-link.err | sed 's/^/  /'; fail=$((fail+1))
		fi
	fi
	if [ -z "$RUN" ] && [ -n "$scc" ] && command -v gdb > /dev/null; then
		$scc -g -o $OUT/g/shared-main tests/shared/main.c -L$OUT/g -lshared -Wl,-rpath,$PWD/$OUT/g
		timeout ${RIVR_TIMEOUT:-300} gdb -batch -ex "set breakpoint pending on" -ex "break lib.rv:34" -ex run -ex bt -ex "print counter" \
			$OUT/g/shared-main > $OUT/shared.gdb 2>&1
		if grep -q "#0  bump (v=5) .*lib.rv:34" $OUT/shared.gdb && grep -q "#1 .* main .*main.c" $OUT/shared.gdb \
			&& grep -q "^\$1 = 37$" $OUT/shared.gdb; then pass=$((pass+1)); else
			echo "FAIL $LANE $OPT shared debug (gdb)"; gdb_log $OUT/shared.gdb; fail=$((fail+1))
		fi
	fi
	summary "$LANE $OPT shared$lonly"
}

# the JIT runs on the host; the JIT of another target: rivr built for it
# (make cross), in qemu or natively (x32)
part_jit() {
	pass=0 fail=0
	MODE=jit
	if [ -z "$RUN" ] && [ "$($RIVR --host-target)" = "$TARGET" ]; then
		run_all
		if command -v gdb > /dev/null; then
			# gdb's JIT events logged: a failure shows whether it saw the registration
			timeout ${RIVR_TIMEOUT:-300} gdb -batch -ex "set debug jit on" -ex "set breakpoint pending on" -ex "break debug.rv:5" \
				-ex run -ex bt -ex "info locals" --args $RIVR_BIN --jit -g --target $TARGET $OPT lib/sys/$TARGET.rv lib/std.rv \
				tests/debug.rv > $OUT/jit-debug.gdb 2>&1
			if grep -q "#0  inner (x=3) .*debug.rv:5" $OUT/jit-debug.gdb && grep -q "#2 .* main () .*debug.rv:13" $OUT/jit-debug.gdb \
				&& grep -q "^y = 9$" $OUT/jit-debug.gdb; then pass=$((pass+1)); else
				echo "FAIL $LANE $OPT jit debug (gdb)"; gdb_log $OUT/jit-debug.gdb; fail=$((fail+1))
			fi
		fi
		if $RIVR --emit-ir --target $TARGET $OPT -o $OUT/ir_jit.rvir lib/sys/$TARGET.rv lib/std.rv tests/fib.rv 2> $OUT/ir_jit.err \
			&& $RIVR --verify-ir --jit --target $TARGET $OPT $OUT/ir_jit.rvir > $OUT/ir_jit.out 2>> $OUT/ir_jit.err \
			&& diff -u tests/fib.expect $OUT/ir_jit.out >> $OUT/ir_jit.err; then
			pass=$((pass+1))
		else
			echo "FAIL $LANE $OPT jit emit-ir"; cat $OUT/ir_jit.err; fail=$((fail+1))
		fi
		# (Windows has no C headers of its own)
		case $TARGET in *-win*) summary "$LANE $OPT jit"; return ;; esac
		if $RIVR --jit --target $TARGET $OPT -lc -lm tests/c/libc.c -- a > $OUT/jit-libc.out 2> $OUT/jit-libc.err \
			&& $RIVR --target $TARGET $OPT -lc -lm tests/c/libc.c -o $OUT/aot-libc 2>> $OUT/jit-libc.err \
			&& run_program $OUT/aot-libc a > $OUT/aot-libc.out \
			&& diff -u $OUT/aot-libc.out $OUT/jit-libc.out >> $OUT/jit-libc.err; then
			pass=$((pass+1))
		else
			echo "FAIL $LANE $OPT jit C with -lc -lm"; cat $OUT/jit-libc.err; fail=$((fail+1))
		fi
		# the variables of several threads, also with an executable's static ones
		for v in --jit "-o $OUT/tlsthread"; do
			if $RIVR --target $TARGET $OPT -lc tests/c/tlsthread.c $v > $OUT/tlsthread.out 2> $OUT/tlsthread.err \
				&& { [ "$v" = --jit ] || run_program $OUT/tlsthread > $OUT/tlsthread.out; } \
				&& printf '0 42 abcd 10 1.5\nexit 42 abcd\n' | diff - $OUT/tlsthread.out >> $OUT/tlsthread.err; then
				pass=$((pass+1))
			else
				echo "FAIL $LANE $OPT threads $v"; cat $OUT/tlsthread.err; fail=$((fail+1))
			fi
		done
		summary "$LANE $OPT jit"
	elif [ "$RUN" != tests/remote.sh ] && [ "$RUN" != - ] && [ -x objs/cross/$TARGET/rivr ]; then
		cpu=$(qemu_cpu_host $TARGET)
		JITRIVR="timeout ${RIVR_TIMEOUT:-300} ${RUN:+$RUN ${cpu:+-cpu $cpu}} objs/cross/$TARGET/rivr"
		run_all
		JITRIVR=
		summary "$LANE $OPT jit${RUN:+ (qemu)}"
	fi
}

part_level() {
	pass=0 fail=0
	MODE=
	run_all
	summary "$LANE $OPT$how"
}

# the optimized IR of tests/opt is target independent for 64-bit words (rv64,
# or the target of "// ir-target: T" for a target feature, with the options
# of "// ir-flags:"; "// ir-only: NAMES" of these functions); "// asm:" lines check that target's -S listing
check_ir() {
	it=$(sed -n 's,^// ir-target: *,,p' $t)
	it=${it:-rv64}
	rt="lib/sys/$it.rv lib/std.rv"
	grep -qx "// ir-standalone" "$t" && rt=
	set -- --target $it -O2 $(sed -n 's,^// ir-flags: *,,p' $t) $rt $t
	# Only the test's own functions count. Check the producer before filtering.
	own='BEGIN { while ((getline l < src) > 0) if (l ~ /^(pub )?fn /) { sub(/^(pub )?fn ([a-z0-9_*\[\]; ]+ )?/, "", l); sub(/\(.*/, "", l); keep[l] = 1 } else if (sub(/^\/\/ ir-only: */, "", l)) only = l
		if (only) { split("", keep); n = split(only, a, " "); while (n) keep[a[n--]] = 1 } }'
	$RIVR "$@" --dump-ir > $OUT/$n.ir || return 1
	awk -v src="$t" "$own"'
		/^fn / { name = $2; sub(/\(.*/, "", name); on = (name in keep) } on' $OUT/$n.ir > $OUT/$n.own || return 1
	expect_ir $t $OUT/$n.own || return 1
	if grep -q "^// asm" $t; then
		$RIVR "$@" -c -S -o $OUT/$n.o > $OUT/$n.s || return 1
		awk -v src="$t" "$own"'
			/^[^\t.#]/ { name = $1; sub(/:.*/, "", name); on = (name in keep) } on' $OUT/$n.s > $OUT/$n.asm || return 1
		expect_ir $t $OUT/$n.asm asm
	fi
}

part_ir() {
	OUT=tmp/tests/ir
	pass=0 fail=0
	# Inlining multi-word results into a root must leave the same IR for both builds.
	if $RIVR --target x86-64 -O2 -c tests/struct_expr.rv -o $OUT/plain.o &&
		$RIVR --target x86-64 -O2 -c --verify-ir --verify-mir tests/struct_expr.rv -o $OUT/verified.o &&
		cmp -s $OUT/plain.o $OUT/verified.o; then
		pass=$((pass+1))
	else
		echo "FAIL ir struct_expr (IR or MIR verification failed or changed the object)"; fail=$((fail+1))
	fi
	# no value lives in the scratch registers of the spill code
	for it in bpf x86-64-windows; do
		if $RIVR --target $it -O2 -c --verify-mir tests/struct_expr.rv -o $OUT/verified.o; then pass=$((pass+1)); else
			echo "FAIL ir verify-mir $it"; fail=$((fail+1))
		fi
	done
	# constructors of objects that a C runtime starts: the section it calls them from
	for it in x86-64-windows:.CRT i386-windows:.CRT x86-64-macos:__mod_init_func arm64-macos:__mod_init_func; do
		[ -e tests/c/exit_hooks.c ] && command -v llvm-readobj > /dev/null || break
		if $RIVR --target ${it%:*} -O2 -c tests/c/exit_hooks.c -o $OUT/hooks.o && llvm-readobj --sections $OUT/hooks.o | grep -qF "${it#*:}"; then pass=$((pass+1)); else
			echo "FAIL ir constructors ${it%:*}"; fail=$((fail+1))
		fi
	done
	# the section attribute in Mach-O objects, linked and run nowhere here
	for it in x86-64-macos arm64-macos; do
		[ -e tests/obj/section.c ] && command -v llvm-readobj > /dev/null || break
		if $RIVR --target $it -O2 -g -c -DEXPECT=3 tests/obj/section.c -o $OUT/section.o \
			&& [ "$(llvm-readobj --sections --relocations $OUT/section.o | grep -c '^ *\(Name: \(calls\|table\|vars\|wide\)\|Section \(calls\|vars\)\) ')" = 6 ]; then pass=$((pass+1)); else
			echo "FAIL ir sections $it"; fail=$((fail+1))
		fi
	done
	# macOS programs with the C library: the symbols dyld binds
	for it in x86-64-macos:--bind arm64-macos:--chained-fixups; do
		[ -e tests/obj/maclibc.c ] && command -v llvm-objdump > /dev/null && llvm-objdump --help | grep -qe "${it#*:}" || continue
		if $RIVR --target ${it%:*} -O2 -lc tests/obj/maclibc.c -o $OUT/maclibc &&
			[ "$(llvm-objdump --macho ${it#*:} $OUT/maclibc | grep -o '_[a-z_]*)*$' | tr -d ')' | sort -u | tr '\n' ' ')" = "___stdoutp _atexit _environ _exit _fprintf _puts " ]; then pass=$((pass+1)); else
			echo "FAIL ir C library ${it%:*}"; fail=$((fail+1))
		fi
	done
	for t in tests/opt/*.rv; do
		[ -e "$t" ] || continue
		n=$(basename $t .rv)
		if check_ir > $OUT/$n.why 2> $OUT/$n.cerr; then pass=$((pass+1)); else
			echo "FAIL ir $n"; sed 's/^/  /' $OUT/$n.cerr $OUT/$n.why; fail=$((fail+1))
		fi
	done
	# a program by way of an IR file is the same
	for it in x86-64 i386 m68k arm64 mips64 ppc64; do
		case $it in x86-64|i386|m68k) t=tests/c/long_double.c ;; *) t=tests/c/long_double_128.c ;; esac
		[ -e "$t" ] || continue
		if $RIVR --target $it -O2 -w $t tests/c/rt.rv -o $OUT/direct 2> $OUT/file.cerr &&
			$RIVR --target $it -O2 -w --emit-ir $t tests/c/rt.rv -o $OUT/file.rvir 2>> $OUT/file.cerr &&
			$RIVR --target $it -O0 $OUT/file.rvir -o $OUT/file 2>> $OUT/file.cerr &&
			$RIVR --target $it -O2 $OUT/file.rvir -o $OUT/file 2>> $OUT/file.cerr && cmp $OUT/direct $OUT/file >> $OUT/file.cerr 2>&1; then
			pass=$((pass+1))
		else
			echo "FAIL ir file $it"; sed 's/^/  /' $OUT/file.cerr; fail=$((fail+1))
		fi
	done
	summary "ir -O2"
}

# the list scheduler (tests/sched): function k's instructions (-S) in the
# order of "// plain: a b ..." without --cpu, of "// order:" for the model
# of "// sched: TARGET CPU", whose cycle estimate is "// cycles: B -> A"
in_order() {
	awk -v seq="$2" '/^k:/ { f = 1; next } /^[^\t.]/ { f = 0 } f { n++; if (!($1 in at)) at[$1] = n }
		END { k = split(seq, s, " "); for (i = 1; i <= k; i++) if (!(s[i] in at) || (i > 1 && at[s[i]] <= at[s[i-1]])) exit 1 }' $1
}
part_sched() {
	OUT=tmp/tests/sched
	pass=0 fail=0
	for t in tests/sched/*.rv; do
		[ -e "$t" ] || continue
		n=$(basename $t .rv)
		set -- $(sed -n 's,^// sched: *,,p' $t)
		if $RIVR --target $1 -O2 -c -S $t -o $OUT/$n.o > $OUT/$n.plain && in_order $OUT/$n.plain "$(sed -n 's,^// plain: *,,p' $t)" &&
			$RIVR --target $1 -O2 -c -S --cpu $2 --sched-stats $t -o $OUT/$n.o > $OUT/$n.s 2> $OUT/$n.stats &&
			in_order $OUT/$n.s "$(sed -n 's,^// order: *,,p' $t)" && grep -qx "k: $(sed -n 's,^// cycles: *,,p' $t) cycles" $OUT/$n.stats; then
			pass=$((pass+1))
		else
			echo "FAIL sched $n"; grep -h "^k:" $OUT/$n.stats 2> /dev/null | sed 's/^/  /'; fail=$((fail+1))
		fi
	done
	summary "sched"
}

# the sources in the layout of STYLE.md (rivr --format); the tests/err
# files with syntax errors are left out (they cannot be formatted);
# tests/format.in formatted is tests/format.expect, which stays as it is
part_format() {
	OUT=tmp/tests/format
	$RIVR --format --check $(find lib tests -name "*.rv" | sort) > $OUT/differ 2> $OUT/err
	# alone as in the set: generics of other files decide no file's layout
	for f in tests/int64.rv tests/memop.rv tests/genericmod.rv; do
		$RIVR --format --check $f >> $OUT/differ 2>> $OUT/err
	done
	$RIVR --format tests/format.in > $OUT/format.out 2>> $OUT/err && cmp -s $OUT/format.out tests/format.expect ||
		echo tests/format.in >> $OUT/differ
	$RIVR --format --check tests/format.expect >> $OUT/differ 2>> $OUT/err
	if [ -s $OUT/differ ] || grep ": error: " $OUT/err | grep -qv "^tests/err/"; then
		echo "FAIL format"; sed 's/^/  /' $OUT/differ; grep ": error: " $OUT/err | grep -v "^tests/err/" | sed 's/^/  /'
		total_fail=$((total_fail+1))
	else
		echo "format: $(find lib tests -name "*.rv" | wc -l) files checked"
	fi
}

# one job: TARGET/STEP+STEP..., a step OPT:PART; the target "-" for the
# target-independent parts
run_job() {
	LANE=${1%%/*}
	TARGET=${LANE%@*}
	RIVR="timeout ${RIVR_TIMEOUT:-300} $RIVR_BIN"
	unset OS_VERSION
	[ "$LANE" = "$TARGET" ] || { export OS_VERSION=${LANE#*@}; RIVR="$RIVR --os-version $OS_VERSION"; }
	steps=$(printf "%s\n" "${1#*/}" | tr + ' ')
	if [ "$TARGET" != - ]; then
		RUN=$(target_runner $LANE)
		case $RUN in -) how=" (compile only)" ;; tests/narrow.sh) how=" (narrow mode)" ;; *) how= ;; esac
	fi
	for s in $steps; do
		OPT=${s%%:*} OUT=tmp/tests/$LANE$OPT
		cpu=$(qemu_cpu $TARGET)
		if [ -n "$cpu" ]; then export QEMU_CPU=$cpu; else unset QEMU_CPU; fi
		part_${s#*:}
	done
}

# a job of a parallel run
if [ -n "$RIVR_JOB" ]; then
	total_pass=0 total_fail=0
	run_job $RIVR_JOB
	echo "$total_pass $total_fail" > $RIVR_RES
	exit
fi

tests/discovery.sh "$RIVR_BIN" || exit 1

# REMOTE=user@host runs its target's programs on that machine instead of qemu
# or the host (EXTS: the extensions it has for the ext mode, CPUS: the models
# for the cpu mode)
[ -n "$REMOTE" ] && { REMOTE_M=$(tests/remote.sh -m) || exit 1; export REMOTE REMOTE_M; }
# a remote CPU's extensions for the ext mode unless EXTS names them: Alpha's
# by its model (the AMASK bits: MVI from the 21164PC, FIX and MVI on the
# 21264, its HRM table 2-15, CIX from the 21264A; none: no ext mode there)
if [ -n "$REMOTE" ] && [ -z "${EXTS+x}" ] && [ "$REMOTE_M" = alpha ]; then
	case $(tests/remote.sh -c) in PCA56 | PCA57) EXTS=mvi ;; EV6) EXTS=fix,mvi ;; EV67 | EV68* | EV69 | EV7*) EXTS=fix,cix,mvi ;; *) REMOTE_NOEXT=1 ;; esac
	export EXTS REMOTE_NOEXT
fi

# avr's programs are freestanding, their exit code from USART1 (tests/avrrun.cc)
build_sims "$TARGETS"

# the jobs in the order of the sequential run; a remote target's in one job,
# its machine runs one program at a time
jobs=
for TARGET in $TARGETS; do
	steps=
	for OPT in $OPTS; do
		rm -rf tmp/tests/$TARGET$OPT
		mkdir -p tmp/tests/$TARGET$OPT
		for p in plain base soft pic cpu ext obj shared jit; do steps="$steps${steps:++}$OPT:$p"; done
	done
	for OPT in $LEVELS; do
		rm -rf tmp/tests/$TARGET$OPT
		mkdir -p tmp/tests/$TARGET$OPT
		steps="$steps${steps:++}$OPT:level"
	done
	if [ "$(target_runner $TARGET)" = tests/remote.sh ]; then
		jobs="$jobs $TARGET/$steps"
	else
		for s in $(printf "%s\n" "$steps" | tr + ' '); do jobs="$jobs $TARGET/$s"; done
	fi
done
for p in ir sched format; do
	rm -rf tmp/tests/$p
	mkdir -p tmp/tests/$p
	jobs="$jobs -/:$p"
done
total_pass=0 total_fail=0

# JOBS jobs at once (default: all), each target's lines printed together
# when its last job ends; JOBS=1 runs them one after another as they print
set -- $jobs
JOBS=${JOBS:-$#}
if [ "$JOBS" -le 1 ]; then
	for j; do run_job $j; done
else
	D=tmp/tests/jobs
	rm -rf $D
	mkdir -p $D
	# the jobs report their end by their number on a FIFO
	mkfifo $D/done && exec 3<> $D/done || exit 1
	# a job is this script in a session of its own (no terminal), its wrapper
	# ends it with all its processes and reports its end
	# (a plain process where the system has no setsid: Git Bash, macOS)
	command -v setsid > /dev/null || setsid() { shift; exec "$@"; }
	trap 'k=0; while [ $k -lt $started ]; do k=$((k+1)); eval p=\$pid$k; [ -n "$p" ] && kill $p; done 2> /dev/null; wait; exit 130' INT TERM HUP
	started=0 running=0 ended=0
	while [ $ended -lt $# ]; do
		while [ $running -lt $JOBS ] && [ $started -lt $# ]; do
			started=$((started+1))
			eval j=\${$started}
			( trap 'kill -TERM -$! 2> /dev/null || kill $!; exit 1' INT TERM HUP
				RIVR="$RIVR_BIN" RIVR_JOB=$j RIVR_RES=$D/$started.res setsid -w tests/${0##*/} > $D/$started.log 2>&1 < /dev/null 3>&- &
				wait $!; echo $started >&3 ) &
			eval pid$started=$!
			running=$((running+1))
		done
		read -r k <&3
		eval pid$k=
		running=$((running-1)) ended=$((ended+1))
		# a target's lines when all its jobs ended, in their order
		eval j=\${$k}
		g=${j%%/*} all=
		i=0
		for j; do
			i=$((i+1))
			[ "${j%%/*}" = "$g" ] || continue
			[ $i -le $started ] && eval "[ -z \"\$pid$i\" ]" || { all=; break; }
			all="$all $i"
		done
		for i in $all; do
			cat $D/$i.log
			if [ -f $D/$i.res ]; then
				read -r p f < $D/$i.res
				total_pass=$((total_pass+p)) total_fail=$((total_fail+f))
			else
				eval j=\${$i}
				echo "FAIL job $j (aborted)"; total_fail=$((total_fail+1))
			fi
		done
	done
	exec 3<&-
	rm -rf $D
fi
echo "total: $total_pass passed, $total_fail failed"
[ $total_fail = 0 ]
