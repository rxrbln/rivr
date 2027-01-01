// codegen: ppc64be - cv ops<=8
// codegen: ppc64be - cvs ops<=8
/* Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#define NI __attribute__((noinline))
NI float cv(unsigned int x) { return (float)x; }
NI float cvs(int x) { return (float)x; }
NI float cv64(unsigned long x) { return (float)x; }

int main(void) {
  if (cv(3) != 3.0f) return 1;
  if (cvs(-3) != -3.0f) return 2;
  if (cv(0xffffffffu) != 4294967295.0f) return 3;
  if (cv64(1UL << 53) != 9007199254740992.0f) return 4;
  return 0;
}
