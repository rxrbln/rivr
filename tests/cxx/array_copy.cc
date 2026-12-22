// rivr C++ test: structured bindings and lambdas copy arrays of any size, those of classes by
// the copy constructors
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

int live, copies;
struct C {
  int v;
  C(int a) : v(a) { live++; }
  C(const C& o) : v(o.v + 10) {
    live++;
    copies++;
  }
  ~C() { live--; }
};
struct S {
  int a, b;
  char c;
};

static void bindings() {
  int p[2] = {1, 2}, q[5] = {1, 2, 3, 4, 5}, g[2][2] = {{1, 2}, {3, 4}};
  char s[3] = {7, 8, 9};
  long long w[2] = {5, 6};
  S t[2] = {{1, 2, 3}, {4, 5, 6}};
  C k[2] = {1, 2};
  auto [u, v] = p;
  u = 5;
  puti(u * 10 + v + p[0]);
  auto [a, b, c, d, e] = q;
  q[4] = 0;
  puti(a + b * 2 + c * 3 + d * 4 + e * 5);
  auto [x, y, z] = s;
  puti(x + y * 10 + z * 100);
  auto [m, n] = w;
  puti(m * 10 + n);
  auto& [r0, r1] = p;
  r1 = 9;
  puti(p[1]);
  auto [t0, t1] = t;
  puti(t0.c * 10 + t1.b);
  auto [g0, g1] = g;
  puti(g0[1] * 10 + g1[0]);
  auto [k0, k1] = k;
  puti(k0.v * 100 + k1.v);
  puti(live);
}

static void captures() {
  C k[2] = {1, 2}, m[10] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
  copies = 0;
  auto f = [k, m] { return k[0].v * 100 + k[1].v + m[9].v; };
  puti(f());
  auto g = [=] { return k[1].v + m[8].v; };
  puti(g());
  puti(copies);
  puti(live);
}

int main() {
  bindings();
  puti(live);
  captures();
  puti(live);
  putstr("\n");
}
