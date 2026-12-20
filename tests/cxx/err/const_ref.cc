// error: cannot bind non-const reference
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int main() {
  int& r = 42;
  return r;
}
