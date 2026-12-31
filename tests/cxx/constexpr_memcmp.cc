// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

constexpr int cmp(const char* a, const char* b, unsigned n) {
  return __builtin_memcmp(a, b, n);
}
static_assert(cmp("abc", "abd", 2) == 0);
static_assert(cmp("abc" + 1, "bd", 2) < 0);
static_assert(cmp("\0\xff", "\0\x7f", 2) > 0);
static_assert(cmp("", "", 0) == 0);
int main() {
  putstr("ok"), NL;
  return 0;
}
