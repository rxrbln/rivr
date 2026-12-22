// temporaries of one arm are destroyed when the rest of the expression throws
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char*, ...);
struct T {
  int v;
  T(int a) : v(a) { printf("C%d ", v); }
  ~T() { printf("D%d ", v); }
  int val() const { return v; }
};
__attribute__((noinline)) int may(int x) {
  if (x > 8)
    throw x;
  return x;
}
int a(int c) { return (c & 1) && T(may(c)).val(); }
int b(int c) { return (c && T(c).val()) && may(c + 8); }
int c(int c) { return may(c && T(c).val() ? 8 : 9); }
int d(int c) { return (c ? T(c).val() : 9) + may(c + 7); }
int e(int c) { return (c & 1 ? T(may(c + 2)).val() : c & 2 ? T(4).val() : 9) + may(c + 6); }
int f(int c) {
  if (c && T(may(c)).val() && may(c + 7))
    return 1;
  return 0;
}
// a temporary the exception kept from being made
int g(int c) {
  return ({
    int y = 1;
    try {
      y = T(may(c * 8)).val();
    } catch (int e) {
      y = e;
    }
    y;
  });
}
int main() {
  int (*fs[])(int) = {a, b, c, d, e, f, g};
  for (auto f : fs) {
    for (int i = 0; i < 4; i++)
      try {
        printf("=%d ", f(i));
      } catch (int e) {
        printf("i%d ", e);
      }
    printf("\n");
  }
}
