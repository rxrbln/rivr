// rivr - shared parts of the kernel benchmark drivers: the clock, the data
// generator, the best of BENCH_RUNS (5) runs, and the C builds of the
// kernels (s_ -O2 without vectorization, o2_ -O2, o3_ -O3 -march=native,
// o3f_ that with -fassociative-math (reassociated float sums as rivr -O3),
// with BENCH_TCC t_ by tcc, none with BENCH_NOC, only o2_ and o3_ with
// BENCH_SCALAR); a driver declares them with C_BUILDS(C_DECL), its
// DECL(prefix), and lists them after rivr's with C_BUILDS(C_IMPL), its
// IMPL(name, prefix)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef BENCH_TCC
#define C_TCC(X) X(t_, "tcc")
#else
#define C_TCC(X)
#endif
#ifdef BENCH_NOC
#define C_BUILDS(X)
#define REF_AT 2
#elif defined BENCH_SCALAR
// a CPU without a vector unit: no unvectorized and reassociated builds
#define C_BUILDS(X) X(o2_, "C -O2") X(o3_, "C -O3 -march=native") C_TCC(X)
#define REF_AT 1
#else
#define C_BUILDS(X) X(s_, "C -O2 scalar") X(o2_, "C -O2") X(o3_, "C -O3 -march=native") X(o3f_, "C -O3 native assoc") C_TCC(X)
#define REF_AT 2
#endif
#define C_DECL(p, name) DECL(p)
#define C_IMPL(p, name) IMPL(name, p),
#define C_ONE(p, name) +1
// rivr's build and the C builds; the C -O2 build is the reference
enum { NBUILDS = 1 C_BUILDS(C_ONE), REF = REF_AT };

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec * 1e-9;
}

static uint64_t benchSeed = 1;
static uint32_t rnd(void) {
  benchSeed = benchSeed * 6364136223846793005ull + 1442695040888963407ull;
  return (uint32_t)(benchSeed >> 33);
}

static volatile int64_t sink;

// the best time of BENCH_RUNS runs of statement s, in seconds
#ifndef BENCH_RUNS
#define BENCH_RUNS 5
#endif
#define BEST(s) ({ \
  double best_ = 1e30; \
  for (int run_ = 0; run_ < BENCH_RUNS; run_++) { \
    double t_ = now(); \
    s; \
    t_ = now() - t_; \
    if (t_ < best_) best_ = t_; \
  } \
  best_; })
