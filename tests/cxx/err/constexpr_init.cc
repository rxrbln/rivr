// flags: -std=c++20
// error: the initializer of the constexpr variable 'bad' has to be constant
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: a signed overflow is no constant
constexpr int next(int x) { return x + 1; }
constexpr int good = next(1), bad = next(__INT_MAX__);
int main() { return good; }
