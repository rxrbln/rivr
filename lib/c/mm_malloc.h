/* rivr - aligned allocation, as Intel's intrinsics name it
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _RIVR_MM_MALLOC_H
#define _RIVR_MM_MALLOC_H
#ifdef _WIN32
#if __has_include(<malloc.h>)
#include <malloc.h>
#define _mm_malloc(n, a) _aligned_malloc(n, a)
#define _mm_free(p) _aligned_free(p)
#endif
#else
#ifdef __cplusplus
extern "C" int posix_memalign(void**, __SIZE_TYPE__, __SIZE_TYPE__) throw();
#else
extern int posix_memalign(void**, __SIZE_TYPE__, __SIZE_TYPE__);
#endif
static __inline__ __attribute__((__unused__)) void* _mm_malloc(__SIZE_TYPE__ n, __SIZE_TYPE__ a) {
  void* p;
  return posix_memalign(&p, a < sizeof(p) ? sizeof(p) : a, n) ? (void*)0 : p;
}
static __inline__ __attribute__((__unused__)) void _mm_free(void* p) { __builtin_free(p); }
#endif
#endif
