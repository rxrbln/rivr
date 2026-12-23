// modes: ext obj
// flags-x86-64: -fno-pie
// obj-reloc: x86-64 R_X86_64_32S R_X86_64_64
// values in stack slots over the joins of an interpreter's loop: many cases to
// one latch, more variables than registers, calls, side exits, loops in loops
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef unsigned long long u64;

__attribute__((noinline)) static u64 mix(u64 a, u64 b) { return (a ^ b >> 7) * 0x9e3779b97f4a7c15ull + b; }

__attribute__((noinline)) static int run(const unsigned char* pc, int fuel, u64* mem, u64* out) {
  u64 a = 1, b = 2, c = 3, d = 4, e = 5, f = 6, g = 7, h = 8, i = 9, j = 10, k = 11, l = 12, m = 13, n = 14, o = 15, p = 16,
      q = 17, r = 18;
  double x = 0.5, y = 1.25;
  const unsigned char* start = pc;
  int depth = 0, status = 0;
  while (fuel-- > 0) {
    switch (*pc++ % 20) {
    case 0: a += b; break;
    case 1: b ^= c + a; break;
    case 2:
      c = d - b;
      e++;
      break;
    case 3: d = mix(d, e); break;
    case 4:
      e = f + g;
      f = h;
      break;
    case 5: {
      u64 t = a;
      a = r;
      r = q;
      q = p;
      p = t;
      break;
    }
    case 6: g = mem[a & 7]; break;
    case 7: mem[b & 7] = h + i; break;
    case 8:
      h = i * 3;
      i = j;
      break;
    case 9:
      j = mix(k, l) + m;
      k = l;
      break;
    case 10:
      if (a & 1) {
        l = n;
        n = o;
      } else {
        o = l;
      }
      break;
    case 11: x = x * 0.5 + (double)(a & 255); break;
    case 12:
      y += x;
      m ^= (u64)y;
      break;
    case 13:
      for (u64 s = b & 15; s; s--) {
        p += s ^ q;
        q = q << 1 | q >> 63;
      }
      break;
    case 14:
      if (++depth > 40) {
        status = 1;
        goto done;
      }
      break;
    case 15:
      depth--;
      r += mix(p, q);
      break;
    case 16:
      if (!pc[0])
        pc = start;
      break;
    case 17: {
      u64 t = m;
      m = n;
      n = t;
      t = c;
      c = o;
      o = t;
      break;
    }
    case 18:
      if (mem[c & 7] == d) {
        status = 2;
        goto done;
      }
      mem[c & 7]++;
      break;
    default: pc = start; break;
    }
  }
done:
  out[0] = a ^ b << 1 ^ c << 2 ^ d << 3 ^ e << 4 ^ f << 5;
  out[1] = g ^ h << 1 ^ i << 2 ^ j << 3 ^ k << 4 ^ l << 5;
  out[2] = m ^ n << 1 ^ o << 2 ^ p << 3 ^ q << 4 ^ r << 5;
  out[3] = (u64)(x * 16) + (u64)y;
  return status * 100 + depth;
}

int main(void) {
  u64 s = 1;
  for (int t = 0; t < 12; t++) {
    unsigned char code[64];
    u64 mem[8] = {1, 2, 3, 4, 5, 6, 7, 8}, out[4];
    for (int i = 0; i < 63; i++) {
      s = s * 6364136223846793005ull + 1442695040888963407ull;
      code[i] = (unsigned char)(s >> 40);
    }
    code[63] = 19;
    int r = run(code, 50 + t * 200, mem, out);
    U(r);
    for (int i = 0; i < 4; i++)
      U(out[i]);
    U(mix(mem[0], mem[7]));
    NL;
  }
  return 0;
}
