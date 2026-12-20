// error: cannot instantiate abstract class
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct Base {
  virtual int f() = 0;
};
int main() {
  Base b;
  return b.f();
}
