// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// error: assignment to read-only variable
const int g;
int main(void) {
  g = 1;
  return g;
}
