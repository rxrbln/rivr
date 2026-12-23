// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: unary + of classes, functions, arrays and numbers
#include "tests/c/rt.h"

struct M {
  int v;
  M operator+() const { return {v + 1}; }
  M operator-() const { return {-v}; }
  int operator~() const { return ~v; }
  bool operator!() const { return !v; }
};
struct F {
  int v;
};
F operator+(F f) { return {f.v * 2}; }
struct C {
  operator int() const { return 7; }
};
enum E { three = 3 };
int twice(int i) { return i * 2; }
template <class T>
int size(T) {
  return sizeof(T);
}

int main() {
  M m{4};
  F f{5};
  I((+m).v);
  I((-m).v);
  I(~m);
  I(!m);
  I((+f).v);
  I((+(+f)).v);
  NL;
  int (*p)(int) = +[](int x) { return x + 1; };
  short s = -3;
  int arr[3] = {1, 2, 3};
  I(p(1));
  I(+C());
  I(+three);
  I(+s);
  I(size(+s));
  I(size(+'c'));
  I((+twice)(4));
  I(*+arr);
  I(size(+arr) == sizeof(int*));
  I(+1.5f * 2);
  NL;
}
