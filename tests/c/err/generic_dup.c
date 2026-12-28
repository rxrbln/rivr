// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// error: duplicate type i16 in _Generic
int main(void) {
  return _Generic((short)1, short: 1, short: 2);
}
