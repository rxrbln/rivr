// Weak functions: their addresses are null in a program without the object
// that defines them (-DPROVIDER), equal everywhere in one with it; main
// returns 1 without, 2 with it.
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int optional(int x);
int always(int x);
#ifdef PROVIDER
int optional(int x) { return x + 2; }
int always(int x) { return x * 3; }
#else
int optional(int x) __attribute__((weak));
int always(int x) __attribute__((weak));
typedef int (*Fn)(int);

static const Fn table[] = {optional, always};
Fn pointer = optional;

__attribute__((noinline)) static int call(int x) { return optional ? optional(x) : -1; }
__attribute__((noinline)) static Fn get(int k) { return k ? always : optional; }

int main(void) {
  int n = 0;
  for (int k = 0; k < 2; k++)
    n += (table[k] != 0) + (get(k) != 0);
  if (!optional)
    return n || pointer || always || call(1) != -1 ? 8 : 1;
  return n == 4 && call(1) == 3 && table[0] == optional && pointer == get(0) && table[1] == get(1) && table[1](5) == 15 ? 2 : 9;
}
#endif
