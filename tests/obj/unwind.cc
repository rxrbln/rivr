// an exception passes through a file without throw and try: its destructors run
// (PART 0 catches, 1 lies between, 2 throws)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int between(int k);
int throws(int k);
extern int gone;
#if PART == 0
int gone;
int main() {
  int r = between(0);
  try {
    between(5);
    return 1;
  } catch (int e) {
    r += e;
  }
  return r == 7 && gone == 4 ? 0 : 2;
}
#elif PART == 1
struct Guard {
  int k;
  ~Guard() { gone += k; }
};
int between(int k) {
  Guard a = { 1 }, b = { 1 };
  return throws(k) + 1;
}
#else
int throws(int k) {
  if (k)
    throw k;
  return 1;
}
#endif
