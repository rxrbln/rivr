#!/bin/sh
# rivr - the cases of tests/tools/find.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d/a/b" "$d/empty_dir" "$d/del" || exit 1
printf 'hello\n' > "$d/a/one.txt"
printf 'WORLD\n' > "$d/a/TWO.TXT"
: > "$d/a/empty.txt"
dd if=/dev/zero bs=2048 count=1 of="$d/a/b/big.bin" 2>/dev/null
ln -s one.txt "$d/a/link.txt"
printf 'rm1\n' > "$d/del/x.tmp"
printf 'rm2\n' > "$d/del/y.tmp"
printf 'keep\n' > "$d/del/z.txt"
export LC_ALL=C

echo "== default print with -maxdepth 1"
(cd "$d" && $PROG . -maxdepth 1 | sort)
echo "-- exit $?"

echo "== -mindepth 2 -type f"
(cd "$d" && $PROG . -mindepth 2 -type f | sort)
echo "-- exit $?"

echo "== -name and -iname"
(cd "$d" && $PROG a -name '*.txt' | sort)
echo "-- iname"
(cd "$d" && $PROG a -iname '*.txt' | sort)

echo "== -type l and -type d"
(cd "$d" && $PROG a -type l | sort)
(cd "$d" && $PROG . -type d | sort)

echo "== -type c, -type p and -type b"
$PROG /dev/null -type c
mkfifo "$d/fifo"
(cd "$d" && $PROG . -type p && $PROG . -type b)
rm "$d/fifo"

echo "== -empty"
(cd "$d" && $PROG . -empty | sort)

echo "== -size +1k and -size 0c"
(cd "$d" && $PROG . -type f -size +1k | sort)
(cd "$d" && $PROG . -type f -size 0c | sort)

echo "== boolean -o, -a, !, ( )"
(cd "$d" && $PROG a \( -name '*.txt' -o -name '*.bin' \) ! -name 'empty*' | sort)

echo "== -name in UTF-8"
mkdir "$d/u"
: > "$d/u/Größe"
: > "$d/u/日本.TXT"
(cd "$d" && $PROG u -name 'Gr?[ß-ü]e' && $PROG u -iname '??.t[w-y]t')

echo "== -print0"
(cd "$d" && $PROG a -maxdepth 1 -name '*.txt' -print0 | tr '\0' '\n' | sort)

echo "== -exec ... ;"
(cd "$d" && $PROG a -maxdepth 1 -type f -name '*.txt' -exec echo "got:{}" \; | sort)

echo "== -exec ... +"
(cd "$d" && $PROG a -maxdepth 1 -type f -name '*.txt' -exec printf '%s\n' {} + | sort)

echo "== -delete"
(cd "$d" && $PROG del -name '*.tmp' -delete)
echo "-- exit $?"
(cd "$d" && $PROG del | sort)

rm -rf "$d"
