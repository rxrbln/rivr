// Scalar float min/max across ordered, IEEE 754-2008 minNum/maxNum, and
// IEEE 754-2019 minimum/maximum modes (runtime, constant-folded, and codegen).
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags-i386: -mieee
// modes: ext cpu
// codegen: rv64 - c_fmin64 fmin
// codegen: rv64 - c_fmax64 fmax
// codegen: rv64 - clamp64 fmin fmax
// codegen: rv64 - ord_min64 !fmin
// codegen: rv64 +zfa c_fminimum64 fminm
// codegen: rv64 +zfa c_fmaximum64 fmaxm
// codegen: arm64 - c_fmin64 fminnm
// codegen: arm64 - c_fmax64 fmaxnm
// codegen: arm64 - c_fminimum64 fmin
// codegen: arm64 - c_fmaximum64 fmax
// codegen: arm64 - ord_min64 fcsel
// codegen: sparc64 - ord_min64 fmovcc
// codegen: sparc64 - ord_max64 fmovcc
// codegen: sparc +v8plus ord_min64 fmovcc
// codegen: alpha - ord_min64 fcmovne
// codegen: alpha - ord_max64 fcmovne
// codegen: mips64 - ord_min64 fminmax
// codegen: mips64 - ord_max64 fminmax
// codegen: mips +r2 ord_min64 fminmax
// codegen: ppc64 power10 c_fminimum64 xsminjdp
// codegen: ppc64 power10 c_fmaximum64 xsmaxjdp
// codegen: x86-64 - ord_min64 fmin
// codegen: x86-64 - ord_max64 fmax
#include "rt.h"

typedef unsigned long long u64;
typedef unsigned int u32;

static u64 bits64(double x) {
  union {
    double f;
    u64 u;
  } v;
  v.f = x;
  return v.u;
}
static double from64(u64 u) {
  union {
    double f;
    u64 u;
  } v;
  v.u = u;
  return v.f;
}
static u32 bits32(float x) {
  union {
    float f;
    u32 u;
  } v;
  v.f = x;
  return v.u;
}
static float from32(u32 u) {
  union {
    float f;
    u32 u;
  } v;
  v.u = u;
  return v.f;
}

double ord_min64(double a, double b) { return a < b ? a : b; }
double ord_max64(double a, double b) { return a > b ? a : b; }
float ord_min32(float a, float b) { return a < b ? a : b; }
float ord_max32(float a, float b) { return a > b ? a : b; }

double c_fmin64(double a, double b) { return __builtin_fmin(a, b); }
double c_fmax64(double a, double b) { return __builtin_fmax(a, b); }
float c_fmin32(float a, float b) { return __builtin_fminf(a, b); }
float c_fmax32(float a, float b) { return __builtin_fmaxf(a, b); }

double c_fminimum64(double a, double b) { return __builtin_fminimum(a, b); }
double c_fmaximum64(double a, double b) { return __builtin_fmaximum(a, b); }
float c_fminimum32(float a, float b) { return __builtin_fminimumf(a, b); }
float c_fmaximum32(float a, float b) { return __builtin_fmaximumf(a, b); }

double clamp64(double x) {
  double t = x < 1.0 ? x : 1.0;
  return t > 0.0 ? t : 0.0;
}
float clamp32(float x) {
  float t = x < 1.0f ? x : 1.0f;
  return t > 0.0f ? t : 0.0f;
}

static int check64(int id, double got, u64 want, int isNan) {
  if (isNan) {
    if (got == got) {
      I(id);
      NL;
      return 1;
    }
    return 0;
  }
  if (bits64(got) != want) {
    I(id);
    NL;
    return 1;
  }
  return 0;
}

static int check32(int id, float got, u32 want, int isNan) {
  if (isNan) {
    if (got == got) {
      I(id);
      NL;
      return 1;
    }
    return 0;
  }
  if (bits32(got) != want) {
    I(id);
    NL;
    return 1;
  }
  return 0;
}

