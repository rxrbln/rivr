#!/bin/sh
# rivr - functions with one value used tens of thousands of times, as many
# blocks or cases compile in linear time: a limit of processor time that
# quadratic scans exceed
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
mkdir -p tmp
d=$(mktemp -d tmp/scaling.XXXXXX)
trap 'rm -rf "$d"' EXIT
fails=0

# TARGET COUNT PARAMETERS STATEMENT: a function of COUNT statements
check() {
	awk -v n=$2 -v p="$3" -v s="$4" 'BEGIN {
		print "void g(void);\nlong f(" p ") {\n  long s = 0, v = x * y;"
		for (i = 0; i < n; i++) print "  " s
		print "  return s;\n}" }' > "$d/k.c"
	compile "$4" -O2 --target $1
}
compile() {
	what=$1
	shift
	(ulimit -t 6; "${RIVR:-build/rivr}" "$@" -c "$d/${src:-k.c}" -o "$d/k.o") 2> "$d/err" && return
	echo "FAIL scaling $*: $what"
	fails=1
}

# a product and its sums
check arm64 60000 "long x, long y, long z" "s = (s ^ (v + z)) + (s >> 3); z += s;"
# the sums around a loop: one cycle of values for their bounds
awk 'BEGIN {
	print "long f(long x, long y, long n) {\n  long s = 0, z = y;\n  for (long i = 0; i < n; i++) {"
	for (i = 0; i < 30000; i++) print "    s = (s ^ (x + z)) + (s >> 3); z += s & 255;"
	print "  }\n  return s + z;\n}" }' > "$d/k.c"
compile "a cycle of 30000 sums" -O2
# accesses at one address, no update forms
check ppc 40000 "long x, long y, int *p, int *q" "*p += x; *q = *p ^ y;"
# compares of one value that are no carries
check ppc 60000 "unsigned long x, unsigned long y" "s = (s ^ (x < (s ^ y))) * 3;"
# equal chains of ifs in both arms: tail merging
awk 'BEGIN {
	print "void g(int);\nvoid f(int a, int b) {\n  if (a) {\n    g(-1);"
	for (k = 0; k < 2; k++) {
		for (i = 0; i < 10000; i++) print "    if (b != " i ") g(" i ");"
		print k ? "  }\n}" : "  } else {\n    g(-2);"
	}
}' > "$d/k.c"
compile "equal tails" -O2
# COUNT STEP EACH CASE: cases STEP apart, one in EACH with a statement
cases() {
	awk -v n=$1 -v s=$2 -v e=$3 -v c="$4" 'BEGIN {
		print "int g(int);\nint f(int a, int b) {\n  int r = b;\n  switch (a) {"
		for (i = 1; i <= n; i++) print "  case " i * s ": " (i % e ? "" : c i "); break;")
		print "  }\n  return r;\n}" }' > "$d/k.c"
	compile "switch of $1 cases, $4" -O0
}
# one value joined from all cases, and cases almost dense enough for tables
cases 48000 2 1 "r = g("
cases 120000 11 100 "g("
# a label per case, most fall through
awk 'BEGIN {
	print "int g(int);\nint f(int a) {\n  int r = 0;\n  switch (a) {"
	for (i = 0; i < 120000; i++) print "  case " i * 3 ": " (i % 3 ? "r += g(" i ");" : "break;")
	print "  }\n  return r;\n}" }' > "$d/k.c"
compile "switch of 120000 cases falling through" -O0
# a constant returned per case
awk 'BEGIN {
	print "int f(int a) {\n  switch (a) {"
	for (i = 0; i < 64000; i++) print "  case " i ": return " i * 37 % 1009 ";"
	print "  }\n  return -1;\n}" }' > "$d/k.c"
compile "switch of 64000 returned constants" -O2
# a return past each more object with a destructor
awk 'BEGIN {
	print "int g(int);\nvoid h(int*);"
	print "struct R { int v; R(int n) : v(n) { h(&v); } ~R() { h(&v); } };\nint f() {"
	for (i = 0; i < 4000; i++) print "  R r" i "(" i ");\n  if (g(" i ")) return " i * 7 ";"
	print "  return -1;\n}" }' > "$d/k.cc"
src=k.cc compile "4000 returns past growing scopes" -O0
src=k.cc compile "4000 returns past growing scopes" -O2
# returns that need the frame, each block before them once the one behind it has it
awk 'BEGIN {
	print "int g(int);\nvoid k(int);\nvoid f(long a, int b) {"
	for (i = 0; i < 80000; i++) print "  if ((a * " 2 * i + 3 " ^ b) == " i ") { g(b + " i "); k(b); return; }"
	print "  g(b - 1);\n  k(b);\n}" }' > "$d/k.c"
compile "a frame for a chain of blocks" -O1 --target ppc
# tables of addresses that initializers fill
cat > "$d/k.cc" <<'C'
int x;
template <int K> struct Table {
  const int* p[200000];
  Table() {
    for (int i = 0; i < 200000; i++)
      p[i] = &x;
  }
};
Table<0> a;
Table<1> b;
C
src=k.cc
compile "addresses stored by initializers" -O2
# a sum joined after each of a row of calls: one value to the allocator
awk 'BEGIN {
	print "int g(int);\nint f(int a, int b) {\n  int r = b;"
	for (i = 0; i < 64000; i++) print "  if (a == " i ") r += g(" i ");"
	print "  return r;\n}" }' > "$d/k.c"
src=k.c
compile "a sum joined after 64000 calls" -O2
# calls on cold paths: values that live here and at the end of the function, with all other calls between
awk 'BEGIN {
	print "int g(int);\nint f(int x, int b) {\n  int s = 0;"
	for (i = 0; i < 16000; i++) print "  s += __builtin_expect(x < " i ", 0) ? g(" i ") : b * " i ";"
	print "  return s;\n}" }' > "$d/k.c"
compile "16000 calls on cold paths" -O2
# loops one after the other, each with a test to move out of it and to unroll
awk 'BEGIN {
	print "void g(int);\nvoid f(int x, int n, int *a) {"
	for (i = 0; i < 2000; i++) print "  for (int i = 0; i < n; i++) { if (x == " i ") { g(" i "); break; } a[i] += " i "; }"
	print "}" }' > "$d/k.c"
compile "2000 loops" -O2
# all bytes read first, then the sums of each word's
awk 'BEGIN {
	print "unsigned f(const unsigned char *p) {\n  unsigned s = 0;"
	for (i = 0; i < 24000; i++) print "  unsigned b" i " = p[" i "];"
	for (i = 0; i < 24000; i += 4) print "  s = s * 5 ^ (b" i " | b" i + 1 " << 8 | b" i + 2 " << 16 | b" i + 3 " << 24);"
	print "  return s;\n}" }' > "$d/k.c"
compile "6000 words from bytes read before" -O2
[ $fails = 0 ] && echo "scaling passed"
exit $fails
