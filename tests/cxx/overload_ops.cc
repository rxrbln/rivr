// rivr C++ test: one candidate set of member, free and built-in operators
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct O {
  int operator<<(int) const { return 1000; }
  int operator-() const { return 5; }
  int operator+(int) const { return 7; }
};
int operator<<(const O&, char) { return 1; }
int operator-(O&) { return 6; }

struct P {
  int v;
};
P operator+(P a, int b) { return P{a.v + b}; }
P operator+(int b, P a) { return P{a.v - b}; }
template <class T>
int operator*(const O&, T) {
  return sizeof(T);
}
int operator*(const O&, int) { return 100; }

enum class SE { a = 1 };
int operator+(SE, SE) { return 42; }
SE operator|(SE x, int y) { return SE((int)x | y); }
int operator!(SE) { return 43; }
enum Pl { p1 = 1,
          p2 };
Pl& operator++(Pl& p) { return p = p2; }
int operator&(Pl, Pl) { return 44; }

struct V {
  operator int() const { return 9; }
};
struct W {
  explicit operator bool() const { return true; }
};
struct Ptr {
  int* p;
  operator int*() const { return p; }
};
struct F {
  int v;
  F(int x) : v(x) {}
  friend bool operator==(const F& a, const F& b) { return a.v == b.v; }
};

// a candidate's converting constructor is not defined before it is chosen
struct Any {
  int v;
  template <class T>
  Any(T t) : v((int)t) {}
};
struct Opaque {};
bool operator<(Any a, Any b) { return a.v < b.v; }
bool operator<(Opaque, Opaque) { return true; }

int main() {
  O o;
  const O c;
  I(o << 'a');
  I(c << 3);
  I(-c);
  I(-o);
  I(o + 'c');
  I(o * 'c');
  I(o * 3);
  NL;
  P p{1};
  I((p + 2).v);
  I((2 + p).v);
  I(SE::a + SE::a);
  I((int)(SE::a | 2));
  I(!SE::a);
  I(SE::a == SE::a);
  Pl q = p1;
  I(++q);
  I(q & q);
  I(q | 4);
  NL;
  V v;
  W w;
  int x[3] = {5, 6, 7};
  Ptr r{x};
  I(v + 1);
  I(v * v);
  I(-v);
  I(w && true);
  I(!w);
  I(*r);
  I(*(r + 2));
  I(F(3) == 3);
  I(4 == F(3));
  NL;
  I(Opaque() < Opaque());
  I(Any(3) < 2.5);
  NL;
}
