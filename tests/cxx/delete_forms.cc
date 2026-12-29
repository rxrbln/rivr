// flags: -std=c++17
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// [expr.delete]/10: the operator with the size where the size is known, for an incomplete class the other
#include "tests/c/rt.h"

alignas(16) static char pool[1024];
static __SIZE_TYPE__ at;
void* operator new(__SIZE_TYPE__ n) {
  void* p = pool + at;
  at += (n + 15) & ~(__SIZE_TYPE__)15;
  return p;
}
void operator delete(void*) noexcept { putstr("plain"); }
void operator delete(void*, __SIZE_TYPE__ n) noexcept { putstr("sized"), I((int)n); }

struct Late;
Late* make();
void drop(Late* p) { delete p; }
struct Late {
  int a[5];
};
Late* make() { return new Late; }
struct With {
  int a[2];
  ~With() { putstr("~"); }
};

int main() {
  drop(make()), NL;
  delete make(), NL;
  delete new With, NL;
  return 0;
}
