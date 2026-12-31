// rivr - <sys/resource.h>: the stack's size is fixed when a program starts
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
typedef unsigned long rlim_t;
struct rlimit {
  rlim_t rlim_cur, rlim_max;
};
#define RLIMIT_STACK 3
#define RLIM_INFINITY (~(rlim_t)0)
extern "C" int getrlimit(int what, rlimit* r);
#ifdef RIVR_SELFHOST_LINUX
extern "C" int setrlimit(int what, const rlimit* r);
#else
static inline int setrlimit(int, const rlimit*) { return -1; }
#endif
