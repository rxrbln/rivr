#!/bin/sh
# rivr - the cases of tests/tools/gzip.rv: runs the program (the command words
# in $PROG) on inputs written into the directory $1 and prints each case's exit
# status, messages and the checksums of its output decompressed (by the system
# gzip and by the program for compression), never the compressed bytes;
# tests/tools/gzip.expect is this output of the program, which GNU gzip 1.15's
# matches but for the cases marked "(GNU: ...)"
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

: > $d/empty
printf 'x' > $d/one
awk 'BEGIN { for (i = 0; i < 40000; i++) printf "%d %s line %d of the test, %x\n", i,
	(i % 7 ? "alpha" : "beta"), i * i % 1009, i * 40503 % 65536 }' > $d/text
# structured bytes, then (an LCG's top bytes) incompressible ones
awk 'BEGIN { for (i = 0; i < 70000; i++) printf "%c%c", i % 251, (i * i) % 256 }' > $d/bin
awk 'BEGIN { x = 1; for (i = 0; i < 100000; i++) { x = (x * 69069 + 1) % 4294967296;
	printf "%c", int(x / 16777216) } }' > $d/rnd
head -c 300000 /dev/zero > $d/zeros
awk 'BEGIN { for (i = 0; i < 50000; i++) printf "ab" }' > $d/ab
cat $d/text $d/rnd $d/bin $d/zeros > $d/big
for l in 1 6 9; do gzip -$l -c $d/text > $d/t$l.gz; done
gzip -c $d/bin > $d/bin.gz
gzip -c < $d/rnd > $d/rnd.gz

# a member of bytes (octal escapes): the header $1, the deflate data $2 of
# "aaaa" and its trailer
H='\037\213\010\000\0\0\0\0\0\003'
AAAA='\113\004\002\000'
trailer() { printf "$1" | gzip -c | tail -c 8 | od -An -to1 | awk '{ for (i = 1; i <= NF; i++) printf "\\%s", $i }'; }
member() { printf "$1$2$(trailer aaaa)"; }
member "$H" "$AAAA" > $d/aaaa.gz
# FEXTRA, FNAME, FCOMMENT and FHCRC (the header's CRC-32, low 16 bits)
X='\037\213\010\036\0\0\0\0\0\003\003\000xyzname\000comment\000'
member "$X$(trailer "$X" | cut -c1-8)" "$AAAA" > $d/flags.gz
member "$X\000\000" "$AAAA" > $d/hcrc.gz
cat $d/t6.gz $d/aaaa.gz $d/t1.gz > $d/cat.gz
{ cat $d/t6.gz; printf '\0\0\0\0'; } > $d/zeros.gz
{ cat $d/aaaa.gz; printf 'junk'; } > $d/junk.gz
{ cat $d/aaaa.gz; printf '\037'; } > $d/part.gz
head -c 1000 $d/t6.gz > $d/trunc.gz
head -c 15 $d/aaaa.gz > $d/trunc2.gz
# the CRC or the length changed
printf "$H$AAAA"'\0\0\0\0\004\0\0\0' > $d/crc.gz
printf "$H$AAAA$(trailer aaaa | cut -c1-16)"'\005\0\0\0' > $d/len.gz
member "$H" '\007' > $d/btype.gz
# a fixed block: a, then a match of 3 at distance 2
member "$H" '\113\004\102\000' > $d/far.gz
# a dynamic block whose code length code is incomplete (4 codes of 7 bits)
member "$H" '\005\000\376\037' > $d/lens.gz
member "$H" '\001\005\000\000\000' > $d/nlen.gz
member '\037\213\011\000\0\0\0\0\0\003' "$AAAA" > $d/method.gz
member '\037\213\010\100\0\0\0\0\0\003' "$AAAA" > $d/rsv.gz
mkdir -p $d/dir

