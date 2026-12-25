// Vectors whose values pass through memory: copies as other lanes, loops, slots
// of several vectors, partly overwritten and escaping ones
// codegen: x86-64 - mad ops<=8
// codegen: x86-64 - sum ops<=22
// codegen: x86-64 - wide ops<=10
// codegen: arm64 - mad ops<=7
// codegen: arm64 - sum ops<=21
#include "rt.h"
typedef float F __attribute__((vector_size(16)));
typedef int V __attribute__((vector_size(16)));
typedef double D __attribute__((vector_size(16), aligned(8)));
typedef float F8 __attribute__((vector_size(32), aligned(16)));
typedef float UF __attribute__((vector_size(16), aligned(4), may_alias));
#define NOINLINE __attribute__((noinline))
#define SHOW(p, n)                \
  do {                            \
    for (int q = 0; q < (n); q++) \
      I((long long)((p)[q] * 4)); \
    NL;                           \
  } while (0)
NOINLINE void mad(F* r, F* a, F* b, F* c) { *r = *a * *b + *c; }
NOINLINE void sum(F* r, F* a, int n) {
  F s = {0};
  for (int i = 0; i < n; i++)
    s += a[i] * 2;
  *r = s;
}
// the start value is a copy, two results
NOINLINE void from(F* r, F* a, F* b, int n) {
  F s = *a, t = s;
  for (int i = 0; i < n; i++)
    if (i & 1)
      s += b[i];
    else
      t = s;
  r[0] = s;
  r[1] = t;
}
// the destination overlaps a source
NOINLINE void shift(float* p) {
  UF v = *(UF*)p;
  v = v + 1;
  *(UF*)(p + 1) = v;
  *(UF*)(p + 3) = v;
}
// one lane changes between the store and the copy
NOINLINE void lane(V* r, V* a, int k, int x) {
  V v = *a + *a;
  v[k & 3] = x;
  *r = v;
}
NOINLINE void swap(V* a, V* b) {
  V x = *a + 1, y = *b + 2;
  for (int i = 0; i < 3; i++) {
    V t = x;
    x = y;
    y = t;
  }
  *a = x;
  *b = y;
}
NOINLINE void wide(F8* r, F8* a) { *r = *r * *a; }
NOINLINE void halves(D* r, double* p) {
  union {
    D v[2];
    double d[4];
  } u;
  for (int i = 0; i < 4; i++)
    u.d[i] = p[i] * 2;
  r[0] = u.v[1];
  r[1] = u.v[0];
}
NOINLINE void touch(V* p) { *p += 1; }
NOINLINE void escape(V* r, V* a, int n) {
  V v = *a + 3;
  for (int i = 0; i < n; i++)
    touch(&v);
  *r = v;
}
int main(void) {
  F f[5] = {{1, 2, 3, 4}, {5, 6, 7, 8}, {-1, 0, 0.5f, 9}, {2, 2, 2, 2}, {0, 1, 0, 1}}, r[2];
  mad(r, f, f + 1, f + 2);
  SHOW((float*)r, 4);
  for (int n = 0; n < 6; n += 5) {
    sum(r, f, n);
    SHOW((float*)r, 4);
    from(r, f, f, n);
    SHOW((float*)r, 8);
  }
  shift((float*)f);
  SHOW((float*)f, 8);
  V v[2] = {{1, 2, 3, 4}, {50, 60, 70, 80}}, w;
  lane(&w, v, 2, 99);
  SHOW((int*)&w, 4);
  swap(v, v + 1);
  SHOW((int*)v, 8);
  F8 x = {1, 2, 3, 4, 5, 6, 7, 8}, y = {8, 7, 6, 5, 4, 3, 2, 1};
  wide(&x, &y);
  SHOW((float*)&x, 8);
  double d[4] = {1, 2, 3, 4};
  D e[2];
  halves(e, d);
  SHOW((double*)e, 4);
  escape(&w, v, 4);
  SHOW((int*)&w, 4);
  return 0;
}
