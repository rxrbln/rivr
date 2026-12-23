// error: a case has to be an integer constant
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int f(int n) {
  const int k = 2;
  switch (n) {
  case k: return 1;
  }
  return 0;
}
