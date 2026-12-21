// modes: obj jit
/* pointers, function pointers, strings, recursion, 64-bit arithmetic */
#include "rt.h"
#include <stdint.h>

typedef int Cmp(const void*, const void*);
static int cmpInt(const void* a, const void* b) {
  int x = *(const int*)a, y = *(const int*)b;
  return x < y ? -1 : x > y;
}
static void swap(char* a, char* b, unsigned n) {
  while (n--) {
    char t = *a;
    *a++ = *b;
    *b++ = t;
  }
}
static void sort(void* base, unsigned n, unsigned size, Cmp* cmp) {
  char* p = base;
  if (n < 2)
    return;
  unsigned last = 0;
  swap(p, p + n / 2 * size, size);
  for (unsigned i = 1; i < n; i++)
    if (cmp(p + i * size, p) < 0)
      swap(p + ++last * size, p + i * size, size);
  swap(p, p + last * size, size);
  sort(p, last, size, cmp);
  sort(p + (last + 1) * size, n - last - 1, size, cmp);
}
static int length(const char* s) {
  const char* e = s;
  while (*e)
    e++;
  return e - s;
}
static int twice(int v) { return 2 * v; }
static int thrice(int v) { return 3 * v; }
static int (*pick(int k))(int) { return k ? thrice : twice; }
static int apply(int (*fp)(int), int v) { return fp(v); }
static uint64_t mix(uint64_t h, uint32_t v) {
  h ^= v;
  h *= 0x100000001b3ull;
  return h << 13 | h >> 51;
}
static int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
static int even(int n);
static int odd(int n) { return n ? even(n - 1) : 0; }
static int even(int n) { return n ? odd(n - 1) : 1; }
static double many(int a, double b, char c, float d, long long e, double f, unsigned char g, int h, int i, double j, int k) {
  return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10 + k * 11;
}
static int rows(int (*m)[4], int n) {
  int s = 0;
  for (int i = 0; i < n; i++)
    for (int j = 0; j < 4; j++)
      s = s * 3 + m[i][j];
  return s;
}
static volatile int vol = 5;
static int absent(const int* p) { return p == 0; }

int main(void) {
  int v[] = {5, -2, 9, 0, 33, 7, -40, 2, 2};
  unsigned n = sizeof v / sizeof v[0];
  sort(v, n, sizeof *v, cmpInt);
  for (int* p = v; p < v + n; ++p)
    I(*p);
  NL;
  I(length("seven c")); I(pick(1)(5)); I(apply(pick(0), 4)); I(apply(&thrice, 4)); I((*pick(1))(2)); NL;
  uint64_t h = 0xcbf29ce484222325ull;
  for (uint32_t i = 0; i < 100; i++)
    h = mix(h, i * 2654435761u);
  U(h); U(h / 1000003); U(h % 1000003); I((int64_t)h / -977); I((int64_t)h % 977); NL;
  I(fib(20)); I(even(11)); I(odd(11)); putd(many(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11)); NL;
  int m[2][4] = {{1, 2, 3, 4}, {5, 6, 7, 8}};
  I(rows(m, 2)); int(*row)[4] = m + 1; I((*row)[2]); I(**m); I(*(m[1] + 1));
  char* s = "pointer" + 3; putstr(s); I(s[-1]); int** pp = &(int*){v}; I(**pp); I(pp[0][8]);
  vol += 2; I(vol++); I(vol); I(*(volatile int*)&vol);
  uintptr_t a = (uintptr_t)&v[3]; I(*(int*)(a - sizeof(int)) == v[2]); I(&v[4] > &v[2]); NL;
  I(__builtin_clz(1000)); I(__builtin_ctzll(1ull << 40)); I(__builtin_popcount(0xf0f0)); U(__builtin_bswap32(0x01020304)); NL;
  int (*fn)(const int*) = absent;
  if (!absent(0) || !fn(1 - 1) || absent(v)) return 1;
  return length(__func__) - 4;
}
