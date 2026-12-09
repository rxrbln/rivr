#!/bin/sh
# rivr - the cases of tests/tools/chgrp.rv (PROG=chgrp tests/tools/chgrp.sh DIR > tests/tools/chgrp.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d/tree/sub" || exit 1
: > "$d/f"
: > "$d/tree/sub/a"
ln -s f "$d/sym"
gid=$(id -g)
gname=$(id -gn)
export LC_ALL=C

echo "== numeric gid"
$PROG "$gid" "$d/f"
echo "-- exit $? same=$(test "$(stat -c %g "$d/f")" = "$gid" && echo yes || echo no)"

echo "== group name"
$PROG "$gname" "$d/f"
echo "-- exit $? same=$(test "$(stat -c %g "$d/f")" = "$gid" && echo yes || echo no)"

echo "== -h symlink"
$PROG -h "$gid" "$d/sym"
echo "-- exit $? same=$(test "$(stat -c %g "$d/sym")" = "$gid" && echo yes || echo no)"

echo "== -R recursive"
$PROG -R "$gid" "$d/tree"
echo "-- exit $? same=$(test "$(stat -c %g "$d/tree/sub/a")" = "$gid" && echo yes || echo no)"

echo "== missing file fails"
$PROG "$gid" "$d/nope" 2>/dev/null
echo "-- exit $?"

rm -rf "$d"
