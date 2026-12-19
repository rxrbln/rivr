// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// error: duplicate type i32 in _Generic
int main(void) {
  return _Generic(1, int: 1, int: 2);
}
