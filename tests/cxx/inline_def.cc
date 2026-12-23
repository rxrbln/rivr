// inline_files.cc's second file
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/cxx/inline_files.h"

int made;
Pool pool;

int Part::area() {
  return v * 3;
}

int other(Shape* s) {
  alignas(Square) char mem[sizeof(Square)];
  Shape* q = new (mem) Square(3);
  total += 10;
  return first.get() + pool.get() + calls(2) * 1000 + sum(1, 2) * 100 + s->area() + q->area() + adder(1)(2) + q->next();
}
