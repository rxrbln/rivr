// flags: -c
// not-on: ppc-macos
// warning: argument: *i8 from the incompatible *i32
// warning: initializer: *i32 from a pointer to const data
// warning: initializer: **const i32 from the incompatible **i32
// warning: conditional: *i32 from the incompatible *i8
// warning: assignment: fn(*const i8) from the incompatible fn(*i32)
// warning: too many initializers
// warning: too many initializers
// warning: the string is longer than its array
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
void puts_(const signed char*);
void take(signed char*);
void fill(const int[3], void*);
void one(int*);
void f(int* p, const int* c, signed char* s, int n, void (*g)(const signed char*)) {
  take(p);
  int* q = c;
  const int** pp = &p;
  q = n ? p : s;
  g = one;
  // all of these are right
  void* v = p;
  unsigned* u = p;
  fill(c, v);
  fill(p, &g);
  const void* cv = c;
  int* const k = v;
  puts_(s);
  goto out;
out:
  (void)q, (void)pp, (void)u, (void)cv, (void)k;
}
int a[2] = {1, 2, 3, 4};
int b = {1, 2};
char s[2] = "abc", t[3] = "abc";
