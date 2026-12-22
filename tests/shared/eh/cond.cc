// a throw expression as an operand of ?:
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char*, ...);

struct S {
  int v;
  S(int x) : v(x) {}
  ~S() { printf("~%d ", v); }
};
int g = 3;
int a(int x) { return x ? throw x : 5; }
int& b(int x) { return x > 0 ? g : throw 1; }
S c(int x) { return x ? S(x) : throw S(8); }

int main() {
  try {
    printf("%d ", a(0));
    b(1) = 7;
    printf("%d ", g);
    printf("%d ", c(2).v);
    printf("%d ", a(9));
  } catch (int e) {
    printf("caught %d\n", e);
  }
  try {
    c(0);
  } catch (const S& s) {
    printf("caught %d\n", s.v);
  }
  return 0;
}
