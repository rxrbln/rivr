// objects of static storage duration are destroyed at exit in the reverse order of
// their construction, function-local ones among them, once each
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct T {
  int v;
  T(int x) : v(x) { puti(x); }
  ~T() { puti(-v); }
};
struct D {
  int v;
  ~D() { puti(-v); }
};
struct Pair {
  T a, b;
  Pair() : a(20), b(21) {}
};
inline T& shared(int x) {
  static T s(x);
  return s;
}
struct User {
  User() { shared(4); }
  ~User() { puti(shared(5).v * 100); }
};
struct Late {
  ~Late() { static T t(30); }
};
struct S {
  static T m;
  inline static T n = T(7);
};

T a(1);
static const T b = T(2);
User user;
D d = {8};
T S::m(6);
Pair pair;
Late late;

void once(int k) {
  if (k > 1) {
    static T s(k);
    static D c = {9};
    putstr("| ");
  }
}

int main() {
  for (int k = 0; k < 4; k++)
    once(k);
  static T never(40);
  if (a.v == 2) {
    static T skipped(50);
  }
  putstr("main\n");
  return 0;
}
