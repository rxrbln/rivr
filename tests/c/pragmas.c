// #pragma pack, _Pragma, #line
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
#pragma pack(push, 1)
struct B {
  char c;
  int i;
  short s;
};
#pragma pack(push, 2)
struct C {
  char c;
  int i;
};
#pragma pack(pop)
struct D {
  char c;
  int i;
};
#pragma pack(pop)
struct E {
  char c;
  int i;
};
#define PACK2 _Pragma("pack(push, 2)")
PACK2 struct F {
  char c;
  int i;
};
_Pragma("pack(pop)") struct G {
  char c;
  int i;
};
#line 77 "other.c"
const char* file = __FILE__;
int line = __LINE__;
#if 0 && (1, 2)
#error
#endif
int main(void) {
  I(sizeof(struct B)), I(sizeof(struct C)), I(sizeof(struct D)), I(sizeof(struct E) == 4 + _Alignof(int));
  I(sizeof(struct F)), I(sizeof(struct G) == sizeof(struct E)), NL;
  putstr(file), putstr(" "), I(line), NL;
}
