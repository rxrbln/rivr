// rivr - <mach-o/dyld.h> (Mac OS X)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdint.h>
#include <unistd.h>
static inline int _NSGetExecutablePath(char* p, uint32_t* n) {
  ssize_t r = readlink("/proc/self/exe", p, *n - 1);
  if (r < 0 || r == (ssize_t)*n - 1) {
    *n *= 2;
    return -1;
  }
  p[r] = 0;
  return 0;
}
