// objects and scalars of static storage duration initialized while the program runs:
// arrays, static data members, static auto; T(...) builds the object itself; a
// declaration as the whole body of a statement
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

int f(int x) {
  puti(x);
  return x;
}
struct Z {
  int v;
  Z() : v(3) { puti(3); }
  Z(int x) : v(x) { puti(x); }
  Z(const Z& o) : v(o.v + 100) { puti(v); }
  ~Z() { puti(-v); }
};
struct H {
  inline static Z z;
  inline static Z y = Z(4);
  static Z w[2];
};
Z H::w[2];
Z g[2] = {Z(5), Z(6)};
int n = f(7), m[3] = {f(8), 9, f(10)};
struct P {
  int a, b;
} p = {f(11), 1};
double d = f(2) * 1.5;
Z paren(Z(12));
auto deduced = Z(13);

int count() {
  static auto k = f(20);
  static auto z = Z(21);
  static Z s[2];
  return ++k + z.v;
}

int main() {
  putstr("main\n");
  puti(count());
  puti(count());
  puti(m[0] + m[1] + m[2] + p.a + p.b + (int)d);
  for (int i = 0; i < 2; i++)
    Z loop(30 + i);
  if (n)
    Z then(32);
  else
    int unused = 1;
  Z local(Z(33)), list[2] = {Z(34), Z(35)};
  goto label;
label:
  Z(36);
  int whole(int(3.5));
  puti(whole);
  putstr("end\n");
  return 0;
}
