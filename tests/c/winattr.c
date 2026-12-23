// only: x86-64-windows i386-windows
// with: tests/c/winattr.rv
/* the Windows compilers' __declspec and calling conventions, with the C runtime's qsort and a pointer of each
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#include "rt.h"

typedef __SIZE_TYPE__ size_t;
typedef int(__cdecl* order)(const void*, const void*);
typedef int(__stdcall* sum3)(int, int, int);
__declspec(dllimport) void* __stdcall GetProcAddress(void* dll, const char* name);
__declspec(dllimport) void* __stdcall LoadLibraryA(const char* name);

static int calls;
extern const __declspec(selectany) int chosen = 7;
__declspec(selectany) int tables[2] = {3, 4};
static __declspec(align(64)) char block[3];
struct __declspec(align(32)) wide {
  char c;
};

static int __cdecl up(const void* a, const void* b) {
  calls++;
  return *(const int*)a - *(const int*)b;
}
static __declspec(noinline) int __stdcall add(int a, int b, int c) {
  return a + 10 * b + 100 * c;
}
static int* __cdecl where(int* v, int i) {
  return v + i;
}
static order __stdcall pick(void) {
  return up;
}
static int(__cdecl* pick2(void))(const void*, const void*) {
  return up;
}

int main(void) {
  int v[] = {5, -2, 9, 0, 7, 1}, i;
  void(__cdecl * sort)(void*, size_t, size_t, order);
  int* (*volatile at)(int*, int) = where;
  sum3 volatile f = add;
  sort = (void(__cdecl*)(void*, size_t, size_t, order))GetProcAddress(LoadLibraryA("msvcrt.dll"), "qsort");
  for (i = 0; i < 100; i++)
    sort(v, 6, sizeof v[0], i & 1 ? pick() : pick2());
  for (i = 0; i < 6; i++)
    I(*at(v, i));
  I(calls > 600);
  I(f(1, 2, 3) + add(4, 5, 6));
  I(where(v, 2) - v);
  I((size_t)block % 64);
  I(sizeof(struct wide));
  I(chosen * 10 + tables[1]);
  NL;
  return 0;
}
