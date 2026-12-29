/* rivr - C <stddef.h> (C11 7.19)
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _STDDEF_H
#define _STDDEF_H
typedef __SIZE_TYPE__ size_t;
typedef __PTRDIFF_TYPE__ ptrdiff_t;
#ifndef __cplusplus
typedef __WCHAR_TYPE__ wchar_t;
#endif
#if defined(__APPLE__)
typedef long double max_align_t;
#elif defined(_WIN32)
typedef double max_align_t;
#else
typedef struct {
  long long ll __attribute__((__aligned__(__alignof__(long long))));
  long double ld __attribute__((__aligned__(__alignof__(long double))));
#ifdef __i386__
  char f128[16] __attribute__((__aligned__(16)));
#endif
} max_align_t;
#endif
#if __STDC_VERSION__ >= 202311L
typedef typeof(nullptr) nullptr_t;
#define unreachable() __builtin_unreachable()
#endif
#ifdef __cplusplus
#define NULL __null
#else
#define NULL ((void*)0)
#endif
#define offsetof(type, member) __builtin_offsetof(type, member)
#endif
