#!/bin/sh
# rivr - the cases of tests/tools/chown.rv (PROG=chown tests/tools/chown.sh DIR > tests/tools/chown.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d/tree/sub" || exit 1
: > "$d/f"
: > "$d/tree/sub/a"
ln -s f "$d/sym"
uid=$(id -u)
gid=$(id -g)
uname=$(id -un)
gname=$(id -gn)
export LC_ALL=C

echo "== numeric uid:gid"
$PROG "$uid:$gid" "$d/f"
echo "-- exit $? same=$(test "$(stat -c %u:%g "$d/f")" = "$uid:$gid" && echo yes || echo no)"

echo "== numeric :gid"
$PROG ":$gid" "$d/f"
echo "-- exit $? same=$(test "$(stat -c %g "$d/f")" = "$gid" && echo yes || echo no)"

echo "== name user:group"
$PROG "$uname:$gname" "$d/f"
echo "-- exit $? same=$(test "$(stat -c %u:%g "$d/f")" = "$uid:$gid" && echo yes || echo no)"

echo "== -h symlink"
$PROG -h "$uid:$gid" "$d/sym"
echo "-- exit $? same=$(test "$(stat -c %u:%g "$d/sym")" = "$uid:$gid" && echo yes || echo no)"

echo "== -R recursive"
$PROG -R "$uid:$gid" "$d/tree"
echo "-- exit $? same=$(test "$(stat -c %u:%g "$d/tree/sub/a")" = "$uid:$gid" && echo yes || echo no)"

echo "== missing file fails"
$PROG "$uid:$gid" "$d/nope" 2>/dev/null
echo "-- exit $?"

rm -rf "$d"
