// only: arm
/* Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#define NI __attribute__((noinline))
NI int div3(int x) { return x / 3; }
NI int hi(int a, int b) { return (int)(((long long)a * b) >> 32); }

int main(void) {
  if (div3(-2147483647) != -715827882) return 1;
  if (div3(2147483647) != 715827882) return 2;
  if (hi(-3, 7) != -1) return 3;
  if (hi(0x40000000, 4) != 1) return 4;
  if (hi(-2147483647 - 1, -1) != 0) return 5;
  return 0;
}
