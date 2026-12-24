/* float values live on some of a block's edges only: jumps into switch
   cases and to shared labels, calls behind them, exits from the middle of
   loops (i386: where the x87 stackifier pops them, codegen/x86/x87.cc)
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#include "rt.h"

typedef struct {
  double r;
  long long i;
} Mem;

static int errors;
__attribute__((noinline)) static double fail(double v, int d) { return d > 0 ? fail(v, d - 1) + 1.0 : (errors++, v); }

/* the divisor and the dividend are dead where the cases jump into others */
__attribute__((noinline)) static long long step(const unsigned char* op, int n, Mem* m) {
  long long acc = 0;
  int pc;
  for (pc = 0; pc < n; pc += 3) {
    int a = op[pc + 1], b = op[pc + 2];
    switch (op[pc]) {
    case 0:
      acc += m[a].i;
      break;
    case 1: {
      double r = m[b].r, x = m[a].r;
      if (r == 0.0)
        goto clear;
      if (x > 64.0)
        goto half;
      m[a].r = x * 0.5 + r * 0.25;
      break;
    }
    case 2:
    clear:
      m[a].r = 0.5;
      m[a].i = 0;
      break;
    case 3:
    half:
      m[a].r *= 0.5;
      m[a].i += m[b].i;
      break;
    case 4: {
      double x = m[a].r, y = m[b].r;
      if (x < y)
        goto clear;
      if (y < 0.25)
        goto bad;
      m[b].r = x - y;
      m[a].r = y + y;
      break;
    }
    case 5:
      m[a].i ^= m[b].i;
      break;
    case 6:
    bad:
      m[a].r = fail(m[b].r, 1) + m[a].r;
      break;
    case 7:
      acc ^= m[a].i + b;
      break;
    default:
      acc++;
      break;
    }
  }
  return acc;
}

/* three values, each live to another label */
__attribute__((noinline)) static double chain(const double* p, int k) {
  double a = p[0] * 0.5, b = p[1] + 1.0, c = p[2] - p[0];
  if (k == 0)
    goto onlya;
  if (c > b)
    goto ab;
  if (k == 1)
    goto bc;
  if (a > c)
    goto none;
  return a + b * c;
ab:
  return b - a;
bc:
  c = c * b;
  if (k > c)
    goto none;
  return c + b;
onlya:
  return a * 4.0;
none:
  return fail(-1.0, k);
}

/* a sum and a bound around a loop left from its middle and repeated in place */
__attribute__((noinline)) static double scan(const double* p, int n, double lim) {
  double s = 0.0, t = lim * 2.0;
  int i = 0;
again:
  for (; i < n; i++) {
    double x = p[i];
    if (x < 0.0) {
      t = t - x;
      i++;
      goto again;
    }
    if (x > t)
      goto over;
    s += x;
  }
  return s + t;
over:
  return fail(s, 2) - p[i];
}

int main(void) {
  static unsigned char code[3 * 256];
  static const double v[] = {1.0, 6.0, 2.0, 0.5, -3.0, 12.0, 40.0, 8.0, 0.25};
  Mem m[8];
  unsigned s = 1;
  int i, k;
  for (i = 0; i < 8; i++) {
    m[i].r = (i & 3) * 0.5;
    m[i].i = i * 7;
  }
  for (i = 0; i < 256; i++) {
    s = s * 1103515245 + 12345;
    code[3 * i] = (s >> 16) % 9;
    code[3 * i + 1] = (s >> 8) & 7;
    code[3 * i + 2] = (s >> 4) & 7;
  }
  I(step(code, sizeof code, m));
  I(step(code + 3, sizeof code - 3, m));
  I(errors);
  NL;
  for (i = 0; i < 8; i++) {
    putd(m[i].r);
    I(m[i].i);
  }
  NL;
  for (k = 0; k < 4; k++)
    for (i = 0; i < 7; i++)
      putd(chain(v + i, k));
  I(errors);
  NL;
  for (i = 0; i < 6; i++) {
    putd(scan(v + i, 9 - i, 3.0));
    putd(scan(v, 4 + i, 16.0));
  }
  I(errors);
  NL;
  return 0;
}
