// error: needs a cast
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int read_int(int* p) { return *p; }
int main(void) {
  int x = 3;
  return read_int(x);
}
