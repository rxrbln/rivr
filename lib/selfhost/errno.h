// rivr - <errno.h>
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#ifdef RIVR_SELFHOST_LINUX
extern "C" int* __errno_location();
#define errno (*__errno_location())
#define ENOMEM 12
#else
extern "C" int errno;
#endif
#define ENOENT 2
#define EINTR 4
#define EEXIST 17
#define EINVAL 22
#define ERANGE 34
#define ENAMETOOLONG 36
#define ENOSYS 38
