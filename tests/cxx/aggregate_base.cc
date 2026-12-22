// aggregates with base classes and anonymous members, {..} as an argument
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"
#include <initializer_list>

struct A {
  int a;
};
struct AD : A {
  int d = 9;
};
struct Empty {};
struct EF : Empty {
  int f;
};
struct T {
  int k;
  T(int x) : k(x) {}
  T(const T& o) : k(o.k + 100) {}
  ~T() { putstr("~"), I(k); }
};
struct Two : AD, T {
  char s[4];
  const int& r;
  int arr[3];
};
struct Pad : A {
  char c;
};
struct Tail : Pad {
  char c2;
  short s;
};
struct Outer {
  AD in;
  int z;
};
struct Anon {
  int p;
  union {
    int x;
    float y;
  };
  struct {
    int s, t : 5;
  };
  int q;
};
static AD table[] = {{{1}, 2}, {3}, {{4}}};
static const Anon anon = {1, {2}, {3, 4}, 5};
static Outer outer = {{{6}, 7}, 8};

int sum(const int (&a)[3]) { return a[0] + a[1] * 10 + a[2] * 100; }
template <int N>
int len(const int (&a)[N]) {
  return N * 10 + a[0];
}
template <class U>
int count(std::initializer_list<U> l) {
  return sizeof(U) * 10 + l.size();
}
int pick(std::initializer_list<int>) { return 1; }
int pick(const AD&) { return 2; }
int which(const T&) { return 1; }
int which(T&&) { return 2; }
int which(std::initializer_list<T*>) { return 3; }
int two(A) { return 1; }
int two(int) { return 2; }
AD make(int x) { return {{x}, x + 1}; }

int main() {
  for (AD& t : table)
    I(t.a), I(t.d);
  I(anon.p), I(anon.x), I(anon.s), I(anon.t), I(anon.q), I(outer.in.a), I(outer.in.d), I(outer.z);
  putstr("\n");
  AD a{{5}, 6}, b{7, 8}, c{9}, d{}, e = {A{3}, 4};
  I(a.a), I(a.d), I(b.a), I(b.d), I(c.a), I(c.d), I(d.a), I(d.d), I(e.a), I(e.d);
  Anon m{1, 2, 3, 4, 5}, m2{1, {.y = 2}, {3}};
  I(m.x), I(m.s), I(m.t), I(m.q), I((int)m2.y), I(m2.s), I(m2.t), I(m2.q);
  EF f{{}, 4};
  Tail t{{{1}, 2}, 3, 4}, t2{1, 2, 3, 4};
  I(f.f), I(t.a), I(t.c), I(t.c2), I(t.s), I(t2.c), I(t2.s);
  putstr("\n");
  int n = 1;
  {
    Two w{{{1}, 2}, {3}, "ab", n, {4, 5}};
    n = 8;
    T three(3);  // copied
    Two* v = new Two{{{1}, 2}, three, {'x'}, n, 7, 8};
    I(w.a), I(w.d), I(w.k), I(w.s[1]), I(w.r), I(w.arr[1]), I(w.arr[2]);
    I(v->k), I(v->s[0]), I(v->s[1]), I(&v->r == &n), I(v->arr[0]), I(v->arr[1]), I(v->arr[2]);
    delete v;
  }
  putstr("\n");
  Outer o{{{1}, 2}, 3};
  AD arr[3]{{{1}, 2}, {{3}}};
  I(o.in.a), I(o.in.d), I(o.z), I(arr[1].a), I(arr[1].d), I(arr[2].d), I(make(4).d);
  I(sum({1, 2, 3})), I(len({4, 5})), I(count({1, 2, 3})), I(count<char>({}));
  I(pick({1, 2, 3})), I(pick({A{1}, 2})), I(which({7})), I(two({1}));
  putstr("\n");
}
