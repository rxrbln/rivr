// rivr C++ test: objects, functions and members as template arguments, explicit instantiation
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=c++17
#include "tests/c/rt.h"

template <class T>
struct Box {
  T t;
  Box(T a);
  int g() { return 1; }
  T h(T a);
  static int s;
};
template <class T>
Box<T>::Box(T a) : t(a) {}
template <class T>
T Box<T>::h(T a) {
  return a + t;
}
template <class T>
int Box<T>::s = 5;
template struct Box<int>;
template <class T>
T twice(T t) {
  return t * 2;
}
template int twice<int>(int);
template char twice(char);
template long Box<long>::h(long);

int obj = 3, other = 4, arr[3] = {7, 8, 9};
int inc(int x) { return x + 1; }
int over(int x) { return x + 10; }
int over(char) { return 0; }
struct S {
  int a, b;
  int f(int x) { return a + x; }
};

template <int* P>
struct Ptr {
  static int get() { return *P; }
};
template <int& R>
int& ref() {
  return R;
}
template <int (*)(int)>
struct Unnamed {
  static const int v = 6;
};
template <int (*F)(int)>
int call(int x) {
  return F(x);
}
template <int S::* M>
int read(S& s) {
  return s.*M;
}
template <class T, T* P>
int typed() {
  return *P;
}
template <auto V>
struct Any {
  static constexpr auto value = V;
};
template <class T, class C>
T member(C& c, T C::* p) {
  return c.*p;
}
template <class R, class C, class A>
R method(C& c, R (C::*p)(A), A a) {
  return (c.*p)(a);
}
void unnamed(int (*)(int), int(int)) {}

// distinct instances for distinct objects
template <int* P>
int count() {
  static int n;
  return ++n;
}

int main() {
  Box<int> b(2);
  I(b.g() + b.h(1));
  I(Box<int>::s);
  I(twice(4));
  NL;
  I(Ptr<&obj>::get());
  I(Ptr<arr>::get());
  ref<obj>()++;
  I(obj);
  I(Unnamed<inc>::v);
  I(call<inc>(1));
  I(call<&over>(1));
  I((typed<int, &other>()));
  I(Any<7>::value);
  I(Any<'c'>::value);
  NL;
  S s{4, 5};
  I(read<&S::a>(s));
  I(read<&S::b>(s));
  I(member(s, &S::b));
  I(method(s, &S::f, 3));
  unnamed(inc, inc);
  count<&obj>();
  I(count<&obj>());
  I(count<&other>());
  NL;
  return 0;
}
