#!/bin/sh
# rivr - check driver discovery in full and BACKENDS= builds
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
ulimit -d "${RIVR_MEMLIMIT:-2097152}" || :  # not on Windows
bin=${1:-${RIVR:-build/rivr}}
rivr() { timeout "${RIVR_TIMEOUT:-300}" "$bin" "$@"; }
fail() { echo "discovery: $*" >&2; exit 1; }

reject() {
	want=$1
	shift
	if err=$(rivr "$@" 2>&1); then fail "accepted $*"; fi
	case $err in *"$want"*) ;; *) fail "$* gave $err" ;; esac
}

mkdir -p tmp
d=$(mktemp -d "$PWD/tmp/discovery.XXXXXX")
trap 'rm -rf "$d"' EXIT
echo 'pub fn u32 mix(u32 a, u32 b) { return (a / b ^ a * b) + a % b; }' > "$d/mix.rv"
echo 'pub fn f64 half(f64 a, f64 b) { return a / b; }' > "$d/half.rv"
rivr -c "$d/mix.rv" -o "$d/default.o" >/dev/null || fail "default target is not built"

targets=$(rivr --list-targets)
printf '%s\n' "$targets" | awk 'NF != 3 || seen[$1]++ {exit 1}' || fail "invalid target list"
reject "unknown target" --target unknown --list-cpus
reject "only one" --list-targets --list-features
reject "no input" --list-features input.rv

while read -r target backend status; do
	case $status in
	not-built)
		reject "BACKENDS=$backend" --target "$target" --list-cpus
		continue ;;
	built) ;;
	*) fail "invalid status for $target" ;;
	esac
	cpus=$(rivr --list-cpus --target "$target")
	printf '%s\n' "$cpus" | awk 'seen[$1]++ {exit 1} END {if (!seen["generic"]) exit 1}' ||
		fail "missing generic or duplicate CPU for $target"
	while read -r model _; do
		rivr --target "$target" --cpu "$model" --list-features >/dev/null ||
			fail "$target listed unusable CPU $model"
	done <<END
$cpus
END
	features=$(rivr --target "$target" --list-features)
	progs="mix half"
	case $target in
	avr) progs=mix ;;  # no floating point
	ppc-macos) progs= ;;  # executables only
	esac
	for p in $progs; do
		rivr --target "$target" -c "$d/$p.rv" -o "$d/p.o" >/dev/null || fail "$target: $p"
	done
	while read -r opt name; do
		[ -n "$opt" ] || continue
		case $opt in --cpu|--no-feature) ;; *) fail "unexpected option $opt" ;; esac
		rivr --target "$target" "$opt" "$name" --list-features >/dev/null ||
			fail "$target listed unusable $opt $name"
		[ $opt = --cpu ] && continue
		for p in $progs; do
			rivr --target "$target" "$opt" "$name" -c "$d/$p.rv" -o "$d/p.o" >/dev/null || fail "$target $opt $name: $p"
		done
	done <<END
$features
END
done <<END
$targets
END

# the system version of the targets that have several
case "$targets" in *"i386-windows x86 built"*)
	rivr --target i386-windows --os-version 4.0 -c "$d/mix.rv" -o "$d/p.o" || fail "--os-version 4.0"
	reject "before 4.0" --target i386-windows --os-version 3.51 "$d/mix.rv"
	reject "has no system versions" --target i386 --os-version 4.0 "$d/mix.rv"
	for v in 4 4. .0 4.0.1 x.y 4.256; do reject "MAJOR.MINOR" --target i386-windows --os-version $v "$d/mix.rv"; done ;;
esac

check() {
	target=$1 pattern=$2
	shift 2
	status=$(printf '%s\n' "$targets" | awk -v t="$target" '$1 == t {print $3}')
	[ "$status" = not-built ] && return 0
	[ "$status" = built ] || fail "missing $target"
	rows=$(rivr --target "$target" "$@")
	printf '%s\n' "$rows" | grep -Eq -- "$pattern" || fail "$target $* missing $pattern"
}

check ppc64-krnl '^970[[:space:]]' --list-cpus
check ppc '^--no-feature[[:space:]]vec$' --cpu 7400 --list-features
check arm64 '^cortex-a53[[:space:]]crc$' --list-cpus
check arm64 '^--no-feature[[:space:]]crc32$' --cpu cortex-a53 --list-features
check arm64 '^--cpu[[:space:]]\+sve2$' --list-features
check x86-64 '^--cpu[[:space:]]\+avx512vnni$' --list-features
check i386 '^--cpu[[:space:]]\+sse2$' --list-features
check rv64 '^--cpu[[:space:]]\+xtheadvector$' --list-features
check bpf '^--cpu[[:space:]]\+v4$' --list-features

# images larger than the device
case $targets in *"avr	avr	built"*)
	echo '[9000]u8 b; fn isize main() { return b[3] as isize; }' > "$d/ram.rv"
	reject "the data takes 9000 bytes" --target avr "$d/ram.rv" -o "$d/ram"
	awk 'BEGIN {printf "pub [70000]u32 t = ["; for (i = 0; i < 70000; i++) printf "%d,", i; print "]; fn isize main() { return t[b[3]] as isize; } [4]u8 b;"}' > "$d/rom.rv"
	reject "bytes of code memory, avr has 262144" --target avr "$d/rom.rv" -o "$d/rom" ;;
esac

# Language selection applies to each following input, and none restores suffixes.
case "$targets" in *"x86-64	x86	built"*)
	echo 'int c99(int x) { return _Generic(x, int: 1, default: 0); }' > "$d/c99.cc"
	echo 'template<class T> int cxx(T x) { return x + 1; }' > "$d/cxx.c"
	echo 'int plain(int x) { return _Generic(x, int: 1, default: 0); }' > "$d/plain.c"
	rivr --target x86-64 -c -x c "$d/c99.cc" -x c++ "$d/cxx.c" -x none "$d/plain.c" -o "$d/lang.o" ||
		fail "per-input -x language selection" ;;
esac

# Overwriting a non-executable file still produces a runnable executable.
case "$targets" in *"x86-64	x86	built"*)
	[ "$(uname -m)" = x86_64 ] || exit 0
	echo 'fn isize main() { return 0; }' > "$d/exec.rv"
	echo old > "$d/exec"
	chmod 0644 "$d/exec"
	rivr --target x86-64 "$d/exec.rv" -o "$d/exec" || fail "executable output"
	[ -x "$d/exec" ] || fail "overwriting left the output non-executable"
	timeout "${RIVR_TIMEOUT:-300}" "$d/exec" || fail "overwritten executable does not run"
	# a default directory named by -I keeps its place behind the compiler's headers
	printf '#include <limits.h>\nint max = INT_MAX;\n' > "$d/limits.c"
	[ ! -e /usr/include/limits.h ] || rivr --target x86-64 -c -I /usr/include/ "$d/limits.c" -o "$d/limits.o" || fail "-I /usr/include" ;;
esac
