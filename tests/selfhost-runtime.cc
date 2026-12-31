// rivr - Linux x86-64 runtime linked without the system C library
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#define CHECK(e)                                                                 \
  do {                                                                           \
    if (!(e)) {                                                                  \
      fprintf(stderr, "selfhost: failed line %d (errno %d)\n", __LINE__, errno); \
      return 1;                                                                  \
    }                                                                            \
  } while (0)

static int state;
static thread_local int seed = 23;
struct Counter {
  int n;
  Counter() : n(seed) {}
  ~Counter() {
    if (state == 2 && n == 42)
      state = 3;
  }
};
static thread_local Counter counter;
__attribute__((constructor)) static void init() { state = 1; }
__attribute__((destructor)) static void fini() {
  if (state == 3)
    puts("selfhost: OK");
}

int main(int argc, char** argv) {
  CHECK(state == 1 && counter.n == 23);
  counter.n += 19;
  CHECK(argc == 2 && !strcmp(argv[1], "check"));
  const char* env = getenv("RIVR_TEST");
  CHECK(env && !strcmp(env, "linux"));
  char *path = realpath(argv[0], nullptr), *exe = realpath("/proc/self/exe", nullptr);
  CHECK(path && exe && !strcmp(path, exe));
  free(path);
  free(exe);
  CHECK(!realpath("", nullptr) && errno == ENOENT);
  rlimit r;
  CHECK(!getrlimit(RLIMIT_STACK, &r) && !setrlimit(RLIMIT_STACK, &r));

  jmp_buf buf;
  int code = setjmp(buf);
  if (!code)
    longjmp(buf, 17);
  CHECK(code == 17);

  int fd = (int)syscall(SYS_memfd_create, "selfhost", 1u);
  CHECK(fd >= 0 && !ftruncate(fd, 4096) && !fchmod(fd, 0600));
  char name[48];
  snprintf(name, sizeof name, "/proc/self/fd/%d", fd);
  struct stat st;
  CHECK(!stat(name, &st) && st.st_size == 4096 && S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0600);
  char* map = (char*)mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  CHECK(map != MAP_FAILED);
  FILE* f = fdopen(fd, "w");
  CHECK(f && fprintf(f, "%.1f %Lg %g %d", 1.25, 6.25L, 2.5, 3) > 0 && !fclose(f));
  CHECK(!mprotect(map, 4096, PROT_READ) && !strcmp(map, "1.2 6.25 2.5 3"));
  CHECK(!munmap(map, 4096));

  for (int n = 1; n <= 524288; n *= 2) {
    char* p = (char*)calloc(1, n);
    CHECK(p && !p[n - 1]);
    p[n - 1] = 'Z';
    p = (char*)realloc(p, n * 2);
    CHECK(p && p[n - 1] == 'Z');
    free(p);
  }
  state = 2;
  return 0;
}