# the input file, then the arguments (@name: the file name in $d); the
# output into $d/out, or into the file $to
run() {
	in=$1
	shift
	printf '== %s <%s\n' "$*" "$in"
	n=$#
	for a; do
		case $a in @*) a=$d/${a#@} ;; esac
		set -- "$@" "$a"
	done
	shift $n
	: > $d/out
	$PROG "$@" < $d/$in > ${to:-$d/out} 2> $d/err
	echo "-- exit $?"
}
errs() { sed "s|$d/||; s|^[^ :]*gzip:|gzip:|; /^$/d; s/^/E: /" $d/err; }
# decompressed output
case_() { run "$@"; cksum < $d/out; errs; }
# compressed output, decompressed by the system gzip and by the program
case_z() {
	run "$@"
	errs
	mv $d/out $d/z
	gzip -dc < $d/z | cksum
	$PROG -dc < $d/z | cksum
}
case_name() { run "$@"; gzip -lN < $d/out | awk 'NR > 1 { print $4 }'; }

for f in empty one text bin rnd zeros ab big; do
	echo "# $f: $(cksum < $d/$f)"
done
for f in empty one text bin rnd zeros ab big; do
	case_z $f -c
done
case_z text -c @text
case_z empty -c @one - @bin
case_z one --stdout @empty @text @one
case_name empty -c @text
case_name text -c
case_name empty -c @dir/../text

for f in t1 t6 t9 bin rnd aaaa flags cat zeros; do
	case_ $f.gz -dc
done
case_ t9.gz -d -c @t1.gz - @aaaa.gz
case_ empty --decompress --stdout @cat.gz

# errors
case_ empty -dc
case_ text -dc
case_ trunc.gz -dc
case_ trunc2.gz -dc
# (GNU: ends at the end of trunc.gz)
case_ empty -dc @trunc.gz @t1.gz
case_ crc.gz -dc
case_ len.gz -dc
case_ btype.gz -dc
# (GNU: writes no "a" before the error)
case_ far.gz -dc
case_ lens.gz -dc
case_ nlen.gz -dc
case_ method.gz -dc
# (GNU: "gzip: stdin has flags 0x40 -- not supported")
case_ rsv.gz -dc
case_ hcrc.gz -dc
case_ junk.gz -dc
case_ part.gz -dc
case_ empty -dc @junk.gz @t1.gz
# (GNU: "missing.gz: No such file or directory")
case_ empty -dc @t1.gz @missing
case_z empty -c @missing @one
# (GNU: "dir is a directory -- ignored", exit status 2)
case_ empty -c @dir
# (GNU: compresses one into one.gz)
case_ empty @one
# (GNU: "Try `gzip --help' ...")
case_ empty -x

echo "== -k / -f / -d in-place"
printf 'hello gzip file\n' > $d/kf
$PROG -k $d/kf
echo "-- -k exit $? orig=$(test -f $d/kf && echo yes) gz=$(test -f $d/kf.gz && echo yes)"
$PROG -k $d/kf 2>/dev/null
echo "-- existing without -f exit $?"
$PROG -kf $d/kf
echo "-- -kf exit $?"
rm -f $d/kf
$PROG -d $d/kf.gz
echo "-- -d exit $? orig=$(test -f $d/kf && echo yes) gz=$(test -f $d/kf.gz && echo yes) content=$(cat $d/kf)"

echo "== -t"
$PROG -t $d/t6.gz
echo "-- -t valid exit $?"
$PROG -t $d/crc.gz 2>/dev/null
echo "-- -t crc exit $?"
$PROG -t $d/trunc.gz 2>/dev/null
echo "-- -t trunc exit $?"

echo "== -l"
$PROG -l $d/aaaa.gz | sed "s|$d/|DIR/|g"
echo "-- -l exit $?"

echo "== -1 and -9"
case_z text -1 -c
case_z text -9 -c

to=/dev/full
case_ text -c
case_ t6.gz -dc
rm -rf $d
