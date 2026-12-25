#!/bin/sh
# rivr - functions in sections of their own leave the others where the
# emitter placed them for their loops; -g of initializers evaluated at
# compile time, whose bodies and objects are gone; _start only with a main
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
[ $fails = 0 ] && echo "sections passed"
exit $fails
