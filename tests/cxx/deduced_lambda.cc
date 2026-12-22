// rivr C++ test: a lambda in the initializer of a variable with a deduced class template is
// one closure, another one per instance of the function around it
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

template <class F> struct ScopeExit {
  F f;
  ~ScopeExit() { f(); }
};
template <class F> ScopeExit(F) -> ScopeExit<F>;
template <class F, class G> struct Two {
  F f;
  G g;
};
template <class F, class G> Two(F, G) -> Two<F, G>;

template <class T> int size(T) {
  auto l = [](T x) { return (int)sizeof x; };
  return l(T());
}

template <class T> T triple(T v) {
  Two t{[&] { return v; }, [=] { return v + v; }};
  return t.f() + t.g();
}

struct Count {
  int n = 0;
  void add(int k) { n += k; }
  int run() {
    static int k = 2;
    {
      ScopeExit end{[&] { add(k); }};
      n = 40;
    }
    return n;
  }
};

int main() {
  int n = 0;
  {
    ScopeExit end{[&] { n++; }};
  }
  puti(n);
  puti(Count().run());
  Two t{[](int x) { return size((char)1) + size(1) * 10 + x; }, [] { return 7; }};
  puti(t.f(100));
  puti(t.g());
  puti(triple(1));
  puti((int)(triple(2.5) * 2));
  putstr("\n");
  return 0;
}
