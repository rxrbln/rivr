#!/bin/sh
# rivr - the cases of tests/tools/rmdir.rv (PROG=rmdir tests/tools/rmdir.sh DIR > tests/tools/rmdir.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d/a" "$d/b" "$d/c" "$d/nonempty" "$d/p/q/r" || exit 1
: > "$d/nonempty/f"
prog_abs=$(command -v "$PROG" 2>/dev/null || echo "$PROG")
case "$prog_abs" in
	/*) ;;
	*) prog_abs=$(/bin/pwd -P)/$prog_abs ;;
esac
export LC_ALL=C

echo "== single and multiple"
$PROG "$d/a" "$d/b" "$d/c"
echo "-- exit $? a=$(test -e "$d/a" && echo yes || echo no) c=$(test -e "$d/c" && echo yes || echo no)"

echo "== nonempty fails"
$PROG "$d/nonempty" 2>/dev/null
echo "-- exit $? exists=$(test -d "$d/nonempty" && echo yes || echo no)"

echo "== text of the error"
(cd "$d" && "$prog_abs" nonempty nonempty/f 2>&1) | sed 's,^.*rmdir: ,rmdir: ,'
echo "-- file=$(test -f "$d/nonempty/f" && echo yes || echo no)"

echo "== missing fails"
$PROG "$d/nope" 2>/dev/null
echo "-- exit $?"

echo "== -p parents"
(cd "$d" && "$prog_abs" -p p/q/r)
echo "-- exit $? p=$(test -e "$d/p" && echo yes || echo no)"

rm -rf "$d"
