// only: x86-64 x32 i386
// modes: obj jit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
__attribute__((noinline)) static int alternative(int x) {
  asm("imul %1,%0" : "+r"(x) : "Ir"(100));
  return x;
}

__attribute__((noinline)) static int boundaries(int x) {
  asm("imul %1,%0" : "+r"(x) : "I"(31));
  asm("imul %1,%0" : "+r"(x) : "N"(255));
  return x;
}

__attribute__((noinline)) static int three(int x, int y) {
  asm("imul %1,%2,%0" : "+r"(x) : "i"(100), "r"(y));
  return x;
}

int main() {
  return alternative(3) != 300 || boundaries(1) != 31 * 255 || three(0, 4) != 400;
}
