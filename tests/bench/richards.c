// rivr - benchmark of Martin Richards' benchmark (tests/lib/richards.rv,
// virtual member functions) against the same classes in C++
// (tests/bench/richardsk.cpp, bench.h's builds): every build must give the
// packet and hold counts of the C version for 10000 and 1000000 idle task
// runs; then milliseconds per 1000000 runs, best of 5; argv[1] names the
// rivr build, argv[2] "c" adds the C++ rows
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "bench.h"

#define DECL(p) void p##richards(int64_t, int64_t*);
DECL()
DECL(s_)
DECL(o2_)
DECL(o3_)

typedef void (*Run)(int64_t, int64_t*);
static const int64_t known[2][3] = {{10000, 23246, 9297}, {1000000, 2326410, 930563}};

int main(int argc, char** argv) {
  const char* names[4] = {argc > 1 ? argv[1] : "rivr", "C++ -O2 scalar", "C++ -O2", "C++ -O3 -march=native"};
  Run runs[4] = {richards, s_richards, o2_richards, o3_richards};
  int c = argc > 2 && !strcmp(argv[2], "c");
  int64_t out[2];
  for (int m = 0; m < (c ? 4 : 1); m++)
    for (int k = 0; k < 2; k++) {
      runs[m](known[k][0], out);
      if (out[0] != known[k][1] || out[1] != known[k][2]) {
        fprintf(stderr, "%s: %lld runs: qpkt %lld hold %lld\n", names[m], (long long)known[k][0], (long long)out[0], (long long)out[1]);
        return 1;
      }
    }
  if (c) printf("%-22s %10s  (Richards, 1000000 idle task runs)\n", "", "ms");
  for (int m = 0; m < (c ? 4 : 1); m++) {
    double t = BEST(runs[m](1000000, out));
    printf("%-22s %10.1f\n", names[m], t * 1e3);
  }
  return 0;
}
