// rivr C++ test: overloaded functions chosen by a type, function template
// specializations with deduced arguments
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

int f(int) { return 1; }
int f(long) { return 2; }
int f(double) { return 3; }
template <class T>
T inc(T x) {
  return x + 1;
}
template <class T, class U>
int two(U) {
  return sizeof(T) * 10 + sizeof(U);
}

struct S {
  int m(int) { return 4; }
  int m(long) { return 5; }
  static int s(char) { return 6; }
  static int s(int) { return 7; }
};

typedef int (*PL)(long);
PL ret() { return f; }
int call(int (*p)(double)) { return p(1); }
int call(void (*)()) { return 9; }

template <class T>
int t(T) {
  return 0;
}
template <class T>
int t(T*) {
  return 1;
}
template <>
int t(char) {
  return 2;
}
template <>
int t(const char*) {
  return 3;
}

template <class T>
struct Box {
  T v;
};
// overloads that differ by the kind of a reference only, declared and defined
template <class T>
int get(Box<T>& b, T d);
template <class T>
int get(Box<T>&& b, T d) {
  return b.v + d + 100;
}
template <>
int get(Box<int>& b, int d) {
  return b.v + d;
}

int main() {
  int (*pf)(long) = f;
  int (*pd)(double) = &f;
  I(pf(1));
  I(pd(1));
  I(call(f));
  I(ret()(1));
  pf = nullptr;
  pf = f;
  I(pf(0));
  I(static_cast<int (*)(int)>(f)(0));
  long (*pt)(long) = inc;
  I((int)pt(41));
  int (*pu)(char) = two<short>;
  I(pu('a'));
  int (S::*pm)(long) = &S::m;
  S s;
  I((s.*pm)(1));
  int (*ps)(int) = S::s;
  I(ps(1));
  int (*arr[])(int) = {f, &f};
  I(arr[1](1));
  NL;
  I(t(1));
  I(t(&s));
  I(t('a'));
  I(t("a"));
  Box<int> b{5};
  I(get(b, 2));
  I(get(Box<int>{5}, 2));
  NL;
  return 0;
}
