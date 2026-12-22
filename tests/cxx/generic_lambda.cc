// rivr C++ test: generic lambdas (packs, default arguments, template parameters, references)
// and member pointers as parameters
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

static void put(int v) { puti(v); }
static void put(const char* s) { putstr(s); }

template <class F, class... A> static auto call(F f, A... a) { return f(a...); }

struct Point {
  int b;
  int add(int x) { return x + b; }
  int mul(int x) const { return x * b; }
};
static int apply(int (Point::*p)(int), Point& o) { return (o.*p)(3); }
static int apply(int (Point::*p)(int) const, const Point* o) { return (o->*p)(3); }
static int member(int Point::*p, Point& o) { return o.*p; }

int main() {
  auto each = [](auto first, auto... rest) {
    put(first);
    (put(rest), ...);
    return (int)sizeof...(rest);
  };
  puti(each(1, 2, "three "));
  puti(each(4));

  auto sum = [](auto x, int y = 3) { return x + y; };
  puti(sum(4, 5));
  puti(sum(4));
  auto mixed = []<class T>(T x, auto y, int z) { return x + y + z; };
  puti(mixed(1, 2, 3));
  auto length = []<class T, int N>(T(&)[N]) { return N; };
  int five[5];
  puti(length(five));

  int v = 1;
  auto refs = [](auto& x, const auto& y, auto&& z, auto* w) {
    x += y;
    puti(x + z + *w);
  };
  refs(v, 2, 3, &v);
  auto all = [&](auto&&... xs) { return (v + ... + xs); };
  puti(all());
  puti(all(1, 2));
  puti(call(all, 1, 2, 3));

  int n = 0;
  auto count = [n](auto x) mutable { return n += x; };
  count(2);
  puti(count(3));
  auto real = [](auto x) -> double { return x; };
  puti((int)(real(3) * 1.5));

  Point p{4};
  int (Point::*local)(int) = &Point::add;
  auto deduced = &Point::add;
  puti(apply(&Point::add, p));
  puti(apply(&Point::mul, &p));
  puti(member(&Point::b, p));
  puti((p.*local)(1));
  puti((p.*deduced)(2));
  return 0;
}
