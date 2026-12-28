// flags: -c
// not-on: ppc-macos
// warning: comparison between pointer and integer
// warning: comparison between pointer and integer
// warning: comparison between pointer and integer
// warning: comparison of the distinct pointer types *i16 and *u16
// warning: comparison of the distinct pointer types *A and *B
// warning: comparison of the distinct pointer types *i16 and fn()
// warning: comparison between pointer and integer
// warning: 'return' without a value in a function that returns i16
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct A;
struct B;
short f(short* p, unsigned short* u, struct A* a, struct B* b, void* v, const short* c, void (*g)(void), long l) {
  if (p == 5)
    return 1;
  if (5 != p || p < l)
    return 2;
  if (p == u)
    return 3;
  if (a == b)
    return 4;
  if (p == g)
    return 5;
  // all of these are right
  if (p == c || a == v || p == 0 || (void*)0 != u || v == u || 0 < p || v == g)
    return 6;
  int x = l == (char*)p;
  if (x)
    return;
  return 0;
}
void h(void) { return; }
