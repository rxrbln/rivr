// rivr - <sys/mman.h>
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <sys/types.h>
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#ifdef RIVR_SELFHOST_LINUX
#define MAP_SHARED 1
#define MAP_FIXED_NOREPLACE 0x100000
#endif
#define MAP_PRIVATE 2
#define MAP_ANONYMOUS 0x20
#define MAP_FAILED ((void*)-1)
extern "C" {
void* mmap(void* at, size_t n, int prot, int flags, int fd, off_t off);
int munmap(void* p, size_t n);
int mprotect(void* p, size_t n, int prot);
}
