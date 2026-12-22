// rivr C++ test: the noexcept operator, noexcept in function types
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=c++17
#include "tests/c/rt.h"

#define NE(...) I((int) noexcept(__VA_ARGS__))

int f();
int g() noexcept;
int h() throw();
int c0() noexcept(false);
struct S {
  S();
  S(const S&) noexcept;
  ~S();
  int m() noexcept;
  int n();
  S& operator=(const S&);
  operator int() noexcept;
};
struct T {
  T() noexcept(false);
};
struct Ud {
  Ud() = default;
};
struct V {
  T t;
};
struct W {
  int i = f();
};
struct Dt {
  ~Dt() noexcept(false);
};
struct Dm {
  Dt d;
};
struct Vb {
  virtual void v();
};
// the condition sees the parameters and the template's arguments
template <class A>
void k(A a) noexcept(noexcept(A(a)) && sizeof(a) == sizeof(int)) {}
template <class A>
struct Mem {
  void set(A a) noexcept(noexcept(A(a)));
};
struct Tc {
  Tc(const Tc&);
  int i;
};
S* s;
int* p;
int (*fp)();
int (*fn)() noexcept;
Vb* vb;

template <class A>
struct Is {
  enum { v = 0 };
};
template <class R>
struct Is<R (*)() noexcept> {
  enum { v = 1 };
};
int over(int (*)()) { return 1; }
int over(int (*)() noexcept) { return 2; }

int f() { return 1; }
int g() noexcept { return 2; }

int main() {
  NE(f());
  NE(g());
  NE(h());
  NE(c0());
  NE(1 + 2);
  NE(S());
  NE(*s);
  NE(S(*(const S*)s));
  NE(s->m());
  NE(s->n());
  NE(*s = *s);
  NE(int(*s));
  NL;
  NE(T());
  NE(Ud());
  NE(V());
  NE(W());
  NE(V(*(V*)0));
  NE(Dt());
  NE(((Dm*)0)->~Dm());
  NE(s->~S());
  NL;
  NE(k(1));
  NE(k('a'));
  NE(k(*(Tc*)0));
  NE(((Mem<int>*)0)->set(1));
  NE(((Mem<Tc>*)0)->set(*(Tc*)0));
  NE(sizeof(f()));
  NE(noexcept(f()));
  NL;
  NE(fp());
  NE(fn());
  NE(vb->v());
  NE(true ? g() : f());
  NE(p[0] = g());
  NE(dynamic_cast<Vb&>(*vb));
  NL;
  fn = g;
  fp = g;
  I(fn() + fp());
  I(Is<decltype(&f)>::v);
  I(Is<decltype(&g)>::v);
  I(over(f));
  I(over(g));
  I(__is_nothrow_constructible(int, int));
  I(__is_nothrow_constructible(S));
  I(__is_nothrow_constructible(S, const S&));
  I(__is_nothrow_constructible(V, V&&));
  I(__is_nothrow_constructible(Tc, const Tc&));
  I(__is_nothrow_assignable(S&, const S&));
  I(__is_nothrow_assignable(int&, int));
  NL;
  return 0;
}
