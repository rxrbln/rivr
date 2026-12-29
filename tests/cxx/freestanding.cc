// flags: -std=c++17 -ffreestanding
// not-modes: obj (a freestanding object has no start code)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// -ffreestanding: new and delete call the program's functions, which C++ declares by itself
#include "tests/c/rt.h"

struct Base {
  int a = 3;
  virtual int get() { return a; }
  virtual ~Base() { putstr("~Base "); }
};
struct Big : Base {
  long more[4] = {1, 2, 3, 4};
  int get() override { return a + (int)more[3]; }
};

static Base* make(bool big) { return big ? new Big : new Base; }
static void drop(Base* b) { delete b; }

alignas(16) static unsigned char pool[256];
static decltype(sizeof 0) used, next;
static int freed;

int run() {
  Base *a = make(true), *b = make(false);
  int* list = new int[3]{5, 6, 7};
  I(a->get()), I(b->get()), I(list[2]), I(used == sizeof(Big) + sizeof(Base) + 3 * sizeof(int));
  drop(a), drop(b);
  delete[] list;
  return freed;
}

void* operator new(decltype(sizeof 0) n) {
  void* p = pool + next;
  used += n;
  next += (n + 15) / 16 * 16;
  return p;
}
void* operator new[](decltype(sizeof 0) n) { return operator new(n); }
void operator delete(void* p, decltype(sizeof 0) n) noexcept { freed += n == (p == pool ? sizeof(Big) : sizeof(Base)) ? 1 : 100; }
void operator delete[](void*) noexcept { freed += 10; }

int main() { I(run()), I(__STDC_HOSTED__), NL; }
