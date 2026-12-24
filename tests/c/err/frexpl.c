// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// not-on: x86-64 x86-64-krnl x32 arm arm-krnl arm64-macos hppa mips mipsel sh4 bpf bpfeb bpfel x86-64-windows i386-windows i386-dos i386 m68k m68k-amigaos rv64 arm64 alpha mips64 mips64el sparc sparc64 ppc ppc64 ppc64be ppc-macos
// error: long double is not supported yet
_Static_assert(sizeof(__builtin_frexpl(1.0, (int*)0)) == sizeof(long double), "frexpl result");
void f(int* exp) { __builtin_frexpl(1.0, exp); }
