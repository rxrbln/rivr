// rivr - SciMark 2.0 benchmark (tests/lib/scimark.rv) against its C
// kernels (tests/bench/scimark, bench.h's builds) on the default problems:
// FFT of 1024, SOR 100 x 100, Monte Carlo, sparse 1000 x 1000 with 5000
// nonzeros, LU 100 x 100; MFLOPS by SciMark's counts, best of 5 runs of a
// fixed number of cycles, and the composite (their mean). The input data
// comes from the C generator; each build's results must equal the C -O2
// build's within 1e-10 (C builds may contract into fused multiply-adds);
// argv[1] names the rivr build, argv[2] "c" adds the C rows
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "bench.h"
#include <math.h>

typedef struct { int m[17], seed, i, j, haveRange; double left, right, width; } Rnd;

#define DECL(p, fft, inv, sor, mc, sp, lu, copy) \
  void p##fft(int, double*); void p##inv(int, double*); \
  void p##sor(int, int, double, double**, int); double p##mc(int); \
  void p##sp(int, double*, double*, int*, int*, double*, int); \
  int p##lu(int, int, double**, int*); void p##copy(int, int, double**, double**);
// rivr's sizes and counts are isize (ptrdiff_t)
void fft_transform(ptrdiff_t, double*);
void fft_inverse(ptrdiff_t, double*);
void sor_execute(ptrdiff_t, ptrdiff_t, double, double**, ptrdiff_t);
double montecarlo_integrate(ptrdiff_t);
void sparse_matmult(ptrdiff_t, double*, double*, int*, int*, double*, ptrdiff_t);
int lu_factor(ptrdiff_t, ptrdiff_t, double**, int*);
void array2d_copy(ptrdiff_t, ptrdiff_t, double**, double**);
static void rv_fft(int n, double* x) { fft_transform(n, x); }
static void rv_inv(int n, double* x) { fft_inverse(n, x); }
static void rv_sor(int m, int n, double w, double** g, int c) { sor_execute(m, n, w, g, c); }
static double rv_mc(int n) { return montecarlo_integrate(n); }
static void rv_sp(int m, double* y, double* v, int* row, int* col, double* x, int c) { sparse_matmult(m, y, v, row, col, x, c); }
static int rv_lu(int m, int n, double** a, int* pivot) { return lu_factor(m, n, a, pivot); }
static void rv_copy(int m, int n, double** b, double** a) { array2d_copy(m, n, b, a); }
#define CDECL(p) DECL(p, FFT_transform, FFT_inverse, SOR_execute, MonteCarlo_integrate, SparseCompRow_matmult, LU_factor, \
                      Array2D_double_copy)
CDECL(s_)
CDECL(o2_)
CDECL(o3_)
Rnd* o2_new_Random_seed(int);
double o2_Random_nextDouble(Rnd*);

struct Impl {
  const char* name;
  void (*fft)(int, double*);
  void (*inv)(int, double*);
  void (*sor)(int, int, double, double**, int);
  double (*mc)(int);
  void (*sp)(int, double*, double*, int*, int*, double*, int);
  int (*lu)(int, int, double**, int*);
  void (*copy)(int, int, double**, double**);
};
#define IMPL(name, p, a, b, c, d, e, f, g) {name, p##a, p##b, p##c, p##d, p##e, p##f, p##g}
#define CIMPL(name, p) IMPL(name, p, FFT_transform, FFT_inverse, SOR_execute, MonteCarlo_integrate, \
                            SparseCompRow_matmult, LU_factor, Array2D_double_copy)

enum { FFTN = 1024, SORN = 100, SPN = 1000, SPNZ = 5000, LUN = 100 };
static double fft0[2 * FFTN], fftx[2 * FFTN], sor0[SORN * SORN], sorg[SORN * SORN], spx[SPN], spy[SPN], spval[SPNZ];
static double lua[LUN * LUN], lulu[LUN * LUN];
static double *sorRows[SORN], *luA[LUN], *luLU[LUN];
static int spcol[SPNZ], sprow[SPN + 1], pivot[LUN];
// cycles per run, then SciMark's flops of one cycle
static const int cycles[5] = {2000, 1000, 4000000, 4000, 200};

static double flops(int k) {
  double n = FFTN, logn = 10;
  switch (k) {
  case 0: return (5.0 * n - 2) * logn + 2 * (n + 1);
  case 1: return (SORN - 1.0) * (SORN - 1.0) * 6.0;
  case 2: return 4.0;
  case 3: return (double)(SPNZ / SPN * SPN) * 2.0;
  default: return 2.0 * LUN * LUN * LUN / 3.0;
  }
}

