// Lanes read from computed vectors, products by one element, sums of vectors
// wider than the unit's, words only read as floats
// modes: ext cpu
// codegen: x86-64 - dot frame<=0
// codegen: x86-64 - dot ops<=12
// codegen: x86-64 - sum8 frame<=0
// codegen: arm64 - dot frame<=0
// codegen: arm64 - scale ops<=5
// codegen: arm64 - sum8 frame<=0
// codegen: x86-64 x86-64-v3 sum8 frame<=0
// codegen: x86-64 x86-64-v3 addi ops<=7
// codegen: ppc64 power8 sum8 ops<=33
// codegen: rv64 rva23 sum8 frame<=0
// codegen: i386 +sse2 dot ops<=14
#include "rt.h"
typedef float F __attribute__((vector_size(16)));
typedef double D __attribute__((vector_size(16), aligned(8)));
typedef int V __attribute__((vector_size(16)));
typedef long long L __attribute__((vector_size(16), aligned(8)));
typedef short H __attribute__((vector_size(16)));
typedef signed char B __attribute__((vector_size(16)));
typedef float F8 __attribute__((vector_size(32), aligned(16)));
typedef int V16 __attribute__((vector_size(64), aligned(16)));
#define N __attribute__((noinline))
N float dot(F* a, F* b) {
  F v = *a * *b;
  return v[0] + v[1] + v[2] + v[3];
}
N double dotd(D* a, D* b) {
  D v = *a * *b;
  return v[1] - v[0];
}
N int doti(V* a, V* b) {
  V v = *a + *b;
  return v[0] - v[1] + v[2] * v[3];
}
N long long dotl(L* a, L* b) {
  L v = *a + *b;
  return v[1] - v[0];
}
// narrow lanes extended by sign and zero
N int narrow(H* a, B* b) {
  H v = *a + *a;
  B w = *b ^ 1;
  return v[3] + (unsigned short)v[4] * 2 + w[5] + (unsigned char)w[15];
}
N long long wide(V* a) {
  V v = *a - 5;
  return (long long)v[2] + (unsigned)v[3];
}
// the vector is stored, a lane overwritten, one at a variable place
N float changed(F* r, F* a, int k) {
  F v = *a + 1;
  *r = v;
  (*r)[2] = 50;
  v[1] = 7;
  float x = v[0] + v[1];
  v[k & 3] = 9;
  return x + v[0] * 10 + v[3] * 100 + (*r)[2] * 1000;
}
// both 16-byte halves
N float ends(F8* a) {
  F8 v = *a * 2;
  return v[0] + v[3] * 10 + v[4] * 100 + v[7] * 1000;
}
// products and sums with one element or value
N void scale(F* r, F* a, float x) { *r = *a * x; }
N void element(F* r, F* a, F* b, float x) {
  r[0] = b[0] - a[0] * x;
  r[1] = a[1] * x + x;
  r[2] = (a[2] + x) * x;
  r[3] = a[0] * b[1][3] + a[1] * b[2][0];
}
N void elementd(D* r, D* a, double x) {
  r[0] = a[0] * x + a[1];
  r[1] = a[1] - a[0] * x;
}
N void sum8(F8* r, F8* a, int n) {
  F8 s = {0};
  for (int i = 0; i < n; i++)
    s += a[i] * 2;
  *r = s;
}
// a slot of parts, one of them exchanged
N void parts(V16* r, V16* a, int n) {
  V16 x = *a, y = x + 1;
  for (int i = 0; i < n; i++) {
    V16 t = x;
    x = y + a[i];
    y = t;
  }
  r[0] = x;
  r[1] = y;
}
typedef struct {
  float x, y, z, w;
} P;
N float copied(P* p, int i, float* q) {
  P v = p[i];
  *q = 100;
  return v.x * 1000 + v.y * 100 + v.z * 10 + v.w;
}
// the bits as an integer as well
N int bits(P* p, int i) {
  P v = p[i];
  union {
    float f;
    int i;
  } u;
  u.f = v.y;
  return u.i + (int)v.y;
}
N void addi(V* r, V* a, V* b) { *r = *a + *b; }
// integer loops shorter than a wide unit's vector
#define SHORT(T, U, name, len)                               \
  N void name(T* r, T* a, T* b, int k, int m) {              \
    for (int i = 0; i < (len); i++)                          \
      r[i] = a[i] + b[i];                                    \
    for (int i = 0; i < (len); i++)                          \
      r[i] = a[i] > b[i] ? r[i] * a[i] : (T)(b[i] >> k);     \
    for (int i = 0; i < (len); i++)                          \
      r[i] ^= (T)((U)a[i] >> 1) < (U)b[i] ? (T)m : (T)~b[i]; \
    for (int i = 0; i < (len); i++)                          \
      r[i] = r[i] < 0 ? -r[i] : r[i] < (T)m ? r[i]           \
                                            : (T)m + 1;      \
  }
SHORT(int, unsigned, int4, 4)
SHORT(int, unsigned, int5, 5)
SHORT(int, unsigned, int7, 7)
SHORT(short, unsigned short, short8, 8)
SHORT(short, unsigned short, short11, 11)
SHORT(signed char, unsigned char, char16, 16)
SHORT(signed char, unsigned char, char23, 23)
SHORT(long long, unsigned long long, long2, 2)
SHORT(long long, unsigned long long, long3, 3)
N int most(int* a, int n) {
  int m = 0;
  for (int i = 0; i < (n & 3) + 1; i++)
    m += a[i] * a[i];
  return m;
}
#define SHOW(p, n)                \
  do {                            \
    for (int q = 0; q < (n); q++) \
      I((long long)((p)[q] * 4)); \
    NL;                           \
  } while (0)
