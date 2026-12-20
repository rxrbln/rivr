// error: '_Atomic' P is not supported yet
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct P {
  int x, y, z;
};
_Atomic struct P p;
int main(void) { return 0; }
