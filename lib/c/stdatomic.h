/* rivr C11 <stdatomic.h>
 * Copyright (C) 2026 René Rebe <rene@exactco.de>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef _RIVR_STDATOMIC_H
#define _RIVR_STDATOMIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ATOMIC_BOOL_LOCK_FREE __rivr_atomic_lock_free
#define ATOMIC_CHAR_LOCK_FREE __rivr_atomic_lock_free
#define ATOMIC_CHAR16_T_LOCK_FREE __rivr_atomic_lock_free
#define ATOMIC_CHAR32_T_LOCK_FREE __rivr_atomic_lock_free
#define ATOMIC_WCHAR_T_LOCK_FREE __rivr_atomic_lock_free
#define ATOMIC_SHORT_LOCK_FREE __rivr_atomic_lock_free
#define ATOMIC_INT_LOCK_FREE __rivr_atomic_lock_free
#define ATOMIC_LONG_LOCK_FREE __rivr_atomic_lock_free
/* 32-bit targets: 64-bit atomics through the lock helpers */
#if __SIZEOF_POINTER__ == 8
#define ATOMIC_LLONG_LOCK_FREE __rivr_atomic_lock_free
#else
#define ATOMIC_LLONG_LOCK_FREE 0
#endif
#define ATOMIC_POINTER_LOCK_FREE __rivr_atomic_lock_free

typedef enum memory_order {
  memory_order_relaxed = 0,
  memory_order_consume = 1,
  memory_order_acquire = 2,
  memory_order_release = 3,
  memory_order_acq_rel = 4,
  memory_order_seq_cst = 5
} memory_order;

typedef _Atomic _Bool atomic_bool;
typedef _Atomic char atomic_char;
typedef _Atomic signed char atomic_schar;
typedef _Atomic unsigned char atomic_uchar;
typedef _Atomic short atomic_short;
typedef _Atomic unsigned short atomic_ushort;
typedef _Atomic int atomic_int;
typedef _Atomic unsigned int atomic_uint;
typedef _Atomic long atomic_long;
typedef _Atomic unsigned long atomic_ulong;
typedef _Atomic long long atomic_llong;
typedef _Atomic unsigned long long atomic_ullong;
typedef _Atomic wchar_t atomic_wchar_t;
typedef _Atomic size_t atomic_size_t;
typedef _Atomic ptrdiff_t atomic_ptrdiff_t;
typedef _Atomic intptr_t atomic_intptr_t;
typedef _Atomic uintptr_t atomic_uintptr_t;
typedef _Atomic intmax_t atomic_intmax_t;
typedef _Atomic uintmax_t atomic_uintmax_t;
#define __RIVR_AT(T) typedef _Atomic T atomic_##T
__RIVR_AT(int_least8_t);
__RIVR_AT(uint_least8_t);
__RIVR_AT(int_least16_t);
__RIVR_AT(uint_least16_t);
__RIVR_AT(int_least32_t);
__RIVR_AT(uint_least32_t);
__RIVR_AT(int_least64_t);
__RIVR_AT(uint_least64_t);
__RIVR_AT(int_fast8_t);
__RIVR_AT(uint_fast8_t);
__RIVR_AT(int_fast16_t);
__RIVR_AT(uint_fast16_t);
__RIVR_AT(int_fast32_t);
__RIVR_AT(uint_fast32_t);
__RIVR_AT(int_fast64_t);
__RIVR_AT(uint_fast64_t);
#undef __RIVR_AT

typedef struct {
  _Atomic unsigned int __val;
} atomic_flag;

#define ATOMIC_FLAG_INIT { 0 }
#define ATOMIC_VAR_INIT(v) (v)

#define atomic_init(obj, val) ((void)(*(obj) = (val)))
#define atomic_is_lock_free(obj) __atomic_is_lock_free(sizeof(*(obj)), (obj))
#define kill_dependency(y) (y)
#define atomic_thread_fence(mo) __atomic_thread_fence(mo)
#define atomic_signal_fence(mo) __atomic_signal_fence(mo)

#define atomic_load_explicit(obj, mo) __atomic_load_n((obj), (mo))
#define atomic_load(obj) __atomic_load_n((obj), memory_order_seq_cst)
#define atomic_store_explicit(obj, val, mo) __atomic_store_n((obj), (val), (mo))
#define atomic_store(obj, val) __atomic_store_n((obj), (val), memory_order_seq_cst)
#define atomic_exchange_explicit(obj, val, mo) __atomic_exchange_n((obj), (val), (mo))
#define atomic_exchange(obj, val) __atomic_exchange_n((obj), (val), memory_order_seq_cst)

#define atomic_compare_exchange_strong_explicit(obj, exp, des, sm, fm) \
  __atomic_compare_exchange_n((obj), (exp), (des), 0, (sm), (fm))
#define atomic_compare_exchange_strong(obj, exp, des) \
  __atomic_compare_exchange_n((obj), (exp), (des), 0, memory_order_seq_cst, memory_order_seq_cst)
#define atomic_compare_exchange_weak_explicit(obj, exp, des, sm, fm) \
  __atomic_compare_exchange_n((obj), (exp), (des), 1, (sm), (fm))
#define atomic_compare_exchange_weak(obj, exp, des) \
  __atomic_compare_exchange_n((obj), (exp), (des), 1, memory_order_seq_cst, memory_order_seq_cst)

#define atomic_fetch_add_explicit(obj, val, mo) __c11_atomic_fetch_add((obj), (val), (mo))
#define atomic_fetch_add(obj, val) __c11_atomic_fetch_add((obj), (val), memory_order_seq_cst)
#define atomic_fetch_sub_explicit(obj, val, mo) __c11_atomic_fetch_sub((obj), (val), (mo))
#define atomic_fetch_sub(obj, val) __c11_atomic_fetch_sub((obj), (val), memory_order_seq_cst)
#define atomic_fetch_or_explicit(obj, val, mo) __atomic_fetch_or((obj), (val), (mo))
#define atomic_fetch_or(obj, val) __atomic_fetch_or((obj), (val), memory_order_seq_cst)
#define atomic_fetch_xor_explicit(obj, val, mo) __atomic_fetch_xor((obj), (val), (mo))
#define atomic_fetch_xor(obj, val) __atomic_fetch_xor((obj), (val), memory_order_seq_cst)
#define atomic_fetch_and_explicit(obj, val, mo) __atomic_fetch_and((obj), (val), (mo))
#define atomic_fetch_and(obj, val) __atomic_fetch_and((obj), (val), memory_order_seq_cst)

#define atomic_flag_test_and_set_explicit(obj, mo) ((_Bool)__atomic_exchange_n(&(obj)->__val, 1U, (mo)))
#define atomic_flag_test_and_set(obj) atomic_flag_test_and_set_explicit((obj), memory_order_seq_cst)
#define atomic_flag_clear_explicit(obj, mo) __atomic_store_n(&(obj)->__val, 0U, (mo))
#define atomic_flag_clear(obj) atomic_flag_clear_explicit((obj), memory_order_seq_cst)

#endif
