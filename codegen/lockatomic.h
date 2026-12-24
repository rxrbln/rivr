// rivr - the word atomics (FT_ATOMIC_CALLS) of CPUs without compare-and-swap, under
// one lock for the program by the target's fn u32 __rv_trylock(*u8 p): 0 where it was free
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#define LOCK_ATOMIC_HELPERS R"RIVR(
u8 __rv_word_lock = 0;
fn __rv_acquire() {
    while (__rv_trylock(&__rv_word_lock) != 0) {}
}
fn __rv_release() {
    atomic_fence();
    __rv_word_lock = 0;
}
fn u32 __atomic_fetch_add_4(*u32 p, u32 v, i32 _m) {
    __rv_acquire();
    u32 o = *p;
    *p = o + v;
    __rv_release();
    o
}
fn u32 __atomic_fetch_or_4(*u32 p, u32 v, i32 _m) {
    __rv_acquire();
    u32 o = *p;
    *p = o | v;
    __rv_release();
    o
}
fn u32 __atomic_fetch_and_4(*u32 p, u32 v, i32 _m) {
    __rv_acquire();
    u32 o = *p;
    *p = o & v;
    __rv_release();
    o
}
fn u32 __atomic_fetch_xor_4(*u32 p, u32 v, i32 _m) {
    __rv_acquire();
    u32 o = *p;
    *p = o ^ v;
    __rv_release();
    o
}
fn u32 __atomic_exchange_4(*u32 p, u32 v, i32 _m) {
    __rv_acquire();
    u32 o = *p;
    *p = v;
    __rv_release();
    o
}
fn u32 __sync_val_compare_and_swap_4(*u32 p, u32 e, u32 d) {
    __rv_acquire();
    u32 o = *p;
    if (o == e)
        *p = d;
    __rv_release();
    o
}
)RIVR"
