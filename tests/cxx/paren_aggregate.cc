// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

void* operator new(__SIZE_TYPE__, void* p) { return p; }
struct Value {
  int n;
  Value(int x) : n(x) {}
  Value(Value&& other) : n(other.n) { other.n = 0; }
};
struct Pair {
  Value a, b;
  int c = 7;
};
int main() {
  alignas(Pair) char storage[sizeof(Pair)];
  Value v(11);
  Pair* p = new (storage) Pair(static_cast<Value&&>(v), 5);
  if (p->a.n == 11 && p->b.n == 5 && p->c == 7 && v.n == 0)
    putstr("ok"), NL;
  return 0;
}
