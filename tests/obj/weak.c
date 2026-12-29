// Weak functions and variables: their addresses are null in a program without
// the object that defines them (-DPROVIDER), equal everywhere in one with it, whose
// definitions replace weak ones; main returns 1 without, 2 with it. (Mach-O has
// only the definitions: -DNO_REFS)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int optional(int x);
int always(int x);
extern const int level;  // (C++: external)
#ifdef PROVIDER
int optional(int x) { return x + 2; }
int always(int x) { return x * 3; }
int hook(int x) { return x + 20; }
int limit(void) { return 7; }
int extra[2] = {5, 6};
const int level = 70;
int counter = 100;
struct Pair {
  int a, b;
} pair = {8, 9};
#else
extern int extra[] __attribute__((weak));
__attribute__((weak)) const int level = 30;
int counter __attribute__((weak));
__attribute__((weak)) struct Pair {
  int a, b;
} pair = {1, 2};
static int* const inPair = &pair.b;
static const int* const inExtra[] = {&level, &counter
#ifndef NO_REFS
                                     , extra
#endif
};
int limit(void) __attribute__((weak));
int limit(void) { return 3; }
__attribute__((weak)) int hook(int x) { return limit() + x; }
int optional(int x) __attribute__((weak));
int always(int x) __attribute__((weak));
typedef int (*Fn)(int);
#ifndef NO_REFS

static const Fn table[] = {optional, always};
Fn pointer = optional;

__attribute__((noinline)) static int call(int x) { return optional ? optional(x) : -1; }
__attribute__((noinline)) static Fn get(int k) { return k ? always : optional; }
#endif

__attribute__((noinline)) static int variables(int with) {
  if (level != (with ? 70 : 30) || counter++ != (with ? 100 : 0) || *inPair != (with ? 9 : 2) || &counter == 0)
    return 0;
  if (*inExtra[0] != level || inExtra[1] != &counter || counter != (with ? 101 : 1))
    return 0;
#ifndef NO_REFS
  if ((extra != 0) != with || (inExtra[2] != 0) != with || (with && (extra[1] != 6 || &extra[0] != inExtra[2])))
    return 0;
#endif
  return 1;
}

int main(void) {
  int n = 0;
#ifdef NO_REFS
  n = limit() == 7;
  return !variables(n) || hook(1) != (n ? 21 : 4) ? 6 : n ? 2 : 1;
#else
  if (!variables(optional != 0))
    return 6;
  for (int k = 0; k < 2; k++)
    n += (table[k] != 0) + (get(k) != 0);
  // not the body seen here
  if (hook(1) != (optional ? 21 : 4) || limit() != (optional ? 7 : 3) || &hook == 0)
    return 7;
  if (!optional)
    return n || pointer || always || call(1) != -1 ? 8 : 1;
  return n == 4 && call(1) == 3 && table[0] == optional && pointer == get(0) && table[1] == get(1) && table[1](5) == 15 ? 2 : 9;
#endif
}
#endif
