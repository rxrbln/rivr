// rivr - benchmark of Adler-32 (tests/lib/adler32.rv) against the same
// loops in C (bench.h) and zlib's adler32: checks that all agree, then
// prints MB/s over 64 MiB; argv[1] names the rivr build, argv[2] "c" adds
// the C rows
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "bench.h"
#include <zlib.h>

#define DECL(p) \
  uint32_t p##adler32_bytes(uint32_t, const uint8_t*, ptrdiff_t); \
  uint32_t p##adler32_sums(uint32_t, const uint8_t*, ptrdiff_t);
DECL()
DECL(s_)
DECL(o2_)
DECL(o3_)

typedef uint32_t (*Fn)(uint32_t, const uint8_t*, ptrdiff_t);
enum { N = 1 << 20, REPS = 64 };
static uint8_t data[N];

static uint32_t zlibAdler(uint32_t a, const uint8_t* p, ptrdiff_t n) { return (uint32_t)adler32(a, p, (uInt)n); }

static void row(const char* name, Fn classic, Fn sums) {
  printf("%-22s", name);
  Fn f[2] = {classic, sums};
  for (int k = 0; k < 2; k++) {
    if (!f[k]) { printf(" %8s", "-"); continue; }
    double t = BEST(for (int r = 0; r < REPS; r++) sink = f[k](1, data, N));
    printf(" %8.0f", (double)N * REPS / t / 1e6);
  }
  printf("\n");
}

int main(int argc, char** argv) {
  for (int i = 0; i < N; i++) data[i] = rnd() >> 8;
  uint32_t want = zlibAdler(1, data, N);
  Fn all[8] = {adler32_bytes, adler32_sums, s_adler32_bytes, s_adler32_sums, o2_adler32_bytes, o2_adler32_sums, o3_adler32_bytes,
              o3_adler32_sums};
  for (int k = 0; k < 8; k++)
    if (all[k](1, data, N) != want || all[k](1, data + 3, N - 7) != zlibAdler(1, data + 3, N - 7)) {
      fprintf(stderr, "adler32: build %d differs from zlib\n", k);
      return 1;
    }
  int c = argc > 2 && !strcmp(argv[2], "c");
  if (c) printf("%-22s %8s %8s  (MB/s)\n", "", "bytes", "sums");
  row(argc > 1 ? argv[1] : "rivr", adler32_bytes, adler32_sums);
  if (c) {
    row(cNames[0], s_adler32_bytes, s_adler32_sums);
    row(cNames[1], o2_adler32_bytes, o2_adler32_sums);
    row(cNames[2], o3_adler32_bytes, o3_adler32_sums);
    row("zlib", zlibAdler, 0);
  }
  return 0;
}
