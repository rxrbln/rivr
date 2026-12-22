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

// tables, thunks and layout of multiple and virtual inheritance; Left, Root and
// ArmA have their tables where their first virtual function is defined
struct Left {
  int l = 1;
  virtual int left();
  virtual ~Left();
};
struct Right {
  int r = 2;
  char s = 3;
  virtual Right* self() { return this; }
  virtual int right() { return r; }
  virtual ~Right() {}
};
struct Both : Left, Right {
  char b = 4;
  Both* self() override;
  int right() override;
};
struct Root {
  int n;
  char c = 5;
  Root(int x);
  virtual int id();
  virtual ~Root();
};
struct ArmA : virtual Root {
  char a = 6;
  ArmA();
  int id() override;
};
struct ArmB : virtual Root, Both {
  char k = 7;
  ArmB() : Root(70) { printf("B%d ", id()); }
  int id() override { return 30 + k; }
};
struct Diamond : ArmA, ArmB {
  char d = 8;
  Diamond(int x);
  ~Diamond();
  int id() override;
  Diamond* self() override;
};
struct Empty {};
struct Tight : Right, Empty {
  [[no_unique_address]] Empty e;
  char t = 9;
};
Diamond* makeDiamond(int x);
int useParts(Left& a, Right& b, Root& c);
int useMember(Diamond* d, int (Diamond::*f)(), int (Right::*g)(), char Diamond::*m);
int (Diamond::*memberOf(int i))();
Diamond copyOf(const Diamond& d);
void sizes(int* out);

// trivially copyable classes with bases, passed in registers by their eightbytes
struct Num {
  Num(double x) : d(x) {}
  double d;
  float f = 2;
};
struct Tail {
  Tail(int x) : n(x) {}
  int n;
  char c = 3;
};
struct FloatInt : Num, Tail {
  FloatInt() : Num(1.5), Tail(4) {}
};
struct Packed : Tail {
  Packed(int x) : Tail(x) {}
  char p = 6;
  float g = 7;
};
struct NoData : Empty, Num {
  NoData(double x) : Num(x) {}
};
struct Pair2 : Empty {
  Empty e;
  float a = 8, b = 9;
};
double byValue(int k, FloatInt a, Packed b, NoData c, Pair2 d, int z);
Packed makePacked(int x);
Pair2 makePair2(float x);
NoData makeNoData(double x);

// class COMPLEX_X87: in st(0) and st(1)
typedef long double _Complex LComplex;
LComplex makeComplex(long double r, long double i);
LComplex chain(int n, LComplex c, LComplex (*make)(long double, long double));
