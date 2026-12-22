// rivr C++ test: which special member functions are trivial
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct Pod {
  int a;
  char b[3];
};
struct Def {
  int x;
  Def() : x(0) {}
  Def(const Def&) = default;
  Def& operator=(const Def&) = default;
};
struct Both {
  Def d[2];
  Pod p;
};
struct Dflt {
  int x;
  Dflt() = default;
  Dflt(int);
  ~Dflt() = default;
};
struct Copy {
  Copy(const Copy&);
};
struct Move {
  int x;
  Move(Move&&) = default;
  Move(const Move&) = delete;
};
struct Assign {
  Assign& operator=(const Assign&);
};
struct Dtor {
  ~Dtor();
};
struct Virt {
  virtual void f();
};
struct Has : Pod {
  Dtor d;
};
struct Init {
  int a = 1;
};

template <class T>
void t() {
  I(__is_trivially_copyable(T) * 1000 + __has_trivial_destructor(T) * 100 + __is_trivially_constructible(T, const T&) * 10 +
    __is_trivially_assignable(T&, const T&));
  I(__is_trivially_constructible(T));
}

int main() {
  t<int>();
  t<Pod>();
  t<Def>();
  t<Both>();
  t<Dflt>();
  t<Copy>();
  NL;
  t<Move>();
  t<Assign>();
  t<Dtor>();
  t<Virt>();
  t<Has>();
  t<Init>();
  I(__is_trivially_constructible(Dflt, int));
  I(__is_trivially_constructible(int, long));
  I(__is_trivially_assignable(int, int));
  I(__is_trivially_assignable(const Pod&, Pod));
  NL;
  return 0;
}
