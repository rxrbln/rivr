// members that may overlap others, made by constructors that are templates
// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct It {
  char* p;
  char tag;
  template <class T>
  It(T* q, char t) : p((char*)q), tag(t) {}
  It(const It& o) : p(o.p), tag(o.tag + 1) {}
  It(It&& o) : p(o.p), tag(o.tag + 10) {}
  ~It() {}
};
struct Fn {
  long long a;
  short b;
  Fn(long long x) : a(x), b(3) {}
  Fn(const Fn& o) : a(o.a), b(o.b + 1) {}
};
struct Agg {
  [[no_unique_address]] It i;
  [[no_unique_address]] Fn f;
  char last;
};
struct Der : It {
  char z;
};
template <class A, class B>
struct Res {
  [[no_unique_address]] A in;
  [[no_unique_address]] B out;
};
char buf[4];
It mk() { return It(buf, 0); }
Agg agg(It i, Fn f) { return {(It&&)i, f, 'L'}; }
Res<It, Fn> res(It& i, Fn& f) { return {i, f}; }

int main() {
  It i(buf, 20);
  Fn f(7);
  Agg a = agg(i, f);
  I(a.i.p == buf);
  I(a.i.tag);
  I(a.f.a);
  I(a.f.b);
  I(a.last);
  NL;
  auto r = res(i, f);
  I(r.in.tag);
  I(r.out.b);
  Der d{i, 'q'}, e{mk(), 'r'}, c = d;
  I(d.tag);
  I(d.z);
  I(e.tag);
  I(e.z);
  I(c.tag);
  I(c.z);
  NL;
}
