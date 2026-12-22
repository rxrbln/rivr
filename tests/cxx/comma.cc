// temporaries of comma operands and GNU statement expressions end with the full expression
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"
#define P(s, n) putstr(s), I(n), putstr(" ")
struct H {
  int v;
  H(int x) : v(x) { P("C", v); }
  H(const H& o) : v(o.v + 100) { P("K", v); }
  ~H() { P("D", v); }
  int g() const { return v; }
};
int f(const H& h) { return h.v; }
void put(int x) { P("p", x); }
int main() {
  H(1).g(), H(2).g(), putstr("x ");
  putstr("|1\n");
  int i = 0;
  for (H(3).g(), i = 0; i < 2; H(4).g(), i++, putstr("s "))
    putstr("b ");
  putstr("|2\n");
  if (H(5).g(), i)
    putstr("y ");
  putstr("|3\n");

  i ? f(H(8)), f(H(9)) : 0, putstr("z ");
  putstr("|4\n");
  int a = (H(1).g(), H(2).g() + f(3));
  I(a), putstr("|5\n");
  (void)(H(1), H(2));
  putstr("|6\n");
  i = 1, H(3), i++;
  I(i), putstr("|7\n");
  ({H h(3);h; }).g();
  putstr("|8\n");
  i = ({H(H(3).g()+5);4; }) + f(1);
  putstr("|9\n");
  {
    H k = ({H h(3);h; });
    I(k.v);
  }
  putstr("|10\n");
  for (int c = 0; c < 2; c++) {
    c ? put(H(1).g()) : put(H(2).g()), put(3);
    c ? (void)H(4) : (void)0, put(5);
    putstr("|c\n");
  }
}
