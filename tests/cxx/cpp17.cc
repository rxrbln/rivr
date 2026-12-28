// rivr C++11/14/17 test: constexpr, attributes, enum class, using aliases, default member init,
// =default/=delete, auto, decltype, trailing return, structured bindings, range-for, if/switch init,
// if constexpr, rvalue refs, variadic templates, type traits, lambdas, conversion ops, braced init
// flags: -std=c++17
// modes: ext
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"
#include <initializer_list>
#include <type_traits>
#include <utility>

// 1. constexpr & [[...]] attributes
constexpr int kBase = 40;
static constexpr int kShift = 2;

[[maybe_unused]] constexpr int add_const(int a, int b) {
  return a + b;
}

// 2. Scoped enums & underlying types
enum class Color : unsigned char {
  Red = 1,
  Green = 2,
  Blue = 5,
};
enum Flags : unsigned short {
  F_A = 1,
  F_B = 4,
};
static_assert(sizeof(Color) == 1, "Color size");
static_assert(sizeof(Flags) == 2, "Flags size");
static_assert(std::is_void_v<const void> && !std::is_void_v<void*>, "is_void");

// 3. Type aliases & alias templates
using I32 = int;
template <typename T>
using Ptr = T*;

template <typename T>
struct Box {
  using value_type = T;
  T v = 7;
  Box() = default;
  Box(T x) : v(x) {}
};

// 4. Default member initializers, =default, =delete, move semantics
struct MoveOnly {
  int val = 11;
  int moved = 0;
  MoveOnly() = default;
  MoveOnly(int x) : val(x) {}
  MoveOnly(const MoveOnly&) = delete;
  MoveOnly& operator=(const MoveOnly&) = delete;
  MoveOnly(MoveOnly&& o) noexcept : val(o.val), moved(1) { o.val = -1; }
  MoveOnly& operator=(MoveOnly&& o) noexcept {
    val = o.val;
    moved = 2;
    o.val = -2;
    return *this;
  }
  ~MoveOnly() = default;
};

// 5. Trailing return type & auto return deduction
auto mul_trail(int a, int b) -> int {
  return a * b;
}
auto add_auto(int a, int b) {
  return a + b;
}

// 6. Custom iterable container & initializer_list
struct SmallArr {
  int data[4];
  int n = 0;
  SmallArr(std::initializer_list<int> il) : n(0) {
    for (auto x : il)
      if (n < 4)
        data[n++] = x;
  }
  int* begin() { return data; }
  int* end() { return data + n; }
};

// 7. Variadic templates, sizeof..., forwarding, if constexpr
int sum_all() {
  return 0;
}
template <typename T, typename... Rest>
int sum_all(T first, Rest&&... rest) {
  return first + sum_all(std::forward<Rest>(rest)...);
}
template <typename... Args>
int count_args(Args&&... args) {
  (void)sizeof...(args);
  return (int)sizeof...(Args);
}
template <typename T>
int kind_code() {
  if constexpr (std::is_same<T, int>::value)
    return 10;
  else
    return 20;
}

// 8. Conversion operators & braced return
struct Pair2 {
  int a = 3;
  int b = 4;
};
Pair2 make_pair2(int x, int y) {
  return {x, y};
}

struct Wrapper {
  int v;
  operator int() const { return v; }
  explicit operator bool() const { return v != 0; }
};

static int apply_fn(int (*fn)(int, int), int a, int b) {
  return fn(a, b);
}

template <typename F>
int call_gen(F f, int a, int b) {
  return f(a, b);
}

int main() {
  // 1. constexpr & attributes
  [[maybe_unused]] int unused = 0;
  int c1 = add_const(kBase, kShift);

  // 2. Scoped enums
  Color col = Color::Green;
  int e1 = static_cast<int>(col) + static_cast<int>(Color::Blue) + Flags::F_B;

  // 3. Type aliases
  I32 v3 = 5;
  Ptr<I32> p3 = &v3;
  Box<int> bdef;
  Box<int>::value_type bval = bdef.v + *p3;

  // 4. Default member init & move semantics
  MoveOnly m1;
  MoveOnly m2(25);
  MoveOnly m3(std::move(m2));
  MoveOnly m4;
  m4 = std::move(m3);
  int mv = m1.val + m4.val + m4.moved + m2.val + m3.val;

  // 5. auto, decltype, trailing return, structured bindings
  auto a1 = mul_trail(6, 7);
  auto& r1 = a1;
  r1 += 1;
  const auto& cr1 = a1;
  auto* pa1 = &a1;
  decltype(a1) d1 = add_auto(cr1, *pa1);
  auto [sx, sy] = make_pair2(9, 13);
  Pair2 p2{10, 20};
  auto& [rx, ry] = p2;
  rx += 5;

  // 6. Range-for, if/switch init-statements, if constexpr
  int arr[4] = {1, 2, 3, 4};
  int rsum = 0;
  for (const auto& x : arr)
    rsum += x;
  SmallArr sa{10, 20, 30};
  for (auto& x : sa)
    x += 1;
  for (auto x : sa)
    rsum += x;

  int ifv = 0;
  if (int k = 7; k > 5)
    ifv = k;
  int swv = 0;
  switch (int s = 2; s) {
  case 1: swv = 10; break;
  case 2:
    swv = 20;
    [[fallthrough]];
  case 3: swv += 3; break;
  }

  // 7. Variadic templates & type traits
  int vs = sum_all(1, 2, 3, 4, 5);
  int vc = count_args(1, 2, 3) + count_args();
  int kc = kind_code<int>() + kind_code<double>();
  int tr = (__is_trivially_copyable(int) ? 1 : 0) + (__is_trivially_destructible(Pair2) ? 2 : 0) +
           (__is_trivially_constructible(int) ? 4 : 0) + (__is_trivially_copyable(MoveOnly) ? 8 : 0);

  // 8. Lambdas (captureless -> fn ptr, [&], [=], [x, &y], generic) & conversion ops
  int l1 = apply_fn([](int x, int y) -> int { return x + y; }, 11, 22);
  int acc = 100;
  auto lref = [&](int d) { acc += d; };
  lref(23);
  auto lval = [=](int d) { return acc + d; };
  int l2 = lval(7);
  int byv = 4, byr = 5;
  auto lmix = [byv, &byr]() {
    byr += byv;
    return byr;
  };
  int l3 = lmix();
  int l4 = call_gen([](const auto& a, const auto& b) { return a * 10 + b; }, 3, 7);

  Wrapper w{42};
  int wi = w;
  int wb = w ? 1 : 0;

  puti(c1);
  puti(e1);
  puti(bval);
  puti(mv);
  puti(d1);
  puti(sx + sy + p2.a + ry);
  puti(rsum);
  puti(ifv + swv);
  puti(vs + vc + kc);
  puti(tr);
  puti(l1 + acc + l2 + l3 + l4);
  puti(wi + wb);
  return 0;
}
