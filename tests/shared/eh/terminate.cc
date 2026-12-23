// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// an exception that leaves a noexcept function ends the program
extern "C" {
int printf(const char*, ...);
int puts(const char*);
__attribute__((returns_twice)) int _setjmp(void**);
[[noreturn]] void longjmp(void**, int);
}
namespace std {
using terminate_handler = void (*)();
terminate_handler set_terminate(terminate_handler) noexcept;
}  // namespace std

static void* back[64];  // glibc's jmp_buf fits
static int destroyed;
struct S {
  int v;
  ~S() { destroyed += v; }
};
__attribute__((noinline)) void thrower(int k) {
  if (k)
    throw k;
}
void (*indirect)(int) = thrower;

void plain(int k) noexcept { throw k; }
void tail(int k) noexcept { thrower(k); }
void ptr(int k) noexcept { indirect(k); }
void cond(int k) noexcept(sizeof(int) == 4) { thrower(k); }
void other(int k) noexcept {
  try {
    thrower(k);
  } catch (char) {
    puts("char");
  }
}
void cleanup(int k) noexcept {
  S s{k};
  thrower(k);
}
struct Dtor {
  int k;
  ~Dtor() { thrower(k); }
};
void dtor(int k) { Dtor d{k}; }
struct Loud {
  int k;
  ~Loud() noexcept(false) { thrower(k); }
};
static inline void small(int k) noexcept { thrower(k); }
// the exception of the inlined noexcept function meets no handler here
void inlined(int k) {
  S s{100};
  try {
    small(k);
    thrower(0);
  } catch (int) {
    puts("inlined caught");
  }
}
void caught(int k) noexcept {
  try {
    S s{1};
    thrower(k);
  } catch (int x) {
    printf("caught %d\n", x);
  }
}
void rethrow(int k) noexcept {
  try {
    thrower(k);
  } catch (...) {
    throw;
  }
}

int main() {
  std::set_terminate([] { longjmp(back, 1); });
  void (*fns[])(int) = {plain, tail, ptr, cond, other, cleanup, dtor, inlined, caught, rethrow};
  for (volatile unsigned i = 0; i < sizeof fns / sizeof *fns; i++) {
    if (_setjmp(back)) {
      printf("%u terminate\n", (unsigned)i);
      continue;
    }
    try {
      fns[i](7);
      printf("%u returned\n", (unsigned)i);
    } catch (int k) {
      printf("%u left with %d\n", (unsigned)i, k);
    }
  }
  try {
    Loud l{3};
    puts("loud");
  } catch (int k) {
    printf("%d\n", k);
  }
}
