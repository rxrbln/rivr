// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 i386
// x87 instructions in inline assembly, with values of the program around them
void puti(long long), putd(double), putstr(const char*);

__attribute__((noinline)) double root(double x) {
  double r;
  __asm__("fldl %1\n\tfsqrt\n\tfstpl %0" : "=m"(r) : "m"(x));
  return r;
}

// all eight registers of the stack, while a to d are needed afterwards
__attribute__((noinline)) double full(double a, double b, double c, double d) {
  double s = a * b, t = c * d, u = a + d, r;
  __asm__("fldl %1\n\tfld1\n\tfldpi\n\tfldz\n\tfld1\n\tfld %%st(1)\n\tfld %%st\n\tfld1\n\t"
          "faddp\n\tfaddp %%st, %%st(1)\n\tfaddp\n\tfaddp\n\tfstp %%st(0)\n\tfaddp\n\tfmulp %%st, %%st(1)\n\t"
          "fld1\n\tfdivp %%st, %%st(1)\n\tfstpl %0" : "=m"(r) : "m"(b));
  return r + s * t - u;
}

// bytes the assembler does not know the meaning of: the clobber names them
__attribute__((noinline)) double named(double a, double b) {
  double p = a * b, q = a - b;
  __asm__ volatile("fninit" : : : "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)");
  return p / q;
}

__attribute__((noinline)) int rounded(double x, unsigned mode) {
  unsigned short old, now;
  int r;
  __asm__("fnstcw %0" : "=m"(old));
  now = (old & ~0xC00) | mode << 10;
  __asm__ volatile("fldcw %1\n\tfldl %2\n\tfistpl %0\n\tfldcw %3" : "=m"(r) : "m"(now), "m"(x), "m"(old));
  return r;
}

__attribute__((noinline)) int order(double a, double b) {
  unsigned short sw;
  __asm__("fldl %2\n\tfldl %1\n\tfucompp\n\tfnstsw %%ax\n\tmovw %%ax, %0" : "=m"(sw) : "m"(a), "m"(b) : "eax");
  return sw & 0x100 ? -1 : sw & 0x4000 ? 0 : 1;
}

int main(void) {
  putd(root(2.25));
  putd(full(2, 3, 4, 5));
  putd(named(6, 4));
  for (unsigned m = 0; m < 4; m++) {
    puti(rounded(2.5, m));
    puti(rounded(-2.5, m));
  }
  puti(order(1, 2));
  puti(order(2, 2));
  puti(order(3, 2));
  putstr("\n");
  return 0;
}
