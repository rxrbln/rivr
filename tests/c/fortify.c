// the checked string functions of fortified headers (Apple's by default),
// their names macros; an asm label names the symbol itself
// with: tests/c/fortify_lib.c
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

#define memcpy(d, ...) __builtin___memcpy_chk(d, __VA_ARGS__, __builtin_object_size(d, 0))
#define memset(d, ...) __builtin___memset_chk(d, __VA_ARGS__, __builtin_object_size(d, 0))

// glibc's fortified functions: inline ones that call the library's
extern int puts(const char *s);
extern inline __attribute__((gnu_inline, always_inline)) int puts(const char *s) { return __builtin_puts(s) + 1; }

char four[4];
int least[__builtin_object_size(four, 2) == 4 ? 3 : -1];

#define STR(x) #x
#define NAME(p, n) STR(p) n
#ifndef __USER_LABEL_PREFIX__  // on Windows
#define __USER_LABEL_PREFIX__
#endif
int renamed(int x) __asm__(NAME(__USER_LABEL_PREFIX__, "original"));
int original(int x) { return x + 1; }

extern int checks;
static __attribute__((noinline)) void copy(char *d, const char *s, __SIZE_TYPE__ n) { memcpy(d, s, n); }

int main(void) {
  char a[16];
  int n = 0;
  memset(a, 'x', sizeof a);
  memcpy(a, "abc", 4);
  I(__builtin_object_size(&a[n++], 0) == (__SIZE_TYPE__)-1);
  I(__builtin_object_size(a, 0));
  I(checks);  // none so far: the lengths fit
  volatile __SIZE_TYPE__ three = 3;
  memcpy(a, "ABC", three);
  I(checks * 1000 + a[1]);
  copy(a + 4, "xyz", three);  // of a size not known there
  I(checks * 1000 + a[6]);
  I(n);
  I(a[1] * 1000 + a[4]);
  I(renamed(5));
  I(puts("four"));
  NL;
  return 0;
}
