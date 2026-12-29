// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// members and elements constructed in place by a call that returns them in registers
#include "tests/c/rt.h"
inline void* operator new(decltype(sizeof 0), void* p) { return p; }

struct F {
  int a;
  int b = 3;
};
struct R {
  int f;
  F b;
};
constexpr R make(int f) { return {f, {f + 1}}; }
__attribute__((noinline)) R made(int f) { return make(f); }
struct K {
  int a;
  R r;
  K(int i) : a(i), r(made(i)) {}
};
constexpr R table[] = {make(1), make(2)};
static_assert(table[1].b.b == 3 && table[1].b.a == 3);

int main() {
  alignas(K) unsigned char mem[2 * sizeof(K)];
  K* second = new (mem + sizeof(K)) K(7);
  K* first = new (mem) K(5);
  I(first->a), I(first->r.b.b), I(second->a), I(second->r.f), NL;
  R l[2] = {made(3), made(4)};
  int after = l[1].b.a;
  I(l[0].b.b), I(l[1].f), I(after), NL;
}
