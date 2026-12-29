// flags: -std=c++17
// modes: jit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// [expr.new]/19, [expr.delete]/10: classes aligned to more than operator new gives have their own functions
#include "tests/c/rt.h"

static_assert(__cpp_aligned_new >= 201606L && __STDCPP_DEFAULT_NEW_ALIGNMENT__ >= sizeof(void*), "");
namespace std {
enum class align_val_t : __SIZE_TYPE__ {};
}

alignas(256) static char pool[8192];
static __SIZE_TYPE__ at;
static void* take(char what, __SIZE_TYPE__ n, __SIZE_TYPE__ align) {
  at = (at + align - 1) & ~(align - 1);
  void* p = pool + at;
  at += n + 1;
  char s[2] = {what, 0};
  putstr(s), U(align);
  return p;
}
void* operator new(__SIZE_TYPE__ n) { return take('n', n, 16); }
void* operator new[](__SIZE_TYPE__ n) { return take('v', n, 16); }
void* operator new(__SIZE_TYPE__ n, std::align_val_t a) { return take('N', n, (__SIZE_TYPE__)a); }
void* operator new[](__SIZE_TYPE__ n, std::align_val_t a) { return take('V', n, (__SIZE_TYPE__)a); }
void operator delete(void*) noexcept { putstr("d"); }
void operator delete[](void*) noexcept { putstr("e"); }
void operator delete(void*, std::align_val_t a) noexcept { putstr("D"), U((int)a); }
void operator delete[](void*, std::align_val_t a) noexcept { putstr("E"), U((int)a); }

struct Plain {
  int v = 1;
};
struct alignas(64) Line {
  int v = 2;
};
struct alignas(128) Base {
  int v = 3;
  virtual ~Base() { putstr("~"); }
};
struct Derived : Base {
  int w = 4;
};
struct alignas(64) Own {
  int v = 5;
  static void* operator new(__SIZE_TYPE__ n) { return take('o', n, 64); }
  static void operator delete(void*) { putstr("c"); }
};
struct alignas(64) OwnAligned {
  int v = 6;
  static void* operator new(__SIZE_TYPE__ n, std::align_val_t a) { return take('O', n, (__SIZE_TYPE__)a); }
  static void operator delete(void*, __SIZE_TYPE__ n, std::align_val_t a) { putstr("C"), U((int)n), U((int)a); }
};
struct alignas(64) Arena {
  int v = 7;
  static void* operator new(__SIZE_TYPE__ n, std::align_val_t a, int k) { return I(k), take('A', n, (__SIZE_TYPE__)a); }
  static void* operator new(__SIZE_TYPE__, void* p) { return p; }
  static void operator delete(void*) {}
};

// by the alignment of a typedef, and three objects by the name of an array
typedef int Wide __attribute__((aligned(64)));
typedef Base Three[3];

template <class T> void one(T* p) {
  I(p->v), I(!((__UINTPTR_TYPE__)p & (alignof(T) - 1)));
  delete p;
  NL;
}
template <class T> void many(T* p) {
  I(p[2].v), I(!((__UINTPTR_TYPE__)p & (alignof(T) - 1)));
  delete[] p;
  NL;
}

int main() {
  one(new Plain), one(new Line), one<Base>(new Derived), one(new Own), one(new OwnAligned), one(new (9) Arena);
  many(new Plain[3]), many(new Line[3]), many(new Base[3]);
  one(new (pool + 4096) Arena);
  Wide* w = new Wide(8);
  const Wide* c = new Wide(9);
  I(*w + *c), I(!((__UINTPTR_TYPE__)w & 63));
  delete w;
  delete c;
  NL;
  many(new Three);
  return 0;
}
