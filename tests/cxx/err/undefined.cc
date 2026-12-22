// error: '_Z7nowherei' is not defined in the files given
// a function defined nowhere is an error where the program uses it, not in a table nothing uses
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct Unused {
  virtual int f();
  virtual int g() { return 1; }
};
int unused(Unused* u) { return u->g(); }
int nowhere(int x);
int main() { return nowhere(1); }