// a mask and its complement, one of them combined with another compare
N void either(H* o, const H* a, const H* b) {
  H x = *a, y = *b;
  *o = ((x > 2) & (x != y)) | (~(x > 2) & y);
}
// an and of two complements, one of them in two of these
N void neither(unsigned short* restrict d, const unsigned short* restrict a, const unsigned short* restrict b, int n) {
  for (int i = 0; i < n; i++)
    d[i] = ~a[i] & ~b[i];
}
N void neithers(unsigned short* restrict d, const unsigned short* restrict a, const unsigned short* restrict b, int n) {
  for (int i = 0; i < n; i++)
    d[i] = (~a[i] & ~b[i]) ^ (~b[i] & ~d[i]);
}
// a choice whose parts are those of another one
N void nested(unsigned char* restrict d, const unsigned char* restrict a, const unsigned char* restrict b,
              const unsigned char* restrict c, int n) {
  for (int i = 0; i < n; i++)
    d[i] = (a[i] < 9 ? (c[i] == a[i] ? ((a[i] >= 5 | c[i] != a[i]) == (a[i] < 9) ? a[i] : c[i]) : 0) : c[i]) ^
           (b[i] < c[i] ? b[i] : a[i]);
}
static void complements(void) {
  static unsigned short p[40], q[40], w[40];
  static unsigned char x[40], y[40], z[40], c[40];
  int t = 0, u = 0, k = 0;
  for (int i = 0; i < 40; i++)
    p[i] = i * 37, q[i] = i % 5 * 9000, x[i] = i % 13, y[i] = i * 7 % 11, z[i] = i % 3 ? i % 13 : i;
  neither(w, p, q, 40);
  for (int i = 0; i < 40; i++)
    t = (t * 31 + w[i]) % 1000003;
  neithers(w, p, q, 40);
  for (int i = 0; i < 40; i++)
    u = (u * 31 + w[i]) % 1000003;
  nested(c, x, y, z, 40);
  for (int i = 0; i < 40; i++)
    k = (k * 31 + c[i]) % 1000003;
  I(t), I(u), I(k), NL;
}
int main(void) {
  F f[4] = {{1, 2, 3, 4}, {5, 6, 7, 8}, {-1, 0, 0.5f, 9}, {2, 2, 2, 2}}, r[4];
  D d[2] = {{1.5, 2.5}, {-3, 4}}, e[2];
  V v[2] = {{1, 2, 3, 4}, {50, 60, 70, -80}};
  L l[2] = {{1LL << 40, -5}, {7, 1LL << 50}};
  H h = {1, -2, 3, -4000, -5000, 6, 7, 8};
  B b = {0, 1, 2, 3, 4, -128, 6, 7, 8, 9, 10, 11, 12, 13, 14, -9};
  I((long long)dot(f, f + 1)), I((long long)(dotd(d, d + 1) * 4)), I(doti(v, v + 1)), I(dotl(l, l + 1)), NL;
  I(narrow(&h, &b)), I(wide(v)), I(wide(v + 1)), NL;
  for (int k = 0; k < 4; k++)
    I((long long)changed(r, f + 1, k));
  NL;
  SHOW((float*)r, 4);
  F8 w[3] = {{1, 2, 3, 4, 5, 6, 7, 8}, {8, 7, 6, 5, 4, 3, 2, 1}, {1, 1, 1, 1, 2, 2, 2, 2}}, s;
  I((long long)ends(w)), NL;
  addi((V*)r, v, v + 1);
  SHOW((int*)r, 4);
  scale(r, f, 1.5f);
  SHOW((float*)r, 4);
  element(r, f, f + 1, 2);
  SHOW((float*)r, 16);
  elementd(e, d, 0.5);
  SHOW((double*)e, 4);
  for (int n = 0; n < 4; n++) {
    sum8(&s, w, n);
    SHOW((float*)&s, 8);
  }
  V16 m[3], o[2];
  for (int i = 0; i < 48; i++)
    ((int*)m)[i] = i * i;
  for (int n = 0; n < 4; n++) {
    parts(o, m, n);
    SHOW((int*)o, 32);
  }
  P p[2] = {{1, 2, 3, 4}, {5, 6, 7, 8}};
  I((long long)copied(p, 1, &p[1].z)), I((long long)p[1].z), I(bits(p, 0)), NL;
#define RUN(T, name)                                    \
  do {                                                  \
    T x[24], y[24], z[24];                              \
    for (int i = 0; i < 24; i++)                        \
      x[i] = i * 37 - 90, y[i] = 60 - i * 23, z[i] = 1; \
    name(z, x, y, 2, 77);                               \
    unsigned long long h = 0;                           \
    for (int i = 0; i < 24; i++)                        \
      h = h * 31 + (unsigned long long)z[i];            \
    U(h);                                               \
  } while (0)
  RUN(int, int4);
  RUN(int, int5);
  RUN(int, int7);
  NL;
  RUN(short, short8);
  RUN(short, short11);
  RUN(signed char, char16);
  RUN(signed char, char23);
  NL;
  RUN(long long, long2);
  RUN(long long, long3);
  NL;
  for (int n = 0; n < 4; n++)
    I(most((int*)v, n));
  NL;
  H g = {9, 8, 3, 7, 6, 6, 5, 4}, o1;
  either(&o1, &h, &g);
  SHOW((short*)&o1, 8);
  complements();
  return 0;
}
