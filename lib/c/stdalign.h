/* rivr - C <stdalign.h> (C11 7.15)
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#ifndef _STDALIGN_H
#define _STDALIGN_H
#if __STDC_VERSION__ < 202311L && !defined(__cplusplus)
#define alignas _Alignas
#define alignof _Alignof
#endif
#define __alignas_is_defined 1
#define __alignof_is_defined 1
#endif
