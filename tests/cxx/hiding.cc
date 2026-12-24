// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// [basic.scope.hiding]: nested classes against functions and variables of their name; the
// braces an aggregate is copied from
#include "tests/c/rt.h"

int err(const char*) { return 100; }
int both(int x) { return x + 1; }
struct both {
  int v;
};
struct outer {
  int v;
};

template <class T>
int size(T) {
  return sizeof(T);
}

struct L {
  struct err {
    char k[3];
    err(const char* s) { k[0] = s[0]; }
  };
  static int one() { return err("x").k[0]; }
  static int two() { return size(err("y")) * 10 + ::err("z"); }
};
template <class S>
struct M {
  struct err {
    char k[5];
    err(const char* s) { k[0] = s[0]; }
  };
  static int one() { return size(err("x")); }
};
int hidden(int outer) {
  struct both b = {both(outer)};
  return b.v + outer;
}
int local() {
  struct err {
    int v;
  };
  return err{7}.v;
}

struct Arr {
  int d[3];
};
struct Pair {
  int x, y;
};
struct Has {
  Arr a;
  Pair p;
  Has() : a({{1, 2, 3}}), p({4, 5}) {}
};
Pair pair({6, 7});

enum class align { left = 1 };
struct Big {
  int n = 5;
  int align(int k) { return n + k; }
  int all(int k) { return align(k) * 2; }
};

int main() {
  I(L::one());
  I(L::two());
  I(M<int>::one());
  I(hidden(4));
  I(local());
  I(Big().all(1) + (int)align::left);
  Has h;
  I(h.a.d[2] * 100 + h.p.x * 10 + h.p.y);
  I(pair.x * 10 + pair.y);
  I(Arr({{8, 9}}).d[1]);
  NL;
}
