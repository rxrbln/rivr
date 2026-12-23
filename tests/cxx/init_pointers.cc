// rivr C++ test: addresses stored, moved, overwritten and cleared by initializers
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

int x[8] = {10, 11, 12, 13, 14, 15, 16, 17};

struct Table {
  const int* p[12];
  Table() : p() {
    for (int i = 12; i-- > 0;)
      p[i] = &x[i & 7];
    for (int i = 0; i < 12; i += 3)
      p[i] = i % 2 ? nullptr : &x[7 - i / 3];
    __builtin_memmove(&p[1], &p[0], 6 * sizeof(p[0]));
    __builtin_memset(&p[9], 0, 2 * sizeof(p[0]));
  }
};
Table table;

struct __attribute__((packed)) Packed {
  char tag;
  const int* a;
  char text[3];
  const int* b;
};
// copied whole an address is read in parts: at startup
template <bool Whole> struct Unaligned {
  Packed p[3];
  Unaligned() : p() {
    for (int i = 0; i < 3; i++) {
      p[i].tag = (char)i;
      p[i].b = &x[i];
      p[i].a = &x[i + 4];
      p[i].text[0] = 'u';
    }
    if (Whole)
      p[0] = p[2];
    p[1].a = p[1].b;
    p[1].b = nullptr;
  }
};
Unaligned<false> unaligned;
Unaligned<true> copied;

struct Copy {
  Table t;
  const int** at;
  int n;
  Copy() : t(table), at(&t.p[2]), n(0) {
    for (const int* q : t.p)
      n += q ? *q : 1;
    at[1] = at[0];
  }
};
Copy copy;

static void show(const int* p) { I(p ? *p : -1); }

static void show(const Packed (&s)[3]) {
  for (const Packed& p : s) {
    I(p.tag);
    show(p.a);
    show(p.b);
    I(p.text[0]);
  }
  NL;
}

int main() {
  for (const int* p : table.p)
    show(p);
  NL;
  show(unaligned.p);
  show(copied.p);
  for (const int* p : copy.t.p)
    show(p);
  I(copy.n);
  I(copy.at == &copy.t.p[2]);
  NL;
}
