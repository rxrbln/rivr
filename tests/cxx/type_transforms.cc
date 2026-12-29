// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// built-in type traits, those that are types too, and unary + as the operand of decltype
#include "tests/c/rt.h"

template <class T, class U>
constexpr bool same = __is_same(T, U);
template <class T, class H>
T* obj(H h) {
  if constexpr (__is_pointer(H))
    return reinterpret_cast<T*>(h);
  else
    return reinterpret_cast<T*>(static_cast<decltype(sizeof 0)>(h));
}
template <class T>
struct Fn {
  static constexpr bool v = __is_function(T);
};
template <class P>
using Pointee = __remove_pointer(P);
template <class T>
struct Box {
  __decay(T) t;
};
enum class E : short { a };
struct C {
  static constexpr unsigned iv[4] = {1, 2, 3, 4};
};
template <class K>
struct B {
  using Word = decltype(+K::iv[0]);
  Word h[2];
};
template <class F>
unsigned length(F&& get) {
  using S = __remove_cvref(decltype(get()));
  return sizeof(S);
}

static_assert(same<Pointee<const int*>, const int> && same<Pointee<int* const>, int> && same<Pointee<int>, int>);
static_assert(same<Pointee<int (*)(int)>, int(int)>);
static_assert(same<__remove_cv(const volatile int), int> && same<__remove_cv(const int*), const int*>);
static_assert(same<__remove_reference_t(const int&), const int> && same<__remove_cvref(const int&&), int>);
static_assert(same<__add_pointer(int&), int*> && same<__add_lvalue_reference(int&&), int&>);
static_assert(same<__add_rvalue_reference(int&), int&> && same<__add_rvalue_reference(int), int&&>);
static_assert(same<__add_lvalue_reference(void), void> && same<__underlying_type(E), short>);
static_assert(same<__decay(const int[3]), const int*> && same<__decay(int(char)), int (*)(char)> && same<__decay(const long&), long>);
static_assert(__is_array(int[2]) && !__is_array(int (&)[2]) && __is_const(const int) && !__is_const(const int&));
static_assert(__is_reference(int&&) && __is_rvalue_reference(int&&) && !__is_lvalue_reference(int&&) && __is_lvalue_reference(int&));
static_assert(!__is_pointer(int C::*) && !__is_pointer(int*&) && __is_pointer(void (*)()) && __is_pointer(int* const));
static_assert(Fn<int(int)>::v && !Fn<int (*)(int)>::v && !Fn<int>::v);
static_assert(same<B<C>::Word, unsigned>);

int main() {
  C c;
  int i = 6;
  I(obj<C>(&c) == &c), I(obj<int>(0ul) == nullptr), NL;
  Pointee<int*> v = 3;
  Box<const char(&)[4]> s{"abc"};
  B<C> b;
  b.h[0] = 7;
  b.h[1] = 8;
  unsigned* p = b.h;
  I(v), putstr(s.t), I(p[0] + p[1]), I(length([&]() -> const long& { static long l = i; return l; }) == sizeof(long)), NL;
}
