// values defined in a block that throws do not reach its landing pad
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char*, ...);
#define NOINLINE __attribute__((noinline))
struct T {
  int v;
  T(int a) : v(a) { printf("C%d ", v); }
  ~T() { printf("D%d ", v); }
};
struct X {
  T a, b;
  X(int i) : a(i), b(i + 1) {
    if (i == 7)
      throw 3;
  }
};
int *gp, a[8] = {1, 2, 3, 4, 5, 6, 7, 8};
NOINLINE int may(int x) {
  ++*gp;
  if (x > 3)
    throw x;
  return x;
}
// a value over a try in the same expression
NOINLINE int over(int n) {
  int r = a[n] * 3;
  return r + ({
           int y = 1;
           try {
             y = may(n);
           } catch (int e) {
             y = e * 10;
           }
           y;
         });
}
// x escapes in the try and is read in the handler
NOINLINE int escape(int n) {
  int x = n, r = 0, z = 0;
  try {
    gp = &x;
    may(n);
    may(n + 1);
  } catch (int e) {
    r = x * 10 + e;
    x = 1;
    may(0);
    r += x * 1000;
  }
  gp = &z;
  return r + x;
}
// the entry block is split before the try
NOINLINE int split(double d) {
  unsigned long u = (unsigned long)d;
  int r = a[u & 7];
  try {
    r += may((int)(d * 1.5)) + a[2];
  } catch (int e) {
    r += e * 1.5 + a[2];
  }
  return r;
}
int main() {
  int z = 0;
  gp = &z;
  try {
    X x(7);
  } catch (int) {
    printf("c\n");
  }
  for (int n = 1; n < 6; n++) {
    int o = over(n);
    gp = &z;
    printf("%d ", o);
    int e = escape(n);
    gp = &z;
    printf("%d ", e);
    printf("%d ", split(n));
    printf("%d\n", z);
  }
}
