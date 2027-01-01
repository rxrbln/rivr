// __int128 as an arithmetic type of C++: overloads, templates, conversions, mangling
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

// a class made from one by its constructor, implicitly, and back
struct Wide {
  U128 v;
  template <class T>
  constexpr Wide(T i) : v(i) {}
  explicit constexpr operator U128() const { return v; }
  friend constexpr bool operator<(const Wide& a, const Wide& b) { return a.v < b.v; }
  friend constexpr Wide operator/(const Wide& a, const Wide& b) { return a.v / b.v; }
};
constexpr __int128 thirds(__int128 a) { return a / 3 + a % 5; }
static_assert(thirds(-16) == -6 && double(thirds(16)) == 6.0 && __int128(-2.5) == -2);
constexpr U128 most = ~U128(0);
static_assert(most / 10 % 10 == 5 && most % 1000003 == most - most / 1000003 * 1000003);
static_assert((__int128)1 << 64);
constexpr __int128 greatest = most >> 1, least = -greatest - 1;
static_assert(greatest + least == -1 && least / 2 * 2 == least && greatest * -1 == least + 1 && least - least == 0);
static_assert(((__int128)1 << 63) * -((__int128)1 << 64) == least && (long long)(least + 5) + 1 == 6);
enum { Seven = (__int128)7 << 70 >> 70 };
static int table[(__int128)8] = {5, 6, 7, 8};

static void classes(U128 a, U128 i) {
  Wide w = a;
  I(a < w / U128(2)), I(w / U128(2) < a), I(U128(w / a)), I(table[i] + i[table]), I(sizeof table / sizeof *table), I(Seven);
  double _Complex z = a;
  I(__real__ z == double(a)), NL;
}

// conditions above 64 bits, conversions from and to floating point in calls
static int above() {
  if constexpr (most << 64)
    return 1;
  else
    return 0;
}
static int whole(__int128 v) { return (int)v; }
static double half(double v) { return v / 2; }
struct Meter {
  __int128 v;
  Meter(__int128 x) : v(x) {}
  operator double() const { return (double)v; }
};

int main() {
  classes(U128(3) << 90, 2);
  __int128 a{5}, b = -3;
  U128 c(1);
  Money m;
  m += 12;
  I(pick(1)), I(pick(a)), I(pick(c)), I(high(~0u)), I(high(b) == ~0ul), NL;
  I(twice(a)), I((long)twice(c << 65) == 0), I(high(twice(c << 65))), I(Size<U128>::bytes), NL;
  I((long)m.units), I(m ? 1 : 0), I(a > b), I(true ? a : 4), I(static_cast<int>(b)), I(bool(a)), NL;
  auto d = a * b;
  I(d == -15), I(d < 0), I(sizeof(d)), I(d ? 1 : 2), I(!d), NL;
  Meter w(2.5);
  __int128 q = w;
  I(above()), I(whole(7.9)), I(half(a) * 2), I(w.v), I(q), NL;
  return 0;
}
