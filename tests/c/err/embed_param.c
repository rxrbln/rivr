// error: unknown #embed parameter 'other::p'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
char a[] = {
#embed "embed_param.c" other::p(1)
};
