// the entries of constructors and destructors join the C runtime's without a gap
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char* format, ...);

struct Counter {
  int n;
  Counter(int k) : n(k) { printf("+%d ", n); }
  ~Counter() { printf("-%d\n", n); }
};
static Counter counter(1);

// a single entry of a pointer's alignment
__attribute__((constructor)) static void up() { counter.n++; }
__attribute__((destructor)) static void down() { printf("down\n"); }

int main() { printf("main %d\n", counter.n > 0); }
