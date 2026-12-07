// rivr - RISC-V latency and throughput probes for a CPU model (codegen/cpu.cc):
// cycles per operation of dependent chains and independent streams, by the
// cycle counter of perf_event; on a RISC-V host with V: g++ -O2 rvlat.cc -o
// rvlat; taskset -c N ./rvlat [probe]
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <linux/perf_event.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

static int fd = -1;
static uint64_t cycles() {
  uint64_t c = 0;
  if (read(fd, &c, sizeof c) != sizeof c)
    return 0;
  return c;
}

#define R4(x) x x x x
#define R16(x) R4(x) R4(x) R4(x) R4(x)
static const long N = 1 << 18;
static const int OPS = 16;
static uint8_t buf[4096] __attribute__((aligned(64)));
static double dbl[64] __attribute__((aligned(64)));

// N iterations of body (asm: %0 the count, %1 buf, %2 dbl) after setup, in
// cycles per op
#define BODY(name, setup, body, ops)                                                      \
  static double name() {                                                                  \
    long n = N;                                                                           \
    void* p = buf;                                                                        \
    double* d = dbl;                                                                      \
    uint64_t t0 = cycles();                                                               \
    __asm__ volatile(".option push\n.option arch,+v,+zba,+zbb,+c\n" setup                 \
                     "1:\n" body "addi %0, %0, -1\nbnez %0, 1b\n.option pop\n"            \
                     : "+r"(n), "+r"(p), "+r"(d)                                          \
                     :                                                                    \
                     : "t0", "t1", "v0", "t2", "t3", "t4", "t5", "t6", "a6", "a7", "ft0", \
                       "ft1", "ft2", "ft3", "ft4", "ft5", "ft6", "ft7", "v1", "v2", "v3", \
                       "v4", "v5", "v6", "v7", "v8", "v9", "v10", "v11", "v12", "v13",    \
                       "v14", "v15", "v16", "v17", "v18", "v19", "v20", "v21", "v22",     \
                       "v23", "v24", "memory");                                           \
    return (double)(cycles() - t0) / N / (ops);                                           \
  }

#define VS(e) "vsetvli t0, zero, " e ", m1, ta, ma\n"
#define INT "li t1, 1\nli t2, 3\nmv t3, %1\nsd t3, 0(%1)\n"
#define FP "fld ft0, 0(%2)\nfld ft1, 8(%2)\nfld ft2, 16(%2)\nfld ft3, 24(%2)\n"
#define VEC(e) VS(e) "vmv.v.i v1, 1\nvmv.v.i v2, 1\nvmv.v.i v3, 1\nvmv.v.i v4, 1\n"
#define VF FP VS("e64") "vfmv.v.f v1, ft0\nvfmv.v.f v2, ft1\nvfmv.v.f v3, ft2\nvfmv.v.f v4, ft2\nvfmv.v.f v5, ft2\nvfmv.v.f v6, ft2\nvfmv.v.f v7, ft2\nvfmv.v.f v8, ft2\n"

