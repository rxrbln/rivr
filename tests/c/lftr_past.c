// A loop ends when the low 32 bits of a counter meet n, also after they went past zero
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
#define NOINLINE __attribute__((noinline))

NOINLINE unsigned long past_zero(const unsigned* start, const unsigned* p) {
    unsigned long long i = start[0];
    unsigned long s = 0, q = (unsigned long)p;
    do {
        s += *(const unsigned*)q;
        q += 4;
        i += 4;
    } while ((unsigned)i != 0);
    return s;
}

NOINLINE unsigned long past_n(const unsigned* start, const unsigned* end, const unsigned* p) {
    unsigned long long i = start[0], n = end[0];
    unsigned long s = 0, q = (unsigned long)p;
    while ((i & 0xffffffffull) != n) {
        s += *(const unsigned*)q;
        q += 8;
        i += 1;
    }
    return s;
}

int main(void) {
    unsigned words[40], start = 0xffffffa0u, n[2] = {0, 9};
    for (int i = 0; i < 40; i++) words[i] = i + 1;
    U(past_zero(&start, words)), NL;
    start = 0xfffffffau;
    U(past_n(&start, &n[0], words)), NL;
    U(past_n(&start, &n[1], words)), NL;
    return 0;
}
