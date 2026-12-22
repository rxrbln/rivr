// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct A { virtual int f(); };
struct B : virtual A { int f(); };
struct C : virtual A { int f(); };
struct D : B, C {};  // error: the virtual function 'f' of 'A' has no unique final overrider in 'D'
int main() {}
