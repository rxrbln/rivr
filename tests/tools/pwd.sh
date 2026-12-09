#!/bin/sh
# rivr - the cases of tests/tools/pwd.rv (PROG=/bin/pwd tests/tools/pwd.sh DIR > tests/tools/pwd.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d/real/sub" || exit 1
ln -s real "$d/sym"
abs=$(cd "$d" && /bin/pwd -P)
prog_abs=$(command -v "$PROG" 2>/dev/null || echo "$PROG")
case "$prog_abs" in
	/*) ;;
	*) prog_abs=$(/bin/pwd -P)/$prog_abs ;;
esac
export LC_ALL=C

echo "== default"
(cd "$abs/real/sub" && PWD="$abs/real/sub" "$prog_abs") | sed "s|$abs|DIR|g"
echo "-- exit $?"

echo "== -P via symlink"
(cd "$abs/sym/sub" && PWD="$abs/sym/sub" "$prog_abs" -P) | sed "s|$abs|DIR|g"
echo "-- exit $?"

echo "== -L via symlink"
(cd "$abs/sym/sub" && PWD="$abs/sym/sub" "$prog_abs" -L) | sed "s|$abs|DIR|g"
echo "-- exit $?"

echo "== -L invalid PWD falls back"
(cd "$abs/real/sub" && PWD="/nonexistent/path" "$prog_abs" -L) | sed "s|$abs|DIR|g"
echo "-- exit $?"

echo "== -L dotdot PWD falls back"
(cd "$abs/real/sub" && PWD="$abs/real/../real/sub" "$prog_abs" -L) | sed "s|$abs|DIR|g"
echo "-- exit $?"

rm -rf "$d"
