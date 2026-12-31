// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

int main() {
  int table[2][3][4]{};
  auto (*rows)[3][4] = table;
  auto (*cells)[4] = rows[1];
  cells[2][3] = 7;
  if (table[1][2][3] == 7 && sizeof(*rows) == 12 * sizeof(int))
    putstr("ok"), NL;
  return 0;
}
