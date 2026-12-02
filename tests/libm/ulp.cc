// rivr - accuracy of the math library (tests/lib/math.rv, its symbols
// prefixed rv_) against the host's libm: the error in ulps against the
// long double function (the double functions) or the double one (the f32
// forms) over special values and random and log-uniform sweeps; exact
// functions must equal the host's bit for bit. Also counts results that
// differ from the host's double function. Exit 1 if a function exceeds its
// limit: 0 for the exact ones, 1 ulp, LIMIT2 (default 2.5) for those that
// round an intermediate: atan2 the quotient y / x, hypot the sum under sqrt,
// musl's hyperbolics expm1 or log1p (documented up to 2 ulp)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
#define F1(n)            \
  double rv_##n(double); \
  float rv_##n##f(float);
F1(sin)
F1(cos)
F1(tan) F1(asin) F1(acos) F1(atan) F1(exp) F1(expm1) F1(log) F1(log2) F1(log10) F1(log1p)
    F1(sinh) F1(cosh) F1(tanh) F1(cbrt) F1(floor) F1(ceil) F1(trunc) F1(round) F1(rint)
#undef F1
        double rv_asinh(double),
    rv_acosh(double), rv_atanh(double), rv_fabs(double), rv_nearbyint(double);
double rv_pow(double, double), rv_atan2(double, double), rv_hypot(double, double), rv_fmod(double, double);
double rv_remainder(double, double), rv_copysign(double, double), rv_nextafter(double, double);
float rv_powf(float, float), rv_atan2f(float, float), rv_hypotf(float, float), rv_fmodf(float, float);
float rv_remainderf(float, float), rv_copysignf(float, float), rv_fabsf(float), rv_ldexpf(float, int);
float rv_frexpf(float, int*);
double rv_remquo(double, double, int*), rv_frexp(double, int*), rv_modf(double, double*);
double rv_ldexp(double, int), rv_scalbn(double, int);
bool rv_isnan(double), rv_isinf(double), rv_isfinite(double), rv_signbit(double);
}

static uint64_t seed = 0x9e3779b97f4a7c15;
static uint64_t rnd() {  // splitmix64
  uint64_t z = (seed += 0x9e3779b97f4a7c15);
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9;
  z = (z ^ (z >> 27)) * 0x94d049bb133111eb;
  return z ^ (z >> 31);
}
static double bits(uint64_t u) {
  double d;
  memcpy(&d, &u, 8);
  return d;
}
static uint64_t ubits(double d) {
  uint64_t u;
  memcpy(&u, &d, 8);
  return u;
}
static uint32_t fbits(float f) {
  uint32_t u;
  memcpy(&u, &f, 4);
  return u;
}
static double uni(double a, double b) { return a + (b - a) * (rnd() >> 11) * 0x1p-53; }
// random sign, exponent in [lo, hi], random significand
static double logu(int lo, int hi) {
  int e = lo + (int)(rnd() % (uint64_t)(hi - lo + 1));
  double m = 1.0 + (rnd() >> 12) * 0x1p-52;
  return (rnd() & 1 ? -1 : 1) * ldexp(m, e);
}
static double pos(int lo, int hi) { return fabs(logu(lo, hi)); }
static double anyd() { return bits(rnd()); }
// integers and halves, quarters near and beyond 2^52
static double halves() {
  int k = rnd() % 56;
  double i = (double)(int64_t)(rnd() >> (63 - k));
  return (rnd() & 1 ? -i : i) * ldexp(1, -(int)(rnd() % 3));
}

static const double SPECIAL[] = {0.0, 0x1p-1074, 0x0.fffffffffffffp-1022, 0x1p-1022, 0x1p-60, 0x1p-27, 1e-10, 0.25, 0.5,
                                 0.5493061443340548, 0.75, 0.9999999999999999, 1.0, 1.0000000000000002, 1.5, 1.5707963267948966, 2.0, 3.0,
                                 3.141592653589793, 4.71238898038469, 6.283185307179586, 10.0, 22.0, 100.0, 709.782712893384, 709.79, 710.0,
                                 745.1332191019411, 746.0, 1e22, 0x1p52, 0x1p52 + 1, 0x1p53, 1e300, 0x1.fffffffffffffp1023, 6381956970095103.0 * 0x1p797,
                                 INFINITY, NAN};
