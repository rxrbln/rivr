// rivr - the C library functions the compiler calls, over the runtime's
// system calls (__rv_syscall): for a rivr compiled by rivr on a system
// without a C library of its own (i386-dos), or not by it (i386-windows from 95 on, ppc-macos, m68k-amigaos)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

typedef uint32_t u32;
typedef uint64_t u64;
typedef intptr_t word;

extern "C" word __rv_syscall(word nr, word a, word b, word c, word d, word e, word f);
#ifdef __AMIGA__
extern "C" word* __rv_args(const char* line, word n, word sp, word needs);
#define __rv_args() __rv_args(nullptr, 0, 0, 1)
#else
extern "C" word* __rv_args();
#endif

#ifdef RIVR_SELFHOST_LINUX
#include <sys/syscall.h>
// Linux x86-64, as in lib/sys/x86-64.rv. Terminate the whole process on exit.
enum { SYS_read = 0,
       SYS_write = 1,
       SYS_close = 3,
       SYS_mmap = 9,
       SYS_mprotect = 10,
       SYS_munmap = 11,
       SYS_ioctl = 16,
       SYS_access = 21,
       SYS_getpid = 39,
       SYS_ftruncate = 77,
       SYS_getcwd = 79,
       SYS_fchmod = 91,
       SYS_exit = 231,
       SYS_openat = 257,
       SYS_unlinkat = 263,
       SYS_readlinkat = 267,
       SYS_prlimit64 = 302,
       SYS_renameat2 = 316,
       SYS_statx = 332 };
extern "C" void __rv_fini();
#elif defined(_WIN32)
// lib/sys/windows.rv's
enum { SYS_exit = 1,
       SYS_read,
       SYS_write,
       SYS_openat,
       SYS_close,
       SYS_lseek,
       SYS_mmap,
       SYS_munmap,
       SYS_mprotect,
       SYS_getpid,
       SYS_unlinkat = 14,
       SYS_renameat2 = 16,
       SYS_getcwd = 18,
       SYS_statx = 20,
       SYS_readlinkat = 29,
       SYS_ioctl = 106 };
#else
// lib/sys/generic.rv's
enum { SYS_getcwd = 17,
       SYS_ioctl = 29,
       SYS_unlinkat = 35,
       SYS_openat = 56,
       SYS_close = 57,
       SYS_lseek = 62,
       SYS_read = 63,
       SYS_write = 64,
       SYS_readlinkat = 78,
       SYS_exit = 93,
       SYS_getpid = 172,
       SYS_munmap = 215,
       SYS_mmap = 222,
       SYS_mprotect = 226,
       SYS_prlimit64 = 261,
       SYS_renameat2 = 276,
       SYS_statx = 291 };
#endif

#ifdef RIVR_SELFHOST_LINUX
static thread_local int errorCode;
extern "C" int* __errno_location() { return &errorCode; }
#else
int errno;
#endif

// the others of math.h are lib/math.rv's
double sqrt(double x) { return __builtin_sqrt(x); }
float sqrtf(float x) { return __builtin_sqrtf(x); }

static word sys(word nr, word a = 0, word b = 0, word c = 0, word d = 0, word e = 0, word f = 0) {
  word r = __rv_syscall(nr, a, b, c, d, e, f);
  if (r > -4096 && r < 0) {
    errno = (int)-r;
    return -1;
  }
  return r;
}

extern "C" {

// --- memory ---

void* memcpy(void* d, const void* s, size_t n) {
  unsigned char* p = (unsigned char*)d;
  const unsigned char* q = (const unsigned char*)s;
  const size_t W = sizeof(size_t);
  if (n >= W && (((uintptr_t)p ^ (uintptr_t)q) & (W - 1)) == 0) {
    while ((uintptr_t)p & (W - 1)) {
      *p++ = *q++;
      n--;
    }
    while (n >= W) {
      *(size_t*)p = *(const size_t*)q;
      p += W;
      q += W;
      n -= W;
    }
  }
  while (n--)
    *p++ = *q++;
  return d;
}

void* memset(void* d, int c, size_t n) {
  unsigned char *p = (unsigned char*)d, b = (unsigned char)c;
  const size_t W = sizeof(size_t);
  if (n >= W) {
    while ((uintptr_t)p & (W - 1)) {
      *p++ = b;
      n--;
    }
    size_t w = b * (~(size_t)0 / 255);
    while (n >= W) {
      *(size_t*)p = w;
      p += W;
      n -= W;
    }
  }
  while (n--)
    *p++ = b;
  return d;
}

void* memmove(void* d, const void* s, size_t n) {
  unsigned char* p = (unsigned char*)d;
  const unsigned char* q = (const unsigned char*)s;
  if (p <= q || p >= q + n)
    return memcpy(d, s, n);
  p += n;
  q += n;
  const size_t W = sizeof(size_t);
  if (n >= W && (((uintptr_t)p ^ (uintptr_t)q) & (W - 1)) == 0) {
    while ((uintptr_t)p & (W - 1)) {
      *--p = *--q;
      n--;
    }
    while (n >= W) {
      p -= W;
      q -= W;
      *(size_t*)p = *(const size_t*)q;
      n -= W;
    }
  }
  while (n--)
    *--p = *--q;
  return d;
}

int memcmp(const void* a, const void* b, size_t n) {
  const unsigned char *p = (const unsigned char*)a, *q = (const unsigned char*)b;
  const size_t W = sizeof(size_t);
  if (n >= W && (((uintptr_t)p ^ (uintptr_t)q) & (W - 1)) == 0) {
    while ((uintptr_t)p & (W - 1)) {
      if (*p != *q)
        return *p - *q;
      p++;
      q++;
      n--;
    }
    while (n >= W && *(const size_t*)p == *(const size_t*)q) {
      p += W;
      q += W;
      n -= W;
    }
  }
  while (n--) {
    if (*p != *q)
      return *p - *q;
    p++;
    q++;
  }
  return 0;
}

void* memchr(const void* p, int c, size_t n) {
  const unsigned char* s = (const unsigned char*)p;
  for (size_t i = 0; i < n; i++)
    if (s[i] == (unsigned char)c)
      return (void*)(s + i);
  return nullptr;
}

size_t strlen(const char* s) {
  size_t n = 0;
  while (s[n])
    n++;
  return n;
}

int strncmp(const char* a, const char* b, size_t n) {
  for (size_t i = 0; i < n; i++)
    if (a[i] != b[i] || !a[i])
      return (unsigned char)a[i] - (unsigned char)b[i];
  return 0;
}

int strcmp(const char* a, const char* b) { return strncmp(a, b, (size_t)-1); }

char* strchr(const char* s, int c) {
  for (;; s++)
    if (*s == (char)c)
      return (char*)s;
    else if (!*s)
      return nullptr;
}

char* strrchr(const char* s, int c) {
  const char* r = nullptr;
  do
    if (*s == (char)c)
      r = s;
  while (*s++);
  return (char*)r;
}

char* strstr(const char* s, const char* sub) {
  for (size_t n = strlen(sub);; s++)
    if (!strncmp(s, sub, n))
      return (char*)s;
    else if (!*s)
      return nullptr;
}

void* mmap(void* at, size_t n, int prot, int flags, int fd, off_t off) {
  return (void*)sys(SYS_mmap, (word)at, (word)n, prot, flags, fd, sizeof(void*) == 4 ? (word)(off >> 12) : (word)off);
}
int munmap(void* p, size_t n) { return (int)sys(SYS_munmap, (word)p, (word)n); }

// a system without page protection has all of memory writable and executable
int mprotect(void* p, size_t n, int prot) {
  return sys(SYS_mprotect, (word)p, (word)n, prot) < 0 && errno != ENOSYS ? -1 : 0;
}

}  // extern "C"

