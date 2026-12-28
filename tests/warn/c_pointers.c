// flags: -c
// not-on: ppc-macos
// warning: argument: *i8 from the incompatible *i16
// warning: initializer: *i16 from a pointer to const data
// warning: initializer: **const i16 from the incompatible **i16
// warning: conditional: *i16 from the incompatible *i8
// warning: assignment: fn(*const i8) from the incompatible fn(*i16)
// warning: too many initializers
// warning: too many initializers
// warning: the string is longer than its array
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
void puts_(const signed char*);
void take(signed char*);
void fill(const short[3], void*);
void one(short*);
void f(short* p, const short* c, signed char* s, int n, void (*g)(const signed char*)) {
  take(p);
  short* q = c;
  const short** pp = &p;
  q = n ? p : s;
  g = one;
  // all of these are right
  void* v = p;
  unsigned short* u = p;
  fill(c, v);
  fill(p, &g);
  const void* cv = c;
  short* const k = v;
  puts_(s);
  goto out;
out:
  (void)q, (void)pp, (void)u, (void)cv, (void)k;
}
int a[2] = {1, 2, 3, 4};
int b = {1, 2};
char s[2] = "abc", t[3] = "abc";
