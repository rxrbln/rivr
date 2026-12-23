// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* a local's location ends where its register or stack slot takes another
   value: its value or <optimized out>, never another variable's */
// gdb: tbreak at1
// gdb: run
// gdb: up
// gdb: info locals
// gdb: tbreak at2
// gdb: continue
// gdb: up
// gdb: info locals
// want: ^#1 .* in narrow
// want: ^vb = 9$
// want: ^#1 .* in joined
// want: ^vc = 23$
// not: ^va = [^8<]
// not: ^#1 .* in joined \(v0=[^,]*, v1=[^5<]
long long arr[16];

#define AT(n) __attribute__((noinline)) void n(void) { __asm__ volatile("" : : : "memory"); }
AT(at1) AT(at2)

__attribute__((noinline)) long long ext(long long x) { return x * 7 + 3; }

__attribute__((noinline)) long long narrow(short v0, unsigned char v1) {
  unsigned char v2 = v0 + 2, va = v1 + 3;
  int vb = v1 + 4;
  v1 = arr[v1 & 15];
  for (int i = 0; i < 3; i++) {
    v2 = vb & arr[v0 & 15];
    arr[((va - v2) | v1) & 15] = vb * ext(vb | va);
    at1();
    arr[i] += v0;
  }
  va = 7 - (v1 - vb);
  return v0 + v1 + v2 + va + vb;
}

__attribute__((noinline)) long long joined(int v0, unsigned v1) {
  short vc = v1 + 2, vd = v0 + 3;
  vc = 25;
  arr[(vc & ext(v0)) & 15] = vd;
  if ((ext(v0) - 11) > v1) {
    for (int i = 0; i < 2; i++) {
      v1 = v1;
      v0 = 22;
      vc = ext(arr[13]);
      arr[i] += vd;
    }
  } else {
    v0 = vc;
    v0 = arr[vc & 15];
    vd = v0;
    vc = 23;
  }
  at2();
  return v0 + v1 + vc + vd;
}

int main(void) {
  long long s = narrow(0, 5);
  s += joined(0, 5);
  return s & 0;
}
