// GNU C at the level of __GNUC__ 4.2, as the system's headers and programs use it
// not-on: x86-64-windows i386-windows
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <limits.h>
#include <stdint.h>
#include "rt.h"

#if !defined(__GNUC__) || !defined(__GNUC_STDC_INLINE__)
#error "no GNU C"
#endif
#define GNUC_PREREQ(a, b) ((__GNUC__ << 16) + __GNUC_MINOR__ >= ((a) << 16) + (b))
#define STR(x) #x
#define XSTR(x) STR(x)

// an expression, not a cast
#define ODD(p) (__extension__({ const int* q_ = (p); (*q_ & 1) != 0; }))

static inline __attribute__((always_inline)) int twice(int x) { return 2 * x; }
__extension__ typedef long long Wide;

int main(void) {
  int three = 3;
  Wide w = INT_MAX;
  I(GNUC_PREREQ(3, 4)), I(GNUC_PREREQ(5, 0)), I(sizeof(XSTR(__USER_LABEL_PREFIX__)) - 1), NL;
  I(!0 && ODD(&three)), I(twice(21)), I(w + 1), I(UINT8_MAX), I(CHAR_BIT), NL;
  return 0;
}
