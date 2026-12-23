// error: assignment to a const object
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct S {
  const int a;
  int b;
};
void f(struct S* s, struct S* t) { *s = *t; }
