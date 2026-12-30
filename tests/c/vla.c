// only: x86-64 x32 i386 arm64 rv64 rv32 ppc ppc64 ppc64be x86-64-windows i386-windows i386-dos ppc-macos bfin
// modes: obj jit
/* C99 variable-length arrays (1D, 2D, typedef, ptr-to-VLA, loop StackRestore) and __builtin_alloca */
#include <float.h>
#include <stddef.h>
#include <stdint.h>
#include "rt.h"

void *alloca(size_t);

struct __attribute__((packed)) PackedBits {
  uint8_t tag;
  uint32_t a : 12;
  uint32_t b : 12;
};

static long long test_goto_vla(int iters, int n) {
  long long total = 0;
  int k = 0;
top:
  if (k < iters) {
    int buf[n];
    buf[0] = k & 7;
    buf[n - 1] = (k >> 3) & 7;
    total += buf[0] + buf[n - 1];
    k++;
    goto top;
  }
  return total;
}

static int test_packed_and_headers(void) {
  struct PackedBits pb = {0x5a, 0xabc, 0x321};
  if (pb.tag != 0x5a || pb.a != 0xabc || pb.b != 0x321)
    return 1;
  pb.a = 0x123;
  pb.b = 0xfed;
  if (pb.tag != 0x5a || pb.a != 0x123 || pb.b != 0xfed)
    return 2;
  if (LDBL_MANT_DIG < 53 || SIG_ATOMIC_MAX <= 0 || WINT_MAX <= 0 || WCHAR_MAX <= 0)
    return 3;
  return 0;
}

static long long sum10(long long a, long long b, long long c, long long d, long long e,
                       long long f, long long g, long long h, long long i, long long j) {
  return a + b + c + d + e + f + g + h + i + j;
}

static long long test_1d(int n) {
  int a[n];
  for (int i = 0; i < n; i++)
    a[i] = i * 3 + 1;
  int *p = a;
  long long s = (long long)sizeof(a);
  for (int i = 0; i < n; i++)
    s += p[i];
  return s;
}

static long long test_2d(int r, int c) {
  int m[r][c];
  for (int i = 0; i < r; i++)
    for (int j = 0; j < c; j++)
      m[i][j] = i * 100 + j;
  int (*p)[c] = m;
  long long s = (long long)sizeof(m) * 1000 + (long long)sizeof(m[0]);
  s += (long long)((p + r) - p);
  for (int i = 0; i < r; i++)
    for (int j = 0; j < c; j++)
      s += p[i][j] + m[i][j];
  return s;
}

static long long test_typedef(int r, int c) {
  typedef int Row[c];
  int orig_c = c;
  c = 999; /* must not affect Row */
  Row g[r];
  for (int i = 0; i < r; i++)
    for (int j = 0; j < orig_c; j++)
      g[i][j] = i + j;
  long long s = (long long)sizeof(g) + (long long)sizeof(Row);
  for (int i = 0; i < r; i++)
    for (int j = 0; j < orig_c; j++)
      s += g[i][j];
  return s;
}

static long long test_loop(int iters, int n) {
  long long total = 0;
  for (int k = 0; k < iters; k++) {
    int buf[n];
    buf[0] = k & 7;
    buf[n - 1] = (k >> 3) & 7;
    total += buf[0] + buf[n - 1];
  }
  return total;
}

static long long test_alloca(int n) {
  int *p = (int *)__builtin_alloca((size_t)n * sizeof(int));
  int *q = (int *)alloca((size_t)n * sizeof(int));
  int aligned = (((uintptr_t)p & 15) == 0) && (((uintptr_t)q & 15) == 0);
  for (int i = 0; i < n; i++) {
    p[i] = i + 1;
    q[i] = (i + 1) * 10;
  }
  long long s = sum10(p[0], p[1], p[2], p[3], q[0], q[1], q[2], q[3], aligned, n);
  return s;
}

int main(void) {
  if (test_goto_vla(100000, 128) != test_loop(100000, 128))
    return 1;
  if (test_packed_and_headers() != 0)
    return 2;
  I(test_1d(10));
  I(test_2d(3, 4));
  I(test_typedef(3, 5));
  I(test_loop(100000, 128));
  I(test_alloca(8));
  NL;
  return 0;
}
