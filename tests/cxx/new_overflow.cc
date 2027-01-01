// flags: -std=c++17
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// lengths that do not fit, without the C++ library: the allocation gets the greatest size
#include "tests/c/rt.h"

typedef __SIZE_TYPE__ size_t;
namespace std {
struct nothrow_t {};
const nothrow_t nothrow{};
}  // namespace std
struct Counted {
  int x;
  ~Counted() {}
};
struct alignas(64) OverAligned {
  char c[64];
};

static char mem[128];
static size_t asked;
void* operator new[](size_t n) {
  asked = n;
  return mem;
}
void* operator new[](size_t n, const std::nothrow_t&) noexcept { return n == (size_t)-1 ? nullptr : mem; }
void operator delete[](void*) noexcept {}
void operator delete[](void*, size_t) noexcept {}

static void show(size_t before = 0) {
  I(asked == (size_t)-1 ? -1 : (int)(asked - before));
  NL;
}
template <class T>
static T* make(size_t n, size_t before = 0) {
  T* p = new T[n];
  show(before);
  return p;
}

int main() {
  const size_t all = -1;
  make<int>(3);
  make<int>(all / 4);
  make<int>(all / 4 + 1);
  make<int[4]>(3);
  make<int[4]>(all / 16 + 1);
  I((char*)make<Counted>(3, sizeof(size_t)) - mem == sizeof(size_t));
  NL;
  make<Counted>(all / 4);
  volatile size_t n = 4;
  int* p = new int[n]{1, 2, 3};
  show();
  I(p[2] * 10 + p[3]);
  NL;
  n = 2;
  p = new int[n]{1, 2, 3};
  show();
  n = all / 2;
  I(new (std::nothrow) int[n]() == nullptr);
  NL;
  n = all / 64 + 1;
  I(new (std::nothrow) OverAligned[n] == nullptr);
  NL;
  volatile int neg = -5;
  I(new (std::nothrow) char[neg] == nullptr);
  NL;
  return 0;
}
