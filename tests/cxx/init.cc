// rivr C++ test: global objects' constructors, the constructor and destructor attributes
// (also on a declaration before the definition and on class members) and function attributes
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// modes: obj jit
#include "tests/c/rt.h"

struct Counter {
  int v;
  Counter(int x) : v(x * 2) {}
};
Counter g{21};

static int hooked;
__attribute__((constructor)) static void early() { hooked += 5; }
static void later() __attribute__((constructor));
static void later() { hooked += 10; }
__attribute__((destructor)) static void last() { putstr("fini\n"); }

__attribute__((always_inline)) int twice(int x) { return 2 * x; }
__attribute__((const)) int sq(int x) { return x * x; }
__attribute__((section(".text.rivr"))) int third(int x) { return x / 3; }

struct Reg {
  __attribute__((constructor)) static void boot() { hooked += 100; }
  __attribute__((noinline)) int get() const { return 7; }
  static int half(int x) __attribute__((const));
};
int Reg::half(int x) { return x / 2; }

struct Al {
  char c;
  __attribute__((aligned(16))) int x;
};

int main() {
  I(g.v);
  I(hooked);
  I(twice(4));
  I(sq(5) + sq(5));
  I(third(9));
  Reg r;
  I(Reg::half(8));
  I(r.get());
  I(sizeof(Al));
  NL;
  return 0;
}
