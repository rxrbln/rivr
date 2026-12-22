// rivr C++ test: the more specialized of function templates and of partial
// specializations
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

template <class T>
struct Q {
  enum { v = 0 };
};
template <class T>
struct Q<T*> {
  enum { v = 1 };
};
template <class T>
struct Q<const T*> {
  enum { v = 2 };
};
template <class R, class... A>
struct Q<R (*)(A...)> {
  enum { v = 3 };
};
template <int N, class... T>
struct Nth {};
template <class A, class B, class... R>
struct Nth<1, A, B, R...> {
  enum { v = 2 };
};
template <int N, class A, class B, class C, class... R>
struct Nth<N, A, B, C, R...> {
  enum { v = 3 };
};
template <class A, class B, class C, class... R>
struct Nth<1, A, B, C, R...> {
  enum { v = 5 };
};
template <class T, int N>
struct Ar {
  enum { v = 0 };
};
template <class T, int N>
struct Ar<T[N], 1> {
  enum { v = 2 };
};
template <class T>
struct Ar<T[3], 1> {
  enum { v = 1 };
};
template <class T, class U = int>
struct Def {
  enum { v = 0 };
};
template <class T>
struct Def<T*> {
  enum { v = 1 };
};

template <class T>
int ptr(T) { return 0; }
template <class T>
int ptr(T*) { return 1; }
template <class T>
int ptr(const T*) { return 2; }
template <class T>
int ref(T&) { return 1; }
template <class T>
int ref(const T&) { return 2; }
template <class T>
int ref(T&&) { return 3; }
template <class T>
int val(T*) { return 1; }
template <class P>
int val(const P&) { return 2; }
template <class A, class B>
int two(A, B) { return 1; }
template <class A>
int two(A, A) { return 2; }
template <class A>
int two(A, int) { return 3; }
template <class T>
struct Box {};
template <class T>
int box(T) { return 1; }
template <class T>
int box(Box<T>) { return 2; }
template <class T>
int box(Box<T*>) { return 3; }
template <class... A>
int var(A...) { return 1; }
template <class T>
int var(T) { return 2; }
template <class T, class... A>
int var(T, A...) { return 3; }
// a name of the calling scope is not one of the templates
template <class T>
struct In {
  static int f(T** x) {
    using P = T**;
    P y = x;
    return val(y);
  }
};

int main() {
  int i = 0;
  const int c = 0;
  I(Q<int>::v);
  I(Q<int*>::v);
  I(Q<const int*>::v);
  I(Q<int (*)(int)>::v);
  I((Nth<1, int, int>::v));
  I((Nth<1, int, int, int>::v));
  I((Nth<2, int, int, int>::v));
  I((Ar<int[3], 1>::v));
  I((Ar<int[4], 1>::v));
  I((Ar<int[4], 2>::v));
  I(Def<int*>::v);
  I((Def<int*, char>::v));
  NL;
  I(ptr(i));
  I(ptr(&i));
  I(ptr(&c));
  I(ref(i));
  I(ref(c));
  I(ref(3));
  I(val(&i));
  I(val(i));
  I(In<char>::f(nullptr));
  NL;
  I(two(1, 'c'));
  I(two('c', 'c'));
  I(two('c', 1));
  I(box(1));
  I(box(Box<int>()));
  I(box(Box<int*>()));
  I(var());
  I(var(1));
  I(var(1, 2));
  NL;
}
