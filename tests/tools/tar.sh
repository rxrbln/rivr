#!/bin/sh
# rivr - the cases of tests/tools/tar.rv: runs the program (the command words
# in $PROG) on directory trees in $1 and verifies round-trip interoperability
# with host /bin/tar (rivr -> GNU, GNU -> rivr, rivr -> rivr) for regular
# files, directories, symlinks, permissions, -C, -v and stdin/stdout pipes
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf $d
umask 022
mkdir -p $d/src/sub/deep || exit 1
chmod 755 $d/src $d/src/sub $d/src/sub/deep
export LC_ALL=C

printf 'hello world\n' > $d/src/hello.txt
chmod 644 $d/src/hello.txt
: > $d/src/empty
chmod 600 $d/src/empty
printf '#!/bin/sh\necho hi\n' > $d/src/sub/run.sh
chmod 755 $d/src/sub/run.sh
awk 'BEGIN { for (i = 0; i < 6000; i++) printf "line %04d: abcdefghij\n", i }' > $d/src/sub/deep/big.txt
chmod 644 $d/src/sub/deep/big.txt
ln -s hello.txt $d/src/link.txt
ln -s sub/run.sh $d/src/run-link

# verify a tree against $d/src (structure, types, permissions, symlink targets, contents)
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

echo "== create -cvf (sorted)"
$PROG -cvf $d/rivr.tar -C $d src | sort
echo "-- exit $?"

echo "== gnu -tf on rivr.tar"
/bin/tar -tf $d/rivr.tar | sort
echo "-- exit $?"

echo "== gnu -xf on rivr.tar"
mkdir -p $d/gnu_out
/bin/tar -xf $d/rivr.tar -C $d/gnu_out
echo "-- exit $?"
verify_tree $d/gnu_out

echo "== gnu -cf -> prog -tf and -xf"
/bin/tar --format=ustar -cf $d/gnu.tar -C $d src
$PROG -tf $d/gnu.tar | sort
echo "-- exit $?"
mkdir -p $d/rivr_from_gnu
$PROG -xf $d/gnu.tar -C $d/rivr_from_gnu
echo "-- exit $?"
verify_tree $d/rivr_from_gnu

echo "== prog -cf - | prog -xvf -"
mkdir -p $d/pipe_out
$PROG -cf - -C $d src | $PROG -xvf - -C $d/pipe_out | sort
echo "-- exit $?"
verify_tree $d/pipe_out

echo "== prog -tvf modes"
$PROG -tvf $d/rivr.tar | awk '{ print $1, ($NF == "->" ? "" : $NF) }' | sort
echo "-- exit $?"

echo "== --strip-components=1"
mkdir -p $d/strip1
$PROG -xf $d/rivr.tar --strip-components=1 -C $d/strip1
echo "-- exit $?"
(cd $d/strip1 && find . | sort)

echo "== --strip-components=2"
mkdir -p $d/strip2
$PROG -xf $d/rivr.tar --strip-components 2 -C $d/strip2
echo "-- exit $?"
(cd $d/strip2 && find . | sort)

echo "== errors: bad checksum"
cp $d/rivr.tar $d/bad.tar
printf 'XXXX' | dd of=$d/bad.tar bs=1 seek=148 count=4 conv=notrunc 2>/dev/null
$PROG -tf $d/bad.tar >/dev/null 2>&1
echo "-- exit $?"

echo "== errors: truncated"
head -c 100 $d/rivr.tar > $d/trunc.tar
$PROG -tf $d/trunc.tar >/dev/null 2>&1
echo "-- exit $?"

echo "== errors: missing archive"
$PROG -tf $d/no_such.tar >/dev/null 2>&1
echo "-- exit $?"

echo "== errors: missing input"
$PROG -cf $d/err.tar -C $d no_such_file >/dev/null 2>&1
echo "-- exit $?"

echo "== errors: bad flag"
$PROG -Z >/dev/null 2>&1
echo "-- exit $?"

rm -rf $d
