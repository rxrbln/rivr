// counted loops of every form as vector loops: <=, !=, counting down, tested
// at the end, counters that wrap in their type, values used after the loop
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// modes: ext cpu
#include "rt.h"
#define N 600
#define F __attribute__((noinline))
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long ul;
int a[N], b[N];
u8 p[N], q[N];

F void le(int n) { for (int i = 0; i <= n; i++) a[i] = b[i] ^ 5; }
F void ule(unsigned m, unsigned n) { for (unsigned i = m; i <= n; i++) a[i] = b[i] ^ 5; }
F void ulle(ul m, ul n) { for (ul i = m; i <= n; i++) a[i] = b[i] ^ 5; }
F void ne(int m, int n) { for (int i = m; i != n; i++) a[i] = b[i] ^ 5; }
F void down(int n) { for (int i = n - 1; i >= 0; i--) a[i] = b[i] ^ 5; }
F void downto(int m, int n) { for (int i = n; i > m; i--) a[i] = b[i] ^ i; }
F int count(int* d, const int* s, int n) { while (n--) *d++ = *s++ ^ 5; return n; }
F ul countl(int* d, const int* s, ul n) { while (n-- > 0) *d++ = *s++ ^ 5; return n; }
F int post(int m, int n) { int i = m; do a[i] = b[i] ^ 5; while (++i < n); return i; }
F int postle(int m, int n) { int i = m, s = 0; do s += b[i]; while (++i <= n); return s + i; }
F int postdown(int n) { int s = 0; do a[n] = b[n], s += b[n]; while (--n); return s; }
F int postptr(int* d, const int* s, const int* e) { int t = 0; do t += *d++ = *s++; while (s != e); return t; }
// each length left over from the loop unrolled
F unsigned lengths(void) {
  unsigned h = 0;
  for (int n = 1; n < 40; n++)
    h = h * 31 + postptr(a, b, b + n);
  return h;
}
F void back(int* d, const int* s, const int* e) { while (s > e) *--d = *--s ^ 5; }
F int multi(int n) { int i = 0; do { int x = b[i]; if (x & 1) x = -x; a[i] = x; } while (++i < n); return i; }
// ints with other steps and exits, up to the ends of their range
F int pairs(int m, int n) { int i; for (i = m; i < n; i += 2) { int s = b[i - m]; a[i] = s * b[i]; a[i + 1] = b[i + 1] * s; } return i; }
F int first(int m, int n) { int i; for (i = m; i <= n; i++) { int j = q[i]; if (b[j] * b[i] > 9000) break; a[j] = 0; } return i; }
F int last(int m, int n) { int i; for (i = n; i >= m; i--) { int j = q[i]; if (b[j] * b[i] > 9000) break; a[j] = i; } return i; }
F int top(int i, int* n) { for (*n = 0; i <= 2147483645; i += 3) a[++*n] ^= i; return i; }
F int bottom(int i, int* n) { for (*n = 0; i >= -2147483647; i -= 2) a[++*n] ^= i; return i; }
// counters of 8 and 16 bits around their end
F int ne8(u8 m, u8 n) { int s = 0; for (u8 i = m; i != n; i++) p[i] = q[i] + 1, s += i; return s; }
F void le8(u8 m, u8 n) { for (u8 i = m; i <= n; i++) p[i] = q[i] + 1; }
F int post8(u8 n) { int k = 0; do p[k] = q[k] + 1, k++; while (--n); return k; }
F int post16(u16 n) { u16 i = 65500; int s = 0; do s += b[(u16)(i + 36)]; while (++i != n); return s; }
F int down8(u8 m, u8 n) { int s = 0; for (u8 i = m; i != n; i--) p[i] = q[i] + 1, s++; return s; }

static void show(void) {
  unsigned h = 0;
  for (int i = 0; i < N; i++) {
    h = h * 31 + a[i] * 7u + p[i];
    a[i] = i;
    p[i] = i;
  }
  U(h);
}
// a signed step, which does not overflow, and an unsigned one, which wraps
F long long wraps(int c, unsigned n, int i, long long* p) {
  long long t = 0;
  for (unsigned k = 0; k < n; k++) {
    if (c & (1 << (k & 7))) {
      p[0] = i;
      i = i + 1;
      p[1] = i;
    } else {
      p[2] = t;
      i = (int)((unsigned)i + 1u);
      p[3] = i;
    }
    t += i;
  }
  return t;
}
F long long wraps2(unsigned n, int i) {
  long long t = 0;
  for (unsigned k = 0; k < n; k++) {
    i = (int)((unsigned)i + 5u) + 1;
    t += i;
  }
  return t;
}
int main(void) {
  for (int i = 0; i < N; i++)
    b[i] = i * 77 - 1000, q[i] = i * 13;
  show();
  for (int n = 1; n < 70; n = n * 2 + n % 3) {
    le(n), show(), ule(3, n), show(), ulle(2, n), show(), ne(1, n), show();
    down(n), show(), downto(2, n), show();
    I(count(a, b, n)), show(), I((long)countl(a, b, n)), show();
    I(post(3, n)), show(), I(postle(3, n)), I(postdown(n)), show();
    I(postptr(a, b, b + n)), show(), back(a + n, b + n, b), show(), I(multi(n)), show();
    NL;
  }
  le(-1), ule(1, 0), ulle(1, 0), ne(4, 4), down(0), downto(3, 3), downto(4, 2), show();
  I(count(a, b, 0)), I((long)countl(a, b, 0)), back(a, b, b), show();
  I(ne8(200, 40)), show(), I(ne8(7, 7)), le8(150, 254), show(), le8(9, 8), show();
  I(post8(0)), show(), I(post8(100)), show(), I(post16(90)), I(down8(30, 200)), show();
  NL;
  int k;
  I(pairs(3, 40)), I(pairs(9, 9)), I(pairs(2, -5)), show(), I(first(4, 90)), I(first(5, 4)), show(), I(last(2, 8)), I(last(60, 90)), show();
  I(top(2147483610, &k)), I(k), show(), I(bottom(-2147483600, &k)), I(k), show();
  NL;
  long long w[4];
  U(lengths()), I(wraps(0, 5, 0x7ffffffd, w)), I(wraps2(5, 0x7ffffff0)), I(wraps2(3, 0x7ffffffd));
  NL;
  return 0;
}
