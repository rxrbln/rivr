// globals of a larger alignment than memory of the system comes with, packed pointers to them
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
#include <stdint.h>

_Alignas(64) char a[3] = {1, 2, 3};
_Alignas(32) static int zero[5];
_Alignas(128) const char text[] = "constant";
char* p = &a[1];
struct __attribute__((packed)) {
  char c;
  int* q;
} odd = {1, &zero[2]};

int main(void) {
  I((uintptr_t)a % 64); I((uintptr_t)zero % 32); I((uintptr_t)text % 128); NL;
  *odd.q = 5;
  I(*p); I(zero[2]); I(zero[4]); putstr(text); NL;
  return 0;
}
