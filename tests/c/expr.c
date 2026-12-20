// modes: obj jit
// exit: 3
/* conversions, promotions, assignment operators, conditionals */
#include "rt.h"
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static int calls;
static int side(int v) {
  calls++;
  return v;
}
static unsigned char uc(int v) { return (unsigned char)v; }
static signed char sc(int v) { return (signed char)v; }

static void convert(int big, unsigned u, long long w) {
  signed char c = (signed char)big;
  unsigned char b = (unsigned char)big;
  short s = (short)big;
  I(c); I(b); I(s);
  I(c < b); I(-1 < u); I(-1 < (int)u); I((long long)-1 < u);
  U(u + w); I(b << 4); I((unsigned char)(b << 4)); U(~b); I(!b); I(-b);
  I(c >> 1); U((unsigned)c >> 28); I(c * b); I(w >> 33); U((uint64_t)w >> 33);
  bool t = big, f = 0.0, h = 0.25;
  I(t); I(f); I(h); I(t + h); NL;
}

static void compound(void) {
  unsigned char c = 250;
  c += 10; I(c);
  c -= 20; I(c);
  c *= 3; I(c);
  c /= 7; I(c);
  c <<= 3; I(c);
  c >>= 9; I(c);
  short s = -7;
  s /= 2; I(s);
  s %= 2; I(s);
  s -= 40000; I(s);
  int i = 5;
  i *= 2.5; I(i);
  i ^= 0xff; I(i);
  i &= ~1; I(i);
  i |= 1 << 10; I(i);
  double d = 1;
  d += i; d /= 4; putd(d);
  unsigned long long w = 1;
  w <<= 40; w -= 1; U(w);
  NL;
}

static void incdec(void) {
  int a[5] = {1, 2, 3, 4, 5}, *p = a, i = 0;
  I(*p++); I(*++p); I((*p)++); I(*p); I(--*p); I(p - a);
  a[i++] = 10; a[i++] += 20; I(i); I(a[0]); I(a[1]);
  i = i++ + ++i > 0 ? 7 : 8; I(i);
  a[side(2)] += side(5); I(calls); I(a[2]);
  a[side(3)]++; I(calls); I(a[3]);
  float f = 1.5f;
  f++; putd(f);
  char c = 127;
  c++; I((signed char)c);
  _Bool b = 1;
  b++; I(b);
  NL;
}

static void values(int x) {
  int a, b, c;
  a = b = c = x + 1; I(a + b + c);
  unsigned char n;
  int full = n = 300; I(full);
  I((a = 3, b = a * 2, a + b));
  I(x ? a : b); I(x > 100 ? 1 : x > 10 ? 2 : 3);
  I(sizeof(x ? 1 : 2.0)); I(sizeof(char) + sizeof 'a'); I(sizeof(a = 9)); I(a);
  I(x && side(0) || side(1)); I(calls);
  I(0 && side(1)); I(1 || side(1)); I(calls);
  const char* s = x ? "yes" : "no";
  putstr(s);
  I((x ? uc : uc)(257)); I(sc(200)); I((*uc)(258)); I((&uc)(259));
  void* v = x ? (void*)0 : &a; I(v == NULL); I(!v);
  NL;
}

static void floats(double d, float f, int i) {
  putd(d + f); putd(f * f); putd(i / 2 + i / 2.0); putd(-d); putd((float)d);
  I((int)d); I((unsigned char)200.7); I((long long)(d * 1e12)); U((unsigned long long)1e19);
  I(d > f); I(d != d); I(!d); I(f ? 1 : 0); putd(0x1.8p3); putd(1e-3); putd(.5f); putd(i);
  putd((unsigned)i * 1.0); putd((unsigned long long)-1);
  putd((float)0x8000008000000001ull); putd((float)0x4000004000000001ll);
  putd((float)-0x4000004000000001ll); I(sizeof(*(char (*)[(int)(long double)3])0)); NL;
}

static void consts(void) {
  I(INT_MIN); I(INT_MAX); U(UINT_MAX); I(LLONG_MIN); I(0x7fffffff); U(0xffffffff); I(2147483648); U(0xffffffffffffffff);
  I('\n'); I('\x41'); I('\101'); I('\''); I(sizeof "a\0b"); I("abc"[1]); I(10 / 3 * 3 + 10 % 3); I(-7 / 2); I(-7 % 3);
  I(1 ? 2 : 3); I(5 > 3 == 1); I(0b101); I(017); I(sizeof(1L) == sizeof(void*)); I(sizeof(1LL)); I(sizeof 1.0f); I('\377' < 0 || '\377' == 255);
  NL;
}

int main(void) {
  convert(-200, 3000000000u, -123456789012345ll);
  compound();
  incdec();
  values(42);
  floats(3.75, 1.25f, 7);
  consts();
  return 3;
}
