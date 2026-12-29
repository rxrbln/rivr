// va_arg of every kind of argument in the registers, on the stack and across both, behind few and
// many named parameters, a va_list copied, passed on and read through a pointer
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 arm64 i386 ppc m68k rv64 rv32 ppc64 ppc64be arm mips mipsel mips64 mips64el sparc sparc64 sh4 avr32 alpha ia64 hppa hppa64 i860 bfin x86-64-windows i386-windows
#include <stdarg.h>
#include "rt.h"

typedef unsigned long long u64;
struct C3 { signed char c[3]; };
struct L2 { long long a, b; };
struct D1 { double a; };
struct D2 { double a, b; };
struct FI { float a; int b; };
struct LD { long long a; double b; };
struct F3 { float a, b, c; };
struct Big { long long v[5]; };
struct A16 { _Alignas(16) long long a, b; };
union UF { float f[2]; };

static u64 mix(u64 h, long long x) { return (h ^ (u64)x) * 1099511628211ull; }
#define MIX(x) h = mix(h, (long long)(x))

static u64 next(char k, va_list *ap, u64 h) {
  switch (k) {
  case 'i': MIX(va_arg(*ap, int)); break;
  case 'q': MIX(va_arg(*ap, long long)); break;
  case 'd': MIX(va_arg(*ap, double) * 4); break;
  case 'p': MIX(*va_arg(*ap, char *)); break;
  case '3': { struct C3 x = va_arg(*ap, struct C3); MIX(x.c[0]); MIX(x.c[2]); break; }
  case 'L': { struct L2 x = va_arg(*ap, struct L2); MIX(x.a); MIX(x.b); break; }
  case 'x': { struct D1 x = va_arg(*ap, struct D1); MIX(x.a * 4); break; }
  case 'D': { struct D2 x = va_arg(*ap, struct D2); MIX(x.a * 4); MIX(x.b * 4); break; }
  case 'H': { struct FI x = va_arg(*ap, struct FI); MIX(x.a * 4); MIX(x.b); break; }
  case 'M': { struct LD x = va_arg(*ap, struct LD); MIX(x.a); MIX(x.b * 4); break; }
  case 'G': { struct F3 x = va_arg(*ap, struct F3); MIX(x.a * 4); MIX(x.c * 4); break; }
  case 'B': { struct Big x = va_arg(*ap, struct Big); MIX(x.v[0]); MIX(x.v[4]); break; }
  case 'A': { struct A16 x = va_arg(*ap, struct A16); MIX(x.a); MIX(x.b); break; }
  case 'U': { union UF x = va_arg(*ap, union UF); MIX(x.f[0] * 4); MIX(x.f[1] * 4); break; }
  }
  return h;
}
__attribute__((noinline)) static u64 list(const char *k, va_list ap) {
  va_list aq;
  u64 h = 7;
  va_copy(aq, ap);
  for (; *k; k++)
    h = next(*k, &aq, h);
  va_end(aq);
  return h;
}
// read here and by the function the list is passed to
#define READ                      \
  va_list ap, aq;                 \
  u64 h = 7;                      \
  va_start(ap, k);                \
  va_copy(aq, ap);                \
  for (const char *s = k; *s; s++) \
    h = next(*s, &ap, h);         \
  if (h != list(k, aq))           \
    h = 0;                        \
  va_end(aq);                     \
  va_end(ap)

__attribute__((noinline)) static u64 few(const char *k, ...) {
  READ;
  return h;
}
__attribute__((noinline)) static u64 floats(int a, double b, float c, const char *k, ...) {
  READ;
  return h + (u64)(a + b * 4 + c * 4);
}
__attribute__((noinline)) static u64 many(long a, long b, long c, long d, long e, long f, long g, long i, long j, const char *k, ...) {
  READ;
  return h + (u64)(a + b + c + d + e + f + g + i + j);
}
__attribute__((noinline)) static struct Big memory(const char *k, ...) {
  READ;
  return (struct Big){{(long long)h}};
}
// the list never leaves the function
__attribute__((noinline)) static int sum(int n, ...) {
  va_list ap;
  int s = 0;
  va_start(ap, n);
  while (n--)
    s += va_arg(ap, int);
  va_end(ap);
  return s;
}
__attribute__((noinline)) static double doubles(double a, ...) {
  va_list ap;
  va_start(ap, a);
  for (double x; (x = va_arg(ap, double)) != 0;)
    a = a * 2 + x;
  va_end(ap);
  return a;
}

// an aligned pair that does not fit ends the registers
#if defined(__LP64__) || defined(_WIN64)
typedef __int128 Wide;
#else
typedef long long Wide;
#endif
__attribute__((noinline)) static int wide(int n, ...) {
  va_list ap;
  va_start(ap, n);
  while (n--)
    va_arg(ap, int);
  int r = (int)va_arg(ap, Wide) * 10;
  r += va_arg(ap, int);
  va_end(ap);
  return r;
}

#define ALL(k, ...)                                                                                      \
  do {                                                                                                   \
    u64 h = few(k, __VA_ARGS__);                                                                         \
    I(h % 1000003);                                                                                      \
    I(floats(1, 0.5, 0.25f, k, __VA_ARGS__) - h == 4 && many(1, 2, 3, 4, 5, 6, 7, 8, 9, k, __VA_ARGS__) - h == 45 && \
      memory(k, __VA_ARGS__).v[0] == (long long)h);                                                      \
  } while (0)

int main(void) {
  struct Big b = {{1, 2, 3, 4, -5}};
  ALL("iqiqiqiqi", -1, 0x200000003ll, 3, -4ll, 5, 6ll, 7, 8ll, 9);
  ALL("didqdiddddddd", 1.5, 2, 3.25, -4ll, 5.0, 6, 7.0, 8.0, 9.0, 10.0, 11.0, 12.0, 13.0);
  ALL("3p3i3", (struct C3){{1, 2, 3}}, "x", (struct C3){{4, 5, -6}}, 7, (struct C3){{8, 9, 10}});
  NL;
  ALL("LiLiLiL", (struct L2){1, 2}, 3, (struct L2){4, 5}, 6, (struct L2){7, 8}, 9, (struct L2){10, 11});
  ALL("xDiDxDD", (struct D1){1.5}, (struct D2){2.5, 3.5}, 4, (struct D2){5.5, 6.5}, (struct D1){7.5}, (struct D2){8.5, 9.5}, (struct D2){1.25, 2.25});
  ALL("HMiGMHMH", (struct FI){1.5f, -2}, (struct LD){3, 4.5}, 5, (struct F3){6, 7, 8.5f}, (struct LD){9, 1.5}, (struct FI){2.5f, 3}, (struct LD){4, 5.5}, (struct FI){6.5f, 7});
  NL;
  ALL("iBqBUU", 1, b, 2ll, b, (union UF){{1.5f, 2.5f}}, (union UF){{3.5f, 4.5f}});
  ALL("AiAiAiAqA", (struct A16){1, 2}, 3, (struct A16){4, 5}, 6, (struct A16){7, 8}, 9, (struct A16){10, 11}, 12ll, (struct A16){13, 14});
  I(wide(6, 1, 2, 3, 4, 5, 6, (Wide)7, 8) + wide(5, 1, 2, 3, 4, 5, (Wide)6, 9));
  I(sum(0));
  I(sum(12, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12));
  putd(doubles(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0, 0.0));
  NL;
  return 0;
}
