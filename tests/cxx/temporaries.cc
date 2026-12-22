// the temporaries of a condition or an arm live to the end of the full expression,
// those of a statement in ({ }) to its end
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct T {
  int v;
  T(int a) : v(a) { putstr("C"), I(v); }
  ~T() { putstr("D"), I(v); }
  int val() const { return v; }
};
int p(int x) {
  putstr("p"), I(x);
  return x;
}
int main() {
  for (int c = 0; c < 3; c++) {
    int x = (c ? T(1).val() : 2) + p(3);
    x += (c & 1 ? T(4).val() : c & 2 ? T(5).val() : 0) ^ p(6);
    x += c && T(7).val();
    if (T(c).val() && p(c))
      I(x);
    if (T(c).val() || p(8))
      I(x);
    if (!(T(c).val() && p(c)))
      I(x);
    x = T(c).val() ? T(9).val() : T(10).val();
    I(x);
    NL;
  }
  for (int i = 0; T(i).val() < 2 && p(i + 1); i++)
    I(i);
  int y = ({
    T(5).val();
    p(1);
    if (p(0))
      T(11).val();
    T(6).val();
  }) + p(2);
  I(y);
  NL;
}
