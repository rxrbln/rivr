// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: attributes of alias declarations and in type names
#include "tests/c/rt.h"

typedef unsigned U;
using A [[gnu::aligned(1), gnu::may_alias]] = U;
using B __attribute__((aligned(1))) = U;
using C = U __attribute__((aligned(1)));
using D [[gnu::aligned(16)]] = char;
template <class T>
using E [[gnu::aligned(1)]] = T;
template <class T, int N>
using V __attribute__((vector_size(N * sizeof(T)))) = T;
template <class T, int N>
using L [[gnu::aligned(N)]] = T;
int counter = 7;
static_assert(sizeof(counter) == sizeof(int) && sizeof(V<short, 4>) == 8 && sizeof(V<int, 4>) == 16 && alignof(L<int, 32>) == 32, "");
struct S {
  using G [[gnu::aligned(1)]] = U;
  static U get(const char* p) { return *(const G*)p; }
};
static_assert(alignof(A) == 1 && alignof(B) == 1 && alignof(C) == 1 && alignof(D) == 16, "alias");
static_assert(alignof(E<U>) == 1 && alignof(S::G) == 1, "alias template, member");

template <class T>
__attribute__((noinline)) U load(const char* p) {
  using H [[gnu::aligned(1)]] = T;
  return *(const H*)p;
}

__attribute__((noinline)) U sum(const char* p) {
  return *(const A*)p + *(const B*)(p + 4) + *(const C*)(p + 8) + *(const E<U>*)p + S::get(p);
}

int main() {
  alignas(8) char b[24];
  for (int i = 0; i < 24; i++)
    b[i] = 1;
  *(A*)(b + 5) = 0x02020202u;
  puti(sum(b + 1) == 0x01010101u * 6), puti(load<U>(b + 3) != 0), puti(b[4] + b[5] + b[8] + b[9]);
  NL;
  return 0;
}