// dependent chains: latency
BODY(add, INT, R16("add t2, t2, t1\n"), OPS)
BODY(shift, INT, R16("slli t2, t2, 1\n"), OPS)
BODY(sh1add, INT, R16("sh1add t2, t2, t1\n"), OPS)
BODY(mul, INT, R16("mul t2, t2, t1\n"), OPS)
BODY(mulw, INT, R16("mulw t2, t2, t1\n"), OPS)
BODY(ld, INT, R16("ld t3, 0(t3)\n"), OPS)
BODY(lbu, INT "sb zero, 0(%1)\n", R16("lbu t4, 0(t3)\nadd t3, t3, t4\n"), OPS)
BODY(fadd, FP, R16("fadd.d ft0, ft0, ft1\n"), OPS)
BODY(fmul, FP, R16("fmul.d ft0, ft0, ft1\n"), OPS)
BODY(fmadd, FP, R16("fmadd.d ft0, ft0, ft1, ft2\n"), OPS)
BODY(fdiv, FP, R16("fdiv.d ft0, ft3, ft0\n"), OPS)
BODY(fdivs, FP "fcvt.s.d ft0, ft0\nfcvt.s.d ft1, ft1\n", R16("fdiv.s ft0, ft1, ft0\n"), OPS)
BODY(fsqrt, FP, R16("fsqrt.d ft0, ft0\n"), OPS)
BODY(fmvxd, FP, R16("fmv.x.d t4, ft3\nfmv.d.x ft3, t4\n"), OPS)
BODY(fld, FP "li t4, 0\nsd zero, 32(%2)\n", R16("fld ft4, 32(%2)\nfmv.x.d t4, ft4\nadd %2, %2, t4\n"), OPS)
BODY(vadd8, VEC("e8"), R16("vadd.vv v1, v1, v2\n"), OPS)
BODY(vadd32, VEC("e32"), R16("vadd.vv v1, v1, v2\n"), OPS)
BODY(vaddx, VEC("e32"), R16("vadd.vx v1, v1, t1\n"), OPS)
BODY(vsll, VEC("e16"), R16("vsll.vi v1, v1, 1\n"), OPS)
BODY(vzext, VEC("e16"), R16("vzext.vf2 v3, v1\nvzext.vf2 v1, v3\n"), OPS * 2)
BODY(vmul32, VEC("e32"), R16("vmul.vv v1, v1, v2\n"), OPS)
BODY(vmul16, VEC("e16"), R16("vmul.vx v1, v1, t1\n"), OPS)
BODY(vfadd, VF, R16("vfadd.vv v1, v1, v2\n"), OPS)
BODY(vfmul, VF, R16("vfmul.vv v1, v1, v2\n"), OPS)
BODY(vfmacc, VF, R16("vfmacc.vv v1, v2, v3\n"), OPS)
BODY(vfdiv, VF, R16("vfdiv.vv v1, v2, v1\n"), OPS)
BODY(vredsum, VEC("e32"), R16("vredsum.vs v1, v2, v1\n"), OPS)
BODY(vmsne, VEC("e8"), R16("vmsne.vx v0, v1, zero\nvmerge.vim v1, v1, 1, v0\n"), OPS)
// vector to scalar and back: vmv.x.s and vmv.s.x, csrr vl, vcpop.m
BODY(vmvxs, VEC("e64"), R16("vmv.s.x v1, t4\nvmv.x.s t4, v1\n"), OPS)
BODY(vcpop, VEC("e8") "vmset.m v0\nli t4, 0\n", R16("vmv.s.x v2, t4\nvcpop.m t4, v2\n"), OPS)
BODY(vle, VEC("e8") "li t4, 0\nvmv.v.i v1, 0\nvse8.v v1, (%1)\n", R16("add t5, %1, t4\nvle8.v v1, (t5)\nvmv.x.s t4, v1\n"), OPS)
BODY(vleff, VEC("e8") "li t4, 0\n", R16("add t5, t0, t4\nvsetvli t5, t5, e8, m1, ta, ma\nvle8ff.v v1, (%1)\ncsrr t4, vl\n"), OPS)
// independent streams: reciprocal throughput
BODY(addT, INT, R4("add t2, t2, t1\nadd t3, t3, t1\nadd t4, t4, t1\nadd t5, t5, t1\n"), OPS)
BODY(mulT, INT, R4("mul t2, t2, t1\nmul t3, t3, t1\nmul t4, t4, t1\nmul t5, t5, t1\n"), OPS)
BODY(ldT, INT, R4("ld t2, 0(%1)\nld t4, 8(%1)\nld t5, 16(%1)\nld t6, 24(%1)\n"), OPS)
BODY(fmaddT, FP, R4("fmadd.d ft4, ft0, ft1, ft2\nfmadd.d ft5, ft0, ft1, ft2\nfmadd.d ft6, ft0, ft1, ft2\nfmadd.d ft7, ft0, ft1, ft2\n"), OPS)
BODY(vaddT, VEC("e8"), R4("vadd.vv v5, v1, v2\nvadd.vv v6, v1, v2\nvadd.vv v7, v1, v2\nvadd.vv v8, v1, v2\n"), OPS)
BODY(vmulT, VEC("e32"), R4("vmul.vv v5, v1, v2\nvmul.vv v6, v1, v2\nvmul.vv v7, v1, v2\nvmul.vv v8, v1, v2\n"), OPS)
BODY(vfmaccT, VF, R4("vfmacc.vv v5, v1, v2\nvfmacc.vv v6, v1, v2\nvfmacc.vv v7, v1, v2\nvfmacc.vv v8, v1, v2\n"), OPS)
BODY(vleT, VEC("e8"), R4("vle8.v v5, (%1)\nvle8.v v6, (%1)\nvle8.v v7, (%1)\nvle8.v v8, (%1)\n"), OPS)
BODY(vseT, VEC("e8"), R4("vse8.v v5, (%1)\nvse8.v v6, (%1)\nvse8.v v7, (%1)\nvse8.v v8, (%1)\n"), OPS)
// a load and an add per pair: do the vector load and ALU pipes issue together
BODY(vleaddT, VEC("e8"), R4("vle8.v v5, (%1)\nvadd.vv v9, v1, v2\nvle8.v v6, (%1)\nvadd.vv v10, v1, v2\n"), OPS / 2)
// load then use, two per group: distinct registers against one reused (no renaming: WAR, WAW)
BODY(vlduse, VEC("e8"), R4("vle8.v v5, (%1)\nvadd.vv v9, v5, v2\nvle8.v v6, (%1)\nvadd.vv v10, v6, v2\n"), OPS / 2)
BODY(vlduseR, VEC("e8"), R4("vle8.v v5, (%1)\nvadd.vv v9, v5, v2\nvle8.v v5, (%1)\nvadd.vv v9, v5, v2\n"), OPS / 2)
// two dependent adds, then four independent: in order 8 cycles, out of order 6
BODY(vinord, VEC("e8"), R4("vadd.vv v1, v1, v2\nvadd.vv v1, v1, v2\nvadd.vv v5, v3, v4\nvadd.vv v6, v3, v4\nvadd.vv v7, v3, v4\nvadd.vv v8, v3, v4\n"), 4)
// a load and its use, the next load waiting for the use to read (no renaming)
BODY(vldchain, VEC("e8"), R16("vle8.v v5, (%1)\nvadd.vv v1, v1, v5\n"), OPS)
BODY(vlduse1, VEC("e8"), R16("vle8.v v5, (%1)\nvadd.vv v9, v5, v2\n"), OPS)
BODY(mixT, INT FP, R4("add t2, t2, t1\nld t4, 0(%1)\nfadd.d ft4, ft1, ft2\nadd t3, t3, t1\nld t6, 8(%1)\nfadd.d ft5, ft1, ft2\nadd t5, t5, t1\nadd a6, a6, t1\n"), 8)
BODY(divT, INT "li t2, -1\nsrli t2, t2, 1\nli t4, 7\n", R4("div t3, t2, t4\ndiv t5, t2, t4\ndiv t6, t2, t4\ndiv a6, t2, t4\n"), OPS)
BODY(fdivT, FP, R4("fdiv.d ft4, ft3, ft0\nfdiv.d ft5, ft3, ft0\nfdiv.d ft6, ft3, ft0\nfdiv.d ft7, ft3, ft0\n"), OPS)
BODY(stT, INT, R4("sd t1, 0(%1)\nsd t1, 8(%1)\nsd t1, 16(%1)\nsd t1, 24(%1)\n"), OPS)
BODY(fmulT, FP, R4("fmul.d ft4, ft0, ft1\nfmul.d ft5, ft0, ft1\nfmul.d ft6, ft0, ft1\nfmul.d ft7, ft0, ft1\n"), OPS)
BODY(vfaddT, VF, R4("vfadd.vv v5, v1, v2\nvfadd.vv v6, v1, v2\nvfadd.vv v7, v1, v2\nvfadd.vv v8, v1, v2\n"), OPS)
BODY(vaddmulT, VEC("e32"), R4("vadd.vv v5, v1, v2\nvmul.vv v6, v1, v2\nvadd.vv v7, v1, v2\nvmul.vv v8, v1, v2\n"), OPS)
BODY(vaddfT, VF, R4("vadd.vv v5, v1, v2\nvfadd.vv v6, v1, v2\nvadd.vv v7, v1, v2\nvfadd.vv v8, v1, v2\n"), OPS)
BODY(divvar, INT "li t2, -1\nsrli t2, t2, 1\nli t4, 7\n", R16("div t5, t2, t4\nandi t5, t5, 1\nadd t2, t2, t5\n"), OPS)
BODY(divwvar, INT "li t2, -1\nsrli t2, t2, 33\nli t4, 7\n", R16("divw t5, t2, t4\nandi t5, t5, 1\naddw t2, t2, t5\n"), OPS)
BODY(divsmall, INT "li t2, 1000\nli t4, 7\n", R16("div t5, t2, t4\nandi t5, t5, 1\nadd t2, t2, t5\n"), OPS)
// independent adds behind a vfdiv chain: the vector unit's issue order
BODY(vdivalone, VF, R4("vfdiv.vv v1, v2, v1\n"), 4)
BODY(vdivadds, VF,
     R4("vfdiv.vv v1, v2, v1\n" R4("vadd.vv v5, v3, v4\nvadd.vv v6, v3, v4\n")), 4)
