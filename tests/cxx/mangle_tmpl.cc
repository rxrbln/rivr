// rivr C++ test: names of function templates and their types (Itanium C++ ABI 5.1)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=c++17
#include "tests/c/rt.h"

#define KEEP __attribute__((used, noinline))

namespace n {
template <class T>
struct V {
  T t;
  template <class U>
  KEEP U h(U u, T a) {
    return u + (U)a;
  }
};
struct S {
  int x;
  KEEP int m(int a) const { return a + x; }
  KEEP operator const int*() const { return &x; }
};
}  // namespace n
template <class... A>
struct P {};
struct Ty {
  typedef int type;
};
enum E { e0 };

template <class T>
KEEP T t1(T a, T* b, const T& c) {
  return a + *b + c;
}
template <class T, int N>
KEEP int t2(T (&)[N]) {
  return N;
}
template <class... A>
KEEP int t3(P<A...>, const A&...) {
  return sizeof...(A);
}
template <class T>
KEEP typename T::type t4(n::V<T>*, n::V<T>*) {
  return 4;
}
template <template <class> class C, class T>
KEEP int t5(C<T>& c) {
  return c.t;
}
template <class T, class C>
KEEP int t6(T C::*, T (*f)(T)) {
  return f(6);
}
template <class T>
KEEP auto t7(T a) {
  return a + 1;
}
int id(int a) { return a; }
KEEP int f1(E*, const char* const*, int (n::S::*f)(int) const, void (*)() noexcept) {
  n::S s{1};
  return (s.*f)(1);
}
KEEP int f2(P<>, P<int, char>&, long double) { return 2; }
// a function type of a member is one of its class only, the pointer a type again
KEEP int f3(int (n::S::*)(int) const, int (n::S::*)(int) const, int (Ty::*)(int) const, int (*)(int)) { return 3; }
KEEP int f4(int (n::S::*)(), int (Ty::*)(), int n::S::*, int n::S::*) { return 4; }
KEEP int operator""_q(unsigned long long x) { return (int)x; }

// overloads that only the template's own types tell apart
template <class T>
struct Id {
  typedef T type;
};
template <class T>
int eq(n::V<T>, typename Id<n::V<T>>::type) {
  return 1;
}
template <class T>
int eq(typename Id<n::V<T>>::type, n::V<T>) {
  return 2;
}

struct ToV {
  operator n::V<int>() const { return n::V<int>(); }
};

extern "C" {
int _Z2t1IiET_S0_PS0_RKS0_(int, int*, const int&);
int _Z2t2IiLi3EEiRAT0__T_(int (&)[3]);
int _Z2t3IJicEEi1PIJDpT_EEDpRKS1_(P<int, char>, const int&, const char&);
int _Z2t4I2TyENT_4typeEPN1n1VIS1_EES6_(n::V<Ty>*, n::V<Ty>*);
int _Z2t5IN1n1VEiEiRT_IT0_E(n::V<int>&);
int _Z2t6IiN1n1SEEiMT0_T_PFS3_S3_E(int n::S::*, int (*)(int));
int _Z2t7IiEDaT_(int);
int _Z2f1P1EPKPKcMN1n1SEKFiiEPDoFvvE(E*, const char* const*, int (n::S::*)(int) const, void (*)() noexcept);
int _Z2f21PIJEERS_IJicEEe(P<>, P<int, char>&, long double);
int _Z2f3MN1n1SEKFiiES2_M2TyKFiiEPFiiE(int (n::S::*)(int) const, int (n::S::*)(int) const, int (Ty::*)(int) const, int (*)(int));
int _Z2f4MN1n1SEFivEM2TyFivEMS0_iS6_(int (n::S::*)(), int (Ty::*)(), int n::S::*, int n::S::*);
int _Zli2_qy(unsigned long long);
char _ZN1n1VIiE1hIcEET_S3_i(n::V<int>*, char, int);
const int* _ZNK1n1ScvPKiEv(const n::S*);
}

int main() {
  int i = 2, ar[3];
  char c = 3;
  n::V<int> v{5};
  n::S s{8};
  P<int, char> p;
  I(t1(1, &i, i) == _Z2t1IiET_S0_PS0_RKS0_(1, &i, i));
  I(t2(ar) == _Z2t2IiLi3EEiRAT0__T_(ar));
  I(t3(p, i, c) == _Z2t3IJicEEi1PIJDpT_EEDpRKS1_(p, i, c));
  I(t4<Ty>(nullptr, nullptr) == _Z2t4I2TyENT_4typeEPN1n1VIS1_EES6_(nullptr, nullptr));
  I(t5(v) == _Z2t5IN1n1VEiEiRT_IT0_E(v));
  I(t6(&n::S::x, id) == _Z2t6IiN1n1SEEiMT0_T_PFS3_S3_E(&n::S::x, id));
  I(t7(1) == _Z2t7IiEDaT_(1));
  NL;
  I(f1(nullptr, nullptr, &n::S::m, nullptr) == _Z2f1P1EPKPKcMN1n1SEKFiiEPDoFvvE(nullptr, nullptr, &n::S::m, nullptr));
#ifdef __x86_64__
  I(f2(P<>(), p, 0) == _Z2f21PIJEERS_IJicEEe(P<>(), p, 0));
#else
  I(1);
#endif
  I(_Z2f3MN1n1SEKFiiES2_M2TyKFiiEPFiiE(&n::S::m, nullptr, nullptr, id));
  I(_Z2f4MN1n1SEFivEM2TyFivEMS0_iS6_(nullptr, nullptr, &n::S::x, nullptr));
  I(7_q == _Zli2_qy(7));
  I(v.h(c, 1) == _ZN1n1VIiE1hIcEET_S3_i(&v, c, 1));
  I((const int*)s == _ZNK1n1ScvPKiEv(&s));
  NL;
  I(eq(v, ToV()));
  I(eq(ToV(), v));
  NL;
  return 0;
}
