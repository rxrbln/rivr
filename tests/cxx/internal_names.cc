// names of anonymous namespaces, lambdas and local classes belong to their file
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// with: tests/cxx/internal_names2.cc
#define VALUE 3
#include "tests/cxx/internal_names.h"
#include "tests/c/rt.h"

int other();

int main() {
  I(all()), I(other());
  putstr("\n");
}