// blocks of a power of two bytes from 1 MiB chunks, larger ones of their own; a header of the usable size before each
static const size_t HEAD = 16, CHUNK = 1 << 20, BIG = 1 << 18;
struct Free {
  Free* next;
};
static Free* freeList[8 * sizeof(size_t)];
static char *chunk, *chunkEnd;

static size_t& sizeOf(void* p) { return *(size_t*)((char*)p - HEAD); }

static char* mapped(size_t n) {
  void* p = mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  return p == MAP_FAILED ? nullptr : (char*)p;
}

static u32 sizeClass(size_t total) {
  return 8 * sizeof(size_t) - (sizeof(size_t) == 8 ? (u32)__builtin_clzll(total - 1) : (u32)__builtin_clz(total - 1));
}

#ifdef RIVR_SELFHOST_LINUX
struct HeapLock {
  static bool held;
  HeapLock() {
    while (__atomic_exchange_n(&held, true, __ATOMIC_ACQUIRE)) {
    }
  }
  ~HeapLock() { __atomic_store_n(&held, false, __ATOMIC_RELEASE); }
};
bool HeapLock::held;
#endif

extern "C" {

void* malloc(size_t n) {
  if (n > (size_t)-1 / 2)
    return nullptr;
  size_t total = n + HEAD < 32 ? 32 : n + HEAD;
  char* p;
  if (total > BIG) {
    p = mapped(total);
  } else {
#ifdef RIVR_SELFHOST_LINUX
    HeapLock lock;
#endif
    u32 k = sizeClass(total);
    total = (size_t)1 << k;
    if (Free* f = freeList[k]) {
      freeList[k] = f->next;
      return f;
    }
    if ((size_t)(chunkEnd - chunk) < total) {
      chunk = mapped(CHUNK);
      chunkEnd = chunk ? chunk + CHUNK : nullptr;
    }
    p = chunk;
    chunk += p ? total : 0;
  }
  if (!p)
    return nullptr;
  sizeOf(p + HEAD) = total - HEAD;
  return p + HEAD;
}

void free(void* p) {
  if (!p)
    return;
  size_t total = sizeOf(p) + HEAD;
  if (total > BIG) {
    munmap((char*)p - HEAD, total);
    return;
  }
#ifdef RIVR_SELFHOST_LINUX
  HeapLock lock;
#endif
  Free* f = (Free*)p;
  u32 k = sizeClass(total);
  f->next = freeList[k];
  freeList[k] = f;
}

void* calloc(size_t n, size_t size) {
  if (size && n > (size_t)-1 / size)
    return nullptr;
  void* p = malloc(n * size);
  return p ? memset(p, 0, n * size) : nullptr;
}

void* realloc(void* p, size_t n) {
  if (p && n <= sizeOf(p))
    return p;
  void* q = malloc(n);
  if (p && q) {
    memcpy(q, p, sizeOf(p));
    free(p);
  }
  return q;
}

// --- the process ---

void exit(int code) {
#ifdef RIVR_SELFHOST_LINUX
  __rv_fini();
#endif
  fflush(nullptr);
  for (;;)
    sys(SYS_exit, code);
}
void abort() { exit(134); }
int abs(int x) { return x < 0 ? -x : x; }
int getpid() { return (int)sys(SYS_getpid); }
long sysconf(int) { return 4096; }
int getrlimit(int what, rlimit* r) {
  u64 v[2] = {8 << 20, 8 << 20};
#ifndef _WIN32  // there codegen/pe.cc's
  if (sys(SYS_prlimit64, 0, what, 0, (word)v) < 0)
    return -1;
#endif
  r->rlim_cur = v[0] < RLIM_INFINITY ? (rlim_t)v[0] : RLIM_INFINITY;
  r->rlim_max = v[1] < RLIM_INFINITY ? (rlim_t)v[1] : RLIM_INFINITY;
  return 0;
}

#ifdef RIVR_SELFHOST_LINUX
int setrlimit(int what, const rlimit* r) { return (int)sys(SYS_prlimit64, 0, what, (word)r); }
#endif

char* getenv(const char* name) {
  static char** env;
  if (!env) {
    word* a = __rv_args();
    env = (char**)(a + a[0] + 2);
  }
  size_t n = strlen(name);
  for (char** e = env; *e; e++)
    if (!strncmp(*e, name, n) && (*e)[n] == '=')
      return *e + n + 1;
  return nullptr;
}

// --- files ---

int open(const char* path, int flags, ...) {
  va_list ap;
  va_start(ap, flags);
  int mode = flags & O_CREAT ? va_arg(ap, int) : 0;
  va_end(ap);
  return (int)sys(SYS_openat, -100, (word)path, flags, mode);
}
int close(int fd) { return (int)sys(SYS_close, fd); }
ssize_t read(int fd, void* p, size_t n) { return sys(SYS_read, fd, (word)p, (word)n); }
ssize_t write(int fd, const void* p, size_t n) { return sys(SYS_write, fd, (word)p, (word)n); }
int unlink(const char* path) { return (int)sys(SYS_unlinkat, -100, (word)path, 0); }
int rename(const char* from, const char* to) { return (int)sys(SYS_renameat2, -100, (word)from, -100, (word)to); }
char* getcwd(char* p, size_t n) { return sys(SYS_getcwd, (word)p, (word)n) < 0 ? nullptr : p; }
ssize_t readlink(const char* path, char* p, size_t n) { return sys(SYS_readlinkat, -100, (word)path, (word)p, (word)n); }
#ifdef RIVR_SELFHOST_LINUX
int fchmod(int fd, mode_t mode) { return (int)sys(SYS_fchmod, fd, mode); }
int ftruncate(int fd, off_t n) { return (int)sys(SYS_ftruncate, fd, n); }
// The JIT creates its dual-mapped backing file via syscall().
long syscall(long nr, ...) {
  if (nr != SYS_memfd_create) {
    errno = ENOSYS;
    return -1;
  }
  va_list ap;
  va_start(ap, nr);
  const char* name = va_arg(ap, const char*);
  unsigned flags = va_arg(ap, unsigned);
  va_end(ap);
  return sys(nr, (word)name, flags);
}
#else
int fchmod(int, mode_t) { return 0; }
#endif

// with TERM set: a console shows escape sequences only with a driver for them
int isatty(int fd) {
  char termios[64];
  return getenv("TERM") && sys(SYS_ioctl, fd, 0x5401, (word)termios) == 0;
}

int stat(const char* path, struct stat* st) {
  // struct statx: mode, inode, size and device
  alignas(8) unsigned char sx[256];
  if (sys(SYS_statx, -100, (word)path, 0, 0x7ff, (word)sx) < 0)
    return -1;
  st->st_mode = *(uint16_t*)(sx + 28);
  st->st_ino = *(u64*)(sx + 32);
  st->st_size = *(off_t*)(sx + 40);
  st->st_dev = *(u64*)(sx + 136);
  return 0;
}

#ifdef RIVR_SELFHOST_LINUX
int access(const char* path, int mode) { return (int)sys(SYS_access, (word)path, mode); }

// O_PATH follows symlinks without opening devices or blocking on FIFOs.
// Ask procfs for the resolved path of the pinned descriptor.
char* realpath(const char* path, char* out) {
  int fd = open(path, 010000000 /* O_PATH */ | 02000000 /* O_CLOEXEC */);
  if (fd < 0)
    return nullptr;
  char link[48];
  snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
  size_t cap = out ? 4096 : 256;
  char* p = out;
  for (;;) {
    if (!out) {
      p = (char*)malloc(cap);
      if (!p) {
        errno = ENOMEM;
        break;
      }
    }
    ssize_t n = readlink(link, p, cap);
    if (n >= 0 && (size_t)n < cap) {
      p[n] = 0;
      close(fd);
      return p;
    }
    if (!out)
      free(p);
    if (n < 0)
      break;
    if (out || cap > (size_t)-1 / 2) {
      errno = ENAMETOOLONG;
      break;
    }
    cap *= 2;
  }
  int saved = errno;
  close(fd);
  errno = saved;
  return nullptr;
}
#else
int access(const char* path, int) {
  struct stat st;
  return stat(path, &st);
}

// the absolute path without "." and ".." (no system here has links), one
// spelling for each: names on a drive ignore case
char* realpath(const char* path, char* out) {
  if (!path || access(path, F_OK))
    return nullptr;
  size_t n = strlen(path), k = 0;
  if (n > (size_t)-1 / 2 - 1024) {
    errno = ENAMETOOLONG;
    return nullptr;
  }
  const size_t PATH_LIM = 4096;
  size_t cap = n + 1024, outCap = out ? PATH_LIM : 2 * cap;
  bool drive = path[0] && path[1] == ':';
  char *cwd = (char*)malloc(cap), *r = out ? out : (char*)malloc(outCap);
  if (!cwd || !r || !getcwd(cwd, cap)) {
    free(cwd);
    if (!out)
      free(r);
    return nullptr;
  }
  auto fail = [&](int err) -> char* {
    free(cwd);
    if (!out)
      free(r);
    errno = err;
    return nullptr;
  };
  size_t start = 0;
  bool cwdDrive = cwd[0] && cwd[1] == ':';
  if (drive) {
    start = 2;
    if (path[2] != '/' && path[2] != '\\') {
      if (cwdDrive && (cwd[0] | 32) == (path[0] | 32)) {
        for (; cwd[k]; k++) {
          if (k + 1 >= outCap)
            return fail(ENAMETOOLONG);
          r[k] = cwd[k] == '\\' ? '/' : cwd[k];
        }
      } else {
        if (outCap < 4)
          return fail(ENAMETOOLONG);
        r[k++] = path[0];
        r[k++] = ':';
      }
    } else {
      if (outCap < 4)
        return fail(ENAMETOOLONG);
      r[k++] = path[0];
      r[k++] = ':';
    }
  } else if (path[0] != '/' && path[0] != '\\') {
    for (; cwd[k]; k++) {
      if (k + 1 >= outCap)
        return fail(ENAMETOOLONG);
      r[k] = cwd[k] == '\\' ? '/' : cwd[k];
    }
  } else if (cwdDrive) {
    if (outCap < 4)
      return fail(ENAMETOOLONG);
    r[k++] = cwd[0];
    r[k++] = ':';
  }
  free(cwd);
  cwd = nullptr;
  while (k && r[k - 1] == '/')
    k--;
  for (size_t i = start; i < n;) {
    size_t e = i;
    while (e < n && path[e] != '/' && path[e] != '\\')
      e++;
    size_t len = e - i;
    if (len == 2 && path[i] == '.' && path[i + 1] == '.') {
      size_t root = k > 1 && r[1] == ':' ? 2 : 0;
      while (k > root && r[k - 1] != '/')
        k--;
      k -= k > root;
    } else if (len && !(len == 1 && path[i] == '.')) {
      if (len >= outCap - k - 1)
        return fail(ENAMETOOLONG);
      r[k++] = '/';
      memcpy(r + k, path + i, len);
      k += len;
    }
    i = e + 1;
  }
  if (!k || (k == 2 && r[1] == ':')) {
    if (k + 1 >= outCap)
      return fail(ENAMETOOLONG);
    r[k++] = '/';
  }
  r[k] = 0;
  if (r[0] != '/')
    for (size_t i = 0; i < k; i++)
      if (r[i] >= 'A' && r[i] <= 'Z')
        r[i] |= 32;
  return r;
}

#endif

// the standard streams write what each call prints, other files gather it
struct FILE {
  int fd;
  bool err;
  bool hasUnget;
  unsigned char unget;
  size_t n, cap;
  char* buf;
  FILE* next;  // of openFiles
};
static FILE std_[3] = {{0, false, false, 0, 0, 0, nullptr, nullptr}, {1, false, false, 0, 0, 0, nullptr, nullptr}, {2, false, false, 0, 0, 0, nullptr, nullptr}};
static FILE* openFiles;
FILE *__stdin = &std_[0], *__stdout = &std_[1], *__stderr = &std_[2];

static void writeAll(FILE* f, const char* p, size_t n) {
  while (n && !f->err) {
    ssize_t k = write(f->fd, p, n);
    if (k < 0 && errno == EINTR)
      continue;
    if (k <= 0)
      f->err = true;
    else {
      p += k;
      n -= (size_t)k;
    }
  }
}

FILE* fdopen(int fd, const char*) {
  FILE* f = (FILE*)calloc(1, sizeof(FILE));
  if (f) {
    f->fd = fd;
    f->next = openFiles;
    openFiles = f;
  }
  return f;
}

FILE* fopen(const char* path, const char* mode) {
  bool plus = strchr(mode, '+') != nullptr;
  int acc = plus ? O_RDWR : (mode[0] == 'r' ? O_RDONLY : O_WRONLY);
  int fl = mode[0] == 'r' ? acc : acc | O_CREAT | (mode[0] == 'a' ? O_APPEND : O_TRUNC);
  int fd = open(path, fl, 0666);
  if (fd < 0)
    return nullptr;
  FILE* f = fdopen(fd, mode);
  if (!f)
    close(fd);
  return f;
}

int fflush(FILE* f) {
  if (!f) {
    int r = 0;
    for (f = openFiles; f; f = f->next)
      r |= fflush(f);
    return r;
  }
  writeAll(f, f->buf, f->n);
  f->n = 0;
  return f->err ? EOF : 0;
}

int fclose(FILE* f) {
  if (!f)
    return EOF;
  int r = fflush(f);
  FILE** at = &openFiles;
  while (*at && *at != f)
    at = &(*at)->next;
  if (*at)
    *at = f->next;
  if (close(f->fd) < 0)
    r = EOF;
  free(f->buf);
  f->buf = nullptr;
  if (f < std_ || f >= std_ + sizeof(std_) / sizeof(std_[0]))
    free(f);
  return r;
}

int ferror(FILE* f) { return f->err; }
int fileno(FILE* f) { return f->fd; }

size_t fread(void* p, size_t size, size_t n, FILE* f) {
  if (!size || !n)
    return 0;
  if (n > (size_t)-1 / size) {
    f->err = true;
    errno = EINVAL;
    return 0;
  }
  size_t got = 0, all = size * n;
  if (f->hasUnget && got < all) {
    ((unsigned char*)p)[got++] = f->unget;
    f->hasUnget = false;
  }
  while (got < all) {
    ssize_t k = read(f->fd, (char*)p + got, all - got);
    if (k < 0 && errno == EINTR)
      continue;
    if (k <= 0) {
      f->err |= k < 0;
      break;
    }
    got += (size_t)k;
  }
  return got / size;
}

size_t fwrite(const void* p, size_t size, size_t n, FILE* f) {
  if (!size || !n)
    return 0;
  if (n > (size_t)-1 / size) {
    f->err = true;
    errno = EINVAL;
    return 0;
  }
  size_t len = size * n;
  if (f >= std_ && f < std_ + 3) {
    writeAll(f, (const char*)p, len);
    return f->err ? 0 : n;
  }
  if (!f->buf) {
    f->cap = 32768;
    f->buf = (char*)malloc(f->cap);
    if (!f->buf)
      f->cap = 0;
  }
  if (len > f->cap - f->n)
    fflush(f);
  if (len > f->cap)
    writeAll(f, (const char*)p, len);
  else {
    memcpy(f->buf + f->n, p, len);
    f->n += len;
  }
  return f->err ? 0 : n;
}

int fgetc(FILE* f) {
  unsigned char b = 0;
  return fread(&b, 1, 1, f) == 1 ? (int)b : EOF;
}

int ungetc(int c, FILE* f) {
  if (c == EOF || f->hasUnget)
    return EOF;
  f->unget = (unsigned char)c;
  f->hasUnget = true;
  return (unsigned char)c;
}

int fputc(int c, FILE* f) {
  char b = (char)c;
  return fwrite(&b, 1, 1, f) == 1 ? (unsigned char)c : EOF;
}
int fputs(const char* s, FILE* f) {
  size_t n = strlen(s);
  return fwrite(s, 1, n, f) == n ? 0 : EOF;
}
int puts(const char* s) { return fputs(s, stdout) < 0 ? EOF : fputc('\n', stdout); }

}  // extern "C"

