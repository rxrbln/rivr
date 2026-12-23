// rivr C++ test (also of tests/shared/eh): many returns past growing chains of destructors, whose code they share
// flags: -std=c++17
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#ifndef THROWS
#include "tests/c/rt.h"
#endif

int trace;

struct D {
  int id;
  D(int i) : id(i) {}
  D(const D& o) : id(o.id + 50) {}
  ~D() { trace = trace * 3 + id; }
};
struct Pair {
  int a;
  float b;
};
struct Big {
  long v[5];
};
#ifdef THROWS
struct Boom {};
#define TRY try
#define CATCH catch (Boom&)
#define THROW throw Boom()
#else
#define TRY
#define CATCH if (k == 200)
#define THROW
#endif

static bool at(int k, int n) {
  if (k == n + 100)
    THROW;
  return k == n;
}

#define STEP(n, x) \
  D d##n(n);       \
  if (at(k, n))    \
  return x
#define STEPS(x)                \
  STEP(1, x);                   \
  STEP(2, x);                   \
  STEP(3, x);                   \
  for (int i = 0; i < 3; i++) { \
    STEP(4, x);                 \
    if (i == 1) {               \
      STEP(5, x);               \
      STEP(6, x);               \
      if (k == 20)              \
        break;                  \
    }                           \
    if (at(k, 7 + i))           \
      return x;                 \
  }                             \
  TRY {                         \
    STEP(10, x);                \
    STEP(11, x);                \
    {                           \
      STEP(12, x);              \
    }                           \
    STEP(13, x);                \
  }                             \
  CATCH {                       \
    trace += 1000;              \
    STEP(14, x);                \
    if (k == 111)               \
      return x;                 \
  }                             \
  STEP(15, x)

static int scalar(int k) {
  int s = k;
  STEPS((s += 3) * 7);
  return -1;
}
static void nothing(int k) { STEPS(); }
static Pair pieces(int k) {
  STEPS((Pair{k * 2, k * 0.5f}));
  return Pair{0, 0};
}
static Big memory(int k) {
  STEPS((Big{{k, k + 1, k + 2, k + 3, k + 4}}));
  return Big{};
}
// the result is one of the variables: kept
static D named(int k) {
  D r(k);
  STEPS(r);
  return r;
}
static D made(int k) {
  STEPS(D(k));
  return D(99);
}

template <class F>
static void all(F f) {
  for (int k = 0; k < 16; k++) {
    trace = 0;
    f(k);
    I(trace);
  }
  for (int k = 101; k < 116; k++) {
    trace = 0;
    TRY { f(k); }
    CATCH { trace += 7; }
    I(trace);
  }
  NL;
}

int main() {
  all([](int k) { I(scalar(k)); });
  all([](int k) { nothing(k); });
  all([](int k) {
    Pair p = pieces(k);
    I(p.a + (int)(p.b * 4));
  });
  all([](int k) {
    Big b = memory(k);
    I(b.v[0] + b.v[4]);
  });
  all([](int k) { I(named(k).id); });
  all([](int k) { I(made(k).id); });
}
