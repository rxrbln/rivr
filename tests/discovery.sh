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
	while read -r opt name; do
		[ -n "$opt" ] || continue
		case $opt in --cpu|--no-feature) ;; *) fail "unexpected option $opt" ;; esac
		rivr --target "$target" "$opt" "$name" --list-features >/dev/null ||
			fail "$target listed unusable $opt $name"
	done <<END
$features
END
done <<END
$targets
END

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
