// rivr - benchmark of the CoreMark workloads (tests/lib/coremark.rv, a
// port; no CoreMark scores) against EEMBC's C sources (tests/bench/coremark,
// bench.h's builds): each build must give EEMBC's known CRCs of the 2K
// performance and validation runs, and the C -O2 build's final CRC; then
// iterations per second of the performance run, best of 5; argv[1] names
// the rivr build, argv[2] "c" adds the C rows
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "bench.h"

#define DECL(p) void p##coremark_run(int16_t, int16_t, int16_t, uint32_t, uint16_t*);
DECL()
DECL(s_)
DECL(o2_)
DECL(o3_)

typedef void (*Run)(int16_t, int16_t, int16_t, uint32_t, uint16_t*);
enum { ITER = 20000 };
static const uint16_t known[2][3] = {{0xe714, 0x1fd7, 0x8e3a}, {0xe3c1, 0x0747, 0x8d84}};

int main(int argc, char** argv) {
  const char* names[4] = {argc > 1 ? argv[1] : "rivr", cNames[0], cNames[1], cNames[2]};
  Run runs[4] = {coremark_run, s_coremark_run, o2_coremark_run, o3_coremark_run};
  uint16_t ref[4], out[4];
  o2_coremark_run(0, 0, 0x66, 100, ref);
  int c = argc > 2 && !strcmp(argv[2], "c");
  for (int m = 0; m < (c ? 4 : 1); m++)
    for (int v = 0; v < 2; v++) {
      runs[m](v ? 0x3415 : 0, v ? 0x3415 : 0, 0x66, 100, out);
      if (out[0] != known[v][0] || out[1] != known[v][1] || out[2] != known[v][2] || (!v && out[3] != ref[3])) {
        fprintf(stderr, "%s: CRCs %04x %04x %04x %04x\n", names[m], out[0], out[1], out[2], out[3]);
        return 1;
      }
    }
  if (c) printf("%-22s %10s  (CoreMark workloads, a port: no CoreMark scores)\n", "", "iter/s");
  for (int m = 0; m < (c ? 4 : 1); m++) {
    double t = BEST(runs[m](0, 0, 0x66, ITER, out));
    printf("%-22s %10.0f\n", names[m], ITER / t);
  }
  return 0;
}
