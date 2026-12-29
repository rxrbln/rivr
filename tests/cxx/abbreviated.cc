// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// abbreviated function templates: parameters with auto, with and without constraints
#include "tests/c/rt.h"

template <class T, class U>
concept Same = __is_same(T, U);
template <class T>
concept Small = sizeof(T) < 4;
namespace n {
template <class T>
concept Any = true;
template <class T, class U>
concept AnySame = Any<T> && __is_same(T, U);
}

enum class E : unsigned char { A = 1, B = 5 };
constexpr unsigned bit(auto e) { return 1u << static_cast<unsigned>(e); }
constexpr unsigned mask = bit(E::A) | bit(E::B);

auto sum(auto... xs) { return (xs + ... + 0); }
template <class R>
R conv(const auto& x) { return static_cast<R>(x); }
unsigned long sizes(auto a, auto* p, auto&& r) { return sizeof(a) * 100 + sizeof(*p) * 10 + sizeof(r); }
const char* kind(Small auto) { return "small"; }
const char* kind(auto) { return "any"; }
int exact(n::AnySame<long> auto x) { return (int)x + 1; }
int exact(n::Any auto x) { return (int)x + 2; }
bool ref(auto&& x) { return __is_lvalue_reference(decltype(x)); }

struct S {
  int v;
  explicit constexpr S(auto x) : v((int)x) {}
  S& operator=(auto x) {
    v = (int)x * 2;
    return *this;
  }
  int operator()(auto a, auto b) const { return v + a * b; }
  static int twice(auto x) { return (int)(x + x); }
  int later(auto x, int k = 3);
  friend int peek(const S& s, auto k) { return s.v + k; }
};
int S::later(auto x, int k) { return v + (int)sizeof(x) * k; }

template <class T>
struct G {
  T t;
  T add(auto x) { return t + (T)x; }
  T out(auto x);
  auto map(auto f) const { return G<decltype(f(t))>{f(t)}; }
};
template <class T>
T G<T>::out(auto x) { return t - (T)x; }

template <class T, int N>
concept Big = sizeof(T) >= N;
template <class T, class U, unsigned N>
concept Both = sizeof(T) + sizeof(U) >= N;
struct Holds {
  int v;
  Holds(Big<4> auto x) : v((int)x) {}
};
int big(Big<4> auto x) { return (int)x; }
int big(...) { return -1; }
template <Both<int, 8> T>
int both(T) { return 2; }
int both(...) { return 1; }

// attributes of parameters
struct Unused {
  int v;
  Unused([[maybe_unused]] auto x) : v(3) {}
};
template <class T>
int attr1([[maybe_unused]] T x) { return sizeof(T) == sizeof(char); }
int attr2([[maybe_unused]] const auto& x, int y [[maybe_unused]] = 2) { return y + 3; }
int attr3(auto* x [[maybe_unused]], int y [[maybe_unused]][2]) { return sizeof(*x) + y[1]; }
int attr4([[maybe_unused]] auto... x) { return sizeof...(x); }
int attr5(__attribute__((unused)) auto x) { return 7; }

int decl(auto x);
int decl(auto x) { return (int)x + 7; }

int main() {
  short s = 1;
  long l = 4;
  int i = 9;
  I(mask), I(sum(1, 2, 3)), I(sum()), NL;
  I(conv<int>(3.7)), I(sizes(s, &i, 'c')), NL;
  putstr(kind(s)), putstr(kind(l)), I(exact(l)), I(exact(2)), I(exact(s)), NL;
  I(ref(i)), I(ref(3)), NL;
  S a(4.5);
  I(a.v), I(a(2, 3)), I(S::twice(1.5)), I(a.later('c')), I(peek(a, 'a')), NL;
  a = 2.5;
  I(a.v), NL;
  G<int> g{10};
  G<double> h{1.5};
  I(g.add(2.9)), I(g.out('\1')), I(100 * (h.add(1))), I(100 * (h.out(l))), NL;
  I(100 * (g.map([](int x) { return x / 4.0; }).t)), I(h.map([](auto x) { return (int)x; }).t), NL;
  I(decl(1)), I(decl(2.5)), NL;
  auto big = [](Same<int> auto a, const Small auto& b) { return a + b; };
  I(big(1, s)), NL;
  I(Holds(5).v), I(::big(3)), I(::big('a')), I(both(1)), I(both('a')), NL;
  int two[2] = {8, 9};
  I(Unused(1).v), I(attr1('c')), I(attr2(1)), I(attr3("c", two)), I(attr4(1, 2, 3)), I(attr5(1));
  I([](auto x [[maybe_unused]]) { return 8; }(1)), NL;
}
