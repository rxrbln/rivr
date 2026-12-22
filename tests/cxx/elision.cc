// a class object returned by name is the caller's; temporaries initialize an object in its
// place, and live to the end of their full expression
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

int copies, alive, bad;
struct N {
  N* me;
  int v;
  N(int a) : me(this), v(a) { alive++; }
  N(const N& o) : me(this), v(o.v) {
    alive++;
    copies++;
  }
  ~N() {
    alive--;
    bad += me != this;
  }
  N& self() { return *this; }
};
struct B {
  N n;
  int x;
  B(int k) : n(k), x(k) {}
  static B make(int k) {
    B b(k);
    b.x++;
    return b;
  }
};

N one(int k) {
  N a(k);
  a.v++;
  return a;
}
N scopes(int k) {
  if (k) {
    N a(k);
    return a;
  }
  N b(7);
  return b;
}
N loop(int k) {
  for (int i = 0;; i++) {
    N a(i);
    if (i == k)
      return a;
  }
}
N chained(int k) {
  N a = one(k);
  N b(1);
  a.v += b.v;
  return a;
}
N lambda(int k) {
  N a(k);
  auto f = [](int j) {
    N b(j);
    return b;
  };
  a.v += f(9).v;
  return a;
}
N mixed(int k) {
  N a(k), b(k + 1);
  if (k > 1)
    return a;
  return b;
}
template <class T>
T generic(int k) {
  T a(k);
  return a;
}
int take(N n) { return n.v; }
N pick(int k) { return k ? N(1) : one(1); }

struct Pair {
  N a, b;
};
Pair both(const N& n) { return Pair{n, one(2)}; }

template <class F>
void check(F f) {
  copies = 0;
  puti(f());
  puti(copies);
}

int main() {
  check([] { N a = one(1); return a.v; });
  check([] { N a = scopes(0), b = scopes(5); return a.v * 10 + b.v; });
  check([] { N a = loop(3); return a.v; });
  check([] { N a = chained(1); return a.v; });
  check([] { N a = lambda(1); return a.v; });
  check([] { N a = generic<N>(4); B b = B::make(5); return a.v * 10 + b.x; });
  check([] { return take(one(1)) + take(N(2)); });
  check([] { N a = pick(0), b = pick(1); return a.v * 10 + b.v; });
  check([] { return N(3).self().v + one(4).self().v; });
  check([] { N a = N(1).self(); return a.v; });
  check([] { N n(3); Pair p = Pair{n, N(4)}, q = both(n); return p.a.v * 10 + q.b.v; });
  check([] { N n(6); auto f = [=] { return n.v; }; return f(); });
  N a = mixed(1), b = mixed(2);
  puti(a.v * 10 + b.v);
  puti(alive);
  puti(bad);
  putstr("\n");
  return 0;
}
