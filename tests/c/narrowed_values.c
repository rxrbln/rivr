// values computed in fewer bits than their type: or trees of bytes, divisions
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
#define NI __attribute__((noinline))

static u16 high(u32 a) { return (a >> 24 & 0xff) | (a >> 8 & 0xff00); }
static short swapped(int a) { return (short)(((u16)a >> 8) | (short)(a << 8)); }
static u16 low(u32 a) { return (a & 0xff) | (a & 0xff00); }

NI u32 port(u32 a) { return high(a); }
NI int below(u32 a) { return high(a) < 1024; }
NI u32 next(u32 a) { return (u32)high(a) + 1; }
NI u32 toggled(u32 a) { return (u16)(high(a) ^ 0x101); }
NI u32 picked(u32 a, int c) { return c ? high(a) : low(a); }
NI int sign(int a) { return swapped(a); }
NI u32 both(u32 a, u32 b) { return high(a) * 65536u + high(b); }

NI long long quot(int a, int b) { return (long long)a / b; }
NI long long rest(int a, int b) { return (long long)a % b; }
NI int quot32(int a, int b) { return a / b; }

int main(void) {
  static const u32 v[] = {0, 0xff, 0x11223344, 0x01000500, 0x80ff7f01, 0xffffffff};
  for (u32 k = 0; k < sizeof v / sizeof *v; k++) {
    u32 a = v[k];
    U(port(a));
    I(below(a));
    U(next(a));
    U(toggled(a));
    U(picked(a, 0));
    U(picked(a, 1));
    I(sign((int)a));
    U(both(a, ~a));
    NL;
  }
  static const int d[] = {-2147483647 - 1, 2147483647, -7, 5};
  for (u32 k = 0; k < sizeof d / sizeof *d; k++) {
    I(quot(d[k], -1));
    I(rest(d[k], -1));
    I(quot(d[k], 3));
    I(rest(d[k], 3));
    I(quot32(d[k], 3));
    NL;
  }
  return 0;
}
