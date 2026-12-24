// rivr C++ test: ?: of classes and other types by the classes' conversions ([expr.cond]/6)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

enum Reg { R0,
           ZERO = 31 };
int made, gone;
struct Lazy {
  int v;
  explicit Lazy(int v) : v(v) { made++; }
  Lazy(const Lazy&) = delete;
  ~Lazy() { gone++; }
  operator unsigned() && { return (unsigned)v; }
};
struct Small {
  short s;
  operator short() const { return s; }
};
struct Real {
  double d;
  operator double() const { return d; }
};
struct Ptr {
  const char* p;
  operator const char*() const { return p; }
};
struct Same {
  int v;
  operator int() const { return v; }
};

void show(unsigned v) { putstr("unsigned "), U(v), NL; }
void show(int v) { putstr("int "), I(v), NL; }
void show(double v) { putstr("double "), putd(v), NL; }

int main() {
  for (int k = 0; k < 2; k++) {
    bool c = k == 0;
    auto a = c ? Lazy(5) : ZERO;
    auto b = c ? ZERO : Lazy(6);
    Small s{-3};
    Real r{2.5};
    Same t{1}, u{2};
    auto d = c ? s : r;
    auto e = c ? s : R0;
    show(a), show(b), show(d), show(e);
    putstr(c ? Ptr{"text"} : "none"), I((c ? t : u).v), NL;
  }
  I(made), I(gone), NL;
}
