// rivr - benchmark of the UTF-8 kernels (tests/lib/utf8.rv) against the
// same loops in C at -O2 and -O3 -march=native: checks that all agree on
// the data, then prints MB/s, best of 5 runs over 64 MiB each; argv[1] is
// the rivr build's name, with argv[2] "c" also the C rows
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DECL(p) \
  int64_t p##utf8_ascii(const uint8_t*, int64_t); \
  int64_t p##utf8_count(const uint8_t*, int64_t); \
  void p##utf8_lead(uint8_t*, const uint8_t*, int64_t); \
  void p##latin1_utf16(uint16_t*, const uint8_t*, int64_t); \
  int64_t p##utf8_valid(const uint8_t*, int64_t);
DECL()
DECL(o2_)
DECL(o3_)

struct Impl {
  const char* name;
  int64_t (*ascii)(const uint8_t*, int64_t);
  int64_t (*count)(const uint8_t*, int64_t);
  void (*lead)(uint8_t*, const uint8_t*, int64_t);
  void (*latin1)(uint16_t*, const uint8_t*, int64_t);
  int64_t (*valid)(const uint8_t*, int64_t);
};

enum { N = 1 << 20, REPS = 64 };
static uint8_t ascii[N], mixed[N], out8[N];
static uint16_t out16[N];
static volatile int64_t sink;

static uint64_t seed = 1;
static uint32_t rnd(void) { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return (uint32_t)(seed >> 33); }
// mostly ASCII, an eighth 2-byte, a sixteenth each 3 and 4-byte characters
static void fill(void) {
  for (int i = 0; i < N; i++) ascii[i] = 0x20 + rnd() % 95;
  int n = 0;
  while (n + 4 <= N) {
    uint32_t r = rnd(), k = r % 16, cp = 0x20 + (r >> 8) % 95;
    if (k == 12 || k == 13) cp = 0x80 + (r >> 8) % 0x780;
    if (k == 14) { cp = 0x800 + (r >> 8) % 0xf800; if (cp >= 0xd800 && cp <= 0xdfff) cp -= 0x800; }
    if (k == 15) cp = 0x10000 + (r >> 8) % 0x100000;
    if (cp < 0x80) mixed[n++] = cp;
    else if (cp < 0x800) { mixed[n++] = 0xc0 | cp >> 6; mixed[n++] = 0x80 | (cp & 0x3f); }
    else if (cp < 0x10000) { mixed[n++] = 0xe0 | cp >> 12; mixed[n++] = 0x80 | (cp >> 6 & 0x3f); mixed[n++] = 0x80 | (cp & 0x3f); }
    else {
      mixed[n++] = 0xf0 | cp >> 18; mixed[n++] = 0x80 | (cp >> 12 & 0x3f);
      mixed[n++] = 0x80 | (cp >> 6 & 0x3f); mixed[n++] = 0x80 | (cp & 0x3f);
    }
  }
  while (n < N) mixed[n++] = 0x41;
}

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec * 1e-9;
}

// MB/s of kernel k of impl m, best of 5
static double rate(const struct Impl* m, int k) {
  double best = 1e30;
  for (int run = 0; run < 5; run++) {
    double t = now();
    for (int r = 0; r < REPS; r++) {
      switch (k) {
      case 0: sink = m->ascii(ascii, N); break;
      case 1: sink = m->count(mixed, N); break;
      case 2: m->lead(out8, mixed, N); break;
      case 3: m->latin1(out16, mixed, N); break;
      case 4: sink = m->valid(ascii, N); break;
      default: sink = m->valid(mixed, N); break;
      }
    }
    t = now() - t;
    if (t < best) best = t;
  }
  return (double)N * REPS / best / 1e6;
}

// the kernel whose results differ, null if all agree
static const char* differs(const struct Impl* a, const struct Impl* b) {
  static uint8_t o8[N];
  static uint16_t o16[N];
  if (a->ascii(ascii, N) != b->ascii(ascii, N) || a->ascii(mixed, N) != b->ascii(mixed, N)) return "ascii";
  if (a->count(mixed, N) != b->count(mixed, N)) return "count";
  if (a->valid(ascii, N) != b->valid(ascii, N) || a->valid(mixed, N) != b->valid(mixed, N) ||
      a->valid(mixed, N - 1) != b->valid(mixed, N - 1))
    return "valid";
  a->lead(out8, mixed, N);
  b->lead(o8, mixed, N);
  if (memcmp(out8, o8, N)) return "lead";
  a->latin1(out16, mixed, N);
  b->latin1(o16, mixed, N);
  return memcmp(out16, o16, sizeof o16) ? "latin1" : NULL;
}

int main(int argc, char** argv) {
  struct Impl impls[3] = {
    {argc > 1 ? argv[1] : "rivr", utf8_ascii, utf8_count, utf8_lead, latin1_utf16, utf8_valid},
    {"C -O2", o2_utf8_ascii, o2_utf8_count, o2_utf8_lead, o2_latin1_utf16, o2_utf8_valid},
    {"C -O3 -march=native", o3_utf8_ascii, o3_utf8_count, o3_utf8_lead, o3_latin1_utf16, o3_utf8_valid},
  };
  fill();
  for (int m = 1; m < 3; m++)
    if (differs(&impls[0], &impls[m])) {
      fprintf(stderr, "%s: %s differs from %s\n", impls[0].name, differs(&impls[0], &impls[m]), impls[m].name);
      return 1;
    }
  int all = argc > 2 && !strcmp(argv[2], "c");
  if (all) printf("%-22s %8s %8s %8s %8s %8s %8s  (MB/s)\n", "", "ascii", "count", "lead", "latin1", "valid-a", "valid-m");
  for (int m = 0; m < (all ? 3 : 1); m++) {
    printf("%-22s", impls[m].name);
    for (int k = 0; k < 6; k++) printf(" %8.0f", rate(&impls[m], k));
    printf("\n");
  }
  return 0;
}
