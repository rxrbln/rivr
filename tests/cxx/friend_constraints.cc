// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// [class.access]/6: constraints of a class's friends and members name its private members
#include "tests/c/rt.h"

template <class T>
concept eq = requires(const T& a) { a == a; };
template <class V>
struct fv {
  template <bool C>
  struct it {
  private:
    using I = V*;
    I p;
    static constexpr bool ok = true;

  public:
    it(I q) : p(q) {}
    friend constexpr bool operator==(const it& a, const it& b)
      requires eq<I>
    { return a.p == b.p; }
    friend int get(const it& a)
      requires(it::ok)
    { return *a.p; }
    template <class T>
    friend int add(const it& a, T b)
      requires eq<I> && eq<T>
    { return *a.p + b; }
    int mem() const
      requires eq<I>
    { return *p; }
    template <class T>
    int mt(T x) const
      requires eq<I>
    { return *p * x; }
    friend bool operator<(const it& a, const it& b)
      requires requires(I q) { q < q; }
    { return a.p < b.p; }
    friend I raw(const it& a) { return a.p; }
  };
};
struct pl {
private:
  using I = int;
  static int s(I x) { return x; }

public:
  friend int fr(pl, decltype(s(1)) k = s(4)) { return k; }
  template <class T>
    requires eq<I>
  friend int ft(pl, T t) { return t; }
};
int main() {
  int k[2] = {3, 4};
  fv<int>::it<true> a(k), b(k + 1);
  I(!(a == a) + (a == b) + get(b) - 4 + add(a, 2) - 5 + a.mem() - 3 + a.mt(2) - 6 + !(a < b) + *raw(b) - 4 + fr(pl()) - 4 + ft(pl(), 6) - 6);
  NL;
}
