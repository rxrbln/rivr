// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// returns in a constructor from a switch and a handler: its members are not destroyed
extern "C" int printf(const char*, ...);
struct V {
  int k;
  V(int x) : k(x) {}
  ~V() { printf("-%d ", k); }
};
struct T {
  V v;
  int n = 0;
  T(int k) : v(k) {
    switch (k) {
    case 1: n = 5; return;
    default: n = 6;
    }
    try {
      if (k == 2)
        return;
      if (k == 3)
        throw k;
      throw 'c';
    } catch (int) {
      n = 7;
      return;
    } catch (char) {
      n = 8;
      if (k == 5)
        throw;
    }
  }
};
int main() {
  for (int i = 1; i < 6; i++)
    try {
      T t(i);
      printf("%d ", t.n);
    } catch (char c) {
      printf("%c\n", c);
    }
}
