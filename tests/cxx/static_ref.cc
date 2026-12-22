// references and initializer lists of static storage duration, their temporaries too
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"
#include <initializer_list>
#define P(s, n) putstr(s), I(n), putstr(" ")

struct C {
  int v;
  C(int x) : v(x) { P("C", v); }
  C(const C& o) : v(o.v + 100) { P("K", v); }
  ~C() { v = 0; }
};
C mk(int x) { return C(x); }
struct RefH {
  const C& r;
  int k;
};
int x = 1, arr[3] = {1, 2, 3};
int& r = x;
int (&ra)[3] = arr;
extern int& ex;
int& ex = arr[1];
namespace n {
const int& c = x;
extern const C& fwd;
const C& fwd = mk(9);
}  // namespace n
struct T {
  static int& m;
  static const C& t;
  static inline const int& in = 15;
};
int& T::m = x;
const C& T::t{mk(13)};
template <class A> struct U { static A& m; };
template <class A> A& U<A>::m = *new A(3);
const C& gr = mk(1);
const int& gi = mk(2).v;
const int& g5 = 5;
C&& grr = C(6);
RefH gh{mk(3), 4};
std::initializer_list<C> gl = {C(7), C(8)};
std::initializer_list<int> gn = {7, 8};
int f() {
  static int& l = x;
  static const C& s = mk(10);
  static std::initializer_list<C> sl = {C(11)};
  static RefH sh{mk(12), 1};
  l++;
  return s.v + sl.begin()->v + sh.r.v;
}

int main() {
  NL;
  r = 5, ra[2] = 9, ex = 8, T::m += 2;
  I(x), I(n::c), I(arr[1]), I(arr[2]), I(&r == &x), I(sizeof(ra) / sizeof(int)), I(U<int>::m), NL;
  I(gr.v), I(gi), I(g5), I(grr.v), I(gh.r.v), I(gl.begin()[1].v), I(gn.begin()[1]), I(n::fwd.v), I(T::t.v), I(T::in), NL;
  int a = f();
  I(a), I(f()), I(x), NL;
  auto l = {4, 5, 6};
  int sum = 0;
  for (int i : l)
    sum += i;
  I(sum), NL;
}
