#!/bin/sh
# rivr - test driver for tests/tools/sftp-server.rv: raw messages, then OpenSSH's sftp on it
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d/r/dir" || exit 1
export LC_ALL=C TZ=UTC
d=$(cd "$d" && pwd)
cd "$d/r" || exit 1

hex() { od -An -v -tx1 | tr -d ' \n'; echo; }

init='\0\0\0\5\1\0\0\0\3'
echo "== version, then an unknown request, a truncated one and a bad handle"
printf "$init"'\0\0\0\5\143\0\0\0\1''\0\0\0\7\21\0\0\0\2\0\1''\0\0\0\15\4\0\0\0\3\0\0\0\4\0\0\0\11' | $PROG | hex
echo "== a message in pieces"
{
	printf '\0\0'
	sleep 0.05
	printf '\0\5\1\0\0'
	sleep 0.05
	printf '\0\3\0\0\0\12\20\0\0\0\7\0\0\0\1'
	sleep 0.05
	printf /
} | $PROG | tail -c 27 | hex
echo "== no version first, bad lengths, an incomplete message"
for m in '\0\0\0\5\4\0\0\0\1' '\0\0\0\0' '\377\377\377\377' "$init"'\0\0\0\11\4'; do
	printf "$m" | $PROG > /dev/null 2>&1
	echo "-- exit $?"
done
echo "== a string longer than its message"
printf "$init"'\0\0\0\11\21\0\0\0\2\377\377\377\377' | $PROG | tail -c 32 | hex

# a file with an offset beyond 32 bits: OPEN (read, write, create), WRITE and READ at 5 GiB, FSTAT
echo "== 64-bit offsets"
printf "$init"'\0\0\0\24\3\0\0\0\1\0\0\0\3big\0\0\0\13\0\0\0\0''\0\0\0\34\6\0\0\0\2\0\0\0\4\0\0\0\0\0\0\0\1\100\0\0\0\0\0\0\3abc''\0\0\0\31\5\0\0\0\3\0\0\0\4\0\0\0\0\0\0\0\1\100\0\0\0\0\0\0\100''\0\0\0\15\4\0\0\0\4\0\0\0\4\0\0\0\0' | $PROG | tail -c 71 | hex
stat -c %s big
rm -f big

# OpenSSH's client says only what is wrong.
if ssh -V 2>&1 | grep -q OpenSSH; then
	run() { sftp -q -b - -D "$PROG" > "$d/out" 2>&1; }
	fails() { printf '%s\n' "$1" | run && echo "no error: $1"; grep -q "$2" "$d/out" || { echo "$1:"; cat "$d/out"; }; }
	check() { "$@" || { echo "failed: $*"; cat "$d/out"; }; }

	printf 'data\0\377\n' > small
	head -c 3000000 /dev/urandom > large
	chmod 640 small
	touch -d '2020-02-03 04:05:06' small
	run <<-END || cat "$d/out"
		get large back
		put back again
		get -p small small2
		mkdir new
		put -p small new/s
		rename new/s new/t
		symlink t new/link
	END
	check cmp large again
	check cmp small small2
	check cmp small new/t
	check [ "$(stat -c '%a %Y' small2 new/t | uniq)" = '640 1580702706' ]
	check [ "$(readlink new/link)" = t ]

	i=0
	while [ $i -lt 1500 ]; do
		: > dir/file-with-a-name-$i
		i=$((i + 1))
	done
	echo 'ls -1 dir' | run
	check [ "$(grep -c '^dir/file' "$d/out")" = 1500 ]
	fails 'get missing' 'not found'
	fails 'rm missing' 'No such file'
	for c in 'rm new' 'rmdir new' 'mkdir new'; do fails "$c" Failure; done
	# version 3 does not replace files
	fails 'rename -l new/t small2' Failure
	printf 'rename new/t small2\nrm new/link\nrmdir new\n' | run
	check [ ! -e new ]
fi
rm -rf "$d"
