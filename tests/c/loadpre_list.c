// Loads through a pointer that a load of the same block gave: of the node the loop is at, not of the last one
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

struct Node {
  struct Node* next;
  int x, y;
};

// p->next is known before the loop and where it begins again, p->next->y is not
__attribute__((noinline)) int walk(struct Node* p) {
  int s = p->next->next != p;
  while (p->next->x) {
    p = p->next;
    s = s * 3 + p->next->y - p->next->next->x;
  }
  return s;
}

int main(void) {
  struct Node n[8];
  for (int i = 0; i < 8; i++) {
    n[i].next = &n[(i + 1) % 8];
    n[i].x = i < 7 ? i + 1 : 0;
    n[i].y = 10 + i;
  }
  for (int i = 0; i < 7; i++)
    I(walk(&n[i]));
  NL;
  return 0;
}