static const int NSPECIAL = sizeof(SPECIAL) / sizeof(SPECIAL[0]);
static double special(int i) { return i < NSPECIAL ? SPECIAL[i] : -SPECIAL[i - NSPECIAL]; }

// |got - ref| in units of the double (or float) grid at ref, infinity as 2^1024 (2^128)
static long double ulps(long double got, long double ref, bool f32) {
  int emax = f32 ? 128 : 1024, p = f32 ? 24 : 53, emin = f32 ? -149 : -1074;
  if (std::isnan(ref) || std::isnan(got))
    return std::isnan(ref) && std::isnan(got) ? 0 : INFINITY;
  if (ref == 0 && got == 0)
    return std::signbit(ref) != std::signbit(got) ? INFINITY : 0;
  long double r = f32 ? (long double)(float)ref : (long double)(double)ref;
  if (std::isinf(r) && got == r)
    return 0;
  if (std::isinf(got))
    got = copysignl(ldexpl(1, emax), got);
  if (std::isinf(ref))
    ref = copysignl(ldexpl(1, emax), ref);
  if (ref == 0)
    return fabsl(got) / ldexpl(1, emin);
  int e;
  frexpl(ref, &e);
  return fabsl(got - ref) / ldexpl(1, e - p > emin ? e - p : emin);
}

struct Stat {
  const char* name;
  long double max = 0;
  double at = 0, at2 = 0;
  long n = 0, diff = 0;
  void add(long double u, double x, double y, bool differs) {
    n++;
    diff += differs;
    if (u > max || (std::isnan(u) && !std::isnan(max))) {
      max = u;
      at = x;
      at2 = y;
    }
  }
};
static int failed = 0;
static void report(Stat& s, double limit) {
  bool bad = !(s.max <= limit);
  failed += bad;
  printf("%-11s %9.4Lf ulp %10ld tests %8ld differ from libm  max at %a %a%s\n", s.name, s.max, s.n, s.diff, s.at, s.at2,
         bad ? "  FAIL" : "");
}
static bool same(double a, double b) { return ubits(a) == ubits(b) || (a != a && b != b); }
static bool samef(float a, float b) { return fbits(a) == fbits(b) || (a != a && b != b); }

typedef double (*Gen)();
struct Gens {
  Gen g;
  long n;
};

static long N = 200000;
static double LIMIT2 = 2.5;

static void test1(const char* name, double (*f)(double), long double (*ref)(long double), double (*lib)(double),
                  float (*ff)(float), float (*libf)(float), Gens* gens, double limit, bool exact) {
  Stat s{name}, sf{nullptr};
  char fname[32];
  snprintf(fname, sizeof fname, "%sf", name);
  sf.name = fname;
  auto one = [&](double x) {
    double got = f(x), l = lib(x);
    long double u = exact ? (same(got, l) ? 0 : INFINITY) : ulps(got, ref(x), false);
    s.add(u, x, 0, !same(got, l));
    if (ff) {
      float xf = (float)x, gf = ff(xf), lf = libf(xf);
      long double uf = exact ? (samef(gf, lf) ? 0 : INFINITY) : ulps(gf, lib(xf), true);
      sf.add(uf, xf, 0, !samef(gf, lf));
    }
  };
  for (int i = 0; i < 2 * NSPECIAL; i++) {
    double x = special(i);
    for (int k = -2; k <= 2; k++)
      one(std::isfinite(x) && x != 0 ? bits(ubits(x) + k) : x);
  }
  for (Gens* g = gens; g->g; g++)
    for (long i = 0; i < g->n * N / 100; i++)
      one(g->g());
  report(s, limit);
  if (ff)
    report(sf, exact ? 0 : 1.0);
}

