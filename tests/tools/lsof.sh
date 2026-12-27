#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
exec 7>"$d/file"
absolute=$(cd "$d" && pwd -P)
ln -sf file "$d/link"
"$PROG" -p $$ "$absolute/file" | grep -q " 7 $absolute/file"
"$PROG" -p $$ "$d/./file" | grep -q " 7 $absolute/file$"
"$PROG" -p $$ "$d/other" "$d/link" | grep -q " 7 $absolute/file$"
if "$PROG" -p $$ "$d/other" >/dev/null; then exit 1; fi
exec 7>&-
echo ok
