// error: is ambiguous
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int f(long x) { return int(x); }
int f(double x) { return int(x); }
int main() {
  return f(1);
}
