// a try without a matching handler still runs the cleanups around it
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char*, ...);
struct T {
  int v;
  T(int a) : v(a) { printf("C%d ", v); }
  ~T() { printf("D%d ", v); }
};
void one() {
  T o(1);
  try {
    throw 1L;
  } catch (int) {
  }
}
void two(int n) {
  T o(2);
  try {
    T p(3);
    try {
      T q(4);
      if (n == 1)
        throw 1;
      if (n == 2)
        throw 2L;
      throw 'c';
    } catch (int e) {
      printf("i%d ", e);
    }
  } catch (long e) {
    printf("l%ld ", e);
  }
}
int main() {
  try {
    one();
  } catch (long) {
    printf("c\n");
  }
  for (int n = 1; n < 4; n++)
    try {
      two(n);
    } catch (...) {
      printf("other");
    }
  printf("\n");
}
