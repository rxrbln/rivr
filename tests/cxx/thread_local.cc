// only: x86-64 x32 arm64 rv64 rv32
// modes: base soft jit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: thread_local objects are constructed at their first use, constants before
// flags: -std=c++20
#include "tests/c/rt.h"

struct Exit {
  void (*f)(void*);
  void* p;
} exits[9];
int nExits;
extern "C" int __cxa_thread_atexit(void (*f)(void*), void* p, void*) noexcept {
  exits[nExits++] = {f, p};
  return 0;
}
struct S {
  int v;
  S(int a) : v(a) { I(a); }
};
struct D : S {
  D(int a) : S(a) {}
  ~D() { I(-v); }
};
int dyn(int k) {
  I(k);
  return k * 2;
}
thread_local int plain = 5;
thread_local S first(1);
static thread_local int second = dyn(2);
namespace n {
thread_local D third(3);
}
struct C {
  static thread_local S m;
  static inline thread_local int in = dyn(20);
  int get() { return m.v + in; }
};
thread_local S C::m(4);
template <class T>
struct Tm {
  static thread_local T t;
};
template <class T>
thread_local T Tm<T>::t(30);
extern thread_local int later;
extern constinit thread_local int constant;
int useLater() { return later + constant; }
thread_local S& ref = n::third;
S global(100);
int local() {
  thread_local D l(40);
  static thread_local int k = dyn(41);
  return ++l.v + ++k;
}

int main() {
  I(plain);
  NL;
  I(sizeof(first) + sizeof(decltype(second)));
  NL;
  // the file's own ones together, those of templates and inline ones alone
  I(useLater());
  NL;
  I(first.v + second + n::third.v + ref.v);
  NL;
  I(C().get());
  I(C().get());
  I(Tm<S>::t.v);
  I(++Tm<S>::t.v);
  NL;
  I(local());
  I(local());
  NL;
  while (nExits--)
    exits[nExits].f(exits[nExits].p);
  NL;
}
thread_local int later = dyn(5);
thread_local int constant = 6;