// scalar adds behind a vfdiv chain: does the scalar core run ahead
BODY(vdivsadds, VF,
     R4("vfdiv.vv v1, v2, v1\n" R16("add t2, t2, t1\n")), 4)

struct Test {
  const char* name;
  double (*f)();
};
#define T(x) {#x, x}
static const Test tests[] = {
    T(add),
    T(shift),
    T(sh1add),
    T(mul),
    T(mulw),
    T(ld),
    T(lbu),
    T(fadd),
    T(fmul),
    T(fmadd),
    T(fdiv),
    T(fdivs),
    T(fsqrt),
    T(fmvxd),
    T(fld),
    T(vadd8),
    T(vadd32),
    T(vaddx),
    T(vsll),
    T(vzext),
    T(vmul32),
    T(vmul16),
    T(vfadd),
    T(vfmul),
    T(vfmacc),
    T(vfdiv),
    T(vredsum),
    T(vmsne),
    T(vmvxs),
    T(vcpop),
    T(vle),
    T(vleff),
    T(addT),
    T(mulT),
    T(ldT),
    T(fmaddT),
    T(vaddT),
    T(vmulT),
    T(vfmaccT),
    T(vleT),
    T(vseT),
    T(vleaddT),
    T(vlduse),
    T(vlduseR),
    T(vdivalone),
    T(vdivadds),
    T(vdivsadds),
    T(vinord),
    T(vldchain),
    T(divvar),
    T(divwvar),
    T(divsmall),
    T(vlduse1),
    T(mixT),
    T(divT),
    T(fdivT),
    T(stT),
    T(fmulT),
    T(vfaddT),
    T(vaddmulT),
    T(vaddfT),
};

int main(int argc, char** argv) {
  struct perf_event_attr a;
  memset(&a, 0, sizeof a);
  a.type = PERF_TYPE_HARDWARE;
  a.size = sizeof a;
  a.config = PERF_COUNT_HW_CPU_CYCLES;
  a.exclude_kernel = 1;
  a.exclude_hv = 1;
  fd = (int)syscall(SYS_perf_event_open, &a, 0, -1, -1, 0);
  if (fd < 0) {
    perror("perf_event_open");
    return 1;
  }
  dbl[0] = 1.5;
  dbl[1] = 1.0;
  dbl[2] = 0.5;
  dbl[3] = 2.0;
  for (const Test& t : tests) {
    if (argc > 1 && std::string_view(argv[1]) != t.name)
      continue;
    double best = 1e30;
    for (int r = 0; r < 5; r++) {
      double c = t.f();
      if (c < best)
        best = c;
    }
    printf("%-10s %6.2f\n", t.name, best);
  }
  return 0;
}
