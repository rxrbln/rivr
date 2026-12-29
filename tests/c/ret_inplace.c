// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// a struct from a call stored in place: what follows it stays
#include "rt.h"

#define NOINLINE __attribute__((noinline))

struct S3 {
  char c[3];
};
struct S6 {
  short a, b, c;
};
struct S12 {
  int a, b, c;
};
struct F12 {
  float a, b, c;
};
struct M12 {
  double a;
  float b;
} __attribute__((packed));

#define TYPE(T, f, last, ...)                                   \
  NOINLINE struct T f(int i) {                                  \
    struct T s = {__VA_ARGS__};                                 \
    return s;                                                   \
  }                                                             \
  struct G##T {                                                 \
    struct T a[2];                                              \
    char guard[8];                                              \
  };                                                            \
  NOINLINE void in_##f(struct G##T* p) {                        \
    struct G##T g = {.guard = "guarded", .a = {f(1), f(2)}};    \
    *p = g;                                                     \
  }                                                             \
  NOINLINE void at_##f(struct G##T* p) {                        \
    p->a[1] = f(3);                                             \
    p->a[0] = f(4);                                             \
  }                                                             \
  NOINLINE void test_##f(void) {                                \
    struct G##T g;                                              \
    in_##f(&g);                                                 \
    I(g.a[1].last), putstr(g.guard);                            \
    at_##f(&g);                                                 \
    I(g.a[1].last), putstr(g.guard);                            \
    struct T v[2] = {f(5), f(6)};                               \
    I(v[1].last * 100 + v[0].last), NL;                         \
  }

TYPE(S3, s3, c[2], {i, i + 1, i + 2})
TYPE(S6, s6, c, i, i + 1, i + 2)
TYPE(S12, s12, c, i, i + 1, i + 2)
TYPE(F12, f12, c, i, i + 1, i + 2)
TYPE(M12, m12, b, i, i + 1)

int main(void) {
  test_s3();
  test_s6();
  test_s12();
  test_f12();
  test_m12();
}