// --- numbers and text ---

// an unsigned integer of any size, 32-bit digits, the lowest first
struct Big {
  u32* d = nullptr;
  u32 n = 0, cap = 0;
  ~Big() { free(d); }
  void push(u32 x) {
    if (n == cap) {
      cap = cap ? 2 * cap : 16;
      d = (u32*)realloc(d, cap * sizeof(u32));
      if (!d)
        abort();
    }
    d[n++] = x;
  }
  void trim() {
    while (n && !d[n - 1])
      n--;
  }
  void mulAdd(u32 m, u32 a) {
    u64 c = a;
    for (u32 i = 0; i < n; i++) {
      c += (u64)d[i] * m;
      d[i] = (u32)c;
      c >>= 32;
    }
    if (c)
      push((u32)c);
  }
  u32 divMod(u32 m) {
    u64 r = 0;
    for (u32 i = n; i-- > 0;) {
      r = r << 32 | d[i];
      d[i] = (u32)(r / m);
      r %= m;
    }
    trim();
    return (u32)r;
  }
  void mulPow(u32 m, u32 k) {
    while (k--)
      mulAdd(m, 0);
  }
  void shl(u32 k) {
    if (!n)
      return;
    if (u32 b = k % 32)
      mulAdd(1u << b, 0);
    if (u32 w = k / 32) {
      for (u32 i = 0; i < w; i++)
        push(0);
      memmove(d + w, d, (n - w) * sizeof(u32));
      memset(d, 0, w * sizeof(u32));
    }
  }
  void half() {
    for (u32 i = 0; i < n; i++)
      d[i] = d[i] >> 1 | (i + 1 < n ? d[i + 1] << 31 : 0);
    trim();
  }
  u32 bits() const { return n ? 32 * n - (u32)__builtin_clz(d[n - 1]) : 0; }
  int cmp(const Big& o) const {
    if (n != o.n)
      return n < o.n ? -1 : 1;
    for (u32 i = n; i-- > 0;)
      if (d[i] != o.d[i])
        return d[i] < o.d[i] ? -1 : 1;
    return 0;
  }
  void sub(const Big& o) {
    u64 b = 0;
    for (u32 i = 0; i < n; i++) {
      u64 x = (u64)d[i] - (i < o.n ? o.d[i] : 0) - b;
      d[i] = (u32)x;
      b = x >> 63;
    }
    trim();
  }
};

