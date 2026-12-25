// Vectors whose values pass through memory: copies as other lanes, loops, slots
// of several vectors, partly overwritten and escaping ones, copies made in
// parts, local copies read by element, one element repeated
// modes: ext cpu
// codegen: x86-64 - mad ops<=8
// codegen: x86-64 - sum ops<=22
// codegen: x86-64 - wide ops<=10
// codegen: arm64 - mad ops<=7
// codegen: arm64 - sum ops<=21
// codegen: arm64 - mat ops<=24
// codegen: x86-64 - mat ops<=29
// codegen: x86-64 x86-64-v3 wide ops<=6
// codegen: x86-64 x86-64-v3 twice frame<=0
// codegen: rv64 rva23 mad ops<=9
// codegen: rv64 rva23 wide ops<=14
// codegen: rv64 rva23 mat ops<=27
// codegen: rv64 rva23 mat frame<=0
// codegen: rv64 rva23 reps frame<=0
#include "rt.h"
typedef float F __attribute__((vector_size(16)));
typedef int V __attribute__((vector_size(16)));
typedef double D __attribute__((vector_size(16), aligned(8)));
typedef float F8 __attribute__((vector_size(32), aligned(16)));
typedef float UF __attribute__((vector_size(16), aligned(4), may_alias));
typedef float AF __attribute__((may_alias));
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
// b[i] through a local copy, its elements repeated
NOINLINE void mat(F* r, F* a, F* b) {
  for (int i = 0; i < 4; i++) {
    F v = b[i];
    r[i] = a[0] * (F){v[0], v[0], v[0], v[0]} + a[1] * (F){v[1], v[1], v[1], v[1]} + a[2] * (F){v[2], v[2], v[2], v[2]} +
           a[3] * (F){v[3], v[3], v[3], v[3]};
  }
}
NOINLINE void reps(F* r, F* a, float x) { *r = *a * (F){x, x, x, x}; }
NOINLINE void repi(V* r, V* a, int x) { *r = *a * (V){x, x, x, x} + (V){7, 7, 7, 7}; }
NOINLINE void almost(V* r, V* a, int x, int y) { *r = *a * (V){x, x, y, x}; }
// the source changes between the copy and its reads, also by aliases
NOINLINE float stale(F* p, F* q, AF* w) {
  F v = *p;
  *q = v + v;
  *w = 100;
  return v[0] * 1000 + v[1] * 100 + v[2] * 10 + v[3];
}
// words copied one after the other to an overlapping place
NOINLINE void smear(float* p) {
  union {
    F v;
    float f[4];
  } u;
  u.v = *(UF*)p * 2;
  p[1] = u.f[0];
  p[2] = u.f[1];
  p[3] = p[1] + u.f[2];
  p[4] = u.f[3];
}
NOINLINE void crossed(float* p, float* q) {
  union {
    F v;
    float f[4];
  } u;
  u.f[0] = p[0];
  q[0] = 50;
  u.f[1] = p[1];
  q[1] = 60;
  u.f[2] = p[2];
  q[2] = 70;
  u.f[3] = p[3];
  *(UF*)q = u.v + u.v;
}
// bytes, at any address
NOINLINE void bytes(V* r, const unsigned char* p) {
  union {
    V v;
    unsigned char b[16];
  } u;
  for (int i = 0; i < 16; i++)
    u.b[i] = p[i];
  *r = u.v + 1;
}
// one result to two places, a loop's variable of two vectors
NOINLINE void twice(F8* r, F8* s, F8* a, int n) {
  F8 v = {0};
  for (int i = 0; i < n; i++)
    v = v + a[i];
  *r = v;
  *s = v;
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
  F m[4] = {{1, 0, 0, 1}, {0, 2, 0, 1}, {0, 0, 3, 1}, {1, 1, 1, 1}}, o[4];
  mat(o, f, m);
  SHOW((float*)o, 16);
  mat(m, m, m);
  SHOW((float*)m, 16);
  reps(r, f, 1.5f);
  SHOW((float*)r, 4);
  repi(&w, v, 3);
  SHOW((int*)&w, 4);
  almost(&w, v, 3, 5);
  SHOW((int*)&w, 4);
  I((long long)stale(f, f, (float*)f + 3)), NL;
  I((long long)stale(f + 1, f + 2, (float*)f + 4)), NL;
  SHOW((float*)f, 12);
  smear((float*)f);
  SHOW((float*)f, 8);
  crossed((float*)f, (float*)f + 1);
  SHOW((float*)f, 8);
  crossed((float*)f, (float*)f + 9);
  SHOW((float*)f, 16);
  unsigned char c[20];
  for (int i = 0; i < 20; i++)
    c[i] = i * 17;
  bytes(&w, c + 3);
  for (int i = 0; i < 4; i++)
    I(((unsigned char*)&w)[i * 4 + 2]);
  NL;
  F8 z[2];
  twice(z, z + 1, &x, 0);
  SHOW((float*)z, 16);
  twice(z, z + 1, &x, 1);
  SHOW((float*)z, 16);
  escape(&w, v, 4);
  SHOW((int*)&w, 4);
  return 0;
}
