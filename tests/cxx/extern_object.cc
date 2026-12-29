// with: tests/cxx/extern_object2.cc
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: an object with a constructor that a file before uses
#include "extern_object.h"

extern S other;
extern int number;
extern const int primes[3];
extern const Range limits;
// not the other file's
constexpr int own[3] = {1, 2, 3};
int second(int i);

int main() {
  I(other.v + number), I(primes[2]), I(limits.last), I(own[number]), I(second(number));
  NL;
}
