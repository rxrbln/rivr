// error: '_Atomic' bit-field is not allowed
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct S {
  _Atomic unsigned a : 3;
};
int main(void) { return 0; }
