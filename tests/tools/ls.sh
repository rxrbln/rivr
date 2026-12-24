#!/bin/sh
# rivr - the cases of tests/tools/ls.rv (PROG=ls tests/tools/ls.sh DIR > tests/tools/ls.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
umask 022
mkdir -p "$d/dir/sub" || exit 1
printf 'nested\n' > "$d/dir/sub/leaf"
printf 'small' > "$d/dir/beta"
printf '0123456789abcdef0123456789abcdef' > "$d/dir/alpha"
printf '#!/bin/sh\n' > "$d/dir/run"
printf 'secret' > "$d/dir/.hidden"
chmod 644 "$d/dir/alpha" "$d/dir/beta" "$d/dir/.hidden" "$d/dir/sub/leaf"
chmod 755 "$d/dir/run" "$d/dir/sub"
ln -s beta "$d/dir/link"
touch -d @1700000100 "$d/dir/alpha"
touch -d @1700000300 "$d/dir/beta"
touch -d @1700000200 "$d/dir/run"
touch -d @1700000060 "$d/dir/sub/leaf"
touch -d @1700000050 "$d/dir/sub"
touch -d @1700000000 "$d/dir/.hidden"
touch -h -d @1700000250 "$d/dir/link"
export LC_ALL=C TZ=UTC

echo "== default"
$PROG "$d/dir"

# Give stdout a real terminal and normalize tabs and padding for GNU ls.
export PROG
export LS_DIR="$d/dir"
echo "== terminal columns"
for cols in 12 80; do
    LS_COLS=$cols script -qec 'stty cols "$LS_COLS" -onlcr; $PROG "$LS_DIR"' /dev/null </dev/null | awk '{$1=$1; print}'
done
echo "== terminal -1"
script -qec 'stty cols 80 -onlcr; $PROG -1 "$LS_DIR"' /dev/null </dev/null

echo "== -a"
$PROG -a "$d/dir"

echo "== -A"
$PROG -A "$d/dir"

echo "== -1 -r"
$PROG -1 -r "$d/dir"

echo "== -S (by size)"
$PROG -S "$d/dir/alpha" "$d/dir/beta" "$d/dir/run" | sed "s|$d|DIR|g"

echo "== -t (by mtime)"
$PROG -t "$d/dir"

echo "== -F (classify)"
$PROG -F "$d/dir"

echo "== -d"
$PROG -d "$d/dir" | sed "s|$d|DIR|g"

echo "== -l files"
$PROG -l "$d/dir/alpha" "$d/dir/beta" "$d/dir/run" "$d/dir/link" |
	awk -v ids="$(stat -c '%U %G %u %g' "$d/dir/alpha")" '
		BEGIN {
			split(ids, a)
			user = a[1] == "UNKNOWN" ? a[3] : a[1]
			group = a[2] == "UNKNOWN" ? a[4] : a[2]
		}
		$3 == user && $4 == group { sub(/^[^ ]+ [^ ]+ [^ ]+ [^ ]+/, $1 " " $2 " USER GROUP") }
		{ print }' | sed "s|$d|DIR|g"

echo "== -lh"
dd if=/dev/zero of="$d/big" bs=1024 count=2 2>/dev/null
chmod 644 "$d/big"
touch -d @1700000100 "$d/big"
$PROG -lh "$d/dir/beta" "$d/big" | awk '{print $1, $5, $9}' | sed "s|$d|DIR|g"

echo "== -R"
$PROG -R "$d/dir" | sed "s|$d|DIR|g"

echo "== -i"
ino_a=$(stat -c %i "$d/dir/alpha")
$PROG -i "$d/dir/alpha" | sed "s|$ino_a|INO|; s|$d|DIR|g"
$PROG -li "$d/dir/alpha" | awk '{print $1, $2, $10}' | sed "s|$ino_a|INO|; s|$d|DIR|g"

echo "== --color=always"
ESC=$(printf '\033')
$PROG --color=always "$d/dir" | sed "s|${ESC}|<ESC>|g"

echo "== --color (bare -> always)"
$PROG --color "$d/dir" | sed "s|${ESC}|<ESC>|g"

echo "== --color=auto (non-tty)"
$PROG --color=auto "$d/dir" | sed "s|${ESC}|<ESC>|g"

echo "== --color=never"
$PROG --color=never "$d/dir" | sed "s|${ESC}|<ESC>|g"

echo "== missing fails"
$PROG "$d/nope" 2>/dev/null
echo "-- exit $?"

echo "== -l setuid, setgid, sticky"
mkdir "$d/sp" "$d/sp/tmp"
: > "$d/sp/suid"
: > "$d/sp/sgid"
chmod 4754 "$d/sp/suid"
chmod 2644 "$d/sp/sgid"
chmod 1777 "$d/sp/tmp"
$PROG -l "$d/sp" | awk 'NF > 2 {print $1, $NF}'

echo "== columns of UTF-8 names"
mkdir "$d/u"
: > "$d/u/Größe"
: > "$d/u/日本"
: > "$d/u/abcd"
: > "$d/u/efghij"
LS_DIR="$d/u" script -qec 'stty cols 18 -onlcr; $PROG "$LS_DIR"' /dev/null </dev/null

rm -rf "$d"
