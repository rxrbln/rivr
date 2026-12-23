/* rivr - the variable arguments of Microsoft's C runtime headers, in place of
   the compiler's own header of this name
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _INC_VADEFS
#define _INC_VADEFS
#include <stddef.h>
#include <stdarg.h>
#include <intrin.h>
#define _UINTPTR_T_DEFINED
typedef __UINTPTR_TYPE__ uintptr_t;
#define __crt_va_start(ap, last) __builtin_va_start(ap, last)
#define __crt_va_arg(ap, T) __builtin_va_arg(ap, T)
#define __crt_va_end(ap) __builtin_va_end(ap)
#endif
