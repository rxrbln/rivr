// C++ thread-local variables of another object: with a constant initializer, constinit there only, one that its thread constructs.
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#ifdef PROVIDER
extern thread_local int fixed;
int two() { return 2; }
thread_local int fixed = 5, made = two();
extern constinit thread_local int constant;
constinit thread_local int constant = 4;
#else
extern thread_local int fixed, made, constant;
__attribute__((noinline)) static int sum() { return fixed + made + constant; }
int main() { return sum() == 11 ? 2 : 1; }
#endif
