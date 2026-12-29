// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* pack elements over the members of inner aggregates; constant objects with bases */
#include "tests/c/rt.h"

namespace counts {
template <class T>
struct Vec {
  T* p = nullptr;
  unsigned n = 0;
  Vec() = default;
  Vec(const Vec&) = delete;
};
struct AnyField {
  template <class T>
  operator T() const;
};
template <class T, class... A>
consteval unsigned field_count(A... a) {
  if constexpr (requires { T{a..., AnyField{}}; })
    return field_count<T>(a..., AnyField{});
  else
    return sizeof...(A);
}
enum class E : unsigned char { a,
                               b };
struct A1 {
  int x;
  float y;
};
struct A2 {
  int x[3];
  A1 a;
  E e;
  bool b = true;
};
struct A3 {
  Vec<int> v;
  A2 q;
  unsigned z[2];
  const char* s;
};
struct A4 {
  A3 m;
  bool c[4];
  double d = 1;
};
struct In {
  Vec<int> pool, off;
  int n = 0;
};
struct A5 {
  In names;
  Vec<In> l;
  E e = E::a;
  bool ccw = false;
  int arr[3] = {1, 1, 1};
};
void run() {
  U(field_count<A1>()), U(field_count<A2>()), U(field_count<A3>()), U(field_count<A4>()), U(field_count<A5>()), NL;
}
}  // namespace counts

namespace bases {
struct Mode {
  int w, h;
};
struct Fb {
  Mode m{};
  const char* name = "fb";
  virtual int probe() { return 1; }

protected:
  int prot = 4;
};
struct Gpu : Fb {
  int regs = 0;
  unsigned long base = 0;
  int irq = -1;
};
struct Cache {
  int n = 3;
  int* p = nullptr;
};
struct Device : Gpu {
  Cache c;
  int vals[4]{};
  bool on = false;
  int probe() override { return regs + 2; }
};
struct Plain {
  int a = 5;
};
struct Mid : Plain {
  int b = 6;
};
struct Top : Mid {
  int c = 7;
};
namespace {
constinit Device g_dev;
constinit Top g_top;
}  // namespace
void run() {
  I(g_dev.probe()), I(g_dev.irq), I(g_dev.c.n), I(g_dev.vals[2]), putstr(g_dev.name), NL;
  I(g_top.a), I(g_top.b), I(g_top.c), NL;
}
}  // namespace bases

int main() {
  counts::run();
  bases::run();
}
