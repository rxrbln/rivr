// error: 'x' is weak but not external
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
void f(void) {
  __attribute__((weak)) int x;
}
