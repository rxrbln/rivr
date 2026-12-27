#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
[ "$("$PROG")" = "$(id -Gn)" ] && echo current
[ "$("$PROG" root)" = "root : $(id -Gn root)" ] && echo named
"$PROG" no_such_user_zzz >/dev/null 2>&1
echo "missing $?"
