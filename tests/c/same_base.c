// flags: --no-pass cse
// A counter a loop keeps in memory, its address computed anew for each access
// (no value numbering): one value in a register by base and offset, not a
// promoted store beside a load moved out of the loop (the compiler recursed
// without end).
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef struct {
  unsigned long long word;
  unsigned used;
} Bits;

unsigned look(Bits* b) { return b->used >> 1; }

void skip(Bits* b, unsigned n) { b->used += n; }

char symbol(Bits* b, const char* t) {
  unsigned v = look(b);
  skip(b, t[v]);
  return v;
}

void stream(char* p, Bits* b, char* e, const char* t) {
  while (p < e - 3)
    *p++ = symbol(b, t);
}

__attribute__((noinline)) unsigned end(Bits* b) { return b->used; }

unsigned decode(char* p, char* e, const char* t) {
  Bits b;
  b.used = 0;
  stream(p, &b, e, t);
  return end(&b);
}

int main(void) {
  static const char t[8] = {1, 2, 3, 1, 4, 1, 0, 0};
  char out[11] = {0};
  U(decode(out, out + sizeof(out), t));
  for (unsigned k = 0; k < sizeof(out); k++)
    I(out[k]);
  NL;
  return 0;
}
