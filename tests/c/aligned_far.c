// data aligned to more than a page: constant, relocated, initialized and zeroed
// modes: obj pic jit
// not-on: avr x86-64-macos arm64-macos ppc-macos (little memory; an image is aligned to a page there)
// not-modes: x86-64-windows/obj i386-windows/obj (8192 bytes at most in COFF objects)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
#include <stdint.h>

#define FAR _Alignas(32768)
FAR const int constant = 1;
int other = 2;
FAR int data = 3;
FAR int zeroed;
FAR int* const relocated = &other;
FAR static const int low[2] = {4, 5};

__attribute__((noinline)) static int off(const void* p) { return (int)((uintptr_t)p % 32768); }

int main(void) {
  I(off(&constant)); I(off(&data)); I(off(&zeroed)); I(off(&relocated)); I(off(low)); NL;
  zeroed = data + constant;
  I(zeroed); I(*relocated); I(low[1]); NL;
  return 0;
}
