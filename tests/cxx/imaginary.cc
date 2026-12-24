// flags: -std=gnu++17
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// GNU imaginary constants in C++, where a literal operator of the name comes first
#include "tests/c/rt.h"
typedef __complex__ double C;
C z = 1.0 + 2.0j;
template <class T>
T twice(T v) { return v * 2.0j; }
namespace lit {
struct Im {
  double v;
};
constexpr Im operator""i(long double v) { return Im{(double)v}; }
constexpr Im operator""i(unsigned long long v) { return Im{(double)v}; }
constexpr int operator""min(unsigned long long v) { return (int)v * 60; }
}  // namespace lit
int main() {
  z = twice(z);
  I(__real__ z), I(__imag__ z), NL;
  using namespace lit;
  Im a = 2.5i, b = 3i;
  I(a.v * 2), I(b.v), I(2min), I(__imag__ 4j), I(sizeof(1.0fj)), NL;
  return 0;
}
