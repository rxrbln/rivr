// rivr - <setjmp.h>, i386: ebx, esi, edi, ebp, the return address, esp;
// PowerPC (ppc.rv): r1, lr, cr, r14 to r31, f14 to f31
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#ifdef __POWERPC__
typedef unsigned jmp_buf[58];
#else
typedef unsigned jmp_buf[6];
#endif
extern "C" {
#ifdef __POWERPC__
int _setjmp(unsigned* r) __attribute__((returns_twice, noinline));
#else
int _setjmp(unsigned* r, ...) __attribute__((returns_twice));
#endif
void longjmp(unsigned* r, int v) __attribute__((noreturn));
}
#define setjmp(b) _setjmp(b)