int main(void) {
  double (*volatile omin64)(double, double) = ord_min64;
  double (*volatile omax64)(double, double) = ord_max64;
  float (*volatile omin32)(float, float) = ord_min32;
  float (*volatile omax32)(float, float) = ord_max32;
  double (*volatile nmin64)(double, double) = c_fmin64;
  double (*volatile nmax64)(double, double) = c_fmax64;
  float (*volatile nmin32)(float, float) = c_fmin32;
  float (*volatile nmax32)(float, float) = c_fmax32;
  double (*volatile imin64)(double, double) = c_fminimum64;
  double (*volatile imax64)(double, double) = c_fmaximum64;
  float (*volatile imin32)(float, float) = c_fminimum32;
  float (*volatile imax32)(float, float) = c_fmaximum32;
  double (*volatile cl64)(double) = clamp64;
  float (*volatile cl32)(float) = clamp32;

  u64 s64 = 1ull << 63;
  double nz64 = from64(s64), pz64 = 0.0, qnan64 = from64(0x7ff8000000000000ull);
  double inf64 = from64(0x7ff0000000000000ull), ninf64 = from64(0xfff0000000000000ull);
  u32 s32 = 1u << 31;
  float nz32 = from32(s32), pz32 = 0.0f, qnan32 = from32(0x7fc00000u);
  float inf32 = from32(0x7f800000u), ninf32 = from32(0xff800000u);

  int err = 0;

  // FMM_ORD (double)
  err |= check64(1, omin64(1.0, 2.0), bits64(1.0), 0);
  err |= check64(2, omin64(2.0, 1.0), bits64(1.0), 0);
  err |= check64(3, omin64(nz64, pz64), 0, 0);
  err |= check64(4, omin64(pz64, nz64), s64, 0);
  err |= check64(5, omin64(qnan64, 1.0), bits64(1.0), 0);
  err |= check64(6, omin64(1.0, qnan64), 0, 1);
  err |= check64(7, omax64(1.0, 2.0), bits64(2.0), 0);
  err |= check64(8, omax64(nz64, pz64), 0, 0);
  err |= check64(9, omax64(pz64, nz64), s64, 0);
  err |= check64(10, omax64(qnan64, 1.0), bits64(1.0), 0);
  err |= check64(11, omax64(1.0, qnan64), 0, 1);

  // FMM_NUM: IEEE 754-2008 minNum/maxNum (double)
  err |= check64(20, nmin64(1.0, 2.0), bits64(1.0), 0);
  err |= check64(21, nmin64(2.0, 1.0), bits64(1.0), 0);
  err |= check64(22, nmin64(-3.5, 2.5), bits64(-3.5), 0);
  err |= check64(23, nmin64(ninf64, inf64), bits64(ninf64), 0);
  err |= check64(24, nmin64(nz64, pz64), s64, 0);
  err |= check64(25, nmin64(pz64, nz64), s64, 0);
  err |= check64(26, nmin64(nz64, nz64), s64, 0);
  err |= check64(27, nmin64(pz64, pz64), 0, 0);
  err |= check64(28, nmin64(qnan64, 1.0), bits64(1.0), 0);
  err |= check64(29, nmin64(1.0, qnan64), bits64(1.0), 0);
  err |= check64(30, nmin64(qnan64, nz64), s64, 0);
  err |= check64(31, nmin64(nz64, qnan64), s64, 0);
  err |= check64(32, nmin64(qnan64, qnan64), 0, 1);

  err |= check64(40, nmax64(1.0, 2.0), bits64(2.0), 0);
  err |= check64(41, nmax64(2.0, 1.0), bits64(2.0), 0);
  err |= check64(42, nmax64(ninf64, inf64), bits64(inf64), 0);
  err |= check64(43, nmax64(nz64, pz64), 0, 0);
  err |= check64(44, nmax64(pz64, nz64), 0, 0);
  err |= check64(45, nmax64(nz64, nz64), s64, 0);
  err |= check64(46, nmax64(pz64, pz64), 0, 0);
  err |= check64(47, nmax64(qnan64, 1.0), bits64(1.0), 0);
  err |= check64(48, nmax64(1.0, qnan64), bits64(1.0), 0);
  err |= check64(49, nmax64(qnan64, nz64), s64, 0);
  err |= check64(50, nmax64(nz64, qnan64), s64, 0);
  err |= check64(51, nmax64(qnan64, qnan64), 0, 1);

  // FMM_IEEE: IEEE 754-2019 minimum/maximum (double)
  err |= check64(60, imin64(1.0, 2.0), bits64(1.0), 0);
  err |= check64(61, imin64(2.0, 1.0), bits64(1.0), 0);
  err |= check64(62, imin64(nz64, pz64), s64, 0);
  err |= check64(63, imin64(pz64, nz64), s64, 0);
  err |= check64(64, imin64(nz64, nz64), s64, 0);
  err |= check64(65, imin64(pz64, pz64), 0, 0);
  err |= check64(66, imin64(qnan64, 1.0), 0, 1);
  err |= check64(67, imin64(1.0, qnan64), 0, 1);
  err |= check64(68, imin64(qnan64, qnan64), 0, 1);

  err |= check64(70, imax64(1.0, 2.0), bits64(2.0), 0);
  err |= check64(71, imax64(2.0, 1.0), bits64(2.0), 0);
  err |= check64(72, imax64(nz64, pz64), 0, 0);
  err |= check64(73, imax64(pz64, nz64), 0, 0);
  err |= check64(74, imax64(nz64, nz64), s64, 0);
  err |= check64(75, imax64(pz64, pz64), 0, 0);
  err |= check64(76, imax64(qnan64, 1.0), 0, 1);
  err |= check64(77, imax64(1.0, qnan64), 0, 1);
  err |= check64(78, imax64(qnan64, qnan64), 0, 1);

  // float (f32) across all 3 modes
  err |= check32(100, omin32(nz32, pz32), 0, 0);
  err |= check32(101, omin32(pz32, nz32), s32, 0);
  err |= check32(102, omin32(qnan32, 1.0f), bits32(1.0f), 0);
  err |= check32(103, omin32(1.0f, qnan32), 0, 1);
  err |= check32(104, omax32(nz32, pz32), 0, 0);
  err |= check32(105, omax32(pz32, nz32), s32, 0);

  err |= check32(110, nmin32(ninf32, inf32), bits32(ninf32), 0);
  err |= check32(111, nmin32(nz32, pz32), s32, 0);
  err |= check32(112, nmin32(pz32, nz32), s32, 0);
  err |= check32(113, nmin32(qnan32, 1.0f), bits32(1.0f), 0);
  err |= check32(114, nmin32(1.0f, qnan32), bits32(1.0f), 0);
  err |= check32(115, nmin32(qnan32, qnan32), 0, 1);
  err |= check32(116, nmax32(ninf32, inf32), bits32(inf32), 0);
  err |= check32(117, nmax32(nz32, pz32), 0, 0);
  err |= check32(118, nmax32(pz32, nz32), 0, 0);
  err |= check32(119, nmax32(qnan32, 1.0f), bits32(1.0f), 0);
  err |= check32(120, nmax32(1.0f, qnan32), bits32(1.0f), 0);
  err |= check32(121, nmax32(qnan32, qnan32), 0, 1);

  err |= check32(130, imin32(nz32, pz32), s32, 0);
  err |= check32(131, imin32(pz32, nz32), s32, 0);
  err |= check32(132, imin32(qnan32, 1.0f), 0, 1);
  err |= check32(133, imin32(1.0f, qnan32), 0, 1);
  err |= check32(134, imax32(nz32, pz32), 0, 0);
  err |= check32(135, imax32(pz32, nz32), 0, 0);
  err |= check32(136, imax32(qnan32, 1.0f), 0, 1);
  err |= check32(137, imax32(1.0f, qnan32), 0, 1);

  // safe-constant clamping (uses native fmin/fmax on RISC-V too)
  err |= check64(140, cl64(-1.0), 0, 0);
  err |= check64(141, cl64(nz64), 0, 0);
  err |= check64(142, cl64(pz64), 0, 0);
  err |= check64(143, cl64(0.5), bits64(0.5), 0);
  err |= check64(144, cl64(2.0), bits64(1.0), 0);
  err |= check64(145, cl64(qnan64), bits64(1.0), 0);
  err |= check32(146, cl32(-1.0f), 0, 0);
  err |= check32(147, cl32(nz32), 0, 0);
  err |= check32(148, cl32(0.5f), bits32(0.5f), 0);
  err |= check32(149, cl32(2.0f), bits32(1.0f), 0);
  err |= check32(150, cl32(qnan32), bits32(1.0f), 0);

  // constant-folded checks
  err |= check64(160, __builtin_fmin(-0.0, 0.0), s64, 0);
  err |= check64(161, __builtin_fmin(0.0, -0.0), s64, 0);
  err |= check64(162, __builtin_fmax(-0.0, 0.0), 0, 0);
  err |= check64(163, __builtin_fmax(0.0, -0.0), 0, 0);
  err |= check64(164, __builtin_fmin(qnan64, 3.0), bits64(3.0), 0);
  err |= check64(165, __builtin_fmax(3.0, qnan64), bits64(3.0), 0);
  err |= check64(166, __builtin_fminimum(-0.0, 0.0), s64, 0);
  err |= check64(167, __builtin_fmaximum(-0.0, 0.0), 0, 0);
  err |= check64(168, __builtin_fminimum(qnan64, 3.0), 0, 1);
  err |= check64(169, __builtin_fmaximum(3.0, qnan64), 0, 1);

  puti(err);
  NL;
  return err;
}
