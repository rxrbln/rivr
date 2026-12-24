// the classes, comparisons and rounding of floating-point values, as <math.h>'s
// macros use them
// xfail: uae-fpu
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -ffp-contract=off
#include "rt.h"
#define D(x) (putd(x), putstr(" "))
#define CLASS(x) __builtin_fpclassify(0, 1, 4, 3, 2, x)
int calls;
double once(double x) {
  calls++;
  return x;
}

void classes(double d, float f) {
  I(__builtin_isnan(d)), I(__builtin_isinf(d)), I(__builtin_isinf_sign(d)), I(__builtin_isfinite(d)), I(__builtin_isnormal(d));
  I(!!__builtin_signbit(d)), I(!!__builtin_signbitf(f)), I(CLASS(d)), I(CLASS(f)), I(__builtin_isnormal(f)), NL;
}
void compare(double a, double b) {
  I(__builtin_isgreater(a, b)), I(__builtin_isgreaterequal(a, b)), I(__builtin_isless(a, b)), I(__builtin_islessequal(a, b));
  I(__builtin_islessgreater(a, b)), I(__builtin_isunordered(a, b)), NL;
}
void rounding(double d, float f) {
  D(__builtin_trunc(d)), D(__builtin_floor(d)), D(__builtin_ceil(d)), D(__builtin_round(d)), D(__builtin_rint(d));
  D(__builtin_truncf(f)), D(__builtin_floorf(f)), D(__builtin_ceilf(f)), D(__builtin_roundf(f)), D(__builtin_nearbyintf(f)), NL;
}

int main(void) {
  volatile double z = 0, one = 1, tiny = 1e-310;
  volatile float ftiny = 1e-40f, fz = 0;
  double inf = one / z, nan = inf - inf;
  classes(1, -1), classes(-z, -fz), classes(-inf, one / fz), classes(__builtin_fabs(nan), ftiny), classes(tiny, 3e30f);
  I(CLASS(0.0)), I(CLASS(__builtin_inf())), I(CLASS(__builtin_nan(""))), I(CLASS(1e-310)), I(CLASS(1.0)), NL;
  compare(1, 2), compare(2, 1), compare(1, 1), compare(1, nan), compare(nan, nan);
  rounding(2.5, -2.5f), rounding(-0.4, 3.5f), rounding(1e18, 16777215.0f), rounding(-inf, 0.99f);
  D(__builtin_copysign(3, -z)), D(__builtin_copysign(-one, 2)), D(__builtin_copysignf(4, -1)), D(__builtin_copysign(2.0, -0.0)), NL;
  // 1 + 2^-60 is lost without a fused operation
  D(__builtin_fma(one + 0x1p-30, one + 0x1p-30, -1 - 0x1p-29) * 0x1p60), D(__builtin_fmaf(3, one, 4)), NL;
  D(__builtin_powi(once(2), 10)), D(__builtin_powi(once(2), -2)), D(__builtin_powif(3, 0)), I(calls), NL;
  I(__builtin_isnan(once(1))), I(__builtin_isless(once(1), once(2))), I(calls), NL;
  return 0;
}
