// vectors by value between rivr and the C compiler: compiled by both, by one as the functions and by the
// other (CALLER) as check(), which gives the number of the failing check
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifdef CALLER
#define F(sig, ...) sig;
#else
#define F(sig, ...) sig { __VA_ARGS__ }
#endif

// vectors of 8 bytes are in MMX registers on i386, and of 8 and fewer no type of Microsoft's compiler
#if defined(__i386__) || defined(_WIN32)
#define SMALL 0
#else
#define SMALL 1
#endif

typedef int I4 __attribute__((vector_size(16)));
typedef float F4 __attribute__((vector_size(16)));
typedef double D2 __attribute__((vector_size(16)));
typedef unsigned char B16 __attribute__((vector_size(16)));
typedef int I2 __attribute__((vector_size(8)));
typedef float F2 __attribute__((vector_size(8)));
typedef short S2 __attribute__((vector_size(4)));
typedef int I8 __attribute__((vector_size(32)));
struct One { I4 v; };
struct Two { F4 a, b; };
struct Four { I4 v[4]; };
struct Half { I2 a, b; };
struct Mix { I4 v; int i; };
struct FV { float a, b; I2 v; };
union UI { F4 v; int i[4]; };
union UF { F4 v; float f[4]; };

F(I4 add(I4 a, I4 b), return a + b;)
F(F4 last(int k, F4 a, double d, F4 b), return b * (float)d + a * (float)k;)
F(D2 swap(D2 a), D2 r = {a[1], a[0]}; return r;)
#if SMALL
F(I2 half(I2 a, F2 b, int k), I2 r = {a[0] + (int)b[1], a[1] * k}; return r;)
F(F2 fhalf(F2 a, I2 b), return a + (float)b[1];)
#ifdef __x86_64__  // (AAPCS64 has none of 4 bytes)
F(S2 word(S2 a, int k, S2 b), return a - b * (short)k;)
#endif
#endif
// more vectors than registers, with other arguments between them on the stack
F(I4 many(I4 a, I4 b, I4 c, I4 d, int k, I4 e, I4 f, I4 g, I4 h, float x, I4 i, char y, I4 j, struct Half l),
  return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j + k + (int)x + y + l.a[1];)
F(struct One one(struct One a, struct One b), a.v -= b.v; return a;)
F(struct Two two(struct Two a, F4 b, struct Two c), struct Two r = {a.b + b, c.a - a.a}; return r;)
F(struct Four four(struct Four a, I4 b), a.v[0] = a.v[3] + b; return a;)
F(struct Half halves(struct Half a, int k, struct Half b), struct Half r = {a.b + k, b.a}; return r;)
F(struct Mix mix(struct Mix a, I4 b), a.v += b; a.i++; return a;)
F(struct FV fv(struct FV a, F4 b), a.a += b[1]; a.v += 3; return a;)
F(union UI ui(union UI a, F4 b), a.v += b; return a;)
F(union UF uf(union UF a, F4 b), a.v -= b; return a;)
#if !defined(_WIN32) || defined(__AVX__)  // (clang splits it)
#define WIDE
F(int wide(int k, I8 a, I8 b), int r = k; for (int i = 0; i < 8; i++) r = r * 3 + a[i] - b[i]; return r;)
#endif
F(B16 call(B16 (*f)(B16, B16), B16 a, B16 b), B16 r = f(a, b); return r ^ b;)

#ifdef CALLER
static volatile int unit = 1;
static int isI(I4 v, int a, int b, int c, int d) { return v[0] == a && v[1] == b && v[2] == c && v[3] == d; }
static int isF(F4 v, float a, float b, float c, float d) { return v[0] == a && v[1] == b && v[2] == c && v[3] == d; }
B16 sub(B16 a, B16 b) { return a - b; }

int check(void) {
  int k = unit;
  I4 a = {k, 2, 3, 4}, b = {10, 20, 30, 40 * k};
  F4 x = {k, 2, 3, 4}, y = {8, 16 * k, 32, 64};
  I2 h = {5, 6 * k};
  F4 g = {1, 7 * k};
  if (!isI(add(a, b), 11, 22, 33, 44)) return 1;
  if (!isF(last(k + 1, x, 0.5, y), 6, 12, 22, 40)) return 2;
  D2 d = swap((D2){k, 3});
  if (d[0] != 3 || d[1] != 1) return 3;
#if SMALL
  F2 g2 = {1, 7 * k};
  I2 r2 = half(h, g2, k + 2);
  if (r2[0] != 12 || r2[1] != 18) return 4;
  F2 f2 = fhalf(g2, h);
  if (f2[0] != 7 || f2[1] != 13) return 5;
#ifdef __x86_64__
  S2 s = word((S2){9, 8}, k + 1, (S2){k, 3});
  if (s[0] != 7 || s[1] != 2) return 6;
#endif
#endif
  if (!isI(many(a, b, a, b, k, a, b, a, b, 2.5f, a, 3, b, (struct Half){h, h}), 337, 662, 987, 1312)) return 7;
  struct One o = one((struct One){a}, (struct One){b});
  if (!isI(o.v, -9, -18, -27, -36)) return 8;
  struct Two t = {x, y};
  t = two(t, x, (struct Two){y, x});
  if (!isF(t.a, 9, 18, 35, 68) || !isF(t.b, 7, 14, 29, 60)) return 9;
  struct Four q = four((struct Four){{a, b, a, b}}, a);
  if (!isI(q.v[0], 11, 22, 33, 44) || !isI(q.v[1], 10, 20, 30, 40) || !isI(q.v[3], 10, 20, 30, 40)) return 10;
  struct Half u = halves((struct Half){h, h + 1}, k, (struct Half){h * 2, h});
  if (u.a[0] != 7 || u.a[1] != 8 || u.b[0] != 10 || u.b[1] != 12) return 11;
  struct Mix m = mix((struct Mix){a, k}, b);
  if (!isI(m.v, 11, 22, 33, 44) || m.i != 2) return 12;
  struct FV v = fv((struct FV){k, 2, h}, g);
  if (v.a != 8 || v.b != 2 || v.v[0] != 8 || v.v[1] != 9) return 13;
  union UI ux = ui((union UI){x}, y);
  if (!isF(ux.v, 9, 18, 35, 68)) return 14;
  union UF uy = uf((union UF){y}, x);
  if (!isF(uy.v, 7, 14, 29, 60)) return 15;
#ifdef WIDE
  if (wide(k, (I8){k, 2, 3, 4, 5, 6, 7, 8}, (I8){0, 0, k}) != 11234) return 16;
#endif
  B16 c = call(sub, (B16)b, (B16)a);
  for (int i = 0; i < 16; i++)
    if (c[i] != (unsigned char)((((B16)b)[i] - ((B16)a)[i]) ^ ((B16)a)[i])) return 17;
  return 0;
}
#endif
