/* rivr - loops around loops as a random generator found them: values read ahead of an inner loop, inner loops
   side by side, a sum no step changes, one that goes round once, lengths kept in memory, conditions,
   an inner loop entered from two blocks or tested at its end, counts of shifts
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
// flags: -O3
#include "rt.h"

#define NI __attribute__((noinline))
#define N 40
#define M 140
static unsigned h;

NI void ahead(unsigned* restrict d, const unsigned* a, const unsigned* b, int n, int m) {
  for (int i = 3; i < n; i++) {
    unsigned s = 0;
    {
      const unsigned* p = a + i;
      for (int j = 0; j < m; j++)
        s += *p;
    }
    {
      const unsigned* p = b;
      for (int j = 0; j < m; j++, p++)
        s = *p * *p;
    }
    d[i] = s;
  }
}
NI void two(unsigned* restrict d, const unsigned* a, const unsigned* b, int n, int m) {
  for (int i = 1; i < n; i++) {
    const unsigned *p = a + i, *q = b;
    unsigned s = 0, t = 0;
    for (int j = 0; j < m; j++, p++, q++)
      s += j * *q + *p;
    p = a + i;
    for (int j = 0; j < m; j++, p++)
      t += *p * *p;
    d[i] = s ^ t;
  }
}
NI void walk(unsigned* restrict d, const unsigned* a, const unsigned* b, int n, int m) {
  for (int i = 0; i < n; i++) {
    unsigned s = 0;
    const unsigned* q = b;
    for (int j = 0; j < m; j++, q++) {
      unsigned e = j - *q;
      s += e * e;
    }
    d[i] = s - a[i];
  }
}
NI void fixed(short* restrict d, const short* a, const short* b, int n, int m) {
  for (int i = 1; i < n; i++) {
    int s = 0;
    for (int j = 0; j < m; j++)
      s += b[j];
    d[i] += s + 1;
  }
}
NI void once(int* restrict d, const int* a, const int* b, int n, int m) {
  for (unsigned i = 3; i < (unsigned)n; i++) {
    int s = a[i];
    for (unsigned j = 0; j < 1; j++)
      s += b[j] * j;
    d[i] = s + m;
  }
}
NI void dots(short* restrict d, const short* a, const short* b, unsigned n, unsigned m) {
  int all = 0;
  for (unsigned i = 1; i < n; i++) {
    int s = d[i], t = 0;
    for (unsigned j = 0; j < m; j++)
      s += a[i * 2 + j] * b[j];
    for (unsigned j = 0; j < m / 2; j++)
      t += b[j] * a[i * 2 + j];
    d[i] += s;
    all += t;
  }
  d[0] = all;
}
NI void ordered(float* restrict d, const float* a, const float* b, int n, int m) {
  for (int i = m & 1; i < n; i++) {
    float s = d[i];
    for (int j = 0; j < 1; j++) {
      if (a[i] == a[i])
        s += b[0];
      if ((float)i == 5)
        break;
    }
    d[i] = s;
  }
}
NI void some(unsigned char* restrict d, const unsigned char* a, const unsigned char* b, long n, long m) {
  for (long i = 1; i < n; i++) {
    if (b[i] > m)
      continue;
    int s = a[i];
    for (long j = 0; j < 1; j++) {
      int e = b[i] - a[j * 2];
      s += e * e;
    }
    d[i] = s;
  }
}
NI void entered(int* restrict d, const int* a, const int* b, int n, int m) {
  for (int i = 0; i < n; i++) {
    int s = 0;
    for (int k = 0; k < 3; k++) {
      if (b[k] > 2)
        d[i] = s;
      for (int j = 0; j < m; j++)
        s += a[i + j] * b[j];
    }
    d[i] ^= s;
  }
}
NI void tested(short* restrict d, const unsigned short* a, const unsigned short* b, int n, int m) {
  for (int i = 0; i < n; i++) {
    const unsigned short* p = a + i;
    int s = 0, j = 0;
    do {
      s += p[j] * b[j] + *a * b[j];
    } while (++j < m);
    d[i] = s;
  }
}
/* counts of more bits than a lane's */
NI void shifted(unsigned short* restrict d, const unsigned short* a, const unsigned short* b, int n, int m) {
  for (int i = 0; i < n; i++) {
    unsigned s = b[0];
    for (int j = 0; j < 8; j++)
      s += (unsigned)a[i + j] << m % 32;
    d[i] = s;
  }
}

#define TEST(f, T)                                         \
  static T f##A[N * 2 + M], f##B[N + M], f##D[N];          \
  h = 0;                                                   \
  for (int i = 0; i < N * 2 + M; i++)                      \
    f##A[i] = (T)(i * 7 % 23 % 9);                         \
  for (int i = 0; i < N + M; i++)                          \
    f##B[i] = (T)(i * 5 % 17 % 7);                         \
  for (int n = 0; n <= N; n += n < 9 ? 1 : 31)             \
    for (int m = 0; m < M; m += m < 9 ? 1 : m < 30 ? 7     \
                                                   : 50) { \
      for (int i = 0; i < N; i++)                          \
        f##D[i] = (T)(i & 7);                              \
      f(f##D, f##A, f##B, n, m);                           \
      for (int i = 0; i < N; i++)                          \
        h = h * 31 + (unsigned)(long long)f##D[i];         \
    }                                                      \
  U(h), NL

int main(void) {
  TEST(ahead, unsigned);
  TEST(two, unsigned);
  TEST(walk, unsigned);
  TEST(fixed, short);
  TEST(once, int);
  TEST(dots, short);
  TEST(ordered, float);
  TEST(some, unsigned char);
  TEST(entered, int);
  TEST(tested, unsigned short);
  TEST(shifted, unsigned short);
  return 0;
}
