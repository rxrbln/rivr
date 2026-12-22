// labels as values (GNU C)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
int run(const unsigned char* code, int acc) {
  static const void* const ops[] = {&&stop, &&inc, &&dbl, &&neg};
#define NEXT goto* ops[*code++]
  NEXT;
inc:
  acc++;
  NEXT;
dbl:
  acc *= 2;
  NEXT;
neg:
  acc = -acc;
  NEXT;
stop:
  return acc;
}
void one(int n) {
  void* to = n ? &&a : &&b;
  goto* to;
a:
  putstr("a ");
  return;
b:
  putstr("b ");
}
int main(void) {
  static const unsigned char code[] = {1, 2, 2, 3, 1, 0};
  I(run(code, 4)), I(run(code + 5, 4)), one(1), one(0), NL;
}