static void test2(const char* name, double (*f)(double, double), long double (*ref)(long double, long double),
                  double (*lib)(double, double), float (*ff)(float, float), float (*libf)(float, float), Gens* gens,
                  double limit, bool exact) {
  Stat s{name}, sf{nullptr};
  char fname[32];
  snprintf(fname, sizeof fname, "%sf", name);
  sf.name = fname;
  auto one = [&](double x, double y) {
    double got = f(x, y), l = lib(x, y);
    long double u = exact ? (same(got, l) ? 0 : INFINITY) : ulps(got, ref(x, y), false);
    s.add(u, x, y, !same(got, l));
    if (ff) {
      float xf = (float)x, yf = (float)y, gf = ff(xf, yf), lf = libf(xf, yf);
      long double uf = exact ? (samef(gf, lf) ? 0 : INFINITY) : ulps(gf, lib(xf, yf), true);
      sf.add(uf, xf, yf, !samef(gf, lf));
    }
  };
  for (int i = 0; i < 2 * NSPECIAL; i++)
    for (int j = 0; j < 2 * NSPECIAL; j++)
      one(special(i), special(j));
  for (Gens* g = gens; g->g; g += 2)
    for (long i = 0; i < g->n * N / 100; i++) {
      double x = g[0].g();
      one(x, g[1].g());
    }
  report(s, limit);
  if (ff)
    report(sf, exact ? 0 : 1.0);
}

// pow's y for a result anywhere in [2^-1100, 2^1100]
static double pow_x;
static double powx() { return pow_x = pos(-1074, 1023); }
static double powy() { return uni(-1100, 1100) / log2(pow_x); }
static double powx1() { return pow_x = 1 + logu(-52, -8); }
static double powxn() { return pow_x = -pos(-12, 12); }
static double powyi() { return (double)((int64_t)(rnd() % 601) - 300); }
static double near1() { return 1 + uni(-0.3, 0.3); }
static double near1b() { return 1 + logu(-52, -2); }
static double pio2k() {
  double k = (double)(rnd() % 2000000);
  return bits(ubits(k * 1.5707963267948966) + (int)(rnd() % 5) - 2);
}

