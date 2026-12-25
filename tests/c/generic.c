// _Generic: ranks and what pointers point to
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
#define T(x) _Generic((x), int: 1, unsigned: 2, long: 3, unsigned long: 4, long long: 5, unsigned long long: 6, char*: 7, const char*: 8, long*: 9, long long*: 10, const long*: 11, default: 0)
struct S {
  long l;
  const char* s;
  char a[4];
};
long fl(void) { return 1; }
const char* fs(void) { return ""; }
typedef const char* str;
// what is not evaluated is constant, temporaries or not
double _Complex z;
double d;
_Static_assert(_Generic((z + d), double _Complex: 1, default: 0) && _Generic(z * 1.0f, double _Complex: 1, default: 0), "type");
_Static_assert(sizeof(z + d) == sizeof z, "size");
int main(void) {
  long l = 1;
  long long ll = 2;
  int i = 3;
  I(T(l + l)), I(T(~0ll)), I(T(-ll)), I(T(l << 1)), I(T(i ? l : i)), I(T(i ? l : ll)), I(T(l + 1)), I(T(-l)), I(T(i + i)), NL;
  I(T(9223372036854775807ll)), I(T(1l)), I(T(-9223372036854775807ll - 1)), NL;
  I(T(sizeof 1) == T((__SIZE_TYPE__)1)), I(T((char*)0 - (char*)0) == T((__PTRDIFF_TYPE__)1)), I(T(_Alignof(int)) == T(sizeof i)), I(T(__builtin_offsetof(struct S, s)) == T(sizeof i)), NL;
  char* c = 0;
  const char* cc = 0;
  str cs = 0;
  struct S s = {0};
  const struct S* p = &s;
  I(T(c)), I(T(cc)), I(T(cs)), I(T("x")), I(T(c + 1)), I(T(cc + 1)), I(T(s.s)), I(T(s.a)), I(T(p->a)), I(T(fs())), NL;
  I(T(&l)), I(T(&ll)), I(T(&s.l)), I(T(&p->l)), I(T(fl())), I(T(&l + 1)), NL;
}
