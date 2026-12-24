// rivr - <setjmp.h>, i386: ebx, esi, edi, ebp, the return address, esp
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
typedef unsigned jmp_buf[6];
extern "C" {
int _setjmp(unsigned* r, ...) __attribute__((returns_twice));
void longjmp(unsigned* r, int v) __attribute__((noreturn));
}
#define setjmp(b) _setjmp(b)
