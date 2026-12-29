// The section attribute: a table gathered from two objects (-DSECOND the other)
// between the linker's ends of it, code and data of one name each, read, written
// and called; main returns 0
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#if defined(__APPLE__)
#define DATA(s) __attribute__((used, section("__DATA," #s)))
#define CODE(s) __attribute__((noinline, section("__TEXT," #s ",regular,pure_instructions")))
extern const int first[] __asm__("section$start$__DATA$table"), last[] __asm__("section$end$__DATA$table");
#elif defined(_WIN32)
#define DATA(s) __attribute__((used, section("." #s "$m")))
#define CODE(s) __attribute__((noinline, section("." #s)))
#else
#define DATA(s) __attribute__((used, section(#s)))
#define CODE(s) __attribute__((noinline, section(#s)))
extern const int first[] __asm__("__start_table"), last[] __asm__("__stop_table");
#endif
typedef struct {
  const char* name;
  int (*fn)(int);
} Entry;
#ifdef SECOND
int twice(int x);
#else
CODE(calls) int twice(int x) { return 2 * x; }
#endif
CODE(calls) static int down(int x) { return x ? down(x - 1) + twice(x) : 0; }
#ifdef SECOND
DATA(table) static const int more[] = {4, 5};
int sum(int x) { return down(x); }
#else
#ifdef _WIN32
__attribute__((used, section(".table$a"))) static const int first[1] = {0};
__attribute__((used, section(".table$z"))) static const int last[1] = {0};
#define FIRST (first + 1)
#else
#define FIRST first
#endif
DATA(table) static const int one[] = {1, 2, 3};
DATA(vars) static int zero[4];
DATA(vars) int counter = 40;
DATA(vars) static Entry entry = {"down", down};
DATA(vars) static int* where = &zero[2];
DATA(wide) static _Alignas(64) char wide[3] = "ab";

int main(void) {
  int n = 0, total = 0;
  for (const int* p = FIRST; p < last; p++)
    if (*p)
      n++, total += *p;
  if (n != EXPECT || total != EXPECT * (EXPECT + 1) / 2)
    return 1;
  *where = 7;
  counter += entry.fn(3);
  if (zero[2] != 7 || zero[0] || counter != 52)
    return 2;
  if (((unsigned long long)&wide & 63) || wide[1] != 'b' || entry.name[0] != 'd')
    return 3;
  return (char*)down < (char*)twice ? (char*)twice - (char*)down > 4096 : (char*)down - (char*)twice > 4096;
}
#endif
