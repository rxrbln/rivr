// rivr - a freestanding C caller of tests/shared/lib.rv, linked with
// ld.lld against the shared object where no target C library is at hand
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
long long apply(long long k, long long x);
long long bump(long long v);
double scaled(double x);
long long classify(long long x, long long d);
extern long long counter;
extern long long* counterPtr;
extern const char* const name;

long long use(void) {
  counter = 37;
  return apply(1, 7) + bump(5) + (long long)scaled(2.0) + classify(3, 0) + *counterPtr + name[0];
}
