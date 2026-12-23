// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// __extension__ before any declaration
#include "../c/rt.h"

__extension__ template <typename T>
using Ptr = T *;
__extension__ template <int N>
struct Vals {
  __extension__ typedef long long ll;
  __extension__ template <typename T>
  T first(T a) { return a + (T)x[0]; }
  __extension__ static_assert(N > 0, "size");
  __extension__ ll x[N];
};
__extension__ static_assert(sizeof(Vals<2>) == 16, "layout");
__extension__ extern "C" int plain(void);
int plain(void) { return 7; }

int main() {
  __extension__ using V = Vals<3>;
  V v = {{4, 5, 6}};
  Ptr<V> p = &v;
  __extension__ int n = __extension__ plain();
  I(p->first(n)), I(p->x[2]), NL;
  return 0;
}
