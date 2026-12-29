// only: rv64 rv32
// flags: --cpu -c
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* an extension taken away and none added: the macros of the others stay */
#include "rt.h"

int main(void) {
  I(__riscv_i), I(__riscv_m), I(__riscv_a), I(__riscv_d);
#if defined(__riscv_c) || defined(__riscv_compressed)
  I(-1);
#endif
  NL;
  return 0;
}
