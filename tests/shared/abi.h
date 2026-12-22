// classes and templates that abi.cc defines and abi_main.cc uses, compiled by rivr and the
// system's compiler
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stdarg.h>

extern "C" int printf(const char* format, ...);
int vsum(int n, va_list a, va_list* b);

template <class T, class U = int> struct Pair {
  T a;
  U b;
};
namespace space {
template <class T> struct Box {
  T v;
  struct Inner {
    T k;
  };
};
struct Point {
  int a;
};
}  // namespace space

struct Shape {
  int v;
  Shape(int a);
  virtual int area();
  virtual int twice() { return v * 2; }
  virtual ~Shape();
};
struct Plain {
  int q;
  Plain(int a);
  ~Plain();
};
struct Defaulted {
  Plain p{8};
  Defaulted();
  virtual ~Defaulted();
};

int pairs(const Pair<int>& a, Pair<char>& b, Pair<Pair<int>, Pair<char>>* c, const Pair<int>& d);
int boxes(space::Box<int>& a, space::Box<char>& b, space::Box<int>::Inner c, space::Box<space::Point> d, space::Point* e,
          space::Box<char>::Inner& f);
int nested(Pair<space::Box<int>>* a, Pair<space::Box<Pair<int>>>* b);
