// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: attributes of a type (may_alias, aligned) are no part of a template argument
#include "tests/c/rt.h"

typedef int I __attribute__((may_alias));
typedef int J __attribute__((aligned(16)));
typedef float V __attribute__((vector_size(16), may_alias));
typedef float W __attribute__((vector_size(16)));
template <class A, class B>
struct Same { enum { v = 0 }; };
template <class A>
struct Same<A, A> { enum { v = 1 }; };
V& make();
I number();

template <class T>
T twice(T a) { return a; }
template <>
I twice<I>(I a) { return a * 3; }
template <class T>
int size(const T&) { return sizeof(T); }
template int size<V>(const V&);
template <class T>
int kind(T*) { return 1; }
template <>
int kind<V>(V*) { return 2; }
template <class T>
int ref(const T&) { return 1; }
template <>
int ref<V>(const V&) { return 2; }
template <class T>
struct Call { enum { v = 0 }; };
template <>
struct Call<V(const V*, I)> { enum { v = 1 }; };

int main() {
  V x = {1, 2, 3, 4};
  puti(Same<V&, decltype(make())>::v + Same<V, W>::v + Same<I, int>::v + Same<J, int>::v + Same<I, decltype(number())>::v +
       Same<V*, W*>::v + Same<const V&, const W&>::v + Same<V[2], W[2]>::v + Call<W(const W*, int)>::v);
  puti(Same<V, I>::v + Same<V*, const W*>::v + Same<volatile I, int>::v + Same<V&, V>::v);
  puti(twice<I>(2)), puti(twice(2));
  puti(size(x)), puti(kind(&x)), puti(ref(x));
  NL;
  return 0;
}
