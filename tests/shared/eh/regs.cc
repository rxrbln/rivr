// registers in a landing pad are not those at the end of the block that threw
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char*, ...);
#define NOINLINE __attribute__((noinline))
struct D {
  int k;
  NOINLINE ~D() { printf("D%d ", k); }
};
NOINLINE int f(D& d) {
  if (d.k > 1)
    throw d.k;
  return d.k + 5;
}
NOINLINE int g(int n) {
  int i;
  {
    D d{n};
    i = f(d);
  }
  printf("i%d ", i);
  return i * 3;
}
int main() {
  printf("%d\n", g(1));
  try {
    g(2);
  } catch (int e) {
    printf("c%d\n", e);
  }
}
