// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: calls evaluated at compile time keep the effects of their operands
// flags: -std=c++17
#include "tests/c/rt.h"

int n;
int eff() { return ++n; }
constexpr int second(int, int b) { return b; }
struct P {
  int a, b;
  constexpr int get() const { return b; }
};
struct C {
  static int stat;
  enum { En = 6 };
  constexpr C() {}
  static constexpr int four() { return 4; }
  static int& ref() { return stat; }
  constexpr int five() const { return 5; }
};
int C::stat = 3;
C make() {
  n += 10;
  return C();
}
constexpr int len(const char* s) { return __builtin_strlen(s); }
constexpr const char tab[] = {'a', 'b', 0, 'c'};

int main() {
  int i = 0;
  I(second(i++, 3));
  I(second(eff(), 4));
  I(second(second(i++, 1), 5));
  I((P{i++, 7}.get()));
  I(i * 10 + n);
  NL;
  I(make().four());
  I(make().five());
  I(make().stat);
  I(make().En);
  make().ref() = 8;
  I(C::stat);
  I(n);
  NL;
  C a[3], *p = a;
  I((p++)->five());
  I(a[i = 1].five());
  I((i++, a[0]).five());
  I((p - a) * 10 + i);
  NL;
  static_assert(second(1, 2) == 2 && len("") == 0);
  static_assert(len("ab\0cd") == 2 && len("ab\0cd" + 1) == 1 && len(tab) == 2);
}
