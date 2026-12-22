/* GNU C: an enum declared before its definition, or never defined, behind pointers
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#include "rt.h"

typedef enum format format;
typedef enum nowhere nowhere;
const nowhere* none(void);
static int is(const format* f, int k);
enum format { RED = 3, GREEN, BLUE };

static int is(const format* f, int k) {
  return *f == k;
}
const nowhere* none(void) {
  return 0;
}

int main(void) {
  format f = GREEN;
  enum format* p = &f;
  I(is(p, GREEN));
  I(is(p, RED));
  *p = BLUE;
  I(f);
  I(none() == 0);
  NL;
  return 0;
}
