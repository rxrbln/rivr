// only: rv64
// modes: obj jit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* GNU extended inline assembly on RISC-V 64: fences, counters, CSRs */
#include <stdint.h>
#include "rt.h"

static uint64_t time_now(void) {
  uint64_t v;
  asm volatile("rdtime %0" : "=r"(v));
  return v;
}

static uint64_t fflags_bits(uint64_t set, uint64_t clear) {
  uint64_t v;
  asm volatile("csrw fflags, zero\n\t"
               "csrs fflags, %1\n\t"
               "csrc fflags, %2\n\t"
               "csrr %0, fflags"
               : "=r"(v)
               : "r"(set), "r"(clear));
  return v;
}

static uint64_t frm_roundtrip(uint64_t mode) {
  uint64_t old, v;
  asm volatile("csrr %0, frm" : "=r"(old));
  asm volatile("csrw frm, %0" : : "r"(mode));
  asm volatile("csrr %0, 2" : "=r"(v));
  asm volatile("csrw frm, %0" : : "r"(old));
  return v;
}

int main(void) {
  asm volatile("fence\n\tfence rw, rw\n\tfence r, w\n\tfence iorw, ow\n\t"
               "fence.tso\n\tfence.i\n\tnop" : : : "memory");
  uint64_t t1 = time_now(), t2 = time_now(), t3;
  asm volatile("csrr %0, time" : "=r"(t3));
  I(t2 >= t1 && t3 >= t2);
  I(fflags_bits(0x1f, 0x05));
  I(frm_roundtrip(1));
  I(frm_roundtrip(4));
  NL;
  return 0;
}
