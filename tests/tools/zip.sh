#!/bin/sh
# rivr - the cases of tests/tools/zip.rv: runs the program ($PROG) on files
# and directory trees in $1 and verifies STORE (-0), DEFLATE (default), -r,
# -q, -j, archive updating, and interoperability with host /usr/bin/unzip
# (and rivr unzip when present)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf $d
umask 022
mkdir -p $d/src/sub/deep || exit 1
chmod 755 $d/src $d/src/sub $d/src/sub/deep
export LC_ALL=C

printf 'hello zip\n' > $d/src/hello.txt
chmod 644 $d/src/hello.txt
: > $d/src/empty
chmod 600 $d/src/empty
printf '#!/bin/sh\necho hi\n' > $d/src/sub/run.sh
chmod 755 $d/src/sub/run.sh
awk 'BEGIN { for (i = 0; i < 2000; i++) printf "line %04d: abcdefghij\n", i }' > $d/src/sub/deep/big.txt
chmod 644 $d/src/sub/deep/big.txt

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

PROG_ABS=$(cd "$(dirname "$PROG")" && pwd)/$(basename "$PROG")
UNZIP_BIN=$(dirname "$PROG_ABS")/unzip

echo "== orig"
verify_tree $d

echo "== zip -r (DEFLATE)"
(cd $d && $PROG_ABS -rq deflate.zip src)
echo "-- exit $?"
/usr/bin/unzip -tqq $d/deflate.zip
echo "-- host unzip -t exit $?"
/usr/bin/unzip -q -d $d/host_def $d/deflate.zip
verify_tree $d/host_def
if [ -x "$UNZIP_BIN" ]; then
	$UNZIP_BIN -tq $d/deflate.zip
	echo "-- rivr unzip -t exit $?"
	$UNZIP_BIN -q -d $d/rivr_def $d/deflate.zip
	verify_tree $d/rivr_def
fi

echo "== zip -0r (STORE)"
(cd $d && $PROG_ABS -0rq store.zip src)
echo "-- exit $?"
/usr/bin/unzip -tqq $d/store.zip
echo "-- host unzip -t exit $?"
/usr/bin/unzip -q -d $d/host_sto $d/store.zip
verify_tree $d/host_sto
if [ -x "$UNZIP_BIN" ]; then
	$UNZIP_BIN -tq $d/store.zip
	echo "-- rivr unzip -t exit $?"
	$UNZIP_BIN -q -d $d/rivr_sto $d/store.zip
	verify_tree $d/rivr_sto
fi

echo "== zip -j (junk paths)"
$PROG_ABS -jq $d/junk.zip $d/src/hello.txt $d/src/sub/run.sh
echo "-- exit $?"
/usr/bin/unzip -Z1 $d/junk.zip | sort
/usr/bin/unzip -p $d/junk.zip hello.txt

echo "== zip update existing archive"
printf 'updated hello\n' > $d/src/hello.txt
printf 'extra file\n' > $d/src/extra.txt
(cd $d && $PROG_ABS -q deflate.zip src/hello.txt src/extra.txt)
echo "-- exit $?"
/usr/bin/unzip -tqq $d/deflate.zip
echo "-- host unzip -t exit $?"
/usr/bin/unzip -p $d/deflate.zip src/hello.txt
/usr/bin/unzip -p $d/deflate.zip src/extra.txt

echo "== errors: missing input"
$PROG_ABS -q $d/err.zip $d/no_such_file >/dev/null 2>&1
echo "-- exit $?"

echo "== errors: missing operands"
$PROG_ABS $d/only_arc.zip >/dev/null 2>&1
echo "-- exit $?"

echo "== errors: bad flag"
$PROG_ABS -Z >/dev/null 2>&1
echo "-- exit $?"

rm -rf $d
