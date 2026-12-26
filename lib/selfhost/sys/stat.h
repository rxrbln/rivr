// rivr - <sys/stat.h>
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <sys/types.h>
struct stat {
  unsigned long long st_dev, st_ino;
  mode_t st_mode;
  off_t st_size;
};
#define S_ISDIR(m) (((m) & 0170000) == 0040000)
#define S_ISREG(m) (((m) & 0170000) == 0100000)
extern "C" {
int stat(const char* path, struct stat* st);
int fchmod(int fd, mode_t mode);
}
