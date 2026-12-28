// short, int and long are types of their own where two of them have one width; their names in
// symbols (Itanium C++ ABI 5.1.5), promotions ([conv.prom]) and enumerations' types ([dcl.enum])
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=c++17
#include "tests/c/rt.h"

template <class T, class U>
constexpr bool same = __is_same(T, U);
constexpr bool narrow = sizeof(int) == 2;
template <bool B, class T, class U>
struct pick { typedef T type; };
template <class T, class U>
struct pick<false, T, U> { typedef U type; };

int f(short) { return 1; }
int f(unsigned short) { return 2; }
int f(int) { return 3; }
int f(unsigned) { return 4; }
int f(long) { return 5; }
int f(unsigned long) { return 6; }
int f(long long) { return 7; }
int g(int) { return 1; }
int g(long) { return 2; }
extern "C" {
int _Z1fs(short);
int _Z1ft(unsigned short);
int _Z1fi(int);
int _Z1fj(unsigned);
int _Z1fl(long);
int _Z1fm(unsigned long);
}

static_assert(same<decltype(short(1) + short(1)), int> && same<decltype(+'a'), int> && same<decltype(~true), int>);
static_assert(same<decltype(+(unsigned short)1), pick<narrow, unsigned, int>::type>);
static_assert(same<decltype(+char16_t(1)), pick<narrow, unsigned, int>::type> && same<decltype(+char32_t(1)), pick<narrow, unsigned long, unsigned>::type>);
static_assert(same<decltype(1u + 1L), pick<(sizeof(long) > sizeof(int)), long, unsigned long>::type> && same<decltype(1L + 1LL), long long>);
static_assert(same<decltype(32768), pick<narrow, long, int>::type> && same<decltype(sizeof 1), decltype(sizeof(char))>);
static_assert((wchar_t(-1) < 0) == (__WCHAR_MIN__ < 0) && sizeof(+L'a') >= sizeof(int));
enum Small { A = 1 };
enum Large { B = 100000 };
enum Negative { C = -1 };
enum class Scoped { D };
enum Short : short { E };
static_assert(sizeof(Small) == sizeof(int) && sizeof(Large) == 4 && sizeof(Scoped) == sizeof(int));
static_assert(same<decltype(+A), int>);
static_assert(same<decltype(+B), pick<narrow, long, int>::type> && same<decltype(+C), int> && same<decltype(+E), int>);
typedef int Single __attribute__((mode(SI)));
typedef unsigned UnsignedSingle __attribute__((mode(SI)));
static_assert(same<Single, pick<narrow, long, int>::type> && same<UnsignedSingle, decltype(__builtin_bswap32(1))>);
static_assert(same<decltype(__builtin_bswap32(1)), pick<narrow, unsigned long, unsigned>::type>);
static_assert(same<__underlying_type(Scoped), int> && !same<short, int> && !same<int, long>);

int main() {
  I(f(short(1))); I(f((unsigned short)1)); I(f(1)); I(f(1u)); I(f(1L)); I(f(1ul)); I(f(1LL)); NL;
  I(f('a')); I(f(true)); I(f(E)); I(f(C)); I(f(short(1) + short(1))); I(g(short(1))); I(g(100000) == (narrow ? 2 : 1)); NL;
  I(_Z1fs(1)); I(_Z1ft(1)); I(_Z1fi(1)); I(_Z1fj(1)); I(_Z1fl(1)); I(_Z1fm(1)); NL;
  return 0;
}
