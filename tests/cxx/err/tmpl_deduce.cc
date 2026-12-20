// error: no matching function for call to 'max_val'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
template <typename T>
T max_val(T a, T b) {
  return a < b ? b : a;
}

int main() {
  return max_val(3, 4.5);
}
