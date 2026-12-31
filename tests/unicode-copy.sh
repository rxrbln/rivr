#!/bin/sh
# rivr - lib/unicode is a copy, byte for byte, of krnl's Unicode library: compares them, or takes the files again
# usage: tests/unicode-copy.sh KRNL [update]
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

from=${1:?usage: tests/unicode-copy.sh KRNL [update]}/lib/unicode
to=$(dirname "$0")/../lib/unicode
[ -f "$from/utf8.h" ] || { echo "no $from/utf8.h"; exit 1; }
if [ "$2" = update ]; then
	mkdir -p "$to/data" && cp "$from"/*.h "$to/" && cp "$from"/data/* "$to/data/" || exit 1
	git -C "$1" log -1 --format="lib/unicode of krnl %H" -- lib/unicode > "$to.commit" || exit 1
fi
# (names files too that the original does not have any more)
diff -r "$from" "$to" && echo "lib/unicode: the same as $from"
