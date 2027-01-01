// rivr C++ test: what __has_attribute, __has_cpp_attribute and __has_builtin say is what the parser does
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=c++20
#include "tests/c/rt.h"

#if !__has_attribute(weak) || !__has_attribute(__vector_size__) || !__has_attribute(format) || __has_attribute(cleanup) || __has_attribute(ifunc) || __has_attribute(nonsense)
#error __has_attribute
#endif
#if __has_cpp_attribute(nodiscard) != 201907L || __has_cpp_attribute(no_unique_address) != 201803L || __has_cpp_attribute(clang::nonnull) || __has_cpp_attribute(nonsense)
#error the standard attributes
#endif
#if !__has_cpp_attribute(gnu::packed) || !__has_cpp_attribute(__gnu__::__aligned__) || __has_cpp_attribute(gnu::ifunc)
#error the attributes of gnu
#endif
#if !__has_builtin(__builtin_expect_with_probability) || !__has_builtin(__sync_fetch_and_add) || !__has_builtin(__is_enum) || __has_builtin(__builtin_choose_expr) || __has_builtin(__builtin_nonsense)
#error __has_builtin
#endif
#if !defined(__riscv) && __has_builtin(__builtin_riscv_clz_32)
#error a RISC-V builtin is unavailable on other targets
#endif

struct Empty {};
struct Holder {
  [[no_unique_address]] Empty e;
  int x;
};
static_assert(sizeof(Holder) == sizeof(int));
#ifdef __APPLE__  // dyld aligns by its pages
#define FAR 4096
#else
#define FAR 8192
#endif
struct Far {
  alignas(FAR) char c;
};
Far far[2];
[[gnu::noinline]] int pick(int x) { return __builtin_expect_with_probability(x > 3, 1, 0.1) ? x * 2 : x; }

int main() {
  I(((unsigned long long)&far[1]) % FAR);
  I(pick(3) + pick(5));
  NL;
}
