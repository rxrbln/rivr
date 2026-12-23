// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: decltype of names, members and expressions; decltype(auto); trailing return types of lambdas
#include "tests/c/rt.h"

template <class T>
struct Kind;
template <>
struct Kind<int> {
  static const int v = 1;
};
template <>
struct Kind<const int> {
  static const int v = 2;
};
template <>
struct Kind<int&> {
  static const int v = 3;
};
template <>
struct Kind<const int&> {
  static const int v = 4;
};
template <>
struct Kind<int&&> {
  static const int v = 5;
};
template <>
struct Kind<int[2]> {
  static const int v = 6;
};
template <>
struct Kind<int (&)[2]> {
  static const int v = 7;
};
#define K(...) I(Kind<decltype(__VA_ARGS__)>::v)

struct S {
  int v;
  int& r;
  const int c;
  int a[2];
  mutable int m;
  static int st;
  void f() const {
    K(v);
    K((v));
    K(this->v);
    K((m));
    K(r);
    K((r));
  }
  decltype(auto) paren() { return (v); }
  decltype(auto) name() { return v; }
  decltype(auto) ref() { return r; }
  decltype(auto) cons() const { return (v); }
};
int S::st;
S mk();
int gi = 1, fi();
int& fr();
int&& fx();
const int& fc();
int garr[2] = {4, 5};

decltype(auto) byName() { return gi; }
decltype(auto) byParen() { return (gi); }
auto trailing() -> decltype(auto) { return (gi); }
auto trailingRef() -> auto& { return gi; }
auto byAuto() { return (gi); }
template <class T>
decltype(auto) same(T& t) { return (t); }
decltype(auto) elem(int* p) { return p[1]; }
decltype(auto) moved(int& x) { return static_cast<int&&>(x); }
decltype(auto) none() {}
decltype(auto) garef = (gi);
decltype(auto) gaval = gi;

int main() {
  int i = 0;
  const int ci = 1;
  int& r = i;
  int&& x = 3;
  S s{1, i, 2, {}, 0};
  const S& cs = s;
  S* p = &s;
  int S::* mp = &S::v;
  K(i);
  K((i));
  K(ci);
  K((ci));
  K(r);
  K(x);
  K((x));
  K(garr);
  K((garr));
  K(garr[1]);
  K(+i);
  NL;
  K(s.v);
  K((s.v));
  K(s.r);
  K(s.c);
  K((s.c));
  K(s.a);
  K((s.a));
  K(cs.v);
  K((cs.v));
  K((cs.m));
  K(p->v);
  K((p->v));
  K((s.st));
  NL;
  K(mk().v);
  K((mk().v));
  K((static_cast<S&&>(s).v));
  K((static_cast<S&&>(s).r));
  K(s.*mp);
  K(cs.*mp);
  K(static_cast<S&&>(s).*mp);
  NL;
  K(fi());
  K(fr());
  K(fx());
  K(fc());
  K(i = 1);
  K(++i);
  K(i++);
  K(i ? i : i);
  K(i ? i : 1);
  K((i, i));
  NL;
  s.f();
  NL;
  struct {
    int a;
    int& b;
  } z{1, i};
  auto [u, w] = z;
  K(u);
  K((u));
  K(w);
  NL;
  auto l = [i, &r] { K(i); K((i)); K(r); K((r)); };
  l();
  NL;

  K(byName());
  K(byParen());
  K(trailing());
  K(trailingRef());
  K(byAuto());
  K(same(gi));
  K(elem(garr));
  K(moved(gi));
  NL;
  K(s.paren());
  K(s.name());
  K(s.ref());
  K(s.cons());
  K(garef);
  K(gaval);
  NL;
  none();
  byParen() = 7;
  same(gi) += 1;
  elem(garr) = 9;
  garef++;
  I(gi);
  I(garr[1]);
  I(gaval);
  NL;

  auto f = [](auto a) -> decltype(a) { return a + 1; };
  auto g = [](auto a, auto b) -> decltype(a + b) { return a + b; };
  auto h = [](auto&& a) -> decltype(auto) { return (a); };
  auto k = [](auto... a) -> decltype((a + ...)) { return (a + ...); };
  auto m = []<class T>(T* q, int n) -> T { return q[n]; };
  auto n = [](int a) -> decltype(a) { return a; };
  auto o = [&]() mutable -> decltype(auto) { return (i); };
  h(i) = 5;
  o()++;
  decltype(auto) y = h(i);
  y++;
  K(f(1));
  K(g(1, 2));
  K(h(i));
  K(k(1, 2));
  K(o());
  I(i);
  I(f(1));
  I(g(1, 'a'));
  I(k(1, 2, 3));
  I(m(garr, 1));
  I(n(3));
  NL;
}
