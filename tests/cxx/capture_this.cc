// [*this] holds a copy, T(x) in sizeof and class arguments of '...'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct T {
  int k;
  T(int x) : k(x) {}
  T(const T& o) : k(o.k + 100) {}
  ~T() { putstr("~"); }
};
struct L {
  T t{1};
  int v = 3;
  int w() const { return v * 2; }
  int inc() { return ++v; }
  auto f() {
    return [*this] { return v + w(); };
  }
  auto g() {
    return [=, *this]() mutable { return inc() + t.k; };
  }
  auto h() const {
    return [*this] {
      auto q = [this] { return v + t.k; };
      return q();
    };
  }
  auto i() {
    return [*this](auto x) { return x + this->v; };
  }
};
template <int N>
struct Z {
  char c[N];
  Z(int = 0) {}
};
int sum(int n, ...) {
  __builtin_va_list ap;
  __builtin_va_start(ap, n);
  T* t = __builtin_va_arg(ap, T*);
  int r = t->k + __builtin_va_arg(ap, int);
  __builtin_va_end(ap);
  return r;
}

int main() {
  L l;
  auto a = l.f();
  auto b = l.g();
  auto c = l.h();
  auto d = l.i();
  l.v = 9, l.t.k = 50;
  I(a()), I(b()), I(b()), I(c()), I(d(7));
  T t(1);
  int r = sum(1, t, 5), s = sum(1, T(3), 6);
  I(r), I(s);
  int x = 3, y = 0;
  I(sizeof(Z<3>(1))), I(sizeof(Z<4>{})), I(sizeof(int (*)(int)) == sizeof(void*)), I(sizeof(char (&)[7]));
  I(sizeof(Z<5>(Z<5>(2)))), I(sizeof(short(x))), I((char(x)) + (int(3)));
  x ? y : y = 4;
  I(y);
  putstr("\n");
}
