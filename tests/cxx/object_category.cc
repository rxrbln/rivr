// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// [over.match.funcs]: the object's value category and qualifiers with operators; references to
// volatile; result types completed by a definition
#include "tests/c/rt.h"

template <class... A>
void show(A... a) {
  (I(a), ...);
  NL;
}

namespace t_refqual {
struct ic {
  template <class H, class... A>
  int operator()(H&&, A&&...) const& { return 1; }
  template <class H, class... A>
  int operator()(H&&, A&&...) && { return 2; }
  int f() const& { return 1; }
  int f() && { return 2; }
  template <class T>
  int g(T) const& { return 1; }
  template <class T>
  int g(T) && { return 2; }
  template <class T>
  int k(T) & { return 3; }
  template <class T>
  int k(T) const& { return 1; }
  template <class T>
  int k(T) && { return 2; }
};
template <class Ix, class T, class... A>
int init(Ix&& i, T&& t, A&&... a) { return static_cast<Ix&&>(i)(static_cast<T&&>(t), static_cast<A&&>(a)...); }
template <class Ix>
auto init2(Ix&& i) -> decltype(static_cast<Ix&&>(i)(1)) { return static_cast<Ix&&>(i)(1); }
template <class Ix>
int init3(Ix i) { return static_cast<Ix&&>(i)(1); }
template <class T>
T&& mv(T& t) { return static_cast<T&&>(t); }
struct holder {
  ic i;
  int run() { return static_cast<ic&&>(i)(1); }
  int run2() && { return static_cast<holder&&>(*this).i(1); }
};
int run() {
  ic a;
  const ic c{};
  holder h;
  show(a(1), ic()(1), mv(a)(1), init(a, 1), init(ic(), 1), init(mv(a), 1, 2), init2(ic()), init2(a), init3(a), h.run(), holder().run2(), mv(a).g(1), a.k(1), c.k(1), mv(a).k(1));
  show(mv(a).f(), a.f(), init(c, 1));
  return 0;
}
struct as {
  int v;
  as& operator=(int a) & {
    v = a;
    return *this;
  }
  void operator=(int a) && {
    v = a + 100;
    r = v;
  }
  int operator[](int) & { return 1; }
  int operator[](int) && { return 2; }
  int operator[](int) const& { return 3; }
  int* operator->() && { return &r; }
  static int r;
  int operator()(int) volatile { return 7; }
  int operator()(int) { return 8; }
};
int as::r;
int t2() {
  as a{1};
  a = 2;
  as{} = 5;
  const as c{3};
  volatile as v{};
  return a.v + as::r + a[0] * 1000 + as{}[0] * 10000 + c[0] * 100000 + v(1) * 1000000 + a(1) * 10000000;
}
struct pr {
  ~pr() { show(t2()); }
} ppr;

}  // namespace t_refqual

namespace t_nsref {
int reg = 1;
volatile int& vr = reg;
const volatile int& cvr = reg;
char32_t cc = U'x';
char32_t& cr = cc;
int f(char32_t&) { return 1; }
int f(unsigned&) { return 2; }
int g(volatile int&) { return 3; }
int g(int&) { return 4; }
wchar_t (&wa)[2] = *new wchar_t[1][2];
extern const char (&ex)[4];
const char (&ex)[4] = "abc";
const long& lt = 7;
const double& dt = 3;
template <int R>
class ch {
  unsigned ks[8];
  int p() { return sizeof(ch::ks); }

public:
  static constexpr int size = sizeof(ch::ks);
  static constexpr int one = sizeof(ch::ks[0]);
  int q() { return p(); }
};
auto& av = vr;
const auto& ac = cc;
auto&& ar = cr;
int z1 = g(av) * 10 + (f(ar) == 1) + (__is_same(decltype(ac), const char32_t&));
struct Z {
  ~Z() { show(z1); }
} zz;
int run() {
  int s = 0;
  for (int i = 0; i < 3; i++)
    s += vr;
  show(s, cvr, f(cr), g(vr), (int)(sizeof(wa) / sizeof(wchar_t)), ex[2], (int)lt, (int)dt, ch<3>::size + ch<3>::one + ch<3>().q());
  return 0;
}

}  // namespace t_nsref

namespace t_retcomp {
template <class T>
struct st {
  T a;
  int p;
  st(T x) : a(x), p(1) {}
  st(const st& o) : a(o.a), p(o.p + 1) {}
  ~st() {}
};
template <class T>
struct ag {
  T a, b;
};
struct pool {
  st<int>* q;
  ag<char>* r;
  st<int> get() { return *q; }
  ag<char> two() const { return *r; }
  st<long> none();
};
ag<short> later(ag<short>* p) { return *p; }
int use(pool& p) {
  ag<char> t = p.two();
  return p.get().p * 10 + p.get().a + t.a * 1000 + t.b;
}
int run() {
  st<int> s(5);
  ag<char> a{1, 2};
  pool p{&s, &a};
  ag<short> l{7, 8};
  show(use(p), later(&l).b);
  return 0;
}

}  // namespace t_retcomp

namespace t_fnptrdecl {
template <class T>
inline T fr() {
  T (*dummy)() = 0;
  (void)dummy;
  return dummy();
}
template <class T>
T* fq(T* q) {
  T(*p) = q;
  T(&r) = *p;
  return &r;
}
struct S {
  int a;
};
int run(int c = 1) {
  int x = 3;
  if (c > 5) {
    fr<void>();
    fr<S>();
    fr<S&>();
    fr<int>();
  }
  return *fq(&x) - 3;
}

}  // namespace t_fnptrdecl

namespace t_ptrbrace {
struct sp {
  const unsigned char* p;
  unsigned long n;
  constexpr sp(const unsigned char* a, unsigned long b) : p(a), n(b) {}
};
struct ag {
  int a, b;
};
struct cs {
  const char* nm;
  unsigned long (*next)(sp);
  int (*agg)(ag, int);
  int (*ref)(const ag&);
};
unsigned long nx(sp s) { return s.n; }
int g(ag a, int c) { return a.a * a.b + c; }
int r(const ag& a) { return a.a - a.b; }
int run() {
  cs c = {"x", nx, g, r};
  const cs& d = c;
  const unsigned char k[3] = {};
  return d.next({k, static_cast<unsigned long>(3)}) + c.agg({2, 3}, 1) + (*c.ref)({9, 4}) - 15 + r({1, 1});
}

}  // namespace t_ptrbrace

int main() {
  I(t_refqual::run());
  I(t_nsref::run());
  I(t_retcomp::run());
  I(t_fnptrdecl::run());
  I(t_ptrbrace::run());
  NL;
}
