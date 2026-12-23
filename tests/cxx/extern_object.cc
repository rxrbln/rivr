// with: tests/cxx/extern_object2.cc
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: an object with a constructor that a file before uses
#include "extern_object.h"

extern S other;
extern int number;

int main() {
  I(other.v + number);
  NL;
}
