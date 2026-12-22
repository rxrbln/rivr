// rivr C++ test: char8_t literals
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=c++20
#include "tests/c/rt.h"

int f(char) { return 1; }
int f(char8_t) { return 2; }
int f(int) { return 3; }
int f(unsigned char) { return 4; }
int g(const char*) { return 1; }
int g(const char8_t*) { return 2; }
template <class T, int N>
int len(const T (&)[N]) {
  return N * 10 + f(T());
}

int main() {
  I(u8"é"[0] == 0xc3);
  I((int)sizeof(u8"é"));
  I(f(u8'a'));
  I(f(u8"x"[0]));
  I(f("x"[0]));
  NL;
  I(g(u8"a"));
  I(g("a"));
  I(g(u8"a"
      "b"));
  I(len(u8"abc"));
  I(len("abc"));
  const char8_t* p = u8"ab";
  char8_t a[] = u8"xyz";
  I(p[1]);
  I((int)sizeof a);
  auto z = +a[0];
  I(f(z));
  NL;
  return 0;
}
