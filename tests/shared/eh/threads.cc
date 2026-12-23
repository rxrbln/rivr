// only: x86-64 x32
// each thread constructs its own thread_local objects and destroys them at its end
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" {
int printf(const char*, ...);
int pthread_create(unsigned long*, const void*, void* (*)(void*), void*);
int pthread_join(unsigned long, void**);
}
struct S {
  int v;
  S(int a) : v(a) { printf("S%d ", a); }
  ~S() { printf("~S%d ", v); }
};
int dyn(int k) {
  printf("dyn%d ", k);
  return k;
}
thread_local S a(1);
static thread_local S b[2] = {2, 3};
inline thread_local int c = dyn(4);
int local() {
  static thread_local S l(5);
  return ++l.v;
}
int all() { return a.v++ + b[1].v + c++ + local(); }

void* use(void*) {
  int first = all();
  printf("| %d %d\n", first, all());
  return nullptr;
}
void* one(void*) {
  printf("| %d\n", local());
  return nullptr;
}
void* none(void*) {
  printf("|\n");
  return nullptr;
}

int main() {
  void* (*fns[])(void*) = {use, none, one, use};
  for (auto f : fns) {
    unsigned long t;
    pthread_create(&t, nullptr, f, nullptr);
    pthread_join(t, nullptr);
    printf("\n");
  }
  use(nullptr);
}
