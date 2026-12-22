// rivr C++ test: operator new and delete of classes, overloaded & and comma
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

typedef __SIZE_TYPE__ sz;
alignas(16) char pool[4096];
sz top;
void* take(sz n) {
  void* p = pool + top;
  top += (n + 15) / 16 * 16;
  return p;
}

struct N {
  int a;
  // static without the word
  void* operator new(sz n) {
    I(1000 + (int)n);
    return take(n);
  }
  void operator delete(void*) { I(1); }
  static void* operator new[](sz n) {
    I(2000 + (int)n);
    return take(n);
  }
  static void operator delete[](void*) { I(2); }
};
struct Sized {
  int v[3];
  static void* operator new[](sz n) {
    I((int)(n - 5 * sizeof(Sized) >= sizeof(sz)));
    return take(n);
  }
  static void operator delete[](void* p, sz n) { I((int)(n - 5 * sizeof(Sized) >= sizeof(sz))); }
};
struct Place {
  int v = 4;
  static void* operator new(sz n, int k, const char* s) {
    I(k + s[0]);
    return take(n);
  }
  static void* operator new(sz) noexcept { return nullptr; }
  static void operator delete(void*, sz n) { I(100 + (int)n); }
};

void* freed;
struct A {
  virtual ~A() { I(10); }
  long a;
};
struct B {
  virtual ~B() { I(11); }
  long b;
};
struct C : A, B {
  long c;
  ~C() { I(12); }
  static void* operator new(sz n) { return take(n); }
  static void operator delete(void* p, sz n) {
    freed = p;
    I((int)(n == sizeof(C)));
  }
};

struct Amp {
  int x;
  int operator&() { return x + 1; }
};
struct Cm {
  int v;
  Cm operator,(const Cm& o) const { return Cm{v * 10 + o.v}; }
};
struct X {};
int operator&(const X&) { return 78; }
int operator,(X, int i) { return i + 1; }

int main() {
  N* n = new N;
  delete n;
  n = new N[3];
  delete[] n;
  NL;
  Sized* s = new Sized[5];
  delete[] s;
  Place* p = new (3, "A") Place;
  I(p->v);
  delete p;
  p = new Place;
  I(p == nullptr);
  NL;
  C* c = new C;
  void* at = c;
  B* b = c;
  delete b;
  I(freed == at);
  NL;
  Amp a{4};
  I(&a);
  I(&X());
  Cm x{1}, y{2};
  I((x, y, y).v);
  I((X(), 5));
  I((1, 2));
  NL;
  return 0;
}
