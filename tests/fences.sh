#!/bin/sh
# rivr - the barriers of each memory order in the objects, in program order
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
mkdir -p tmp
d=$(mktemp -d tmp/fences.XXXXXX)
trap 'rm -rf "$d"' EXIT

cat > "$d/accesses.c" <<'C'
int a(int* p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }
int b(int* p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
int c(int* p) { return __atomic_load_n(p, __ATOMIC_SEQ_CST); }
void d(int* p, int v) { __atomic_store_n(p, v, __ATOMIC_RELAXED); }
void e(int* p, int v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
void f(int* p, int v) { __atomic_store_n(p, v, __ATOMIC_SEQ_CST); }
C
cat > "$d/fences.c" <<'C'
void a(void) { __atomic_thread_fence(__ATOMIC_RELAXED); }
void b(void) { __atomic_thread_fence(__ATOMIC_ACQUIRE); }
void c(void) { __atomic_thread_fence(__ATOMIC_RELEASE); }
void d(void) { __atomic_thread_fence(__ATOMIC_ACQ_REL); }
void e(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
void f(void) { __atomic_signal_fence(__ATOMIC_SEQ_CST); }
C

# FILE "TARGET OPTIONS" "CODE=NAME ..." "NAME ...": the instruction words
# among the codes (in memory's byte order) are the names'
fails=0
check() {
	timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" -O2 -c --target $2 "$d/$1.c" -o "$d/o"
	got=$(od -An -v -tx1 -w4 "$d/o" | tr -d ' ' | awk -v codes="$3" '
		BEGIN { n = split(codes, c, " "); for (i = 1; i <= n; i++) { split(c[i], x, "="); name[x[1]] = x[2] } }
		$1 in name { printf "%s%s", s, name[$1]; s = " " }')
	[ "$got" = "$4" ] && return
	echo "FAIL fences $1 $2: $got, not $4"
	fails=1
}

arm64="bf3b03d5=ish bf3903d5=ishld 0000c0b9=ldr 000040b9=ldr 00fcdf88=ldar 010000b9=str 01fc9f88=stlr"
ppc64="ac04007c=sync ac04207c=lwsync"
ppc="7c0004ac=sync 7c2004ac=lwsync"
rv64="0f003003=rw,rw 0f003002=r,rw 0f001003=rw,w 0f003083=tso"
sparc64="8143e00f=membar"
alpha="0040ff63=mb"

# x86: one locked instruction, in the listing
for t in x86-64 i386; do
	for s in accesses fences; do
		n=$("${RIVR:-build/rivr}" -O2 -c -S --target $t "$d/$s.c" -o "$d/o" | grep -c mfence || :)
		[ "$n" = 1 ] || { echo "FAIL fences $s $t: $n barriers, not 1"; fails=1; }
	done
done
check accesses arm64 "$arm64" "ldr ldar ldar str stlr stlr"
check fences arm64 "$arm64" "ishld ish ish ish"
check accesses ppc64 "$ppc64" "lwsync sync lwsync lwsync sync"
check fences ppc64 "$ppc64" "lwsync lwsync lwsync sync"
check accesses ppc "$ppc" "lwsync sync lwsync lwsync sync"
check fences ppc "$ppc" "lwsync lwsync lwsync sync"
check accesses "rv64 --cpu -c" "$rv64" "r,rw rw,rw r,rw rw,w rw,w rw,rw"
check fences "rv64 --cpu -c" "$rv64" "r,rw rw,w tso rw,rw"
check accesses sparc64 "$sparc64" "membar"
check fences sparc64 "$sparc64" "membar"
check accesses alpha "$alpha" "mb mb mb mb mb"
check fences alpha "$alpha" "mb mb mb mb"
[ $fails = 0 ] && echo "fences passed"
exit $fails