// num / den in the nearest double of prec bits, its last one 2^emin at least
static double nearest(Big& num, Big& den, int prec, int emin) {
  if (!num.n)
    return 0;
  // the quotient has prec bits or one more: the last one's weight 2^e
  int e = (int)num.bits() - (int)den.bits() - prec;
  if (e < emin)
    e = emin;
  if (e < 0)
    num.shl((u32)-e);
  else
    den.shl((u32)e);
  u32 k = (u32)prec + 2;
  den.shl(k);
  u64 q = 0;
  for (;; den.half()) {
    q <<= 1;
    if (num.cmp(den) >= 0) {
      num.sub(den);
      q |= 1;
    }
    if (!k--)
      break;
  }
  // rounded once: with prec + 1 bits the last one joins the remainder
  bool rest = num.n != 0, up;
  if (q >> prec) {
    up = (q & 1) && (rest || (q & 2));
    q >>= 1;
    e++;
  } else {
    num.shl(1);
    int c = num.cmp(den);
    up = c > 0 || (c == 0 && (q & 1));
  }
  return ldexp((double)(q + up), e);
}

static int digitOf(char c) {
  return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'z' ? (c | 32) - 'a' + 10
                                                                             : 99;
}

static double parseFloat(const char* s, char** end, int prec, int emin, int emax) {
  const char* p = s;
  while (*p == ' ' || (*p >= '\t' && *p <= '\r'))
    p++;
  bool neg = *p == '-', any = false, dot = false;
  if (*p == '-' || *p == '+')
    p++;
  int base = p[0] == '0' && (p[1] | 32) == 'x' && (digitOf(p[2]) < 16 || (p[2] == '.' && digitOf(p[3]) < 16)) ? 16 : 10;
  if (base == 16)
    p += 2;
  Big num, den;
  den.push(1);
  long e = 0;
  u32 used = 0;
  for (;; p++) {
    if (*p == '.' && !dot) {
      dot = true;
      continue;
    }
    int d = digitOf(*p);
    if (d >= base)
      break;
    any = true;
    e -= dot;
    // more digits than any halfway point has: only whether they are zero counts
    if (used > 1100) {
      e++;
      if (d && !(num.d[0] & 1))
        num.d[0] |= 1;
      continue;
    }
    used += num.n || d;
    if (num.n)
      num.mulAdd((u32)base, (u32)d);
    else if (d)
      num.push((u32)d);
  }
  if (!any) {
    if (end)
      *end = (char*)s;
    return 0;
  }
  if (base == 16)
    e *= 4;
  const char* x = p;
  if ((*x | 32) == (base == 16 ? 'p' : 'e')) {
    x++;
    bool en = *x == '-';
    if (*x == '-' || *x == '+')
      x++;
    if (digitOf(*x) < 10) {
      long v = 0;
      for (; digitOf(*x) < 10; x++)
        if (v < 100000)
          v = v * 10 + digitOf(*x);
      e += en ? -v : v;
      p = x;
    }
  }
  if (end)
    *end = (char*)p;
  double r = 0;
  bool zero = !num.n;
  long mag = e + (base == 16 ? (long)num.bits() : (long)used);
  if (zero)
    ;
  else if (mag > 1100)
    r = HUGE_VAL;
  else if (mag > -1200) {
    if (base == 16)
      (e < 0 ? den : num).shl((u32)(e < 0 ? -e : e));
    else
      (e < 0 ? den : num).mulPow(10, (u32)(e < 0 ? -e : e));
    r = nearest(num, den, prec, emin);
    if (r >= ldexp(1, emax))
      r = HUGE_VAL;
  }
  if (!zero && (r < ldexp(1, emin + prec - 1) || r == HUGE_VAL))
    errno = ERANGE;
  return neg ? -r : r;
}

