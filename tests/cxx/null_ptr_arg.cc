// rivr C++ test: literal 0 passed to pointer parameter via function pointer / extern "C"
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

extern "C" int is_null_c(const int* p) { return p == 0; }

static int is_null_cxx(const int* p) { return p == nullptr; }

int main() {
  int x = 5;
  int (*fp)(const int*) = is_null_cxx;
  if (!is_null_c(0) || !is_null_c(1 - 1) || is_null_c(&x))
    return 1;
  if (!fp(0) || !fp(1 - 1) || !fp(nullptr) || fp(&x))
    return 2;
  putstr("ok\n");
  return 0;
}
