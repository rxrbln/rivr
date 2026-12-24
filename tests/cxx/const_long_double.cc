// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// long double in constant expressions: variables, parameters, members, conversions
#include "tests/c/rt.h"

constexpr long double power(long double x, int n) {
  long double r = 1;
  for (; n; n--)
    r *= x;
  return r;
}
constexpr long double root(long double x) {
  long double r = x, last = 0;
  while (r != last) {
    last = r;
    r = (r + x / r) / 2;
  }
  return r;
}
struct Pair {
  long double a, b;
  constexpr Pair(long double x) : a(x), b(-x) {}
  constexpr long double sum() const { return a + b; }
};
constexpr long long whole(long double x) { return (long long)x; }
constexpr long double from(unsigned long long x) { return x; }
constexpr float narrow(long double x) { return (float)x; }
constexpr bool ordered(long double a, long double b) { return a < b && a <= b && a != b && !(a == b); }

constexpr Pair pair(1.5L);
constexpr long double table[] = {power(2, 70), power(-0.5L, 3), root(16)};
static_assert(pair.sum() == 0 && pair.b == -1.5L, "");
static_assert(power(3, 5) == 243 && power(2, 70) / power(2, 68) == 4, "");
static_assert(root(2.25L) == 1.5L, "");
static_assert(whole(-3.99L) == -3 && whole(4e18L) == 4000000000000000000, "");
static_assert(from(~0ull) > 1.8446744073709551e19L && (unsigned long long)from(1ull << 63) == 1ull << 63, "");
static_assert(narrow(0.1L) == 0.1f && (double)power(0.5L, 2) == 0.25, "");
static_assert(ordered(-1, 1e-300L) && !ordered(2, 2), "");
constexpr double half = (double)(power(2, 3) / 16);

int main() {
  volatile long double x = 16;
  I(table[0] == power(2, 70));
  I(table[1] * 8);
  I(table[2] * table[2] == x);
  I(pair.a * 2);
  I(half * 10);
  NL;
}
