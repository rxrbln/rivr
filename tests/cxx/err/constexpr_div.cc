// flags: -std=c++20
// error: the initializer of the constexpr variable 'bad' has to be constant
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: nor is a quotient that overflows
constexpr int div(int x, int y) { return x / y; }
constexpr int good = div(-7, 2), bad = div(-__INT_MAX__ - 1, -1);
int main() { return good; }
