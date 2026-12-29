// flags: -std=c++17
// only: x86-64
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* rivr's own <algorithm>, which the hosted compilers are built with */
#ifndef __NO_INLINE__
#define __NO_INLINE__ 1  // the system's stdlib.h without bodies that need its library
#endif
#include <algorithm>
#include "tests/c/rt.h"

extern "C" void* alloc(long n);  // the library's, whose free is C's
extern "C" void* malloc(size_t n) { return alloc((long)n); }

int main() {
  int v[40];
  for (int i = 0; i < 40; i++)
    v[i] = i * 7 % 40;
  auto big = [](int x) { return x > 38; };
  I(std::any_of(v, v + 40, big)), I(std::any_of(v, v, big)), I(std::any_of(v, v + 5, big));
  I((int)(std::find_if(v, v + 40, big) - v)), I((int)(std::find_if(v, v + 5, big) - v)), NL;
  std::sort(v, v + 40);
  I((int)(std::lower_bound(v, v + 40, 17) - v)), I((int)(std::lower_bound(v, v + 40, 99) - v)), I((int)(std::lower_bound(v, v + 40, -1) - v)), NL;
  std::stable_sort(v, v + 40, [](int a, int b) { return a % 4 < b % 4; });
  for (int i = 0; i < 40; i += 9)
    I(v[i]);
  I(std::lower_bound(v, v + 40, 2, [](int a, int b) { return a % 4 < b; }) - v == 20), NL;
  return 0;
}
