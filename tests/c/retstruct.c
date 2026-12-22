// a struct that every return returns by name is built in the result's memory
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef struct {
  long a[8];
  int n;
} B;
#define N __attribute__((noinline))
B g;
int hits;
N B f(const B* p) {
  B r;
  for (int i = 0; i < 8; i++)
    r.a[i] = p->a[7 - i] + 1;
  r.n = p->n;
  return r;
}
N B fg(void) {
  B r;
  r.n = 0;
  for (int i = 0; i < 8; i++) {
    r.a[i] = g.a[7 - i];
    r.n += g.a[i];
  }
  return r;
}
N B two(int k) {
  B r = {{1}}, s = {{2}};
  if (k)
    return r;
  return s;
}
N B loop(int k) {
  for (int i = 0;; i++) {
    B r = {{0}};
    r.a[i & 7] = i;
    if (i == k)
      return r;
    hits += r.a[0];
  }
}
N B rec(int k) {
  B r;
  if (!k) {
    r = (B){{9}};
    return r;
  }
  r = rec(k - 1);
  r.a[k] = k;
  r.n++;
  return r;
}
N B byval(B p) {
  p.n++;
  return p;
}
N B sw(int k) {
  B r = {{0}};
  switch (k) {
  case 1: r.n = 1; return r;
  default: goto out;
  }
out:
  r.n = 7;
  return r;
}
N B expr(int k) {
  B r = {{k}};
  int z = ({ if (k) return f(&r); 3; });
  r.n = z;
  return r;
}
void p(B b) {
  for (int i = 0; i < 8; i++)
    puti(b.a[i]);
  puti(b.n);
  NL;
}
int main() {
  B x = {{1, 2, 3, 4, 5, 6, 7, 8}, 3}, *q = &x;
  g = x;
  g = fg();
  p(g);
  g = fg();
  p(g);
  x = f(&x);
  *q = f(q);
  p(x);
  B t[2];
  t[1] = f(&x);
  t[0] = f(&t[1]);
  p(t[0]);
  p(two(0));
  p(two(1));
  p(loop(9));
  p(rec(5));
  x = byval(x);
  p(x);
  p(sw(1));
  p(sw(2));
  p(expr(0));
  p(expr(4));
  struct {
    int k;
    B b;
  } w;
  w.b = f(&x);
  w.b = f(&w.b);
  p(w.b);
}
