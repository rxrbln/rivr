// C23: keywords, inferred types, constexpr objects, nullptr, attributes
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=gnu23
// not-on: m68k-amigaos
#include "rt.h"
#include <stddef.h>
#include <stdbool.h>
static_assert(true);
static_assert(sizeof(bool) == 1, "m");
constexpr int N = 5;
constexpr double PI = 3.25;
struct CS {
  int a, b;
};
constexpr struct CS cs = {1, 2};
int arr[N];
static_assert(N == 5 && cs.b == 2);
enum E : unsigned char { A = 200,
                         B };
static_assert(sizeof(enum E) == 1);
static int* none = nullptr;
alignas(16) char al[3];
static_assert(alignof(short) == 2);
[[nodiscard]] static int f(int, [[maybe_unused]] int y) { return 3; }
[[noreturn]] void die();
static int nn(void* p) { return _Generic(nullptr, nullptr_t: 1, default: 2) + (p == nullptr); }
static int sw(int k) {
  switch (k) {
  case 1: return 5;
  case 2: [[fallthrough]];
  case 3: return 7;
  default: unreachable();
  }
}
static int noproto();
static int noproto() { return 1'000 + 0b101; }
#ifdef XX
#elifdef __STDC_VERSION__
int ed = 1;
#endif
#if __has_c_attribute(nodiscard) && true
int hc = 1;
#endif
#define V(a, ...) f(a __VA_OPT__(, ) __VA_ARGS__)
int main() {
  const int ci = 4;
  typeof_unqual(ci) m = 3;
  m++;
  auto x = 2.5;
  static auto sx = 7L;
  constexpr int loc[] = {1, 2, 3};
  constexpr unsigned char u = 'a';
  int z[3] = {};
  static_assert(_Generic(true, bool: 1, default: 0));
  static_assert(_Generic(u8"a"[0], unsigned char: 1, default: 0));
  static_assert(_Generic(u8'a', unsigned char: 1, default: 0));
  bool* bp = &(bool){true};
  I(N);
  I(arr[0]);
  I(sizeof arr);
  I(B);
  I(none == nullptr);
  I((long)al % 16);
  I(V(1, 2));
  I(nn(nullptr));
  I(nn(&m));
  I(sw(1) + sw(3));
  I(noproto());
  I(ed + hc);
  I(m);
  putd(x);
  I(sx);
  I(loc[2]);
  I(u);
  I(z[2]);
  I(*bp);
  putd(PI);
  I(cs.a);
  if (nullptr)
    I(9);
  if (!nullptr)
    I(8);
  int* ip = nullptr;
  ip = nullptr;
  I(!ip);
  bool b = nullptr;
  I(b);
  constexpr static int si = 6;
  I(si);
  for (constexpr int i = 1;;) {
    I(i);
    break;
  }
  goto end;
end:
  int late = 3;
  I(late);
  NL;
last:
}
