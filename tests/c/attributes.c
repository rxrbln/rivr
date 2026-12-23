// attributes and enumerations: the types they change
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#define __attribute__(x)  // as <sys/cdefs.h> for unknown compilers: has no effect
#include "rt.h"
struct A {
  char c;
  int i;
} __attribute__((packed));
struct G {
  char c;
  int i __attribute__((packed));
  char d;
};
typedef int int16a __attribute__((aligned(16)));
struct H {
  char c;
  int16a i;
};
enum __attribute__((packed)) P { P0, P1 = 200 };
enum Q { Q0 = -1, Q1 = 0x80000000 };
enum R { R0 = 0x100000000 };
typedef float __attribute__((may_alias)) mf;
__attribute__((noinline)) int alias(int* p, mf* q) {
  *p = 1;
  *q = 2.0f;
  return *p;
}
const volatile int hw = 3;
[[noreturn]] void stop(void);
int fall(int x) {
  switch (x) {
  case 1: x++; __attribute__((fallthrough));
  case 2: { x += 2; } __attribute__((__fallthrough__));
  case 3: __attribute__((unused)) int y = x; return y * 10;
  }
  return 0;
}
int main(void) {
  I(sizeof(struct A)), I(sizeof(struct G)), NL;
  I(_Alignof(int16a)), I(sizeof(struct H)), I(__builtin_offsetof(struct H, i)), NL;
  enum Q q = Q1;
  enum R r = R0;
  I(sizeof(enum P)), I(sizeof(enum Q)), I(q), I(sizeof(R0)), I(r), NL;
  int x;
  I(alias(&x, (mf*)&x)), I(hw), I(fall(1)), I(fall(2)), I(fall(3)), NL;
}
