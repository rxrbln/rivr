// rivr C++ Tier 1 test: bool, refs, namespaces, using, extern "C", overloading, casts, cond decls
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <cstddef>
#include <cstdint>
#include "tests/c/rt.h"

static_assert(sizeof(bool) == 1, "bool is 1 byte");
static_assert(1 + 2 == 3);

int gval = 100;

namespace math {
int gval = 200;
int add(int a, int b) { return a + b; }
namespace inner {
int mul(int a, int b) { return a * b; }
}
}

namespace {
int secret = 77;
int get_secret() { return secret; }
}

// Overloading & default arguments
int ov(int x) { return 10 + x; }
int ov(double x) { return 20 + int(x); }
int ov(bool b) { return b ? 31 : 30; }
int ov(char c) { return 40 + int(c - 'a'); }
int ov(int a, int b) { return 50 + a + b; }

int ref_ov(int& x) {
  x += 1;
  return 1;
}
int ref_ov(const int& x) { return 2 + x * 0; }

int add3(int a, int b = 10, int c = 20) { return a + b + c; }

// References: params, returns, const ref temp, struct member
void swap_ref(int& a, int& b) {
  int t = a;
  a = b;
  b = t;
}

int arr[4] = {10, 20, 30, 40};
int& at(int i) { return arr[i]; }

int read_cref(const int& r) { return r * 2; }

struct Pair {
  int x;
  int y;
};

enum Color { Red = 1, Green = 2, Blue = 3 };

struct RefWrap {
  int& target;
};

int next_n(int& k) {
  if (k <= 0)
    return 0;
  return k--;
}

extern "C" int c_helper(int x);
extern "C" int c_helper(int x) { return x * 3; }

int main() {
  // bool, true, false, nullptr
  bool t = true, f = false;
  I(t);
  I(f);
  I(1 < 2);
  I(2 < 1);
  I(!f);
  int* np = nullptr;
  I(np == nullptr);

  // References
  int a = 5, b = 9;
  int& ra = a;
  ra = 12;
  I(a);
  swap_ref(a, b);
  I(a);
  I(b);
  at(2) = 99;
  I(arr[2]);
  const int& cr = 21;
  I(cr);
  I(read_cref(15));
  I(read_cref(a));
  int z = 7;
  RefWrap rw = {z};
  rw.target = 33;
  I(z);

  // Namespaces, ::, using
  I(::gval);
  I(math::gval);
  I(math::add(3, 4));
  I(math::inner::mul(6, 7));
  I(get_secret());
  {
    using namespace math;
    I(add(10, 20));
    using math::inner::mul;
    I(mul(3, 5));
  }

  // Overloading & default args
  I(ov(1));
  I(ov(2.5));
  I(ov(true));
  I(ov('c'));
  I(ov(3, 4));
  int mv = 5;
  const int cv = 6;
  I(ref_ov(mv));
  I(mv);
  I(ref_ov(cv));
  I(ref_ov(100));
  I(add3(1));
  I(add3(1, 2));
  I(add3(1, 2, 3));

  // Casts & functional casts & tags without prefix
  I(static_cast<int>(3.9));
  I(int(4.8));
  int xval = 42;
  const int* cp = &xval;
  int* mp = const_cast<int*>(cp);
  *mp = 43;
  I(xval);
  std::intptr_t ip = reinterpret_cast<std::intptr_t>(mp);
  int* mp2 = reinterpret_cast<int*>(ip);
  I(*mp2);
  Pair p = {3, 4};
  Color c = Blue;
  I(p.x + p.y + c);

  // if / while condition declarations
  if (int v = 8)
    I(v);
  int cnt = 3, sum = 0;
  while (int v = next_n(cnt))
    sum += v;
  I(sum);

  // extern "C" and <cstddef>/<cstdint>
  std::size_t sz = sizeof(std::int32_t);
  I(sz);
  I(c_helper(7));
  NL;
  return 0;
}
