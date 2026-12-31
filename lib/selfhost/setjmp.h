// rivr - <setjmp.h>, i386: ebx, esi, edi, ebp, the return address, esp;
// PowerPC (ppc.rv): r1, lr, cr, r14 to r31, f14 to f31; m68k (m68k.rv): d2 to d7,
// a2 to a7, the return address
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#ifdef RIVR_SELFHOST_LINUX
typedef unsigned jmp_buf[16];
#elif defined(__POWERPC__)
typedef unsigned jmp_buf[58];
#elif defined(__m68k__)
typedef unsigned jmp_buf[13];
#else
typedef unsigned jmp_buf[6];
#endif
extern "C" {
#if defined(__POWERPC__) || defined(__m68k__)
int _setjmp(unsigned* r) __attribute__((returns_twice, noinline));
#else
int _setjmp(unsigned* r, ...) __attribute__((returns_twice));
#endif
void longjmp(unsigned* r, int v) __attribute__((noreturn));
}
#define setjmp(b) _setjmp(b)
