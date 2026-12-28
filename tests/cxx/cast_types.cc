// T(...) of every type of one keyword and of decltype, in parentheses and as an operand:
// an expression, not a cast to a function type ([dcl.ambig.res])
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=c++20
#include "tests/c/rt.h"

#define FORMS(T) (T(-1) < T(0)), (T(3) + T(1) == T(4)), int(sizeof(T(1)) == sizeof(T)), int(sizeof(T(-1) + 1) >= sizeof(T)), int((T{}) == T())
template <class... A>
void show(A... a) {
  (I(a), ...);
  NL;
}
struct Of {
  wchar_t w;
  Of(wchar_t c) : w(c) {}
};
int main() {
  show(FORMS(short));
  show(FORMS(long));
  show(FORMS(unsigned));
  show(FORMS(char8_t));
  show(FORMS(char16_t));
  show(FORMS(char32_t));
  show(FORMS(decltype(1)));
  show(FORMS(__typeof__(1)));
  show((wchar_t(-1) < 0) == (__WCHAR_MIN__ < 0), (wchar_t(3) + 1), sizeof(wchar_t(1)) == sizeof(wchar_t));
#ifdef __LP64__
  show(FORMS(__int128));
#else
  show(1, 1, 1, 1, 1);  // __int128 needs 64-bit registers
#endif
  Of of(wchar_t(65)), other(decltype(1)(66));
  I(of.w);
  I(other.w);
  int(*pointer)(int) = nullptr;
  I((decltype(pointer)(nullptr)) == pointer);
  NL;
  return 0;
}
