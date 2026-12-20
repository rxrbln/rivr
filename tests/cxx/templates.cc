// rivr C++ Tier 2 test: function templates, deduction, explicit args, non-type params, specialization, member templates
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

template <typename T>
T max_val(T a, T b) {
  return a < b ? b : a;
}

template <typename T>
void swap_val(T& a, T& b) {
  T tmp = a;
  a = b;
  b = tmp;
}

template <typename T>
T add_const_ref(const T& a, const T& b) {
  return a + b;
}

template <typename T>
T deref_add(T* p, const T* q) {
  return *p + *q;
}

template <typename R, typename T>
R convert_val(T x) {
  return static_cast<R>(x);
}

template <int N>
int add_n(int x) {
  return x + N;
}

template <typename T, int N>
T sum_arr(const T (&a)[N]) {
  T s = 0;
  for (int i = 0; i < N; i++)
    s += a[i];
  return s;
}

// Non-template overload preferred over template when exact match
template <typename T>
int pick(T x) {
  return static_cast<int>(x) + 100;
}

int pick(int x) {
  return x + 1;
}

// Explicit function template specialization + recursive template
template <typename T>
int special(T x) {
  return static_cast<int>(x) * 2;
}

template <>
int special<int>(int x) {
  return x * 10;
}

template <int N>
int fact() {
  return N * fact<N - 1>();
}

template <>
int fact<0>() {
  return 1;
}

namespace math {
template <typename T>
T clamp(T v, T lo, T hi) {
  if (v < lo)
    return lo;
  if (v > hi)
    return hi;
  return v;
}
}  // namespace math

struct Scaler {
  int factor;
  Scaler(int f) : factor(f) {}
  template <typename T>
  T scale(T x) const {
    return x * static_cast<T>(factor);
  }
  template <typename R>
  R factor_as() const {
    return static_cast<R>(factor);
  }
};

template <typename T>
struct MiniBox {
  T v;
  MiniBox(T x) : v(x) {}
  template <typename U>
  U combine(U y) const {
    return static_cast<U>(v) + y;
  }
};

template <typename T>
T unwrap_box(const MiniBox<T>& b) {
  return b.v;
}

int main() {
  // Deduction: T, T&, const T&, T*, const T*
  I(max_val(3, 7));
  I(max_val<int>(9, 4));
  I(static_cast<int>(max_val(2.5, 6.5) * 10));

  int a = 10, b = 20;
  swap_val(a, b);
  I(a);
  I(b);

  I(add_const_ref(15, 27));
  I(deref_add(&a, &b));

  // Explicit return type template argument
  I(static_cast<int>(convert_val<double>(5) * 4));

  // Non-type template parameters & array reference deduction
  I(add_n<5>(10));
  I(add_n<-3>(10));
  int arr[4] = {1, 2, 3, 4};
  I(sum_arr(arr));

  // Overload preference: non-template exact match vs template
  I(pick(5));
  I(pick(5.0));
  I(pick<int>(5));

  // Explicit specialization & recursive non-type template
  I(special(3));
  I(special(3.0));
  I(fact<5>());

  // Namespace-scoped function template
  I(math::clamp(15, 0, 10));
  I(math::clamp<int>(-5, 0, 10));

  // Member function templates (non-template class & class template)
  Scaler sc(3);
  I(sc.scale(7));
  I(static_cast<int>(sc.factor_as<double>() * 2.5));

  MiniBox<int> mb(40);
  I(unwrap_box(mb));
  I(static_cast<int>(mb.combine(2.5) * 2));
  I(static_cast<int>(mb.combine<double>(1.5) * 2));

  NL;
  return 0;
}
