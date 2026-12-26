// rivr - <sys/resource.h>: the stack's size is fixed when a program is linked
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
typedef unsigned long rlim_t;
struct rlimit {
  rlim_t rlim_cur, rlim_max;
};
#define RLIMIT_STACK 3
#define RLIM_INFINITY (~(rlim_t)0)
static inline int getrlimit(int, rlimit*) { return -1; }
static inline int setrlimit(int, const rlimit*) { return -1; }
