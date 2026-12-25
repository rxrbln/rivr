// lanes read from computed vectors and sums of all, some or repeated lanes: reductions
// modulo the lanes' width, floats in their order, reads after calls and in branches
// modes: ext cpu
// codegen: x86-64 - sum ops<=10
// codegen: x86-64 x86-64-v3 sum ops<=9
// codegen: x86-64 x86-64-v3 dot4 frame<=0
// codegen: arm64 - sum ops<=7
// codegen: arm64 armv9 sum frame<=0
// codegen: rv64 rva23 sum frame<=0
// codegen: rv64 rva23 dot frame<=0
// codegen: ppc64 power8 sum frame<=32
// codegen: ppc64be power8 dot4 ops<=16
// flags: -ffp-contract=off -fno-associative-math
#include "rt.h"
typedef int V __attribute__((vector_size(16)));
typedef unsigned U4 __attribute__((vector_size(16)));
typedef long long L __attribute__((vector_size(16)));
typedef short H __attribute__((vector_size(16)));
typedef signed char B __attribute__((vector_size(16)));
typedef float F __attribute__((vector_size(16)));
typedef double D __attribute__((vector_size(16)));
typedef int V8 __attribute__((vector_size(32)));
typedef long long L4 __attribute__((vector_size(32)));
typedef float F8 __attribute__((vector_size(32)));
typedef double D4 __attribute__((vector_size(32)));
#define N __attribute__((noinline))

N int sum(V* a, V* b) {
  V v = *a + *b;
  return v[0] + v[1] + v[2] + v[3];
}
N int mixed(V* a, V* b, int x) {
  V v = *a ^ *b;
  return v[3] + x + (v[1] + v[0]) + x * 3 + v[2];
}
N int three(V* a, V* b) {
  V v = *a + *b;
  return v[0] + v[1] + v[3];
}
N int twice(V* a, V* b) {
  V v = *a + *b;
  return v[0] + v[1] + v[2] + v[3] + v[1];
}
N int minus(V* a, V* b) {
  V v = *a + *b;
  return v[0] + v[1] + v[2] - v[3];
}
N long long wide(V* a, V* b) {
  V v = *a + *b;
  return (long long)v[0] + v[1] + v[2] + v[3];
}
N unsigned long long uwide(U4* a, U4* b) {
  U4 v = *a + *b;
  return (unsigned long long)v[0] + v[1] + v[2] + v[3];
}
N int two(V* a, V* b, V* c) {
  V v = *a + *b, w = *a - *c;
  return v[0] + v[1] + w[0] + w[1] + v[2] + v[3] + w[2] + w[3];
}
N long long sumd(L* a, L* b) {
  L v = *a ^ *b;
  return v[0] + v[1];
}
N short sums(H* a, H* b) {
  H v = *a + *b;
  return v[0] + v[1] + v[2] + v[3] + v[4] + v[5] + v[6] + v[7];
}
N int sumh(H* a, H* b) {
  H v = *a + *b;
  return v[0] + v[1] + v[2] + v[3] + v[4] + v[5] + v[6] + v[7];
}
N signed char sumb(B* a, B* b) {
  B v = *a + *b;
  signed char s = 0;
  for (int i = 0; i < 16; i++)
    s += v[i];
  return s;
}
N int sum8(V8* a, V8* b) {
  V8 v = *a + *b;
  return v[0] + v[1] + v[2] + v[3] + v[4] + v[5] + v[6] + v[7];
}
N int low8(V8* a, V8* b) {
  V8 v = *a + *b;
  return v[0] + v[1] + v[2] + v[3];
}
N int high8(V8* a, V8* b) {
  V8 v = *a + *b;
  return v[4] + v[5] + v[6] + v[7];
}
N long long suml4(L4* a, L4* b) {
  L4 v = *a ^ *b;
  return v[0] + v[1] + v[2] + v[3];
}
N float dot(F* a, F* b) {
  F v = *a * *b;
  return v[0] + v[1] + v[2] + v[3];
}
N float back(F* a, F* b) {
  F v = *a * *b;
  return v[3] + v[2] + v[1] + v[0];
}
N float pairs(F* a, F* b) {
  F v = *a * *b;
  return (v[0] + v[1]) + (v[2] + v[3]);
}
N float acc(F* a, F* b, float s) {
  F v = *a * *b;
  return s + v[0] + v[1] + v[2] + v[3];
}
N float dot8(F8* a, F8* b) {
  F8 v = *a * *b;
  return v[0] + v[1] + v[2] + v[3] + v[4] + v[5] + v[6] + v[7];
}
N float some8(F8* a, F8* b) {
  F8 v = *a * *b;
  return v[6] - v[1] * v[4];
}
N double dotd(D* a, D* b) {
  D v = *a * *b;
  return v[0] + v[1];
}
N double dot4(D4* a, D4* b) {
  D4 v = *a * *b;
  return v[0] + v[1] + v[2] + v[3];
}
N double high4(D4* a, D4* b) {
  D4 v = *a * *b;
  return v[3] / v[2];
}
N int id(int x) { return x; }
N int call(V* a, V* b) {
  V v = *a + *b;
  int x = id(v[2]);
  return x * 3 + v[1] + v[0] + v[2] + v[3];
}
N int branch(V* a, V* b, int c) {
  V v = *a + *b;
  if (c)
    return v[0] + v[1] + v[2] + v[3];
  return c + v[2] * 2;
}
N int loop(V* a, int n) {
  int s = 0;
  for (int i = 0; i < n; i++) {
    V v = a[i] * a[i];
    s += v[0] + v[1] + v[2] + v[3];
  }
  return s;
}
N unsigned high32(U4* a, U4* b) {
  U4 v = *a * *b;
  return (v[1] >> 7) + (v[3] & 0xffff) + v[2];
}
N unsigned long long ext(U4* a, U4* b) {
  U4 v = *a + *b;
  return (unsigned long long)v[1] << 8 | v[2] >> 24;
}
N double zero(D* a, D* b) {
  D v = *a * *b;
  return 1 / (v[0] + v[1]);
}

