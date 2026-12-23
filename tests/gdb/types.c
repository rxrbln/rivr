// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* parameters where a breakpoint on the function stops, bit-fields, a struct
   that is only declared */
// gdb: break ef
// gdb: break sf
// gdb: run
// gdb: continue
// gdb: print/d gb
// gdb: print/d gu
// gdb: print *gp
// gdb: ptype struct b
// gdb: info functions ^[es]f$
// want: Breakpoint 1, ef \(p=1, q=0x[0-9a-f]* <gc> "abc"\)
// want: Breakpoint 2, sf \(x=1, y=2\)
// want: ^\$1 = \{a = 5, b = 17, c = -100, d = -3, e = 120, f = 1, g = \{x = 2, y = 3\}\}
// want: ^\$2 = \{all = -2072745083, lo = 5\}
// want: ^\$3 = <incomplete type>
// want: c : 12;
// want: static i32 sf\(i32, i32\);
// not: static .* ef\(
struct op;
struct b {
  unsigned a : 3, b : 5;
  int c : 12;
  long long d : 40;
  char e;
  unsigned f : 1;
  struct {
    unsigned x : 4, : 3, y : 9;
  } g;
} gb = {5, 17, -100, -3, 'x', 1, {2, 3}};
union u {
  unsigned lo : 4;
  unsigned all;
} gu;
struct op *gp;
char gc[] = "abc";

__attribute__((noinline)) static int sf(int x, int y) {
  __asm__ volatile("");
  return x * y;
}

__attribute__((noinline)) int ef(int p, const char* q) { return sf(p, p + 1) + q[0]; }

int main(void) {
  gu.all = 2222222221u;
  gu.lo = 5;
  __asm__ volatile("" : : "m"(gb), "m"(gu), "m"(gp));
  return ef(1, gc) != 99;
}
