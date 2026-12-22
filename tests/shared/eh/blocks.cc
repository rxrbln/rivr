// blocks the optimizer copies or splits keep their landing pad
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char*, ...);
#define NOINLINE __attribute__((noinline))
struct D {
  int k;
  ~D() { printf("D%d ", k); }
};
struct E {};
NOINLINE void f(int x) {
  if (x == 2)
    throw 1;
  printf("f%d ", x);
}
// unswitched on c
NOINLINE void unswitch(int n, bool c) {
  D d{7};
  for (int i = 0; i < n; i++) {
    D e{i};
    if (c)
      printf("t ");
    f(i);
    if (c)
      printf("u ");
    else
      printf("v ");
  }
}
NOINLINE int seven(int a) {
  if (a == 5)
    throw 7;
  return 0;
}
// inlined, its loop unrolled
int twice(int a) {
  for (int i = 0; i < 2; i++) {
    if (a & 8)
      throw E{};
    seven(a);
  }
  return 0;
}
NOINLINE int small(unsigned long a) {
  if (a > 4)
    throw 7;
  return (int)a;
}
// the conversion expands to several blocks
int convert(double d) {
  try {
    return small((unsigned long)d);
  } catch (int e) {
    return -e;
  }
}
int main() {
  for (int c = 0; c < 2; c++)
    try {
      unswitch(5, c);
    } catch (int) {
      printf("c\n");
    }
  for (int i = 3; i < 10; i++) {
    int k = 0;
    try {
      twice(i);
    } catch (int) {
      k = 1;
    } catch (E&) {
      k = 2;
    }
    printf("%d ", k);
  }
  printf("%d %d\n", convert(3.0), convert(9.0));
}
