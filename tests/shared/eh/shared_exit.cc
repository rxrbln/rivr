// rivr C++ test: exceptions between returns that share their destructors' code
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char*, ...);
#define THROWS
#define I(x) printf("%lld ", (long long)(x))
#define NL printf("\n")
#include "../../cxx/shared_exit.cc"
