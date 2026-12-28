// partial specializations and function templates with a pack of values of a type
// narrower than int against one value: the latter is more specialized
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

enum class Tone : unsigned char { low, mid, high };

template <class V>
struct Of {
  template <V...>
  struct List {};
  template <class T>
  struct Kind { enum { v = 0 }; };
  template <V... Vs>
  struct Kind<List<Vs...>> { enum { v = 100 + sizeof...(Vs) }; };
  template <V A>
  struct Kind<List<A>> { enum { v = 10 + (int)A }; };
  template <V A, V... Vs>
  struct Kind<List<A, A, Vs...>> { enum { v = 20 + sizeof...(Vs) }; };

  template <V... Vs>
  static int kind(List<Vs...>) { return sizeof...(Vs); }
  template <V A>
  static int kind(List<A>) { return 10 + (int)A; }
};

template <class V>
void all() {
  typedef Of<V> O;
  constexpr V a = (V)0, b = (V)1;
  typedef typename O::template List<> None;
  typedef typename O::template List<b> One;
  typedef typename O::template List<b, a> Two;
  typedef typename O::template List<a, a, b> Same;
  I(O::template Kind<int>::v), I(O::template Kind<None>::v), I(O::template Kind<One>::v), I(O::template Kind<Two>::v), I(O::template Kind<Same>::v);
  I(O::kind(None())), I(O::kind(One())), I(O::kind(Two())), I(O::kind(Same()));
  NL;
}

// all of them true
template <bool...>
struct Bools {};
template <class A, class B>
struct Is { enum { v = 0 }; };
template <class A>
struct Is<A, A> { enum { v = 1 }; };
template <bool... Bs>
struct All : Is<Bools<true, Bs...>, Bools<Bs..., true>> {};

// of a named type
template <Tone... Ts>
struct Scale { enum { v = sizeof...(Ts) }; };
template <class T>
struct Tones { enum { v = 0 }; };
template <Tone... Ts>
struct Tones<Scale<Ts...>> { enum { v = 100 + sizeof...(Ts) }; };
template <Tone A>
struct Tones<Scale<A>> { enum { v = 10 + (int)A }; };
template <char... Cs>
struct Chars {};
template <char... Cs>
int text(Chars<Cs...>) { return sizeof...(Cs); }
template <char C>
int text(Chars<C>) { return C; }

int main() {
  all<bool>();
  all<char>();
  all<signed char>();
  all<short>();
  all<unsigned short>();
  all<char16_t>();
  all<Tone>();
  all<int>();
  all<unsigned long long>();
  I((All<true, true>::v)), I((All<true, false>::v)), I(All<>::v), NL;
  I(Tones<Scale<>>::v), I(Tones<Scale<Tone::high>>::v), I((Tones<Scale<Tone::low, Tone::mid>>::v));
  I(text(Chars<>())), I(text(Chars<40>())), I((text(Chars<1, 2, 3>()))), NL;
  return 0;
}