static u64 parseInt(const char* s, char** end, int base, u64 max, bool isSigned) {
  const char* p = s;
  while (*p == ' ' || (*p >= '\t' && *p <= '\r'))
    p++;
  bool neg = *p == '-', over = false;
  if (*p == '-' || *p == '+')
    p++;
  if ((base == 0 || base == 16) && p[0] == '0' && (p[1] | 32) == 'x' && digitOf(p[2]) < 16) {
    p += 2;
    base = 16;
  } else if (base == 0)
    base = *p == '0' ? 8 : 10;
  if (isSigned && neg)
    max++;
  u64 v = 0;
  const char* from = p;
  for (int d; (d = digitOf(*p)) < base; p++) {
    over |= v > (max - (u32)d) / (u32)base;
    v = v * (u32)base + (u32)d;
  }
  if (end)
    *end = (char*)(p == from ? s : p);
  if (over) {
    errno = ERANGE;
    return isSigned && neg ? 0 - max : max;
  }
  return neg ? 0 - v : v;
}

// where vsnprintf and vfprintf put their text
struct Out {
  char* p;
  size_t cap, n = 0;
  FILE* f;
  void put(char c) {
    if (n == cap && f) {
      fwrite(p, 1, cap, f);
      total += n;
      n = 0;
    }
    if (n < cap)
      p[n] = c;
    n++;
  }
  void put(const char* s, size_t k) {
    while (k--)
      put(*s++);
  }
  void fill(char c, long k) {
    while (k-- > 0)
      put(c);
  }
  size_t total = 0;
};

