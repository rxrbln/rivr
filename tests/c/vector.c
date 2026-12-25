// GNU C vectors: operators, conversions, shuffles, initializers, static functions
#include "rt.h"
typedef int V __attribute__((vector_size(16)));
typedef unsigned UV __attribute__((vector_size(16)));
typedef float F __attribute__((vector_size(16)));
typedef double D __attribute__((vector_size(16)));
typedef short S __attribute__((vector_size(16)));
typedef unsigned char B __attribute__((vector_size(16)));
typedef signed char C8 __attribute__((vector_size(8)));
typedef long long L __attribute__((vector_size(16)));
typedef float F2 __attribute__((vector_size(8)));
typedef float F8 __attribute__((vector_size(32), aligned(16)));
#define SHOW(...)                                             \
  do {                                                        \
    __typeof__(__VA_ARGS__) x_ = (__VA_ARGS__);               \
    for (unsigned q = 0; q < sizeof(x_) / sizeof(x_[0]); q++) \
      I((long long)(x_[q] * 4));                              \
    NL;                                                       \
  } while (0)
V ga = {1, -2, 3, 4}, gz;
F gf = {1.5f, 2, -3, 0.25f};
const V table[2] = {{1, 2, 3, 4}, 5, 6, 7, 8};
struct P {
  char c;
  V v;
} gp = {1, {9, 8}};
int n;
static int next(void) { return ++n; }
static V addv(V a, V b) { return a + b; }
static F mix(F a, F b, float t) { return a * (1 - t) + b * t; }
static struct P bump(struct P p) {
  p.v += 1;
  return p;
}
V* where(void) {
  n++;
  return &gz;
}
int main(void) {
  V a = ga, b = {5, 6, 7, 0};
  F f = gf, g = {2, 4, 8, 16};
  SHOW(a + b * 2 - 1);
  SHOW(f * g + f);
  SHOW(a < b);
  SHOW(f > g);
  SHOW((a == b) | (a != b));
  SHOW(-a);
  SHOW(~a);
  SHOW(a << 3);
  SHOW(a >> 1);
  SHOW((UV)a >> 28);
  SHOW(1 << b);
  SHOW(b % 4);
  SHOW(b / 2);
  S s = {1, 2, 3, 4, -5, -6, 32767, -32768};
  SHOW(s + s);
  SHOW(s * 3);
  SHOW(s >> 1);
  SHOW(s < 0);
  B u = {250, 251, 252, 253, 254, 255};
  SHOW(u + 5);
  SHOW(u - 1);
  SHOW(u >> 4);
  SHOW(u > 251);
  C8 c = {1, 2, 3, 4, 5, 6, 7, -128};
  SHOW(c + c);
  SHOW(-c);
  L l = {1ll << 40, -7};
  SHOW(l * 3);
  SHOW(l < 0);
  a += 1;
  SHOW(a);
  a <<= b;
  SHOW(a);
  a++;
  --a;
  SHOW(a++);
  SHOW(++a);
  f += 0.5f;
  f /= 2;
  SHOW(f);
  a[2] = 77;
  a[next()] += 3;
  SHOW(a);
  I(n);
  NL;
  *where() += 2 + ga;
  SHOW(gz);
  I(n);
  NL;
  where()[0][1] = 5;
  SHOW(gz);
  I((ga + ga)[2]);
  NL;
  SHOW((V)f);
  SHOW((F)((UV)f ^ 0x80000000u));
  F2 h = {1, 2};
  long long bits = (long long)h;
  h = (F2)bits;
  SHOW(h);
  D d = (D)(L){0x3ff0000000000000ll, 0x4000000000000000ll};
  SHOW(d);
  SHOW(d / 4);
  SHOW((S)(V){0x10001, 0x20002} * 3);
  SHOW(__builtin_shuffle(a, (V){3, 2, 1, 0}));
  SHOW(__builtin_shuffle(a, b, (V){0, 4, 7, 9}));
  SHOW(__builtin_shuffle(a, b));
  SHOW(__builtin_shufflevector(a, b, 0, 5, -1 + 1, 7));
  SHOW(__builtin_shufflevector(a, b, 7, 0));
  SHOW(__builtin_convertvector(f, V));
  SHOW(__builtin_convertvector(a, F));
  SHOW(__builtin_convertvector(h, D));
  SHOW(addv(a, b));
  SHOW(mix(f, g, 0.5f));
  SHOW(bump(gp).v);
  SHOW(table[1]);
  SHOW(table[1] + (V){1, 2, 3, 4});
  SHOW((V){1, 2} + 1);
  V arr[3] = {a, b, a + b};
  for (int i = 0; i < 3; i++) {
    arr[i] = arr[i] * i + arr[2 - i];
    SHOW(arr[i]);
  }
  F8 w = {1, 2, 3, 4, 5, 6, 7, 8};
  w = w * w;
  SHOW(w);
  F fs = {0};
  for (int i = 0; i < 10; i++)
    fs += f * (float)i;
  SHOW(fs);
  return 0;
}
