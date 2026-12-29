// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* macOS: calls, data and addresses in data of the C library, bound at load by dyld (run.sh compares the words) */
typedef struct FILE FILE;
extern FILE* __stdoutp;
extern char** environ;
int puts(const char*);
int fprintf(FILE*, const char*, ...);
int atexit(void (*)(void));
int (*const table[2])(const char*) = {puts, puts};
char*** env = &environ;
static void bye(void) { puts("bye"); }
int main(int argc, char** argv) {
  atexit(bye);
  table[argc > 5]("one");
  fprintf(__stdoutp, "two %d %d\n", argc, table[0] == puts && *env == environ);
  return 3;
}
