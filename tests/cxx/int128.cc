// __int128 as an arithmetic type of C++: overloads, templates, conversions, mangling
// only: x86-64 x32 arm64 rv64 ppc64 ppc64be mips64 mips64el sparc64 alpha ia64 hppa64 x86-64-windows
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "../c/rt.h"

typedef unsigned __int128 U128;

static int pick(int) { return 1; }
static int pick(__int128) { return 2; }
static int pick(U128) { return 3; }
static unsigned long high(const U128& __restrict v) { return v >> 64; }

template <class T>
static T twice(T x) { return x + x; }
template <class T>
struct Size {
  static const int bytes = sizeof(T);
};
struct Money {
  __int128 units = -7;
  Money& operator+=(const __int128& o) {
    units += o;
    return *this;
  }
  explicit operator bool() const { return units != 0; }
};

int main() {
  __int128 a{5}, b = -3;
  U128 c(1);
  Money m;
  m += 12;
  I(pick(1)), I(pick(a)), I(pick(c)), I(high(~0u)), I(high(b) == ~0ul), NL;
  I(twice(a)), I((long)twice(c << 65) == 0), I(high(twice(c << 65))), I(Size<U128>::bytes), NL;
  I((long)m.units), I(m ? 1 : 0), I(a > b), I(true ? a : 4), I(static_cast<int>(b)), I(bool(a)), NL;
  auto d = a * b;
  I(d == -15), I(d < 0), I(sizeof(d)), I(d ? 1 : 2), I(!d), NL;
  return 0;
}
