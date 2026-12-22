// tail duplication renumbers the blocks and their landing pads
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char*, ...);
struct N {
  N *l, *r;
  int k;
};
struct A {
  int v;
  A(int x) : v(x) { printf("C%d ", v); }
  ~A() { printf("D%d ", v); }
};
int main(int argc, char**) {
  N n3{0, 0, 3}, n2{0, &n3, 2}, n1{0, 0, 1};
  N root{&n1, &n2, 2};
  N *x = &root, *y = 0;
  while (x) {
    if (x->k < argc + 1)
      x = x->r;
    else {
      y = x;
      x = x->l;
    }
  }
  if (y)
    printf("%d ", y->k);
  try {
    A a(1);
    bool b = a.v;
    if (b)
      throw 5;
  } catch (int e) {
    printf("c%d ", e);
  }
  printf("end\n");
}
