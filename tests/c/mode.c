// __attribute__((mode)) of typedefs, which system headers use
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef int guard_t __attribute__((mode(__DI__)));
typedef unsigned int u8_t __attribute__((__mode__(QI)));
typedef int i16_t __attribute__((mode(HI))), plain_t;
typedef unsigned __attribute__((mode(SI))) u32_t;
typedef int word_t __attribute__((mode(word)));

int main() {
  guard_t g = 1;
  u8_t b = 300;
  i16_t h = 40000;
  g <<= 40;
  I(sizeof g), I(g >> 38), I(b), I(h), I(sizeof(plain_t)), I(sizeof(u32_t)), I(sizeof(word_t) >= sizeof(void*)), NL;
}
