// a jump from a try to a label leaves its scopes
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char*, ...);
#define NOINLINE __attribute__((noinline))
struct T {
  int v;
  T(int a) : v(a) { printf("C%d ", v); }
  ~T() { printf("D%d ", v); }
};
NOINLINE int may(int x) {
  if (x % 5 == 3)
    throw x;
  return x;
}
int out(int n) {
  int r = 0;
  {
    T a(n);
    try {
      if (n == 1)
        goto out;
      r += may(n);
      if (n == 2)
        goto in;
    } catch (int e) {
      r += e;
      goto out;
    }
  in:
    r += may(n + 1);
  }
out:
  r += 100;
  return r + may(n + 2);
}
int again(int n) {
  int k = 0;
again:
  try {
    T a(k);
    k++;
    if (k < n)
      goto again;
    may(k);
  } catch (int e) {
    if (e < 10) {
      k += 5;
      goto again;
    }
    return e;
  }
  return k;
}
int main() {
  int (*fs[])(int) = {out, again};
  for (auto f : fs) {
    for (int i = 0; i < 6; i++)
      try {
        printf("=%d ", f(i));
      } catch (int e) {
        printf("i%d ", e);
      }
    printf("\n");
  }
}