int main(int argc, char** argv) {
  if (argc > 1)
    N = atol(argv[1]);
  if (getenv("LIMIT2"))
    LIMIT2 = atof(getenv("LIMIT2"));
  // generators with their share of N in percent
  Gens trig[] = {{[] { return logu(-30, 1023); }, 100}, {[] { return uni(-10, 10); }, 50}, {pio2k, 50}, {nullptr, 0}};
  Gens inv1[] = {{[] { return uni(-1, 1); }, 100}, {[] { return logu(-60, 0); }, 50}, {nullptr, 0}};
  Gens atn[] = {{[] { return logu(-60, 80); }, 100}, {[] { return uni(-3, 3); }, 50}, {nullptr, 0}};
  Gens ex[] = {{[] { return uni(-746, 710); }, 100}, {[] { return logu(-60, 10); }, 50}, {nullptr, 0}};
  Gens exm[] = {{[] { return uni(-40, 710); }, 100}, {[] { return logu(-60, 5); }, 50}, {nullptr, 0}};
  Gens lg[] = {{[] { return fabs(anyd()); }, 100}, {near1, 50}, {near1b, 50}, {[] { return logu(-1074, 1023); }, 20}, {nullptr, 0}};
  Gens lg1p[] = {{[] { return pos(-60, 1023); }, 100}, {[] { return uni(-1, 1); }, 50}, {[] { return -pos(-60, -1); }, 50}, {nullptr, 0}};
  Gens hyp[] = {{[] { return uni(-711, 711); }, 100}, {[] { return logu(-60, 5); }, 50}, {nullptr, 0}};
  Gens th[] = {{[] { return uni(-25, 25); }, 100}, {[] { return logu(-60, 5); }, 50}, {nullptr, 0}};
  Gens ash[] = {{[] { return logu(-60, 1023); }, 100}, {[] { return uni(-4, 4); }, 50}, {nullptr, 0}};
  Gens ach[] = {{[] { return 1 + pos(-52, 1023); }, 100}, {[] { return uni(1, 3); }, 50}, {nullptr, 0}};
  Gens ath[] = {{[] { return uni(-1, 1); }, 100}, {[] { return logu(-60, -1); }, 50}, {nullptr, 0}};
  Gens all[] = {{anyd, 100}, {[] { return logu(-1074, 1023); }, 50}, {nullptr, 0}};
  Gens rnd1[] = {{anyd, 50}, {halves, 100}, {[] { return logu(-3, 60); }, 50}, {nullptr, 0}};

  test1("sin", rv_sin, sinl, sin, rv_sinf, sinf, trig, 1, false);
  test1("cos", rv_cos, cosl, cos, rv_cosf, cosf, trig, 1, false);
  test1("tan", rv_tan, tanl, tan, rv_tanf, tanf, trig, 1, false);
  test1("asin", rv_asin, asinl, asin, rv_asinf, asinf, inv1, 1, false);
  test1("acos", rv_acos, acosl, acos, rv_acosf, acosf, inv1, 1, false);
  test1("atan", rv_atan, atanl, atan, rv_atanf, atanf, atn, 1, false);
  test1("exp", rv_exp, expl, exp, rv_expf, expf, ex, 1, false);
  test1("expm1", rv_expm1, expm1l, expm1, rv_expm1f, expm1f, exm, 1, false);
  test1("log", rv_log, logl, log, rv_logf, logf, lg, 1, false);
  test1("log2", rv_log2, log2l, log2, rv_log2f, log2f, lg, 1, false);
  test1("log10", rv_log10, log10l, log10, rv_log10f, log10f, lg, 1, false);
  test1("log1p", rv_log1p, log1pl, log1p, rv_log1pf, log1pf, lg1p, 1, false);
  test1("cbrt", rv_cbrt, cbrtl, cbrt, rv_cbrtf, cbrtf, all, 1, false);
  test1("sinh", rv_sinh, sinhl, sinh, rv_sinhf, sinhf, hyp, LIMIT2, false);
  test1("cosh", rv_cosh, coshl, cosh, rv_coshf, coshf, hyp, LIMIT2, false);
  test1("tanh", rv_tanh, tanhl, tanh, rv_tanhf, tanhf, th, LIMIT2, false);
  test1("asinh", rv_asinh, asinhl, asinh, nullptr, nullptr, ash, LIMIT2, false);
  test1("acosh", rv_acosh, acoshl, acosh, nullptr, nullptr, ach, LIMIT2, false);
  test1("atanh", rv_atanh, atanhl, atanh, nullptr, nullptr, ath, LIMIT2, false);
  test1("floor", rv_floor, nullptr, floor, rv_floorf, floorf, rnd1, 0, true);
  test1("ceil", rv_ceil, nullptr, ceil, rv_ceilf, ceilf, rnd1, 0, true);
  test1("trunc", rv_trunc, nullptr, trunc, rv_truncf, truncf, rnd1, 0, true);
  test1("round", rv_round, nullptr, round, rv_roundf, roundf, rnd1, 0, true);
  test1("rint", rv_rint, nullptr, rint, rv_rintf, rintf, rnd1, 0, true);
  test1("nearbyint", rv_nearbyint, nullptr, nearbyint, nullptr, nullptr, rnd1, 0, true);
  test1("fabs", rv_fabs, nullptr, fabs, rv_fabsf, fabsf, all, 0, true);

  Gens pw[] = {{powx, 100}, {powy, 0}, {powx1, 50}, {powy, 0}, {powxn, 30}, {powyi, 0}, {[] { return logu(-100, 100); }, 30}, {[] { return uni(-10, 10); }, 0}, {nullptr, 0}};
  Gens a2[] = {{[] { return logu(-1074, 1023); }, 50}, {[] { return logu(-1074, 1023); }, 0}, {[] { return pow_x = logu(-20, 20); }, 50}, {[] { return pow_x * uni(-3, 3); }, 0}, {nullptr, 0}};
  Gens md[] = {{[] { return logu(-1074, 1023); }, 100}, {[] { return logu(-1074, 1023); }, 0}, {halves, 50}, {[] { return logu(-3, 10); }, 0}, {anyd, 30}, {anyd, 0}, {nullptr, 0}};
  test2("pow", rv_pow, powl, pow, rv_powf, powf, pw, 1, false);
  test2("atan2", rv_atan2, atan2l, atan2, rv_atan2f, atan2f, a2, LIMIT2, false);
  test2("hypot", rv_hypot, hypotl, hypot, rv_hypotf, hypotf, a2, LIMIT2, false);
  test2("fmod", rv_fmod, nullptr, fmod, rv_fmodf, fmodf, md, 0, true);
  test2("remainder", rv_remainder, nullptr, remainder, rv_remainderf, remainderf, md, 0, true);
  test2("copysign", rv_copysign, nullptr, copysign, rv_copysignf, copysignf, md, 0, true);
  test2("nextafter", rv_nextafter, nullptr, nextafter, nullptr, nullptr, md, 0, true);

  // the functions with more results or integer arguments, bit for bit
  Stat rq{"remquo"}, fx{"frexp"}, fxf{"frexpf"}, mf{"modf"}, ld{"ldexp"}, ldf{"ldexpf"}, cl{"classify"};
  for (long i = 0; i < 2 * N + 4 * NSPECIAL * NSPECIAL; i++) {
    bool sp = i < 4 * NSPECIAL * NSPECIAL;
    double x = sp ? special(i % (2 * NSPECIAL)) : (i & 1 ? anyd() : logu(-1074, 1023));
    double y = sp ? special(i / (2 * NSPECIAL)) : (i & 2 ? anyd() : logu(-1074, 1023));
    int q1, q2, e1, e2;
    double r1 = rv_remquo(x, y, &q1), r2 = remquo(x, y, &q2);
    // quo: the low 3 bits of the quotient, its sign that of x / y
    bool qok = ((q1 - q2) & 7) == 0 && (q1 == 0 || (q1 < 0) == (std::signbit(x) != std::signbit(y)));
    rq.add(same(r1, r2) && (r2 != r2 || qok) ? 0 : INFINITY, x, y, !same(r1, r2) || q1 != q2);
    r1 = rv_frexp(x, &e1), r2 = frexp(x, &e2);
    fx.add(same(r1, r2) && (!std::isfinite(x) || e1 == e2) ? 0 : INFINITY, x, 0, !same(r1, r2));
    float xf = (float)x, f1 = rv_frexpf(xf, &e1), f2 = frexpf(xf, &e2);
    fxf.add(samef(f1, f2) && (!std::isfinite(xf) || e1 == e2) ? 0 : INFINITY, xf, 0, !samef(f1, f2));
    double i1, i2;
    r1 = rv_modf(x, &i1), r2 = modf(x, &i2);
    mf.add(same(r1, r2) && same(i1, i2) ? 0 : INFINITY, x, 0, !same(r1, r2));
    int n = (int)(rnd() % 4400) - 2200;
    r1 = rv_ldexp(x, n), r2 = ldexp(x, n);
    ld.add(same(r1, r2) && same(rv_scalbn(x, n), r2) ? 0 : INFINITY, x, n, !same(r1, r2));
    f1 = rv_ldexpf(xf, n / 8), f2 = ldexpf(xf, n / 8);
    ldf.add(samef(f1, f2) ? 0 : INFINITY, xf, n / 8, !samef(f1, f2));
    bool ok = rv_isnan(x) == (bool)std::isnan(x) && rv_isinf(x) == (bool)std::isinf(x) &&
              rv_isfinite(x) == (bool)std::isfinite(x) && rv_signbit(x) == (bool)std::signbit(x);
    cl.add(ok ? 0 : INFINITY, x, 0, !ok);
  }
  Stat* more[] = {&rq, &fx, &fxf, &mf, &ld, &ldf, &cl};
  for (Stat* s : more)
    report(*s, 0);
  printf(failed ? "%d FAILED\n" : "all within their limits\n", failed);
  return failed != 0;
}
