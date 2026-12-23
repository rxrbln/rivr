// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: declarators of explicit specializations and instantiations
#include "tests/c/rt.h"

int five = 5;
template <class T>
T* ptr(T*) { return nullptr; }
template <>
int* ptr<int>(int*) { return &five; }
template <>
const char* ptr(const char* p) { return p + 1; }
template <class T>
const T& ref(const T& x) { return x; }
template <>
const int& ref<int>(const int&) { return five; }
template <class T>
T&& moved(T& x) { return (T&&)x; }
template <>
int&& moved<int>(int& x) {
  x++;
  return (int&&)x;
}
template <class T>
auto trailing(T x) -> T { return x; }
template <>
auto trailing<int>(int x) -> int { return x + 9; }

template <class T>
struct S {
  static T* sp;
  static const char* name;
  T arr[2];
  T* p() { return arr; }
  int operator+(int x) { return x; }
  template <class U>
  U* q(U* u) { return u; }
};
template <>
int* S<int>::sp = &five;
template <>
const char* S<int>::name = "int";
template <>
const char* S<long>::name = "long";
template <>
int* S<int>::p() { return arr + 1; }
template <>
int S<int>::operator+(int x) { return x * 2; }
template <>
template <>
char* S<int>::q<char>(char* u) { return u + 1; }
template <class T>
bool operator<(S<T>&, S<T>&) { return false; }
template <>
bool operator< <int>(S<int>&, S<int>&) { return true; }

template <class T>
const char* const type = "?";
template <>
const char* const type<int> = "i";
template <>
const char* const type<int*> = "p";
template <auto N>
int val = 1;
template <>
int val<nullptr> = 7;
template <int* P>
int at = 1;
template <>
int at<&five> = 8;
template <template <class> class C>
int tmpl = 1;
template <>
int tmpl<S> = 6;
template <class T>
T arr[3];
template <>
int arr<int>[3] = {1, 2, 3};
namespace n {
template <class T>
int k(T) { return 1; }
}  // namespace n
template <>
int n::k<int>(int) { return 2; }

template long* ptr<long>(long*);
template const long& ref<long>(const long&);
template long* S<long>::p();
template int n::k<char>(char);

int main() {
  int z = 1;
  S<int> s, t;
  char c[] = "abc";
  I(*ptr(&z));
  I(*ptr((const char*)c));
  I(ref(3));
  I(moved(z));
  I(trailing(1));
  NL;
  I(*S<int>::sp);
  I(*S<int>::name);
  I(*S<long>::name);
  I((int)(s.p() - s.arr));
  I(s + 4);
  I(*s.q(c));
  I(s < t);
  NL;
  I(*type<int>);
  I(*type<int*>);
  I(*type<char>);
  I(val<nullptr>);
  I(at<&five>);
  I(arr<int>[2]);
  I(tmpl<S>);
  I(n::k(1));
  I(n::k('c'));
  NL;
}
