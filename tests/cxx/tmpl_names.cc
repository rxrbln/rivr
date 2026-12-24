// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// names of function templates inside of declarators and behind 'operator()', '<' after a
// value in a default argument, constants in unevaluated operands
#include "tests/c/rt.h"

void h(int x) { I(x); }
template <class T>
void (*handler(T))(int) {
  return h;
}
template <class T>
T (&three(T a))[3] {
  static T v[3] = {a, a, a};
  return v;
}

template <class T, unsigned W, bool = W < static_cast<unsigned>(sizeof(T) * 8), class = void>
struct Shift {
  static constexpr T value = 0;
};
template <class T, unsigned W, class V>
struct Shift<T, W, true, V> {
  static constexpr T value = T(1) << W;
};

template <class T>
struct Gen {
  typedef T Result;
  struct Param {
    T a;
  };
  static constexpr T min() { return 0; }
  static constexpr T max() { return 7; }
  template <class G>
  Result operator()(G& g) { return (*this)(g, p); }
  template <class G>
  Result operator()(G& g, const Param& q);
  Param p{5};
};
template <class T>
template <class G>
typename Gen<T>::Result Gen<T>::operator()(G& g, const Param& q) {
  return g + q.a;
}

template <bool B>
struct Bool {
  static constexpr bool value = B;
};
template <class T>
concept Ranged = requires { requires Bool<(T::min() < T::max())>::value; };
static_assert(Ranged<Gen<long>> && !Ranged<int>);

int main() {
  handler(1)(2);
  I(three(7)[2]);
  I((Shift<unsigned, 3>::value)), I((Shift<unsigned, 32>::value));
  long g = 3;
  I(Gen<int>()(g)), NL;
}
