// rivr - shared parts of the kernel benchmark drivers: the clock, the data
// generator, the best of 5 runs, and the C builds of the kernels (s_ -O2
// without vectorization, o2_ -O2, o3_ -O3 -march=native)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char* const cNames[3] = {"C -O2 scalar", "C -O2", "C -O3 -march=native"};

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

// the best time of 5 runs of statement s, in seconds
#define BEST(s) ({ \
  double best_ = 1e30; \
  for (int run_ = 0; run_ < 5; run_++) { \
    double t_ = now(); \
    s; \
    t_ = now() - t_; \
    if (t_ < best_) best_ = t_; \
  } \
  best_; })
