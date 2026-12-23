// rivr C++ test: inline functions and variables, templates and classes of a header that two files include
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// with: tests/cxx/inline_def.cc
#include "tests/cxx/inline_files.h"

Pool first;

int main() {
  Square s(4);
  puti(calls(1));
  puti(sum(5, 6));
  puti(other(&s));
  puti(calls(0));
  puti(sum(0, 0));
  puti(total);
  puti(s.next());
  puti(unit.v + Shape::count + Shape::LIMIT);
  puti(adder(10)(5));
  puti(made);
  puti(pool.size(1) + first.size(2.0));
  Whole w(2);
  puti(w.area());
  putstr("\n");
  return 0;
}
