// rivr C++ test: types that share a representation are different types at
// every level: cv, character and integer types, enumerations, parameters
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

template <class A, class B>
struct Same {
  static const int v = 0;
};
template <class A>
struct Same<A, A> {
  static const int v = 1;
};

enum class Scoped { a };
enum Plain { b };
struct S {
  int m;
};

// one static member per instance
template <class T>
struct N {
  static int c;
};
template <class T>
int N<T>::c = 0;

template <class T>
struct Kind {
  static const int v = 0;
};
template <class T>
struct Kind<T*> {
  static const int v = 1;
};
template <class T, class C>
struct Kind<T C::*> {
  static const int v = 10 + sizeof(T);
};
template <class R, class... A>
struct Kind<R(A...)> {
  static const int v = 20 + sizeof...(A);
};
template <class T, int K>
struct Kind<T[K]> {
  static const int v = 40 + K;
};
template <class T>
struct Kind<T[]> {
  static const int v = 50;
};

#define P(...) puti(Same<__VA_ARGS__>::v)

int main() {
  P(char, signed char);
  P(char, unsigned char);
  P(long, long long);
  P(int, Scoped);
  P(int, Plain);
  P(wchar_t, int);
  P(char16_t, unsigned short);
  P(int*, const int*);
  P(int**, const int**);
  P(int* const, int*);
  P(int&, int&&);
  P(int(int&), int(const int&));
  P(int (S::*)(int), int (S::*)(int) const);
  P(int S::*, const int S::*);
  P(int[3], const int[3]);
  NL;
  P(int, signed);
  P(long, signed long int);
  P(int const*, const int*);
  P(const char**, char const**);
  P(int(int), int(const int));
  P(int(int[3]), int(int*));
  P(Scoped, Scoped);
  NL;
  N<char**>::c = 1;
  N<const char**>::c = 2;
  N<int(int&)>::c = 3;
  N<int(const int&)>::c = 4;
  N<long>::c = 5;
  N<long long>::c = 6;
  N<Scoped>::c = 7;
  N<int>::c = 8;
  I(N<char**>::c);
  I(N<const char**>::c);
  I(N<int(int&)>::c);
  I(N<int(const int&)>::c);
  I(N<long>::c);
  I(N<long long>::c);
  I(N<Scoped>::c);
  I(N<int>::c);
  NL;
  I(Kind<int>::v);
  I(Kind<const char*>::v);
  I(Kind<char S::*>::v);
  I(Kind<int(int, char)>::v);
  I(Kind<int[7]>::v);
  I(Kind<int[]>::v);
  NL;
  return 0;
}