// one run of kernel k: cycles c
static double run(const struct Impl* m, int k, int c) {
  double r = 0;
  switch (k) {
  case 0:
    for (int i = 0; i < c; i++) { m->fft(2 * FFTN, fftx); m->inv(2 * FFTN, fftx); }
    break;
  case 1:
    memcpy(sorg, sor0, sizeof sorg);
    m->sor(SORN, SORN, 1.25, sorRows, c);
    break;
  case 2: r = m->mc(c); break;
  case 3: m->sp(SPN, spy, spval, sprow, spcol, spx, c); break;
  default:
    // LU swaps row pointers; each run starts from the rows in order (the
    // cycles keep the permutation, as SciMark's harness does)
    for (int i = 0; i < LUN; i++) luLU[i] = &lulu[LUN * i];
    for (int i = 0; i < c; i++) { m->copy(LUN, LUN, luLU, luA); m->lu(LUN, LUN, luLU, pivot); }
    break;
  }
  return r;
}

static int near(const double* a, const double* b, int n) {
  for (int i = 0; i < n; i++)
    if (fabs(a[i] - b[i]) > 1e-10 * (1 + fabs(b[i]))) return 0;
  return 1;
}

static const char* const kernels[5] = {"FFT", "SOR", "Monte Carlo", "sparse", "LU"};
// the kernel where m does not compute what ref does on one cycle, -1 if none
static int differs(const struct Impl* m, const struct Impl* ref) {
  static double a[2 * FFTN], b[SORN * SORN];
  memcpy(fftx, fft0, sizeof fftx);
  ref->fft(2 * FFTN, fftx);
  memcpy(a, fftx, sizeof a);
  memcpy(fftx, fft0, sizeof fftx);
  m->fft(2 * FFTN, fftx);
  if (!near(fftx, a, 2 * FFTN)) return 0;
  run(ref, 1, 10);
  memcpy(b, sorg, sizeof b);
  run(m, 1, 10);
  if (!near(sorg, b, SORN * SORN)) return 1;
  if (run(m, 2, 100000) != run(ref, 2, 100000)) return 2;
  run(ref, 3, 1);
  memcpy(a, spy, sizeof spy);
  run(m, 3, 1);
  if (!near(spy, a, SPN)) return 3;
  run(ref, 4, 1);
  memcpy(b, lulu, sizeof lulu);
  run(m, 4, 1);
  return near(lulu, b, LUN * LUN) ? -1 : 4;
}

int main(int argc, char** argv) {
  struct Impl impls[4] = {
    IMPL(argc > 1 ? argv[1] : "rivr", rv_, fft, inv, sor, mc, sp, lu, copy),
    CIMPL(cNames[0], s_), CIMPL(cNames[1], o2_), CIMPL(cNames[2], o3_)};
  // SciMark's data in its order, from its generator
  Rnd* R = o2_new_Random_seed(101010);
  for (int i = 0; i < 2 * FFTN; i++) fft0[i] = o2_Random_nextDouble(R);
  for (int i = 0; i < SORN * SORN; i++) sor0[i] = o2_Random_nextDouble(R);
  for (int i = 0; i < SPN; i++) spx[i] = o2_Random_nextDouble(R);
  int nr = SPNZ / SPN;
  for (int i = 0; i < nr * SPN; i++) spval[i] = o2_Random_nextDouble(R);
  sprow[0] = 0;
  for (int r = 0; r < SPN; r++) {
    int step = r / nr < 1 ? 1 : r / nr;
    sprow[r + 1] = sprow[r] + nr;
    for (int i = 0; i < nr; i++) spcol[sprow[r] + i] = i * step;
  }
  for (int i = 0; i < LUN * LUN; i++) lua[i] = o2_Random_nextDouble(R);
  for (int i = 0; i < SORN; i++) sorRows[i] = &sorg[SORN * i];
  for (int i = 0; i < LUN; i++) { luA[i] = &lua[LUN * i]; luLU[i] = &lulu[LUN * i]; }
  int c = argc > 2 && !strcmp(argv[2], "c");
  for (int m = 0; m < (c ? 4 : 1); m++)
    if (m != 2 && differs(&impls[m], &impls[2]) >= 0) {
      fprintf(stderr, "%s: %s differs from %s\n", impls[m].name, kernels[differs(&impls[m], &impls[2])], impls[2].name);
      return 1;
    }
  if (c) printf("%-22s %8s %8s %8s %8s %8s %9s  (MFLOPS)\n", "", "FFT", "SOR", "MC", "sparse", "LU", "composite");
  for (int m = 0; m < (c ? 4 : 1); m++) {
    printf("%-22s", impls[m].name);
    double sum = 0;
    for (int k = 0; k < 5; k++) {
      memcpy(fftx, fft0, sizeof fftx);
      double t = BEST(sink = (int64_t)run(&impls[m], k, cycles[k]));
      double mf = flops(k) * cycles[k] / t / 1e6;
      sum += mf;
      printf(" %8.0f", mf);
    }
    printf(" %9.0f\n", sum / 5);
  }
  return 0;
}
