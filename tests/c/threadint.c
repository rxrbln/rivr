// int results of an inlined function that are constants on its exits, tested
// by the caller in a loop: threaded through the extension
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: x86-64 - step branches<=22
#include "rt.h"

typedef struct List {
  int n;
  long v[4];
} List;
typedef struct Node {
  int flags;
  long sum;
} Node;

__attribute__((noinline)) int visit(Node* n, long x) {
  n->sum += x;
  return n->sum % 23 == 0;
}

static int scan(Node* n, List* l) {
  int saved = n->flags;
  if (!l)
    return 0;
  n->flags &= ~3;
  for (int i = 0; i < l->n; i++) {
    long x = l->v[i];
    if (!x)
      continue;
    visit(n, x);
    n->flags |= saved;
    if (n->sum > 900)
      return 1;
    if (visit(n, x) || visit(n, x + 1) || visit(n, x + 2))
      return 2;
  }
  n->flags = saved;
  return 0;
}

int step(Node* n, List* a, List* b, List* c, int k) {
  while (k--) {
    n->flags |= 1;
    if (scan(n, a))
      return 2;
    n->flags &= ~4;
    if (scan(n, b))
      return 3;
    if (scan(n, c))
      return 4;
  }
  return 0;
}

int main(void) {
  List a = {4, {3, 0, 9, 4}}, b = {2, {5, 7}}, c = {1, {11}};
  for (int s = 0; s < 12; s++) {
    Node n = {s & 7, s};
    int r = step(&n, &a, s & 1 ? &b : 0, &c, 1 + s % 4);
    I(r);
    I(n.flags);
    I(n.sum);
    NL;
  }
  return 0;
}
