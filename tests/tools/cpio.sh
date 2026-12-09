#!/bin/sh
# rivr - the cases of tests/tools/cpio.rv: runs the program ($PROG) on a
# directory tree in $1 and verifies SVR4 newc (070701) and POSIX odc (070707)
# create, list, extract, -d, -v, -u, -H, -F, -D, symlinks, permissions and
# interoperability with host /bin/cpio
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf $d
umask 022
mkdir -p $d/src/sub/deep || exit 1
chmod 755 $d/src $d/src/sub $d/src/sub/deep
export LC_ALL=C

printf 'hello cpio\n' > $d/src/hello.txt
chmod 644 $d/src/hello.txt
: > $d/src/empty
chmod 600 $d/src/empty
printf '#!/bin/sh\necho hi\n' > $d/src/sub/run.sh
chmod 755 $d/src/sub/run.sh
awk 'BEGIN { for (i = 0; i < 2000; i++) printf "line %04d: abcdefghij\n", i }' > $d/src/sub/deep/big.txt
chmod 644 $d/src/sub/deep/big.txt
ln -s hello.txt $d/src/link.txt
ln -s sub/run.sh $d/src/run-link

(cd $d && find src | sort) > $d/list

verify_tree() {
	root=$1
	(
		cd "$root" || exit 1
		find src | sort | while IFS= read -r p; do
			if [ -L "$p" ]; then
				printf 'L %s -> %s\n' "$p" "$(readlink "$p")"
			elif [ -d "$p" ]; then
				printf 'D %s %s\n' "$p" "$(stat -c %a "$p")"
			elif [ -f "$p" ]; then
				printf 'F %s %s %s\n' "$p" "$(stat -c %a "$p")" "$(cksum < "$p")"
			fi
		done
	)
}

echo "== orig"
verify_tree $d

echo "== create newc -ov -H newc -F -D"
$PROG -ov -H newc -F $d/rivr.newc -D $d < $d/list 2>&1
echo "-- exit $?"

echo "== prog -t on newc"
$PROG -t -F $d/rivr.newc
echo "-- exit $?"

echo "== gnu -t on rivr.newc"
/bin/cpio -t --quiet -F $d/rivr.newc
echo "-- exit $?"

echo "== gnu -id on rivr.newc"
mkdir -p $d/gnu_newc
/bin/cpio -id --quiet -F $d/rivr.newc -D $d/gnu_newc
echo "-- exit $?"
verify_tree $d/gnu_newc

echo "== gnu newc -> prog -id"
/bin/cpio -o -H newc --quiet -F $d/gnu.newc -D $d < $d/list
mkdir -p $d/prog_newc
$PROG -id -F $d/gnu.newc -D $d/prog_newc
echo "-- exit $?"
verify_tree $d/prog_newc

echo "== create odc -o -H odc -F -D"
$PROG -o -H odc -F $d/rivr.odc -D $d < $d/list
echo "-- exit $?"

echo "== gnu -id on rivr.odc"
mkdir -p $d/gnu_odc
/bin/cpio -id --quiet -F $d/rivr.odc -D $d/gnu_odc
echo "-- exit $?"
verify_tree $d/gnu_odc

echo "== gnu odc -> prog -id"
/bin/cpio -o -H odc --quiet -F $d/gnu.odc -D $d < $d/list
mkdir -p $d/prog_odc
$PROG -id -F $d/gnu.odc -D $d/prog_odc
echo "-- exit $?"
verify_tree $d/prog_odc

echo "== pipe -o | -idv"
mkdir -p $d/pipe_out
$PROG -o -D $d < $d/list | $PROG -idv -D $d/pipe_out 2>&1
echo "-- exit $?"
verify_tree $d/pipe_out

echo "== -u overwrite"
printf 'modified\n' > $d/pipe_out/src/hello.txt
$PROG -id -F $d/rivr.newc -D $d/pipe_out
cat $d/pipe_out/src/hello.txt
$PROG -idu -F $d/rivr.newc -D $d/pipe_out
cat $d/pipe_out/src/hello.txt

echo "== errors: bad magic"
printf '000000badheader' > $d/bad.cpio
$PROG -t -F $d/bad.cpio >/dev/null 2>&1
echo "-- exit $?"

echo "== errors: truncated"
head -c 50 $d/rivr.newc > $d/trunc.cpio
$PROG -t -F $d/trunc.cpio >/dev/null 2>&1
echo "-- exit $?"

echo "== errors: missing archive"
$PROG -t -F $d/no_such.cpio >/dev/null 2>&1
echo "-- exit $?"

echo "== errors: bad format"
$PROG -o -H bogus >/dev/null 2>&1
echo "-- exit $?"

echo "== errors: bad flag"
$PROG -Z >/dev/null 2>&1
echo "-- exit $?"

rm -rf $d
