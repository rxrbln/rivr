#!/bin/sh
# rivr - the cases of tests/tools/unzip.rv: runs the program ($PROG) on
# PKZIP archives in $1 (STORE and DEFLATE, multi-file, subdirectories) and
# verifies -l, -d, -p, -q, -o, -t, CRC-32 error detection and path traversal
# protection
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf $d
umask 022
mkdir -p $d/src/sub/deep || exit 1
chmod 755 $d/src $d/src/sub $d/src/sub/deep
export LC_ALL=C

printf 'hello unzip\n' > $d/src/hello.txt
chmod 644 $d/src/hello.txt
: > $d/src/empty
chmod 600 $d/src/empty
printf '#!/bin/sh\necho hi\n' > $d/src/sub/run.sh
chmod 755 $d/src/sub/run.sh
awk 'BEGIN { for (i = 0; i < 2000; i++) printf "line %04d: abcdefghij\n", i }' > $d/src/sub/deep/big.txt
chmod 644 $d/src/sub/deep/big.txt

(cd $d && /usr/bin/zip -rq deflate.zip src) || exit 1
(cd $d && /usr/bin/zip -0rq store.zip src) || exit 1

verify_tree() {
	root=$1
	(
		cd "$root" || exit 1
		find src | sort | while IFS= read -r p; do
			if [ -d "$p" ]; then
				printf 'D %s %s\n' "$p" "$(stat -c %a "$p")"
			elif [ -f "$p" ]; then
				printf 'F %s %s %s\n' "$p" "$(stat -c %a "$p")" "$(cksum < "$p")"
			fi
		done
	)
}

echo "== orig"
verify_tree $d

echo "== -l (names and lengths)"
$PROG -lq $d/deflate.zip | awk '{ print $1, $4 }' | sort
echo "-- exit $?"

echo "== -t deflate.zip"
$PROG -tq $d/deflate.zip
echo "-- exit $?"

echo "== -t store.zip"
$PROG -tq $d/store.zip
echo "-- exit $?"

echo "== extract deflate.zip -q -d"
$PROG -q -d $d/out_deflate $d/deflate.zip
echo "-- exit $?"
verify_tree $d/out_deflate

echo "== extract store.zip -q -d"
$PROG -q -d $d/out_store $d/store.zip
echo "-- exit $?"
verify_tree $d/out_store

echo "== -p single file to stdout"
$PROG -p $d/deflate.zip src/hello.txt
echo "-- exit $?"
$PROG -p $d/store.zip src/sub/run.sh | cksum
echo "-- exit $?"

echo "== -o overwrite behavior"
printf 'changed\n' > $d/out_deflate/src/hello.txt
$PROG -q -d $d/out_deflate $d/deflate.zip src/hello.txt
cat $d/out_deflate/src/hello.txt
$PROG -qo -d $d/out_deflate $d/deflate.zip src/hello.txt
cat $d/out_deflate/src/hello.txt

echo "== CRC corruption check"
sed 's/hello unzip/Xello unzip/' $d/store.zip > $d/corrupt.zip
$PROG -tq $d/corrupt.zip >/dev/null 2>&1
echo "-- test exit $?"
$PROG -qo -d $d/out_corrupt $d/corrupt.zip >/dev/null 2>&1
echo "-- extract exit $?"

echo "== path traversal protection"
sed 's|src/hello\.txt|../escape.txt|g' $d/store.zip > $d/evil.zip
mkdir -p $d/jail/sub
$PROG -qo -d $d/jail/sub $d/evil.zip >/dev/null 2>&1
echo "-- exit $?"
if [ -e $d/jail/escape.txt ]; then echo "ESCAPED"; else echo "safe"; fi

echo "== errors: invalid archive"
printf 'not a zip file' > $d/bad.zip
$PROG -l $d/bad.zip >/dev/null 2>&1
echo "-- exit $?"

echo "== errors: missing archive"
$PROG -l $d/no_such.zip >/dev/null 2>&1
echo "-- exit $?"

echo "== errors: bad flag"
$PROG -Z >/dev/null 2>&1
echo "-- exit $?"

rm -rf $d
