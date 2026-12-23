// flags: -std=c++20
// error: the initializer of the constexpr variable 'bad' has to be constant
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: an overflow in the initializer itself
constexpr int one() { return 1; }
constexpr int good = 2147483646 + one(), bad = 2147483647 + one();
int main() { return good != 2147483647; }
