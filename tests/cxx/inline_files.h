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

// its type information, with a base, is the second file's
struct Part : Shape {
  Part(int x) : Shape(x) {}
  int area() override;
};
struct Whole : Part {
  Whole(int x) : Part(x) {}
  int area() override { return Part::area() + 1; }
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

// a class template that a member of a global's class uses
template <class T>
struct Twice {
  static constexpr int value = 2 * sizeof(T);
};
struct Pool {
  int n = 1;
  template <class T>
  int size(T) { return Twice<T>::value + n; }
  int get() {
    if constexpr (Twice<char>::value == 2)
      return size('a');
    return 0;
  }
  ~Pool() { puti(get()); }
};
extern Pool pool;   // defined by the second file
extern Pool first;  // by the first one

int other(Shape* s);
