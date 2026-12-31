// rivr - startup of the static x86-64 Linux compiler
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <stdlib.h>

using Init = void (*)();
struct Destructor {
  void (*fn)(void*);
  void* obj;
  Destructor* next;
};
static Destructor* dtors;
static long* initialStack;
extern "C" {
extern Init __init_array_start[], __init_array_end[], __fini_array_start[], __fini_array_end[];
long __rv_tcb __attribute__((section(".bss.tcb"), used));
long __rv_syscall(long, long, long, long, long, long, long);
int main(int, char**);
long* __rv_args() { return initialStack; }

int __cxa_thread_atexit(void (*fn)(void*), void* obj, void*) {
  auto* d = (Destructor*)malloc(sizeof(Destructor));
  if (!d)
    return -1;
  *d = {fn, obj, dtors};
  dtors = d;
  return 0;
}

void __rv_fini() {
  while (dtors) {
    auto* d = dtors;
    dtors = d->next;
    d->fn(d->obj);
    free(d);
  }
  for (Init* p = __fini_array_end; p != __fini_array_start;)
    (*--p)();
}

void __rv_start(long* stack) {
  initialStack = stack;
  // The sole thread uses the loaded TLS image in place. FS:0 holds its
  // own address, immediately following the aligned static TLS block.
  long tp = (long)&__rv_tcb;
  __rv_tcb = tp;
  if (__rv_syscall(158, 0x1002, tp, 0, 0, 0, 0))  // arch_prctl(ARCH_SET_FS)
    __rv_syscall(231, 127, 0, 0, 0, 0, 0);
  for (Init* p = __init_array_start; p != __init_array_end; ++p)
    (*p)();
  exit(main((int)*stack, (char**)(stack + 1)));
}
}

// Explicitly linked guest programs get their requested libraries, without
// loading those libraries into the compiler or creating a file on disk.
extern "C" long runLinuxGuest(const void* image, size_t size, const char** args) {
  int fd = (int)syscall(SYS_memfd_create, "rivr", 1u);  // MFD_CLOEXEC
  if (fd < 0)
    return -errno;
  while (size) {
    ssize_t n = write(fd, image, size);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return n ? -errno : -5;
    image = (const char*)image + n;
    size -= n;
  }
  long* env = initialStack + initialStack[0] + 2;
  return __rv_syscall(322, fd, (long)"", (long)args, (long)env, 0x1000, 0);  // execveat, AT_EMPTY_PATH
}
