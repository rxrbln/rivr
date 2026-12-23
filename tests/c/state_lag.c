// state machines that switch on the state before the last one
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef unsigned char u8;
#define NI __attribute__((noinline))

static int classOf(u8 c) {
  if (c < 50)
    return 1;
  if (c < 100)
    return 2;
  if (c < 150)
    return 3;
  if (c < 200)
    return 4;
  return 0;
}
static unsigned step(unsigned h, int state, u8 c) {
  switch (state) {
  case 0: return h * 3 + c;
  case 1: return h * 5 ^ c;
  case 2: return h + 11;
  case 3: return h ^ h >> 3;
  default: return h - c;
  }
}
NI unsigned lag(const u8* p, int n) {
  unsigned h = 7;
  int prev = 0, s = 0;
  for (int i = 0; i < n; i++) {
    h = step(h, prev, p[i]);
    prev = s;
    s = classOf(p[i]);
  }
  return h;
}
NI unsigned lag2(const u8* p, int n) {
  unsigned h = 7;
  int a = 1, b = 2, s = 0;
  for (int i = 0; i < n; i++) {
    h = step(h, a, p[i]);
    a = b;
    b = s;
    s = classOf(p[i]);
  }
  return h;
}
NI unsigned swapping(const u8* p, int n) {
  unsigned h = 7;
  int a = 1, b = 2;
  for (int i = 0; i < n; i++) {
    int t = a;
    h = step(h, a, p[i]);
    a = b;
    b = t;
  }
  return h;
}

int main(void) {
  static const u8 b[] = {1, 220, 1, 60, 120, 180, 3, 90, 210};
  for (int n = 0; n <= (int)sizeof b; n++) {
    U(lag(b, n));
    U(lag2(b, n));
    U(swapping(b, n));
    NL;
  }
  return 0;
}
