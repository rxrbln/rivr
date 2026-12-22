# runs trap.c: the signal is SIGILL or SIGTRAP, by the target
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
{ $PROG; code=$?; } 2> /dev/null
[ $code = 0 ] || echo stopped
