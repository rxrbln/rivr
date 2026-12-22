// frames only where a path needs them: several calls on cold paths, values
// that live across them and are used before, within and after, loops
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef unsigned int u32;
typedef unsigned long long u64;
#define NI __attribute__((noinline))

static u32 calls;
NI static u32 slow(u32 a, u32 b) {
  calls += a;
  return a * 31 + b;
}
NI static double fslow(double a) {
  calls++;
  return a * 0.5 + 1;
}

// two regions, fast in between
NI static u32 two(u32* p, u32 a, u32 b) {
  if (a > 90) {
    p[0] = slow(a, b);
    a -= 7;
  }
  p[1] += a ^ b;
  if (b > 90)
    p[2] = slow(b, a) + a;
  return a * 3 + b + p[1];
}
// alternatives, a merge without a frame
NI static u32 either(u32 kind, u32 x, u32 y) {
  u32 r = x;
  if (kind == 0)
    r = slow(x, y) - y;
  else if (kind == 1)
    r = y;
  else if (kind == 2)
    r = slow(y, x) ^ x;
  return r + x * y;
}
// a call within a loop, a fast loop before and after
NI static u32 loops(const u32* p, u32 n) {
  u32 s = 0, i;
  for (i = 0; i < n; i++)
    s += p[i];
  if (s & 1)
    for (i = 0; i < n; i++)
      if (p[i] & 4)
        s = slow(s, p[i]) + i;
  for (i = 0; i < n; i++)
    s ^= p[i] << (i & 7);
  return s;
}
NI static double floats(double a, double b, int n) {
  if (n > 5)
    b = fslow(a) + b;
  a = a * b;
  if (n < 2)
    a += fslow(b) * a;
  return a - b;
}
// a critical edge into the call's block
NI static u32 edge(u32 a, u32 b, u32 c) {
  if (a < b) {
    if (c & 1)
      goto call;
    return a;
  }
  if (c & 2)
    goto call;
  if (a > 3 * b)
    return c + b;
  return b;
call:
  return slow(a, c) + b * c;
}
NI static u64 wide(u64 a, u64 b, u32 k) {
  u64 r = a + b;
  switch (k) {
  case 0: return r;
  case 1: r ^= slow((u32)a, k); break;
  case 2: r -= b >> 3; break;
  case 3: r += slow((u32)b, (u32)r) * a; break;
  default: return a;
  }
  return r * 5 + a;
}

int main(void) {
  u32 p[4] = {1, 2, 3, 4}, q[23], h = 0;
  for (u32 i = 0; i < 23; i++)
    q[i] = i * 77 + (i >> 1);
  for (u32 i = 0; i < 120; i += 13)
    for (u32 j = 1; j < 120; j += 17) {
      h = h * 33 + two(p, i, j);
      h = h * 33 + either(i & 3, i, j) + p[0] + p[2];
      h = h * 33 + edge(i, j, i ^ j);
      u64 w = wide(i * 0x10000000full, j, i % 5);
      h = h * 33 + (u32)w + (u32)(w >> 32);
    }
  U(h);
  for (u32 n = 0; n < 23; n += 3)
    h = h * 33 + loops(q, n);
  U(h);
  for (int n = 0; n < 8; n++)
    U((u64)(floats(n + 8.5, 3.25, n) * 16));
  U(calls);
  NL;
  return 0;
}
