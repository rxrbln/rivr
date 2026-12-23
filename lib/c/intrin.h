/* rivr - the functions Microsoft's compiler knows by name: atomic operations,
   barriers, bits (its headers declare them, no library has them)
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _RIVR_INTRIN_H
#define _RIVR_INTRIN_H
#ifdef __cplusplus
extern "C" {
#endif
#define __RV_FN __inline__ __attribute__((__always_inline__))
#define __RV_ATOMIC(T, N)                                                                                      \
  __RV_FN T __cdecl _InterlockedExchange##N(T volatile* p, T v) { return __atomic_exchange_n(p, v, 5); }       \
  __RV_FN T __cdecl _InterlockedExchangeAdd##N(T volatile* p, T v) { return __sync_fetch_and_add(p, v); }      \
  __RV_FN T __cdecl _InterlockedAnd##N(T volatile* p, T v) { return __sync_fetch_and_and(p, v); }              \
  __RV_FN T __cdecl _InterlockedOr##N(T volatile* p, T v) { return __sync_fetch_and_or(p, v); }                \
  __RV_FN T __cdecl _InterlockedXor##N(T volatile* p, T v) { return __sync_fetch_and_xor(p, v); }              \
  __RV_FN T __cdecl _InterlockedCompareExchange##N(T volatile* p, T v, T old) {                                \
    return __sync_val_compare_and_swap(p, old, v);                                                             \
  }
#define __RV_COUNT(T, N)                                                                       \
  __RV_FN T __cdecl _InterlockedIncrement##N(T volatile* p) { return __sync_add_and_fetch(p, 1); } \
  __RV_FN T __cdecl _InterlockedDecrement##N(T volatile* p) { return __sync_sub_and_fetch(p, 1); }
#define __RV_PLAIN(T, N)                                                                  \
  __RV_FN T __cdecl __iso_volatile_load##N(const volatile T* p) { return *p; }            \
  __RV_FN void __cdecl __iso_volatile_store##N(volatile T* p, T v) { *p = v; }
__RV_ATOMIC(char, 8)
__RV_ATOMIC(short, 16)
__RV_ATOMIC(long, )
__RV_ATOMIC(__int64, 64)
__RV_COUNT(short, 16)
__RV_COUNT(long, )
__RV_COUNT(__int64, 64)
__RV_PLAIN(char, 8)
__RV_PLAIN(short, 16)
__RV_PLAIN(int, 32)
__RV_PLAIN(__int64, 64)
__RV_FN void* __cdecl _InterlockedExchangePointer(void* volatile* p, void* v) { return __atomic_exchange_n(p, v, 5); }
__RV_FN void* __cdecl _InterlockedCompareExchangePointer(void* volatile* p, void* v, void* old) {
  return __sync_val_compare_and_swap(p, old, v);
}
__RV_FN void __cdecl _ReadWriteBarrier(void) { __atomic_signal_fence(5); }
__RV_FN void __cdecl _ReadBarrier(void) { __atomic_signal_fence(5); }
__RV_FN void __cdecl _WriteBarrier(void) { __atomic_signal_fence(5); }
__RV_FN void __cdecl __faststorefence(void) { __sync_synchronize(); }
__RV_FN void __cdecl _mm_mfence(void) { __sync_synchronize(); }
__RV_FN void __cdecl _mm_pause(void) { __asm__ __volatile__("pause"); }
__RV_FN void __cdecl __debugbreak(void) { __asm__ __volatile__("int3"); }
__RV_FN unsigned char __cdecl _BitScanForward(unsigned long* i, unsigned long v) {
  if (v)
    *i = (unsigned long)__builtin_ctz(v);
  return v != 0;
}
__RV_FN unsigned char __cdecl _BitScanReverse(unsigned long* i, unsigned long v) {
  if (v)
    *i = 31ul - (unsigned long)__builtin_clz(v);
  return v != 0;
}
__RV_FN unsigned char __cdecl _BitScanForward64(unsigned long* i, unsigned __int64 v) {
  if (v)
    *i = (unsigned long)__builtin_ctzll(v);
  return v != 0;
}
__RV_FN unsigned char __cdecl _BitScanReverse64(unsigned long* i, unsigned __int64 v) {
  if (v)
    *i = 63ul - (unsigned long)__builtin_clzll(v);
  return v != 0;
}
#undef __RV_ATOMIC
#undef __RV_COUNT
#undef __RV_PLAIN
#undef __RV_FN
#ifdef __cplusplus
}
#endif
#endif
