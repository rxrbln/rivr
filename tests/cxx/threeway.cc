// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// defaulted comparisons ([class.compare]) with a <compare> of its own
#include "tests/c/rt.h"

namespace std {
struct Zero {
  constexpr Zero(int) {}
};
struct partial_ordering {
  signed char v;
  static const partial_ordering less, equivalent, greater, unordered;
  friend constexpr bool operator==(partial_ordering a, Zero) { return a.v == 0; }
  friend constexpr bool operator<(partial_ordering a, Zero) { return a.v == -1; }
  friend constexpr bool operator>(partial_ordering a, Zero) { return a.v == 1; }
  friend constexpr bool operator<=(partial_ordering a, Zero) { return a.v == 0 || a.v == -1; }
  friend constexpr bool operator>=(partial_ordering a, Zero) { return a.v == 0 || a.v == 1; }
  friend constexpr bool operator==(partial_ordering, partial_ordering) = default;
};
inline constexpr partial_ordering partial_ordering::less{-1}, partial_ordering::equivalent{0}, partial_ordering::greater{1}, partial_ordering::unordered{-128};
struct weak_ordering {
  signed char v;
  static const weak_ordering less, equivalent, greater;
  constexpr operator partial_ordering() const { return {v}; }
  friend constexpr bool operator==(weak_ordering a, Zero) { return a.v == 0; }
  friend constexpr bool operator<(weak_ordering a, Zero) { return a.v < 0; }
  friend constexpr bool operator>(weak_ordering a, Zero) { return a.v > 0; }
};
inline constexpr weak_ordering weak_ordering::less{-1}, weak_ordering::equivalent{0}, weak_ordering::greater{1};
struct strong_ordering {
  signed char v;
  static const strong_ordering less, equal, greater;
  constexpr operator partial_ordering() const { return {v}; }
  constexpr operator weak_ordering() const { return {v}; }
  friend constexpr bool operator==(strong_ordering a, Zero) { return a.v == 0; }
  friend constexpr bool operator<(strong_ordering a, Zero) { return a.v < 0; }
  friend constexpr bool operator>(strong_ordering a, Zero) { return a.v > 0; }
  friend constexpr bool operator<=(strong_ordering a, Zero) { return a.v <= 0; }
  friend constexpr bool operator>=(strong_ordering a, Zero) { return a.v >= 0; }
};
inline constexpr strong_ordering strong_ordering::less{-1}, strong_ordering::equal{0}, strong_ordering::greater{1};
}  // namespace std

template <class A, class B>
constexpr bool same = false;
template <class A>
constexpr bool same<A, A> = true;

struct P {
  int x;
  short a[3];
  auto operator<=>(const P&) const = default;
};
struct Q : P {
  double d;
  auto operator<=>(const Q&) const = default;
};
struct Weak {
  int k;
  std::weak_ordering operator<=>(const Weak& o) const { return k / 10 <=> o.k / 10; }
  bool operator==(const Weak& o) const { return k / 10 == o.k / 10; }
};
struct W {
  Weak w;
  int n;
  friend auto operator<=>(const W&, const W&) = default;
};
// only == and <: with a return type that is given
struct Old {
  int k;
  bool operator==(const Old& o) const { return k == o.k; }
  bool operator<(const Old& o) const { return k < o.k; }
};
struct O {
  Old o;
  friend std::strong_ordering operator<=>(const O&, const O&) = default;
  bool operator<(const O&) const = default;
};
// an own == stays, there is no other
struct E {
  int k;
  auto operator<=>(const E&) const = default;
  bool operator==(const E&) const { return true; }
};
struct None {
  auto operator<=>(const None&) const = default;
};
template <class T>
struct Two {
  T a, b;
  auto operator<=>(const Two&) const = default;
};
static_assert(Two<int>{1, 2} < Two<int>{1, 3} && Two<int>{1, 2} == Two<int>{1, 2} && Two<int>{2, 0} >= Two<int>{1, 9});

template <class T>
void show(const char* s, const T& a, const T& b) {
  putstr(s), putstr(" ");
  I(a < b), I(a > b), I(a == b), I(a != b), NL;
}

int main() {
  P p{1, {1, 2, 3}}, q{1, {1, 3, 0}};
  static_assert(same<decltype(p <=> q), std::strong_ordering> && same<decltype(Q() <=> Q()), std::partial_ordering>);
  static_assert(same<decltype(W() <=> W()), std::weak_ordering> && same<decltype(None() <=> None()), std::strong_ordering>);
  show("P", p, q);
  show("P", q, p);
  show("P", p, p);
  double nan = __builtin_nan("");
  show("Q", Q{p, 1.0}, Q{p, 2.0});
  show("Q", Q{p, nan}, Q{p, nan});
  I((Q{p, nan} <=> Q{p, 1.0}) == std::partial_ordering::unordered), I((1.0 <=> nan) == std::partial_ordering::unordered), NL;
  show("W", W{{11}, 2}, W{{12}, 1});
  show("W", W{{11}, 2}, W{{21}, 1});
  show("O", O{{1}}, O{{2}});
  show("O", O{{3}}, O{{2}});
  show("O", O{{3}}, O{{3}});
  show("E", E{1}, E{2});
  show("None", None(), None());
  show("Two", Two<char>{'a', 'b'}, Two<char>{'a', 'a'});
}
