// rivr C++ test: ranking of conversion sequences in overload resolution, copy
// initialization, braced lists and their deduction
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct B {
  int b;
};
struct D : B {
  int d;
};
struct DD : D {};
struct Cv {
  Cv(const B&) {}
  Cv(int) {}
};

int base(B*) { return 1; }
int base(void*) { return 2; }
int near(B*) { return 1; }
int near(D*) { return 2; }
int nearRef(const D&) { return 2; }
int nearRef(const B&) { return 1; }
int boolean(void*) { return 1; }
int boolean(bool) { return 2; }
int std_(const B&) { return 1; }
int std_(Cv) { return 2; }
// by the size of the result: not every target defines functions with '...'
char (&user(Cv))[1];
char (&user(...))[2];
int ref(const int&) { return 1; }
int ref(int&&) { return 2; }
int cv(int*) { return 1; }
int cv(const int*) { return 2; }
int lv(int&) { return 1; }
int lv(const int&) { return 2; }
int prom(char) { return 1; }
int prom(int) { return 2; }
int prom(unsigned) { return 3; }
int prom(long long) { return 4; }
int prom(double) { return 5; }
int two(int, double) { return 1; }
int two(long, int) { return 2; }

enum E { a,
         b };
enum U : unsigned { u1 };
enum L { l1 = 1ll << 40 };
enum C1 : char { c1 };
int under(int) { return 1; }
int under(char) { return 2; }

struct Ex {
  int k;
  explicit Ex(int) : k(1) {}
  Ex(double) : k(2) {}
};
int arg(Ex e) { return e.k; }
Ex ret() { return 1; }
struct Ec {
  explicit Ec(int) {}
};
char (&only(Ec))[1];
char (&only(...))[2];

namespace std {
template <class T>
class initializer_list {
  const T* p;
  decltype(sizeof(0)) n;

public:
  constexpr initializer_list() : p(nullptr), n(0) {}
  constexpr initializer_list(const T* a, decltype(sizeof(0)) b) : p(a), n(b) {}
  constexpr decltype(sizeof(0)) size() const { return n; }
  constexpr const T* begin() const { return p; }
  constexpr const T* end() const { return p + n; }
};
}  // namespace std

template <class T>
int list(std::initializer_list<T> l) {
  return (int)(l.size() * 10 + sizeof(T));
}
template <class T>
int nested(std::initializer_list<std::initializer_list<T>> l) {
  return (int)(l.size() * 100 + l.begin()->size() * 10 + sizeof(T));
}
template <class T, unsigned N>
int array(const T (&x)[N]) {
  return (int)(N * 10 + x[N - 1]);
}
template <class T>
int plain(T, B x) {
  return x.b + (int)sizeof(T);
}

int main() {
  D d;
  DD dd;
  int i = 0;
  short s = 1;
  const int ci = 2;
  E e = a;
  I(base(&d));
  I(near(&dd));
  I(nearRef(dd));
  I(boolean(&i));
  I(std_(d));
  I(sizeof(user(3)));
  NL;
  I(ref(1));
  I(ref(i));
  I(cv(&i));
  I(cv(&ci));
  I(lv(i));
  I(lv(ci));
  NL;
  I(prom(s));
  I(prom('a'));
  I(prom(true));
  I(prom(1.5f));
  I(prom(e));
  I(prom(u1));
  I(prom(+e));
  I(under(c1));
  I(two(1, 2.0));
  NL;
  Ex x = 1;
  Ex y(1);
  Ex z{1};
  static Ex w = 1;
  I(x.k);
  I(y.k);
  I(z.k);
  I(w.k);
  I(arg(1));
  I(ret().k);
  I(sizeof(only(1)));
  NL;
  I(list({1, 2, 3}));
  I(list({'a', 'b'}));
  I(nested({{1LL, 2LL}, {3LL}}));
  I(array({4, 5, 6}));
  I(plain('c', {7}));
  NL;
}
