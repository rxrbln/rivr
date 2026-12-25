// an exception leaves the initializer of an array, a class or a list: what it
// has made is destroyed once, members before the temporaries they are made from
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <initializer_list>
extern "C" int printf(const char*, ...);
int bad;
struct D {
  int v;
  D(int x) : v(x) {
    if (v == bad)
      throw v;
    printf("C%d ", v);
  }
  D(const D& o) : v(o.v + 100) {
    if (v == bad)
      throw v;
    printf("K%d ", v);
  }
  D g() { return D(*this); }
  ~D() { printf("D%d ", v); }
};
struct A {
  D x, y;
};
struct B {
  D x, y, z;
};
struct N {
  A a;
  D z;
};
struct R {
  D a;
  const D& r;
  D&& s;
  D b;
};
struct L {
  D a;
  std::initializer_list<D> l;
  D b;
};
struct V {
  V(std::initializer_list<D> l) { printf("V%d ", (int)l.size()); }
  ~V() { printf("~V "); }
};
void run(int k) {
  switch (k) {
  case 0: { D b[3] = {D(3).g(), D(4).g(), D(5).g()}; } break;
  case 1: { B b = {D(3).g(), D(4).g(), D(5).g()}; } break;
  case 2: { N n = {{D(3).g(), D(4).g()}, D(5).g()}; } break;
  case 3: { A b[2] = {{3, D(4).g()}, {D(5).g(), 6}}; } break;
  case 4: delete[] new D[3]{D(3).g(), 4, D(5).g()}; break;
  case 5: delete new B{D(3).g(), D(4).g(), D(5).g()}; break;
  case 6: { V v{3, D(4), 5}; } break;
  case 7: { R r{3, 4, D(2).g(), 5}; } break;
  case 8: { R r{D(4).g(), D(2).g(), 5, 1}; } break;
  case 9: { L l{3, {2, 4}, 5}; } break;
  }
}
int main() {
  for (int k = 0; k < 10; k++)
    for (int b : {0, 4, 104, 5, 105}) {
      bad = b;
      printf("%d.%d: ", k, b);
      try {
        run(k);
      } catch (int x) {
        printf("caught %d", x);
      }
      printf("\n");
    }
}
