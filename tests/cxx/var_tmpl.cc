// with: tests/cxx/var_tmpl2.cc
// flags: -std=c++17
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: variable templates are objects that the files of a program share
#include "var_tmpl.h"
#define P(s) (putstr(s), putstr(" "))

struct H {
  template <class U>
  static int s;
  template <class U>
  static const char* const name;
  static int use();
};
template <class T>
struct G {
  template <class U>
  static int s;
  template <class U>
  static inline int in = sizeof(T) * 10 + sizeof(U);
  int get() { return s<T> + in<char>; }
};
template <class T>
struct Late {
  template <class U>
  static int v;
};
int early() { return Late<int>::v<char>; }
template <class A>
template <class B>
int Late<A>::v = sizeof(A) * 10 + sizeof(B);
template <class U>
int H::s = 7;
template <class U>
const char* const H::name = "any";
template <class A>
template <class B>
int G<A>::s = 5 + sizeof(B);

template <class T>
int braced{4};
template <class T>
T* ptr = nullptr;
template <class T>
T arr[3] = {1, 2, 3};
template <class T>
constexpr decltype(sizeof(T)) size = sizeof(T);
template <class T>
const char* kind = "value";
template <class T>
const char* kind<T*> = "pointer";
template <>
const char* kind<int> = "int";
template <class T, class U = char>
constexpr bool same = false;
template <class T>
constexpr bool same<T, T> = true;
struct D {
  int v;
  D(int a) : v(a) { I(a); }
};
template <int N>
D dyn2{N * 2};
template <class T>
const int& ref = braced<T>;

template <int N>
struct Fn {
  constexpr int operator()() const { return N; }
};
template <int N>
inline constexpr Fn<N> fns;
inline constexpr auto seven = fns<7>;
template <class T>
struct Names {
  static const T list[2];
};
template <>
const char Names<char>::list[2];
template <class T>
const T Names<T>::list[2] = {1, 2};

int eight() { return 8; }
template <class T>
struct Stat {
  static int s;
  static const int c;
};
template <class T>
int Stat<T>::s = 1;
template <class T>
const int Stat<T>::c = 2;
template <>
int Stat<int>::s = 5;
template <>
const int Stat<int>::c = 6;
template <>
int Stat<long>::s = eight();

int main() {
  NL;
  shared<int> ++;
  bump();
  I(shared<int>);
  I(shared<char>);
  I(&shared<int> == address());
  I(inlined<short>);
  NL;
  I(H::s<int> ++);
  I(H::s<int> + H::s<char>);
  P(H::name<int>);
  G<short> g;
  G<short>::in<char> += 1;
  I(g.get());
  I(early());
  Late<int>::v<char> ++;
  I(early());
  NL;
  braced<int> += 1;
  I(braced<int> * 10 + braced<char>);
  I(ref<int>);
  I(!ptr<int>);
  arr<short>[1] = 9;
  I(arr<short>[1] + arr<int>[1]);
  I(sizeof arr<short>);
  I(size<short>);
  P(kind<char>);
  P(kind<char*>);
  P(kind<int>);
  I(same<int> * 2 + same<char>);
  const int* p = &constant<int>;
  I(*p + (p == &constant<int>));
  NL;
  I(dyn2<3>.v);
  NL;
  I(Stat<int>::s * 10 + Stat<int>::c);
  I(Stat<char>::s * 10 + Stat<char>::c);
  I(Stat<long>::s * 10 + Stat<long>::c);
  I(seven() + Names<int>::list[1]);
  NL;
}
