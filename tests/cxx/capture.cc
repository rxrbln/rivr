// rivr C++ test: implicit captures are variables of the function around the lambda, not of the
// caller whose use defines that function
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct P {
  int *t, i;
  int next() {
    auto f = [&]() -> int { return t[i] == 5 ? t[++i] : 0; };
    int r = f();
    return r * 10 + i;
  }
  int nested() {
    int y = 3;
    auto f = [&] {
      int z = 4;
      auto g = [&] { return i * 100 + y * 10 + z; };
      return g();
    };
    return f();
  }
};
template <class... A> int sum(A... a) {
  auto f = [&] {
    auto g = [=] { return (a + ... + 0); };
    return g();
  };
  return f();
}

int main() {
  int t[] = {5, 6, 0}, i = 9, y = 7, z = 8, f = 1, g = 2, pair[2] = {1, 2};
  P p{t, 0};
  puti(p.next());
  puti(p.nested());
  auto h = [=] {
    P q{nullptr, 5};
    return q.nested() + i + y + z + f + g;
  };
  puti(h());
  puti(sum(1, 2, 3));
  auto [u, v] = pair;
  auto k = [&] { return u * 10 + v; };
  puti(k());
  putstr("\n");
}
