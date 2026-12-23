// the composite type of a conditional's pointers (C11 6.5.15p6), tags declared in
// a condition (6.8.4p3), side effects of operands whose value is known
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=gnu17
#include "rt.h"
struct T {
  int m;
};
int id(int v) { return v; }

int main(void) {
  int i = 1;
  const int ci = 2;
  int* p = &i;
  const int* cp = &ci;
  void* vp = 0;
  int (*f)() = 0, (*pf)(int) = id;
#define TYPE(e) I(_Generic(e, int*: 1, const int*: 2, volatile int*: 3, const volatile int*: 4, void*: 5, const void*: 6, int (*)(int): 7, default: 0))
  TYPE(i ? 0 : p), TYPE(i ? (void*)0 : cp), TYPE(i ? cp : 0), TYPE(i ? p : cp), TYPE(i ? cp : p);
  TYPE(i ? vp : cp), TYPE(i ? p : vp), TYPE(i ? (volatile int*)p : cp), TYPE(i ? f : pf), TYPE(i ? pf : f), NL;
  if (sizeof(struct T { int a, b; }) == 8)
    I(sizeof(struct T));
  I(sizeof(struct T));
  while (sizeof(struct T { char c; }) == 1 && i--)
    I(sizeof(struct T));
  switch (sizeof(struct T { char c[3]; })) {
  case 3: I(sizeof(struct T));
  }
  do {
    I(sizeof(struct T));
  } while (sizeof(struct T { char c[7]; }) == 1);
  I(sizeof(struct T)), NL;
  I(__imag__ ++i), I(i), I(__real__ i++), I(i), NL;
  return 0;
}
