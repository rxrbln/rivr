// only: arm64
/* Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#define NI __attribute__((noinline))
NI unsigned long wideu(unsigned a, unsigned b) { return (unsigned long)a * b; }
NI long wides(int a, int b) { return (long)a * b; }
NI unsigned long addu(unsigned a, unsigned b, unsigned long c) { return c + (unsigned long)a * b; }
NI long adds(int a, int b, long c) { return c + (long)a * b; }
NI long subs(int a, int b, long c) { return c - (long)a * b; }
NI long negs(int a, int b) { return -((long)a * b); }
NI unsigned long shared(unsigned a, unsigned b) { return (unsigned long)a + (unsigned long)a * b; }

int main(void) {
  if (wideu(0x80000003u, 0x80000001u) != 0x4000000200000003UL) return 1;
  if (wides(-3, 7) != -21) return 2;
  if (addu(0x80000003u, 0x80000001u, 9) != 0x400000020000000cUL) return 3;
  if (adds(-3, 7, 30) != 9) return 4;
  if (subs(-3, 7, 4) != 25) return 5;
  if (shared(0x80000003u, 0x80000001u) != 0x4000000280000006UL) return 6;
  if (negs(-3, 7) != 21 || negs(0x7fffffff, -2) != 0xfffffffeL) return 7;
  return 0;
}
