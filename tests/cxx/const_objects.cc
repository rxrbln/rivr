// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: constant expressions of any literal type, constexpr objects
#include "tests/c/rt.h"

constexpr double root(double x) {
  double r = x / 2;
  for (int i = 0; i < 30; i++)
    r = (r + x / r) / 2;
  return r;
}
static_assert(root(2.0) > 1.414 && root(2.0) < 1.415);

constexpr int cases(int x) {
  switch (x) {
  case 1: return 10;
  case 2: x++; [[fallthrough]];
  case 3: return x * 100;
  default: break;
  }
  return -1;
}
static_assert(cases(1) == 10 && cases(2) == 300 && cases(9) == -1);

constexpr int primes(int n) {
  bool c[100] = {};
  int k = 0;
  for (int i = 2; i < n; i++)
    if (!c[i]) {
      k++;
      for (int j = i * i; j < n; j += i)
        c[j] = true;
    }
  return k;
}
static_assert(primes(100) == 25);

constexpr int heap(int n) {
  int *p = new int[n], s = 0;
  for (int i = 0; i < n; i++)
    p[i] = i;
  for (int i = 0; i < n; i++)
    s += p[i];
  delete[] p;
  return s;
}
static_assert(heap(10) == 45);

union Num {
  char pad;
  int i;
  constexpr Num(int x) : i(x) {}
};
constexpr Num num(7);
static_assert(num.i == 7);

struct Base {
  constexpr virtual int f() const { return 1; }
};
struct Derived : Base {
  int v;
  constexpr Derived(int x) : v(x) {}
  constexpr int f() const override { return v; }
};
constexpr int of(const Base& b) { return b.f(); }
static_assert(of(Derived(7)) == 7 && of(Base()) == 1);

struct P {
  int x, y;
  constexpr P(int a, int b) : x(a), y(b) {}
  constexpr int s() const { return x + y; }
  constexpr bool operator==(const P& o) const { return x == o.x && y == o.y; }
};
constexpr P p(1, 2);
static_assert(p.x == 1 && p.s() == 3);
inline constexpr P ip{3, 4};
static_assert(ip.s() == 7);
constexpr const P& rp = p;
constexpr const int* px = &p.x;
static_assert(rp.x == 1 && *px == 1 && px == &p.x);

template <class T, int N>
struct Arr {
  T d[N];
  constexpr T operator[](int i) const { return d[i]; }
  constexpr T& operator[](int i) { return d[i]; }
  constexpr const T* end() const { return d + N; }
};
constexpr Arr<int, 5> squares() {
  Arr<int, 5> a{};
  for (int i = 0; i < 5; i++)
    a[i] = i * i;
  return a;
}
constexpr auto tab = squares();
static_assert(tab[3] == 9 && tab.end()[-1] == 16);

struct S {
  static constexpr P q{5, 6};
  static constexpr Arr<int, 5> t = squares();
};
static_assert(S::q.y == 6 && S::t[2] == 4);
template <class T>
struct ST {
  static constexpr T v{7, 8};
};
static_assert(ST<P>::v.s() == 15);

struct Name {
  const char* n;
  int v;
};
constexpr Name names[] = {{"a", 1}, {"bc", 2}};
static_assert(names[1].v == 2 && names[1].n[1] == 'c');

struct Defaults {
  int k = 3, m = k + 1;
};
constexpr Defaults dk{5};
static_assert(dk.m == 6);

// a user-provided destructor of no effect in a constant (std::optional's)
template <class T>
struct Opt {
  union Store {
    char e;
    T v;
    constexpr Store(T x) : v(x) {}
    constexpr ~Store() {}
  } st;
  bool has = true;
  constexpr Opt(T x) : st(x) {}
  constexpr const T& operator*() const { return st.v; }
};
constexpr Opt<int> opt = 3;
static_assert(*opt == 3 && opt.has);

// wraps, so no undefined behaviour
constexpr unsigned hash(const char* s) {
  unsigned x = 2166136261u;
  for (; *s; s++)
    x = (x ^ (unsigned)*s) * 16777619u;
  return x;
}
static_assert(hash("abc") == 0x1a47e90b);

// the last results that fit, and undefined ones that are no constants
constexpr int negate(int x) { return -x; }
constexpr long long rotate(unsigned long long x, int n) { return x << n | x >> (64 - n); }
static_assert(negate(2147483647) - 1 < -2147483647 && rotate(3, 1) == 6 && (rotate(3, 63) & 3) == 1);
static_assert((1 || 2147483647 + 1) && (unsigned)-1 + 1 == 0);
template <int N, int = N + 1>
constexpr int fits(int) { return 1; }
template <int N>
constexpr int fits(long) { return 0; }
template <int N, int = 1 << N>
constexpr int shifts(int) { return 1; }
template <int N>
constexpr int shifts(long) { return 0; }
template <int N, int = negate(N)>
constexpr int negates(int) { return 1; }
template <int N>
constexpr int negates(long) { return 0; }
static_assert(fits<2147483646>(0) && !fits<2147483647>(0) && shifts<30>(0) && !shifts<32>(0));
static_assert(negates<-2147483647>(0) && !negates<-2147483647 - 1>(0));

template <int... I>
constexpr int total() {
  constexpr int v[] = {I...};
  int s = 0;
  for (int x : v)
    s += x;
  return s;
}
static_assert(total<1, 2, 3>() == 6);

// not constant for every argument, and no error where it is not asked to be
constexpr int third(int n) {
  int a[3] = {1, 2, 3};
  return a[n];
}
template <int N>
constexpr bool inRange = requires { typename Arr<int, third(N)>; };
static_assert(inRange<2> && !inRange<3>);

#ifndef __powerpc__
// arguments of `...` that the function does not read
// (the targets whose functions with '...' can be defined)
#if defined(__x86_64__) || defined(__aarch64__) || defined(__i386__)
constexpr int dots(int x, ...) { return x; }
static_assert(dots(3, 2.5) == 3 && dots(4) == 4);
#endif
#endif

int main() {
  constexpr P l(8, 9);
  static_assert(l.s() == 17 && l == P(8, 9));
  static constexpr P sl{1, 1};
  static_assert(sl.s() == 2);
  constexpr double r = root(9.0);
  static_assert(r == 3.0);
  constexpr auto twice = [](int x) { return x * 2; };
  static_assert(twice(4) == 8);
  int z[l.x], q = 3;
  I((int)(sizeof z / sizeof *z));
  I(tab[2]);
  I(ip.x + rp.y);
  I(num.i + *opt);
  I(names[1].n[0]);
  I((int)r + twice(q));
  I(of(Derived(q)));
  if constexpr (l.x == 8)
    I(sl.s());
  NL;
}