// the decimal digits of x > 0, all of them, and the place of the point after
// the first: x = d.ddd * 10^e. A double's expansion ends: m * 2^-k is m * 5^k / 10^k
struct Digits {
  Big b;
  char* s = nullptr;
  int n = 0, e = 0;
  explicit Digits(double x) {
    int k;
    u64 m = (u64)ldexp(frexp(x, &k), 53);
    k -= 53;
    b.push((u32)m);
    b.push((u32)(m >> 32));
    b.trim();
    if (k > 0)
      b.shl((u32)k);
    else
      b.mulPow(5, (u32)-k);
    s = (char*)malloc(b.n * 10 + 10);
    if (!s)
      abort();
    while (b.n) {
      u32 r = b.divMod(1000000000);
      for (int i = 0; i < 9; i++, r /= 10)
        s[n++] = (char)('0' + r % 10);
    }
    while (s[n - 1] == '0')
      n--;
    for (int i = 0; i < n / 2; i++) {
      char t = s[i];
      s[i] = s[n - 1 - i];
      s[n - 1 - i] = t;
    }
    e = n - 1 + (k < 0 ? k : 0);
  }
  ~Digits() { free(s); }
  // rounded to the first k digits, ties to even
  void round(int k) {
    if (k >= n)
      return;
    bool up = false;
    if (k >= 0) {
      up = s[k] > '5' || (s[k] == '5' && k && ((s[k - 1] - '0') & 1));
      for (int i = k + 1; s[k] == '5' && !up && i < n; i++)
        up = s[i] != '0';
    }
    n = k < 0 ? 0 : k;
    if (!up)
      return;
    int i = n;
    while (i > 0 && s[i - 1] == '9')
      i--;
    if (i) {
      s[i - 1]++;
      n = i;
    } else {
      s[0] = '1';
      n = 1;
      e++;
    }
  }
  char at(int i) const { return i >= 0 && i < n ? s[i] : '0'; }
};

struct Conv {
  bool left = false, plus = false, space = false, zero = false, alt = false;
  int width = 0, prec = -1;
  // the sign or prefix, zeros and the text of len characters in the field
  void field(Out& o, const char* pre, long zeros, const char* s, size_t len) const {
    size_t np = strlen(pre);
    long pad = width - (long)(np + len) - zeros;
    if (!left && !zero)
      o.fill(' ', pad);
    o.put(pre, np);
    o.fill('0', zeros + (zero && !left ? pad : 0));
    o.put(s, len);
    if (left)
      o.fill(' ', pad);
  }
};

static void formatFloat(Out& o, Conv c, double x, char conv) {
  bool neg = __builtin_signbit(x) != 0, upper = conv < 'a';
  const char* sign = neg ? "-" : c.plus ? "+"
                             : c.space  ? " "
                                        : "";
  x = fabs(x);
  if (x != x || x > 1.7976931348623157e308) {
    c.zero = false;
    c.field(o, sign, 0, x != x ? upper ? "NAN" : "nan" : upper ? "INF"
                                                               : "inf",
            3);
    return;
  }
  conv |= 32;
  char exp[16];
  size_t ne = 0;
  auto exponent = [&](char mark, int e, int digits) {
    char t[12];
    int n = 0;
    exp[ne++] = (char)(upper ? mark - 32 : mark);
    exp[ne++] = e < 0 ? '-' : '+';
    for (u32 v = (u32)(e < 0 ? -e : e); v || n < digits; v /= 10)
      t[n++] = (char)('0' + v % 10);
    while (n)
      exp[ne++] = t[--n];
  };
  Out text{nullptr, 0, 0, nullptr};
  // the length first, then the text into a buffer of it
  char* buf = nullptr;
  if (conv == 'a') {
    int e = 0;
    u64 m = x == 0 ? 0 : (u64)ldexp(frexp(x, &e), 53);
    e -= x != 0;
    if (x != 0 && e < -1022) {
      m >>= -1022 - e;
      e = -1022;
    }
    if (c.prec >= 0 && c.prec < 13) {
      u32 cut = 4 * (13 - (u32)c.prec);
      u64 rest = m & (((u64)1 << cut) - 1), half = (u64)1 << (cut - 1);
      m >>= cut;
      m += rest > half || (rest == half && (m & 1));
      m <<= cut;
    }
    int n = c.prec < 0 ? 13 : c.prec;
    if (c.prec < 0)
      while (n && !(m >> (4 * (13 - n)) & 15))
        n--;
    const char* hex = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    exponent('p', e, 1);
    text.cap = (size_t)n + 24;
    text.p = buf = (char*)malloc(text.cap);
    if (!buf)
      return;
    text.put((char)('0' + (m >> 52)));
    if (n || c.alt)
      text.put('.');
    for (int i = 1; i <= n; i++)
      text.put(i <= 13 ? hex[m >> (52 - 4 * i) & 15] : '0');
    text.put(exp, ne);
    char pre[4] = {0, 0, 0, 0};
    size_t k = 0;
    if (*sign)
      pre[k++] = *sign;
    pre[k++] = '0';
    pre[k] = upper ? 'X' : 'x';
    c.field(o, pre, 0, buf, text.n);
    free(buf);
    return;
  }
  int prec = c.prec < 0 ? 6 : c.prec, e = 0;
  Digits* d = x == 0 ? nullptr : new Digits(x);
  bool fixed = conv == 'f';
  if (conv == 'g') {
    if (!prec)
      prec = 1;
    if (d) {
      d->round(prec);
      e = d->e;
    }
    fixed = e >= -4 && e < prec;
    int last = d ? d->n - 1 : 0;  // the last digit without zeros behind
    while (last > 0 && d->s[last] == '0')
      last--;
    if (c.alt)
      last = prec - 1;
    prec = fixed ? last - e : last;
    if (prec < 0)
      prec = 0;
  } else if (d) {
    d->round(fixed ? d->e + 1 + prec : prec + 1);
    e = d->n ? d->e : 0;
  }
  int whole = fixed && e > 0 ? e + 1 : 1;
  text.cap = (size_t)whole + (size_t)prec + 24;
  text.p = buf = (char*)malloc(text.cap);
  if (!buf) {
    delete d;
    return;
  }
  auto digit = [&](int i) { return d ? d->at(i) : '0'; };
  if (fixed) {
    for (int i = e < 0 ? e : 0; i <= e + prec; i++) {
      if (i == e + 1)
        text.put('.');
      text.put(digit(i));
    }
    if (!prec && c.alt)
      text.put('.');
  } else {
    exponent('e', e, 2);
    for (int i = 0; i <= prec; i++) {
      if (i == 1)
        text.put('.');
      text.put(digit(i));
    }
    if (!prec && c.alt)
      text.put('.');
    text.put(exp, ne);
  }
  c.field(o, sign, 0, buf, text.n);
  free(buf);
  delete d;
}

