// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// Class template argument deduction: the constructors and guides as candidates of one overload resolution
#include <initializer_list>
#include "tests/c/rt.h"

template <class... T>
void out(T... v) {
  (puti(v), ...);
  NL;
}

template <class T, class U>
constexpr bool same = false;
template <class T>
constexpr bool same<T, T> = true;

template <class T>
struct Vec {
  using value_type = T;
  typedef const T& cref;
  int how;
  Vec(int n, cref v) : how(1) {}
  Vec(value_type* p) : how(2) {}
  Vec(std::initializer_list<value_type> l) : how(3 + (int)l.size() * 10) {}
  template <class It>
  Vec(It b, It e, char) : how(4) {}
};
template <class It>
Vec(It, It, char) -> Vec<decltype(*It() + 0)>;

template <class T, class U = int>
struct Two {
  int how;
  Two(T, U = 0) : how(1) {}
  Two(T*, char) : how(2) {}
};
Two(short) -> Two<long>;  // over the constructor

template <class T>
struct Agg {
  static int s;
  T a;
  int b;
};
struct Derived : Agg<char> {};

template <class T = double>
struct Def {
  T t;
};

template <class... Fs>
struct Over : Fs... {
  using Fs::operator()...;
};
template <class... Fs>
Over(Fs...) -> Over<Fs...>;

template <class T>
struct Sig;
template <class R, class C, class... A>
struct Sig<R (C::*)(A...) const> {
  using type = R(A...);
};
template <class S>
struct Fun;
template <class R, class... A>
struct Fun<R(A...)> {
  int n = sizeof...(A);
  template <class F>
  Fun(F) {}
};
template <class F, class S = typename Sig<decltype(&F::operator())>::type>
Fun(F) -> Fun<S>;

template <class T>
struct Big {
  T t;
  explicit Big(T t) : t(t) {}
};
template <class T>
  requires(sizeof(T) > 4)
Big(T) -> Big<char>;

int main() {
  Vec a{1, 2, 3}, c{a}, f = a;
  Vec b(3, 1.5), e = {1.0, 2.0};
  Vec d{a, a};
  int arr[2] = {};
  Vec g(arr), h(arr, arr + 2, 'x');
  out(same<decltype(a), Vec<int>>, same<decltype(b), Vec<double>>, same<decltype(c), Vec<int>>,
      same<decltype(d), Vec<Vec<int>>>, same<decltype(e), Vec<double>>, same<decltype(f), Vec<int>>);
  out(same<decltype(g), Vec<int>>, same<decltype(h), Vec<int>>, a.how, b.how, d.how, e.how,
      g.how, h.how);

  Two t(3.0);
  Two t1((short)1);
  Two t2(arr, 'x');
  Two t3(1, 2L);
  out(same<decltype(t), Two<double, int>>, same<decltype(t1), Two<long, int>>,
      same<decltype(t2), Two<int, int>>, same<decltype(t3), Two<int, long>>, t.how, t2.how);

  Agg p{1.5f, 2}, r{p};
  Agg q = {'c', 3};
  Derived dd;
  Agg s = dd;
  Def u;
  Def v{3};
  out(same<decltype(p), Agg<float>>, same<decltype(q), Agg<char>>, same<decltype(r), Agg<float>>,
      same<decltype(s), Agg<char>>, same<decltype(u), Def<double>>, same<decltype(v), Def<int>>);

  Over o{[](int) { return 1; }, [](double) { return 2; }};
  Fun fn = [](int x, char) { return x + 1.0; };
  Big b1(1);
  Big b2(1.0);
  out(o(1), o(1.0), same<decltype(fn), Fun<double(int, char)>>, same<decltype(new Agg{2L, 1}), Agg<long>*>,
      same<decltype(b1), Big<int>>, same<decltype(b2), Big<char>>);
}
