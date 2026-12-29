// C++ corner cases: designated initializers with sizeof..., in member initializers and subscripts, in conditions;
// a condition of a base and a derived class object; character arrays in member initializers
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

template <class... T> void show(T... v) {
  (I(v), ...);
  NL;
}

struct S {
  int a = 0, n = 0;
};
template <class... A> S designated(A... a) { return S{.a = (a + ...), .n = sizeof...(A)}; }
template <class... A> S listed(A... a) { return S{sizeof...(A), (a * ...)}; }
template <class... A> int filled(A... a) {
  int v[sizeof...(A) + 1] = {a..., sizeof...(A)};
  return v[sizeof...(A)] * 10 + v[0];
}

struct Q {
  int x;
  bool operator!=(const Q& o) const { return x != o.x; }
  explicit operator bool() const { return x > 2; }
};

struct Plain {
  int id;
};
struct A : Plain {
  int tag;
  A(int t) : Plain{t * 2}, tag(t) {}
  A(const A& o) : Plain(o), tag(o.tag + 100) {}
  virtual int id2() const { return 1; }
};
struct B : A {
  using A::A;
  int id2() const override { return 3; }
};

struct Members : Plain {
  S s;
  char text[6];
  unsigned char bytes[4];
  char16_t wide[3];
  Members() : Plain{.id = 7}, s{.a = 5, .n = 6}, text("hello"), bytes("abc"), wide(u"xy") {}
};
template <int N> struct Name {
  char s[N];
  Name() : s("ab") {}
};

struct Table {
  int operator[](S s) const { return s.a * 100 + s.n; }
};

int main() {
  S s = designated(1, 2, 3), t = listed(4, 5);
  show(s.a, s.n, t.a, t.n, filled(8, 9));

  int rounds = 0;
  for (int i = 0; Q{.x = i} != Q{3}; i++)
    rounds++;
  if (Q{.x = 3})
    rounds += 10;
  if (Q q{4})
    rounds += q.x * 100;
  if (Q q = {.x = 1})
    rounds += 10000;
  while (Q{.x = rounds} != Q{500})
    rounds++;
  show(rounds);

  A a(1);
  B b(2);
  for (int i = 0; i < 2; i++) {
    const A& r = i ? a : b;
    A& w = i ? b : a;
    w.tag += 10;
    show(r.id2(), r.tag, &r == (i ? &a : &b), &(i ? a : b) == &r);
  }
  const A k(7);
  const B c(5);
  const A& r = a.tag ? c : k;
  show(r.id2(), r.tag, &r == &c);

  Members m;
  show(m.id, m.s.a, m.s.n, m.wide[1]);
  putstr(m.text);
  putstr((const char*)m.bytes);
  putstr(Name<5>().s);
  NL;
  show(Table()[{.a = 3, .n = 4}]);
}
