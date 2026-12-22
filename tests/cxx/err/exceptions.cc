// flags: --target arm64 -c
// error: C++ exceptions are not supported on arm64 yet
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int g(int);
int main() {
  try {
    return g(1);
  } catch (int e) {
    return e;
  }
}