N void scale(D* r, D* a, double s) { *r = *a * s + (D){0.5, 0.5}; }
N void scalef(F* r, F* a, float s) { *r = *a * s - 2; }
N void shift(L* r, L* a, int k) { *r = (*a << k) + (*a >> 3) * 5; }
#define ALIGN __attribute__((aligned(32)))
static int ia[16] ALIGN, ib[16] ALIGN, ic[16] ALIGN;
static short ha[8] ALIGN, hb[8] ALIGN;
static signed char ba[16] ALIGN, bb[16] ALIGN;
static long long la[4] ALIGN, lb[4] ALIGN;
static float fa[8] ALIGN, fb[8] ALIGN;
static double da[4] ALIGN, db[4] ALIGN;
int main() {
  for (int i = 0; i < 16; i++)
    ia[i] = 0x7ffffff0 - i * 77777777, ib[i] = i * 1234567 - 99, ic[i] = i * i * 7919, ba[i] = i * 37, bb[i] = 100 - i * 11;
  for (int i = 0; i < 8; i++)
    ha[i] = 32000 - i * 7001, hb[i] = i * 911, fa[i] = i & 1 ? 4096.0f * (i + 1) : 0.25f * (i + 1), fb[i] = i & 2 ? -1.5f : 1.75f;
  for (int i = 0; i < 4; i++)
    la[i] = 0x123456789abcdefll * (i + 3), lb[i] = ~0ll / (i + 1), da[i] = i & 1 ? 65536 : 0.75, db[i] = i > 1 ? -1.25 : 1.5;
  V *a = (V*)ia, *b = (V*)ib, *c = (V*)ic;
  I(sum(a, b)), I(mixed(a, b, 5)), I(three(a, b)), I(twice(a, b)), I(minus(a, b)), I(two(a, b, c)), NL;
  I(wide(a, b)), U(uwide((U4*)a, (U4*)b)), I(sumd((L*)la, (L*)lb)), I(suml4((L4*)la, (L4*)lb)), NL;
  I(sums((H*)ha, (H*)hb)), I(sumh((H*)ha, (H*)hb)), I(sumb((B*)ba, (B*)bb)), NL;
  I(sum8((V8*)a, (V8*)b)), I(low8((V8*)a, (V8*)b)), I(high8((V8*)a, (V8*)b)), NL;
  F *f = (F*)fa, *g = (F*)fb;
  D *d = (D*)da, *e = (D*)db;
  I(dot(f, g) * 8), I(back(f, g) * 8), I(pairs(f, g) * 8), I(acc(f, g, 0.9f) * 8), NL;
  I(dot8((F8*)f, (F8*)g) * 8), I(some8((F8*)f, (F8*)g)), NL;
  I(dotd(d, e)), I(dot4((D4*)d, (D4*)e)), I(high4((D4*)d, (D4*)e) * 8), NL;
  I(call(a, b)), I(branch(a, b, 1)), I(branch(a, b, 0)), I(loop(a, 4)), U(high32((U4*)a, (U4*)c)), U(ext((U4*)a, (U4*)b)), NL;
  // each order rounds to another sum
  float p[4] __attribute__((aligned(16))) = {1e30f, 1, -1e30f, 3}, q[4] __attribute__((aligned(16))) = {1, 1, 1, 1};
  I(dot((F*)p, (F*)q)), I(back((F*)p, (F*)q)), I(pairs((F*)p, (F*)q)), I(acc((F*)p, (F*)q, 5)), NL;
  double z[2] __attribute__((aligned(16))) = {-0.0, -0.0}, one[2] __attribute__((aligned(16))) = {1, 1};
  I(zero((D*)z, (D*)one) < 0), NL;
  D x;
  F y;
  L w;
  scale(&x, e, 4), scalef(&y, g, 8), shift(&w, (L*)la, 7);
  I(x[0] * 2), I(x[1] * 2), I(y[1]), I(y[2]), I(w[0]), I(w[1]), NL;
  return 0;
}
