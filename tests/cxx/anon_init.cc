// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: member initializers of anonymous unions and the structs in them, of arrays
// flags: -std=c++17
#include "tests/c/rt.h"

inline void* operator new(__SIZE_TYPE__, void* p) noexcept { return p; }

struct Obj {
  int v;
  Obj(int x = 7) : v(x) {}
};
struct A {
  union {
    long long all;
    struct {
      short b, c;
      int d;
    };
  };
  A() : b(2), c(3), d(4) {}
  A(int) : all(9) {}
};
struct B {
  union {
    int a = 1;
    struct {
      short lo, hi;
    };
    double d;
  };
  B() {}
  B(int) : d(2.5) {}
  B(short x) : lo(x), hi(x) {}
};
union C {
  double d;
  int a = 5;
  C() {}
  C(int) : d(1.5) {}
};
struct D {
  union {
    char pad;
    Obj deep;
  };
  union {
    int other[4];
    struct {
      int bits : 5, more : 6;
    };
  };
  D() : deep(40), bits(-3), more(9) {}
};
struct E {
  struct {
    int o = 7;
    int k = 8;
  };
  int z;
};
struct F {
  char big[70000];
  int part[2000];
  Obj objs[300];
  F() : big(), part{1, 2, 3}, objs() {}
};
static F f;
// (no constant initialization: at the run time, in memory of any alignment)
struct G {
  char c, big[101];
  short s[70];
  char text[8], names[2][4];
  G() : c('c'), big{1, 2}, s{}, text{"abc"}, names{"xy", {'z'}} {}
};
static int count(const char* p, int n) {
  int k = 0;
  while (n--)
    k += *p++ != 0;
  return k;
}

int main() {
  A a, a1(1);
  I(a.b);
  I(a.c);
  I(a.d);
  I((int)a1.all);
  NL;
  B b, b1(1), b2((short)6);
  I(b.a);
  I((int)(b1.d * 2));
  I(b2.lo + b2.hi);
  C c, c1(1);
  I(c.a);
  I((int)(c1.d * 2));
  NL;
  D d;
  I(d.deep.v);
  I(d.bits);
  I(d.more);
  E e;
  I(e.o);
  I(e.k);
  NL;
  I(f.big[69999]);
  I(f.part[2]);
  I(f.part[1999]);
  I(f.objs[299].v);
  char mem[sizeof(G) + 2];
  for (char& c : mem)
    c = -1;
  G* g = new (mem + (-(__UINTPTR_TYPE__)mem & 1)) G;
  I(count((char*)g, sizeof(G)));
  I(g->big[1]);
  putstr(g->text);
  putstr(g->names[0]);
  putstr(g->names[1]);
  NL;
}
