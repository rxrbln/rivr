// only: arm64
// modes: obj jit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* GNU extended inline assembly on AArch64: barriers, hints, system registers */
#include <stdint.h>
#include "rt.h"

static uint64_t counter(void) {
  uint64_t v;
  asm volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(v) : : "memory");
  return v;
}

static uint64_t fpcr_rounding(uint64_t mode) {
  uint64_t old, v;
  asm volatile("mrs %0, fpcr" : "=r"(old));
  asm volatile("msr fpcr, %0" : : "r"((old & ~(3ull << 22)) | mode << 22));
  asm volatile("mrs %0, fpcr" : "=r"(v));
  asm volatile("msr fpcr, %0" : : "r"(old));
  return v >> 22 & 3;
}

int main(void) {
  asm volatile("dmb ish\n\tdmb ishld\n\tdmb ishst\n\tdsb sy\n\tdsb oshst\n\tdmb #10\n\t"
               "isb sy\n\tclrex\n\tyield\n\tnop" : : : "memory");
  asm volatile("mrs x9, nzcv\n\tmsr nzcv, x9" : : : "x9", "cc");
  uint64_t t1 = counter(), t2 = counter(), f;
  asm volatile("mrs %0, cntfrq_el0" : "=r"(f));
  I(t2 >= t1);
  I(f > 0);
  I(fpcr_rounding(3));
  I(fpcr_rounding(1));
  NL;
  return 0;
}
