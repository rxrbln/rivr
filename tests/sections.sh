#!/bin/sh
# rivr - functions in sections of their own leave the others where the
# emitter placed them for their loops; -g of initializers evaluated at
# compile time, whose bodies and objects are gone; _start only with a main;
# the relocations a program for krnl on Blackfin keeps
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
mkdir -p tmp
d=$(mktemp -d tmp/sections.XXXXXX)
trap 'rm -rf "$d"' EXIT
fails=0

cat > "$d/k.cc" <<'C'
typedef unsigned long size;
extern "C" {
long sum(const int* p, size n) {
  long s = 0;
  for (size i = 0; i < n; i++)
    s += p[i] ^ (long)i;
  return s;
}
void lower(int* p, size n, int k) {
  if (!k)
    return;
  for (size i = 0; i < n; i++)
    if (p[i] > k)
      p[i] -= k;
}
int count(const char* s) {
  int n = 0;
  while (*s)
    n += *s++ == 'x';
  return n;
}
unsigned gcd(unsigned a, unsigned b) {
  while (b) {
    unsigned t = a % b;
    a = b;
    b = t;
  }
  return a;
}
}
MORE
C
# the functions' places modulo the alignment their loops rely on: fetch lines on
# x86-64, loop heads elsewhere
places() {
	"${RIVR:-build/rivr}" -O2 -c --target $1 "-DMORE=$2" "$d/k.cc" -o "$d/k.o"
	line=32
	[ $1 = x86-64 ] && line=64
	nm "$d/k.o" | sed -n 's/^\(.*\) T \(sum\|lower\|count\|gcd\)$/\1 \2/p' | while read -r at name; do
		echo "$name $((0x$at % line))"
	done
}
for t in x86-64 arm64 rv64; do
	want=$(places $t "")
	for more in '__attribute__((section(".text.x"))) int x(int a) { return a * 3; }' \
		'inline int y(int a) { return a * 3; } extern int (*const z)(int) = y;'; do
		got=$(places $t "$more")
		if [ -z "$want" ] || [ "$want" != "$got" ]; then
			echo "FAIL sections $t: $more"
			fails=1
		fi
	done
done
# a section for each function and object, whose loops keep their places
cat > "$d/g.c" <<'C'
extern int other(const char*);
static int zeroed[8];
int table[2] = {1, 2};
static __attribute__((noinline)) int inner(int x) { return other("a") * x; }
int used(int x) { return inner(x) + table[x]; }
int unused(int x) { return zeroed[x]++; }
C
for t in x86-64 ppc bfin; do
	"${RIVR:-build/rivr}" -O2 -c --target $t -ffunction-sections -fdata-sections "$d/g.c" -o "$d/g.o"
	got=$(llvm-readelf -SW "$d/g.o" | sed -n 's/^ *\[ *[0-9]*\] \(\.[a-z]*\.[a-zA-Z.0-9]*\) .*/\1/p' | grep -v rela | sed 's/\.\.Lstr[0-9]*$/.L/' | sort | tr '\n' ' ')
	if [ "$got" != ".bss.zeroed .data.table .rodata.L .text.inner .text.unused .text.used " ]; then
		echo "FAIL sections $t: $got"
		fails=1
	fi
done
cat > "$d/i.cc" <<'C'
struct N {
  int v;
  N(int x) : v(x) {}
  N(const N&) = delete;
};
N make() { return 5; }
N made = make();
int (*fn)(int) = [](int x) { return 2 * x; };
C
# with -g each has its own lines and range; large objects in .bss take no memory
echo 'char big[1u << 30], other[1u << 30];' > "$d/b.c"
for t in x86-64 ppc64be; do
	if ! "${RIVR:-build/rivr}" -O2 -g -c --target $t -ffunction-sections "$d/g.c" -o "$d/g.o" ||
		! llvm-dwarfdump --verify "$d/g.o" > "$d/g.txt" || ! "${RIVR:-build/rivr}" -c --target $t -fdata-sections "$d/b.c" -o "$d/b.o"; then
		echo "FAIL sections $t: debug information, or .bss"
		fails=1
	fi
done
for o in -O0 -O2; do
	if ! "${RIVR:-build/rivr}" $o -g -std=c++17 -c "$d/i.cc" -o "$d/i.o"; then
		echo "FAIL sections $o -g: evaluated initializers"
		fails=1
	fi
done
echo 'int main(int, char**); void start(void) { main(0, 0); }' > "$d/s.c"
"${RIVR:-build/rivr}" -c "$d/s.c" -o "$d/s.o"
if [ "$(nm "$d/s.o" | grep -c _start)" != 0 ]; then
	echo "FAIL sections: _start in an object that only declares main"
	fails=1
fi
cat > "$d/k.c" <<'C'
int data[4] = {1, 2, 3, 4};
static const char* const names[] = {"one", "two"};
static int one(void) { return 1; }
int (*volatile fn)(void) = one;
int* volatile at = &data[2];
int main(int c, char** v) { return fn() + *at + names[c & 1][0]; }
C
# each names the section of its target, with -g, too
want=".data .data .data.rel.ro .rodata .rodata .text .data "
for g in "" -g; do
	"${RIVR:-build/rivr}" -O2 $g --target bfin-krnl "$d/k.c" -o "$d/k"
	got=$(llvm-readelf -r "$d/k" | sed -n 's/^0.* \(\.[a-z.]*\) + .*/\1/p' | tr '\n' ' ')
	if [ "$got" != "$want" ]; then
		echo "FAIL sections bfin-krnl $g: relocations against $got"
		fails=1
	fi
done
cat > "$d/a.cc" <<'C'
struct X {
  int v;
  X();
  ~X();
};
X::X() : v(7) {}
X::~X() {}
C
"${RIVR:-build/rivr}" -O2 -shared "$d/a.cc" -o "$d/a.so"
for sym in _ZN1XC1Ev _ZN1XC2Ev _ZN1XD1Ev _ZN1XD2Ev; do
	if ! nm -D --defined-only "$d/a.so" | grep -q " $sym$"; then
		echo "FAIL sections: dynamic C++ alias $sym"
		fails=1
	fi
done
[ $fails = 0 ] && echo "sections passed"
exit $fails
