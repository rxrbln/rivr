// rivr C++ test: constant evaluation: class objects are values, references and closures see
// the variables themselves, and what it does not know is left to run time
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct T {
  int a, b;
};
struct K {
  int x;
  constexpr K(int v) : x(v) {}
};
struct Out {
  int a;
  T in;
};
constexpr double turn(__UINT32_TYPE__ x, int n) { return (__INT32_TYPE__)(x << n | x >> (32 - n)); }
constexpr int recurse(T s, int n) {
  if (n == 0)
    return s.a;
  T t{n, 0};
  return recurse(t, n - 1) + s.a * 10;
}
constexpr int copy() {
  K a(1);
  K b = a;
  b.x = 5;
  return a.x * 10 + b.x;
}
constexpr void set(K k) { k.x = 9; }
constexpr int byValue() {
  K a(3);
  set(a);
  return a.x;
}
constexpr int assign() {
  K a(3), b(4);
  a = b;
  b.x = 7;
  return a.x * 10 + b.x;
}
constexpr K make(int n) {
  K k(n);
  return k;
}
constexpr int result() {
  K a = make(2), b = make(3);
  a.x = 8;
  return a.x * 10 + b.x;
}
constexpr int literal(int n) {
  T t{n, n + 1};
  n = 50;
  return t.a + t.b;
}
constexpr int nested() {
  Out o{1, {2, 3}};
  T i = o.in;
  o.in.a = 7;
  return o.in.a * 100 + i.a * 10 + o.a;
}
constexpr int alias() {
  int x = 1;
  int& r = x;
  x = 5;
  return r;
}
constexpr void inc(int& r) { r++; }
constexpr int byReference() {
  int x = 1;
  inc(x);
  inc(x);
  return x;
}
constexpr int pointers() {
  int a = 1, b = 2;
  int* p = &a;
  int** q = &p;
  *q = &b;
  return *p;
}
constexpr int closures() {
  int x = 1;
  auto f = [&] { return x; };
  auto g = [=] { return x; };
  x = 5;
  return f() * 10 + g();
}
struct Odd {
  short a;
  const int* p;
};
constexpr int oddPointer() {
  int x = 4;
  Odd s = {1, &x}, t = s;
  short k = 2;
  auto f = [k, &x] { return x * k; };
  auto g = f;
  return *t.p * 10 + t.a + g();
}
constexpr int oddZero() {
  int x = 5, sum = 0;
  for (int i = 0; i < 3; i++) {
    Odd z{};
    z.p = &x;
    sum += *z.p;
  }
  return sum;
}
static_assert(oddPointer() == 49 && oddZero() == 15);
static_assert(recurse(T{7, 0}, 2) == 91 && copy() == 15 && byValue() == 3 && assign() == 47);
static_assert(result() == 83 && literal(1) == 3 && nested() == 721 && alias() == 5);
static_assert(byReference() == 3 && pointers() == 2 && closures() == 51);

constexpr Out rows[] = {{1, {2, 3}}, {4, {5, 6}}, {7, {8, 9}}};
constexpr int find(int a) {
  int k = 0;
  while (rows[k].a != a)
    k++;
  Out r = rows[k];
  r.a = 0;
  return k * 100 + rows[k].in.b * 10 + r.in.a + r.a;
}
static_assert(find(7) == 298);

constexpr int elements(int n) {
  T v[2] = {{n, 0}, {n + 1, 0}};
  n = 9;
  return v[0].a * 10 + v[1].a;
}
static int side;
struct Guard {
  ~Guard() { side++; }
};
static int guarded() {
  Guard g;
  return 1;
}
int atRunTime = guarded(), late = elements(3);

static int table(int i) {
  constexpr auto mask = [](unsigned hi) constexpr {
    auto bit = [&](unsigned v) { return v >> 4 == hi ? 1u << (v & 15) : 0u; };
    return bit(1) | bit(18) | bit(3);
  };
  static constexpr unsigned M[2] = {mask(0), mask(1)};
  static_assert(mask(1) == 4);
  // a rotate's result is as signed as other values
  static_assert(turn(1, 31) == -2147483648.0 && turn(1, 4) == 16);
  return M[i];
}

int main() {
  puti(atRunTime);
  puti(side);
  puti(late);
  puti(table(0));
  puti(table(1));
  putstr("\n");
}
