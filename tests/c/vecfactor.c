// products of vectors by the lanes of another: its lanes splat from one register, not across a store;
// doubled lanes; loops over arrays of vectors counted by an int whose upper half is not its extension
// modes: ext cpu
// flags: -ffp-contract=off -fno-associative-math
// codegen: arm64 - mul ops<=17
// codegen: x86-64 - mul ops<=26
// codegen: x86-64 - add ops<=19
// codegen: ppc64 power8 mul ops<=27
// codegen: ppc 7400 pick ops<=9
#include "rt.h"
typedef float F __attribute__((vector_size(16)));
typedef int V __attribute__((vector_size(16)));
typedef int V8 __attribute__((vector_size(32)));
#define N __attribute__((noinline))

N void mul(F* r, F* a, F* b) {
  for (int i = 0; i < 4; i++)
    r[i] = a[0] * b[i][0] + a[1] * b[i][1] + a[2] * b[i][2] + a[3] * b[i][3];
}
N void rows(float* r, float* a, float* b) {
  for (int i = 0; i < 4; i++)
    for (int j = 0; j < 4; j++)
      r[4 * i + j] = a[j] * b[4 * i + 3] + a[4 + j] * b[4 * i + 2] + a[8 + j] * b[4 * i + 1] + a[12 + j] * b[4 * i];
}
// r may be b: the factors after the first store are its new values
N void chain(F* r, F* a, float* b) {
  r[0] = a[0] * b[0] + a[1] * b[1];
  r[1] = a[2] * b[2] + a[3] * b[3];
}
N void dbl(F* r, F* a, int n) {
  F s = {0};
  for (int i = 0; i < n; i++)
    s += a[i] * 2;
  *r = s;
}
N void add(V* r, V* a, V* b, int n) {
  for (int i = 0; i < n; i++)
    r[i] = (a[i] + b[i]) ^ a[i];
}
N void addu(V* r, V* a, V* b, unsigned n, unsigned from) {
  for (unsigned i = from; i < n; i++)
    r[i] += a[i] - b[i];
}
N void down(V* r, V* a, int n, int to) {
  for (int i = n; i > to; i--)
    r[i] += a[i] * 3;
}
N int pick(V8* a, V8* b) {
  V8 v = *a + *b;
  return v[1] + v[6];
}

int main(void) {
  static F a[4], b[4], r[4];
  static V x[9], y[9], z[9];
  for (int i = 0; i < 16; i++) {
    ((float*)a)[i] = i + 1;
    ((float*)b)[i] = (i * 7 % 5) - 1.5f;
  }
  for (int i = 0; i < 36; i++) {
    ((int*)x)[i] = i * 1000003;
    ((int*)y)[i] = i * i - 50;
  }
  mul(r, a, b);
  for (int i = 0; i < 16; i++)
    putd(((float*)r)[i]);
  NL;
  rows((float*)r, (float*)a, (float*)b);
  for (int i = 0; i < 16; i++)
    putd(((float*)r)[i]);
  NL;
  chain(b, a, (float*)b);
  for (int i = 0; i < 8; i++)
    putd(((float*)b)[i]);
  NL;
  dbl(r, a, 4), dbl(r + 1, a, 0), dbl(r + 2, a, -3);
  putd(r[0][0]), putd(r[0][3]), putd(r[1][1]), putd(r[2][2]), NL;
  volatile long long big = 0x500000000ll;
  add(z, x, y, (int)(big + 7));
  addu(z, x, y, (unsigned)(big + 8), 1);
  add(z + 8, x, y, (int)(big + 0x80000000ll));
  addu(z + 8, x, y, (unsigned)big, 0);
  down(z, y, (int)(big + 8), (int)(big + 2));
  down(z, y, (int)(big - 1), (int)(big - 1));
  for (int i = 0; i < 36; i++)
    I(((int*)z)[i]);
  NL;
  I(pick((V8*)x, (V8*)y)), I(pick((V8*)y, (V8*)y)), NL;
  return 0;
}