static void format(Out& o, const char* f, va_list ap) {
  for (; *f; f++) {
    if (*f != '%') {
      o.put(*f);
      continue;
    }
    Conv c;
    for (f++;; f++)
      if (*f == '-')
        c.left = true;
      else if (*f == '+')
        c.plus = true;
      else if (*f == ' ')
        c.space = true;
      else if (*f == '0')
        c.zero = true;
      else if (*f == '#')
        c.alt = true;
      else
        break;
    auto number = [&]() {
      int v = 0;
      if (*f == '*') {
        f++;
        return va_arg(ap, int);
      }
      for (; *f >= '0' && *f <= '9'; f++)
        v = v * 10 + *f - '0';
      return v;
    };
    int w = number();
    if (w < 0) {
      c.left = true;
      unsigned uw = 0u - (unsigned)w;
      c.width = uw > 0x7fffffffu ? 0x7fffffff : (int)uw;
    } else
      c.width = w;
    if (*f == '.') {
      f++;
      c.prec = number();
    }
    int size = sizeof(int);
    for (;; f++)
      if (*f == 'h')
        size /= 2;
      else if (*f == 'l')
        size = size == sizeof(int) && sizeof(long) == sizeof(int) && f[1] != 'l' ? sizeof(long) : 8;
      else if (*f == 'j' || *f == 'L')
        size = 8;
      else if (*f == 'z' || *f == 't')
        size = sizeof(size_t);
      else
        break;
    char conv = *f, buf[72];
    switch (conv) {
    case 'c':
      buf[0] = (char)va_arg(ap, int);
      c.zero = false;
      c.field(o, "", 0, buf, 1);
      continue;
    case 's': {
      const char* s = va_arg(ap, const char*);
      if (!s)
        s = "(null)";
      size_t n = 0;
      while ((c.prec < 0 || n < (size_t)c.prec) && s[n])
        n++;
      c.zero = false;
      c.field(o, "", 0, s, n);
      continue;
    }
    case 'n': {
      size_t cnt = o.total + o.n;
      if (size == 1)
        *va_arg(ap, signed char*) = (signed char)cnt;
      else if (size == 2)
        *va_arg(ap, short*) = (short)cnt;
      else if (size == 8)
        *va_arg(ap, int64_t*) = (int64_t)cnt;
      else
        *va_arg(ap, int*) = (int)cnt;
      continue;
    }
    case 'a':
    case 'A':
    case 'e':
    case 'E':
    case 'f':
    case 'F':
    case 'g':
    case 'G':
      formatFloat(o, c, f[-1] == 'L' ? (double)va_arg(ap, long double) : va_arg(ap, double), conv);
      continue;
    case 'd':
    case 'i':
    case 'u':
    case 'x':
    case 'X':
    case 'o':
    case 'p': break;
    case 0: return;
    default: o.put(conv); continue;
    }
    if (conv == 'p') {
      size = sizeof(void*);
      c.alt = true;
      conv = 'x';
    }
    u64 v = size == 8 ? va_arg(ap, u64) : va_arg(ap, unsigned);
    const char* pre = "";
    if (conv == 'd' || conv == 'i') {
      int64_t s = size == 8 ? (int64_t)v : size == 4 ? (int32_t)v
                                       : size == 2   ? (int16_t)v
                                                     : (int8_t)v;
      pre = s < 0 ? "-" : c.plus ? "+"
                      : c.space  ? " "
                                 : "";
      v = s < 0 ? 0 - (u64)s : (u64)s;
    } else if (size < 4)
      v &= size == 2 ? 0xffff : 0xff;
    u32 base = conv == 'o' ? 8 : (conv | 32) == 'x' ? 16
                                                    : 10;
    if (c.alt && base == 16 && v)
      pre = conv == 'x' ? "0x" : "0X";
    const char* hex = conv == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
    size_t at = sizeof buf;
    for (; v; v /= base)
      buf[--at] = hex[v % base];
    long len = (long)(sizeof buf - at), zeros = (c.prec < 0 ? 1 : c.prec) - len;
    if (c.alt && base == 8 && zeros < 1)
      zeros = 1;
    if (c.prec >= 0)
      c.zero = false;
    c.field(o, pre, zeros < 0 ? 0 : zeros, buf + at, (size_t)len);
  }
}

static bool isSpace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

// where vfscanf and vsscanf read their text
struct In {
  FILE* f;
  const char* s;
  size_t n = 0;
  int get() {
    int c = f ? fgetc(f) : (*s ? (unsigned char)*s++ : EOF);
    if (c != EOF)
      n++;
    return c;
  }
  void unget(int c) {
    if (c == EOF)
      return;
    n--;
    if (f)
      ungetc(c, f);
    else
      s--;
  }
};

