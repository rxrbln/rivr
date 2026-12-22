// inline_files.cc's header, in both of its files
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"
#include <new>

extern int made;

struct Shape {
  int v;
  static inline int count = 3;
  static constexpr int LIMIT = 40;
  Shape(int x) : v(x) { made++; }
  virtual ~Shape() {}
  virtual int area() { return v; }
  int next() { return v + ++count; }
};
struct Square : Shape {
  Square(int x) : Shape(x) {}
  int area() override { return v * v; }
};

inline Shape unit(1);  // constructed once
inline int total = 5;
struct Ended {
  const char* s;
  ~Ended() { putstr(s); }
};
inline Ended ended{"ended\n"};  // destroyed once

inline int calls(int x) {
  static int n;
  n += x;
  return n;
}
template <class T>
T sum(T a, T b) {
  static T last;
  T r = a + b + last;
  last = a;
  return r;
}
inline auto adder(int k) {
  return [k](int x) { return x + k; };
}

int other(Shape* s);
