// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: an object has what it instantiates or specializes explicitly, without a use
template <class T>
struct S {
  int f();
  static int n;
  static T a[2];
  struct In {
    int g();
    static int z;
  };
  template <class U>
  int t(U);
};
template <>
struct S<long> {
  S(int);
  int f();
  static int n;
  int v;
  template <class U>
  int t(U);
};
template <>
int S<char>::f();
template <>
int S<char>::n;

#ifdef PROVIDER
template <class T>
int S<T>::f() { return n; }
template <class T>
int S<T>::n = 1;
template <class T>
T S<T>::a[2] = {2, 3};
template <class T>
int S<T>::In::g() { return z; }
template <class T>
int S<T>::In::z = 4;
template struct S<int>;
template int S<short>::n;

S<long>::S(int x) : v(x) {}
int S<long>::f() { return v; }
int S<long>::n = 6;
template <class U>
int S<long>::t(U u) { return u + 1; }
template int S<long>::t(int);
template <>
int S<char>::f() { return 7; }
template <>
int S<char>::n = 8;
#else
int main() {
  S<long> l(9);
  bool ok = S<int>().f() == 1 && S<int>::n == 1 && S<int>::a[1] == 3 && S<int>::In().g() == 4 && S<int>::In::z == 4 &&
            S<short>::n == 1 && l.f() == 9 && S<long>::n == 6 && l.t(1) == 2 && S<char>().f() == 7 &&
            S<char>::n == 8;
  return ok ? 2 : 3;
}
#endif
