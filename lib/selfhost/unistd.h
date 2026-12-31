// rivr - <unistd.h>
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <sys/types.h>
#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4
#define _SC_PAGESIZE 30
extern "C" {
#ifdef RIVR_SELFHOST_LINUX
long syscall(long nr, ...);
int ftruncate(int fd, off_t n);
#endif
int close(int fd);
ssize_t read(int fd, void* p, size_t n);
ssize_t write(int fd, const void* p, size_t n);
int access(const char* path, int mode);
int unlink(const char* path);
char* getcwd(char* p, size_t n);
ssize_t readlink(const char* path, char* p, size_t n);
int isatty(int fd);
int getpid();
long sysconf(int name);
}