static int scan(In& in, const char* f, va_list ap) {
  int assigned = 0;
  auto skipSpace = [&]() {
    int c;
    while ((c = in.get()) != EOF && isSpace(c))
      ;
    return c;
  };
  auto storeInt = [&](int size, u64 v) {
    if (size == 1)
      *va_arg(ap, unsigned char*) = (unsigned char)v;
    else if (size == 2)
      *va_arg(ap, unsigned short*) = (unsigned short)v;
    else if (size == 8)
      *va_arg(ap, u64*) = v;
    else
      *va_arg(ap, unsigned*) = (unsigned)v;
  };
  for (; *f; f++) {
    if (isSpace((unsigned char)*f)) {
      int c = skipSpace();
      in.unget(c);
      continue;
    }
    if (*f != '%') {
      int c = in.get();
      if (c != (unsigned char)*f) {
        in.unget(c);
        return assigned || c != EOF ? assigned : EOF;
      }
      continue;
    }
    f++;
    if (*f == '%') {
      int c = skipSpace();
      if (c != '%') {
        in.unget(c);
        return assigned || c != EOF ? assigned : EOF;
      }
      continue;
    }
    bool suppress = *f == '*';
    if (suppress)
      f++;
    size_t width = 0;
    for (; *f >= '0' && *f <= '9'; f++)
      width = width * 10 + (size_t)(*f - '0');
    int size = sizeof(int);
    bool isLong = false;
    for (;; f++)
      if (*f == 'h')
        size = size > 1 ? size / 2 : 1;
      else if (*f == 'l') {
        size = isLong ? 8 : sizeof(long);
        isLong = true;
      } else if (*f == 'j' || *f == 'L') {
        size = 8;
        isLong = true;
      } else if (*f == 'z' || *f == 't')
        size = sizeof(size_t);
      else
        break;
    char conv = *f;
    if (!conv)
      break;
    if (conv == 'n') {
      if (!suppress)
        storeInt(size, (u64)in.n);
      continue;
    }
    if (conv == 'c') {
      size_t want = width ? width : 1, got = 0;
      char* dst = suppress ? nullptr : va_arg(ap, char*);
      for (; got < want; got++) {
        int c = in.get();
        if (c == EOF)
          break;
        if (dst)
          dst[got] = (char)c;
      }
      if (got < want)
        return assigned ? assigned : EOF;
      if (!suppress)
        assigned++;
      continue;
    }
    int c = skipSpace();
    if (c == EOF)
      return assigned ? assigned : EOF;
    size_t rem = width ? width : (size_t)-1;
    if (conv == 's') {
      char* dst = suppress ? nullptr : va_arg(ap, char*);
      size_t got = 0;
      while (c != EOF && !isSpace(c)) {
        if (dst)
          dst[got] = (char)c;
        got++;
        if (--rem == 0) {
          c = EOF;
          break;
        }
        c = in.get();
      }
      if (c != EOF)
        in.unget(c);
      if (dst)
        dst[got] = 0;
      if (!suppress)
        assigned++;
      continue;
    }
    if ((conv | 32) == 'f' || (conv | 32) == 'e' || (conv | 32) == 'g' || (conv | 32) == 'a') {
      char sbuf[64], *buf = sbuf;
      size_t n = 0, cap = sizeof(sbuf);
      auto push = [&](char ch) {
        if (n + 1 >= cap) {
          size_t nc = cap * 2;
          char* nb = (char*)malloc(nc);
          if (!nb)
            return false;
          memcpy(nb, buf, n);
          if (buf != sbuf)
            free(buf);
          buf = nb;
          cap = nc;
        }
        buf[n++] = ch;
        return true;
      };
      auto next = [&]() {
        if (--rem == 0)
          return EOF;
        return in.get();
      };
      if (c == '+' || c == '-') {
        push((char)c);
        c = next();
      }
      int base = 10;
      bool dot = false, exp = false, expSign = false;
      if (c == '0') {
        push('0');
        c = next();
        if ((c | 32) == 'x') {
          base = 16;
          push((char)c);
          c = next();
        }
      }
      while (c != EOF) {
        if (!exp && c == '.' && !dot) {
          dot = true;
          push('.');
        } else if (!exp && (c | 32) == (base == 16 ? 'p' : 'e')) {
          exp = true;
          push((char)c);
        } else if (exp && !expSign && (buf[n - 1] | 32) == (base == 16 ? 'p' : 'e') && (c == '+' || c == '-')) {
          expSign = true;
          push((char)c);
        } else if (digitOf((char)c) < (exp ? 10 : base)) {
          push((char)c);
        } else {
          in.unget(c);
          break;
        }
        c = next();
      }
      buf[n] = 0;
      char* end = buf;
      double val = parseFloat(buf, &end, isLong ? 53 : 24, isLong ? -1074 : -149, isLong ? 1024 : 128);
      bool ok = end != buf;
      if (buf != sbuf)
        free(buf);
      if (!ok)
        break;
      if (!suppress) {
        if (isLong)
          *va_arg(ap, double*) = val;
        else
          *va_arg(ap, float*) = (float)val;
        assigned++;
      }
      continue;
    }
    int base = conv == 'o' ? 8 : (conv | 32) == 'x' || conv == 'p' ? 16
                             : conv == 'i'                         ? 0
                                                                   : 10;
    if (conv == 'p')
      size = sizeof(void*);
    else if (conv != 'd' && conv != 'i' && conv != 'u' && conv != 'o' && (conv | 32) != 'x') {
      in.unget(c);
      break;
    }
    bool neg = false, any = false;
    if (c == '+' || c == '-') {
      neg = c == '-';
      c = --rem ? in.get() : EOF;
    }
    if ((base == 0 || base == 16) && c == '0') {
      any = true;
      if (--rem) {
        int c2 = in.get();
        if ((c2 | 32) == 'x') {
          base = 16;
          c = --rem ? in.get() : EOF;
        } else {
          if (base == 0)
            base = 8;
          c = c2;
        }
      } else
        c = EOF;
    } else if (base == 0)
      base = 10;
    u64 v = 0;
    while (c != EOF) {
      int d = digitOf((char)c);
      if (d >= base) {
        in.unget(c);
        break;
      }
      v = v * (u32)base + (u32)d;
      any = true;
      c = --rem ? in.get() : EOF;
    }
    if (!any)
      break;
    if (neg)
      v = 0 - v;
    if (!suppress) {
      storeInt(size, v);
      assigned++;
    }
  }
  return assigned;
}

extern "C" {

double strtod(const char* s, char** end) { return parseFloat(s, end, 53, -1074, 1024); }
float strtof(const char* s, char** end) { return (float)parseFloat(s, end, 24, -149, 128); }
long strtol(const char* s, char** end, int base) { return (long)parseInt(s, end, base, (unsigned long)-1 >> 1, true); }
unsigned long strtoul(const char* s, char** end, int base) { return (unsigned long)parseInt(s, end, base, (unsigned long)-1, false); }
long long strtoll(const char* s, char** end, int base) { return (long long)parseInt(s, end, base, (u64)-1 >> 1, true); }
unsigned long long strtoull(const char* s, char** end, int base) { return parseInt(s, end, base, (u64)-1, false); }

int vsnprintf(char* p, size_t n, const char* fmt, va_list ap) {
  Out o{p, n ? n - 1 : 0, 0, nullptr};
  format(o, fmt, ap);
  if (n)
    p[o.n < n ? o.n : n - 1] = 0;
  return (int)o.n;
}

int vfprintf(FILE* f, const char* fmt, va_list ap) {
  char buf[512];
  Out o{buf, sizeof buf, 0, f};
  format(o, fmt, ap);
  fwrite(buf, 1, o.n, f);
  return (int)(o.total + o.n);
}

int vfscanf(FILE* f, const char* fmt, va_list ap) {
  In in{f, nullptr, 0};
  return scan(in, fmt, ap);
}

int vsscanf(const char* s, const char* fmt, va_list ap) {
  In in{nullptr, s, 0};
  return scan(in, fmt, ap);
}

int snprintf(char* p, size_t n, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int r = vsnprintf(p, n, fmt, ap);
  va_end(ap);
  return r;
}
int fprintf(FILE* f, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int r = vfprintf(f, fmt, ap);
  va_end(ap);
  return r;
}
int printf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int r = vfprintf(stdout, fmt, ap);
  va_end(ap);
  return r;
}
int fscanf(FILE* f, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int r = vfscanf(f, fmt, ap);
  va_end(ap);
  return r;
}
int sscanf(const char* s, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int r = vsscanf(s, fmt, ap);
  va_end(ap);
  return r;
}
int scanf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int r = vfscanf(stdin, fmt, ap);
  va_end(ap);
  return r;
}

}  // extern "C"
