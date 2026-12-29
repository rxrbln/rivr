// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "extern_object.h"

int f() { return 1; }
S other(30);
int number = f();

// constants declared extern before: of the program
extern const int primes[3];
extern const Range limits;
constexpr int own[3] = {7, 8, 9};
int second(int i) { return own[i]; }
constexpr int primes[3] = {3, 5, 7};
constexpr Range limits = {4, 9};
