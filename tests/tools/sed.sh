#!/bin/sh
# rivr - the cases of tests/tools/sed.rv: runs the program (the command words
# in $PROG) on inputs written into the directory $1 and prints each case's
# output, messages and exit status; tests/tools/sed.expect is this output of
# GNU sed (PROG=sed tests/tools/sed.sh DIR > tests/tools/sed.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"
# the cases run in $d: a relative program path from here
case $PROG in
/*) ;;
*/*) PROG=$PWD/$PROG ;;
esac

printf 'one foo\ntwo bar\nthree foo bar\nfour\nfive foo\n' > $d/text
printf 'a\nb' > $d/nonl
printf 'x=1;y=22\n(ab)(cd)\naaa bbb aaa\nTab\there\\back\001\n' > $d/misc
printf 's/foo/FOO/\n# a comment\n/two/{\n  s/bar/BAR/p\n}\n' > $d/script
printf 'p\nk\n' > $d/badscript
printf 'inserted\n' > $d/rfile
: > $d/empty
# a line of more than the read buffer (64 KB)
awk 'BEGIN { for (i = 0; i < 9000; i++) printf "word%d ", i; print ""; print "end" }' > $d/long

# the input file, then the arguments (in $d)
run() {
	in=$1
	shift
	printf '== %s <%s\n' "$*" "$in"
	(cd $d && $PROG "$@" < $in > out 2> err)
	echo "-- exit $?"
}
case_() { run "$@"; cat $d/out; sed 's/^/E: /' $d/err; }
case_sum() { run "$@"; cksum < $d/out; sed 's/^/E: /' $d/err; }

case_ text 's/foo/FOO/'
case_ text 's/o/0/g'
case_ text 's/o/0/2'
case_ text 's/o/0/2g'
case_ text -n 's/foo/X/p'
case_ text 's/\(t[a-z]*\) \(.*\)/\2 \1/'
case_ text 's/[aeiou]/<&>/g;s/\&/and/'
case_ text 's|o\|f|[\|]|g'
case_ text 's/x*/-/g'
case_ text 's/o*/-/g'
case_ text 's/^/> /;s/$/ </'
case_ text 's/[[:space:]]\{1,\}/_/g'
case_ text 's/o\{2\}/00/;s/e\{1,2\}$/E/'
case_ text 's/\(.\)\1/<\1\1>/g'
case_ text 's/[^a-f ]/./g'
case_ text 's/.*/"&"/;s/"\(.*\)"/\1\n/'
case_ text -n '/foo/p'
case_ text '/foo/d'
case_ text -n '/two/,/four/p'
case_ text -n '2,3p;$p'
case_ text -n '4,2p'
case_ text '2!d'
case_ text -n '\,bar,='
case_ text '/foo/!s/^/-/'
case_ text '2q'
case_ text '3q7'
case_ text -n '$='
case_ text '2{s/two/2/;s/bar/B/}'
case_ text -e '1{' -e 'h;d' -e '}' -e 'G'
case_ text 'n;d'
case_ text '$!N;s/\n/ + /'
case_ text -n 'h;n;G;p'
case_ text ':a;N;$!ba;s/\n/,/g'
case_ text '$!N;P;D'
case_ text 'x;$!d;x;G'
case_ text '1i\
first' -e '$a\' -e 'last'
case_ text '2,4c\
changed'
case_ text '3!c\
other'
case_ text '2a   appended\tx'
case_ text '1i\  lead\
second'
case_ text 'y/abcdefghijklmnopqrstuvwxyz/ABCDEFGHIJKLMNOPQRSTUVWXYZ/'
case_ text '/foo/{s/foo/[&]/;t;s/^/no:/}'
case_ text 's/x/y/;tl;s/^/nosub /;:l'
case_ text '2r rfile'
case_ text -n '/bar/w wout' ; cat $d/wout
case_ text 's/foo/F/w /dev/stdout'
case_ text -f script
case_ text -n -e 's/o/O/' -f script -e p
case_ text '#n
/three/p'
case_ text 's/\(o\)\(n\)*e/[\1\2]/'
case_ text 's/x*\(o*\)*/<\1>/'
case_ nonl p
case_ nonl '$a\
end'
case_ nonl 'N;P;D'
case_ misc -n l
case_ misc 's/[[:punct:]]/./g;s/[[:digit:]]\{2,\}/N/'
case_ misc 's/\(a*\) \(b*\) \1/\2-\1/;s/(\(..\))/[\1]/g'
case_ misc 's/[]]//;s/[\t]/TAB/;s/\\/BS/'
case_ misc 's/[.]/X/;s/^\(.*\)=\(.*\);\(.*\)$/\3 \2 \1/'
case_ empty p
case_ text -s -n '$=' text nonl
case_ text -n '$=' text nonl
case_ text p nofile text
case_sum long 's/word\([0-9]*5\) /\1,/g'
case_ long -n '$!{s/.*\(word899[0-9]\).*/\1/;l}'
case_ text 's/\(/x/'
case_ text 's/a/b'
case_ text 'k'
case_ text '{p'
case_ text 'p}'
case_ text '1,2q'
case_ text 's/a/b/0'
case_ text 's/a/\1/'
case_ text 'bfoo'
case_ text 'y/ab/x/'
case_ text '1,p'
case_ text '0p'
case_ text 'pq'
case_ text 's/x*\{2,1\}/y/'
case_ text '/[[:foo:]]/p'
case_ text '/a\{1/p'
case_ text 's/a/b/gg'
case_ text '//p'
case_ text -f badscript
case_ text -e p -e 'k'
case_ text '/x'
case_ text '1#c'
case_ text -E 's/(foo|bar)/[\1]/g'
case_ text -E 's/o+/0/g'
case_ text -E 's/fo?/X/g'
case_ text -E 's/o{2}/00/'
case_ text -r 's/^([a-z]+) ([a-z]+)/\2:\1/'
case_ misc -E 's/\((..)\)/[\1]/g'
case_ text -E -n '/foo|four/p'
printf 'alpha 1\nbeta 2\n' > $d/ip1
chmod 755 $d/ip1
printf 'gamma 3\ndelta 4\n' > $d/ip2
case_ empty -i -E 's/([a-z]+) ([0-9]+)/\2=\1/' ip1 ip2
cat $d/ip1
cat $d/ip2
stat -c %a $d/ip1
# characters of UTF-8, as GNU's in a UTF-8 locale
export LC_ALL=C.UTF-8
printf 'Grüße aus Köln\n日本語 text\nabc äöü xyz\ne\314\201tude\n' > $d/utf8
case_ utf8 's/./X/g'
case_ utf8 's/[äöü]/<&>/g'
case_ utf8 's/[^a-z ]/_/g'
case_ utf8 's/[à-ý]/R/g'
case_ utf8 's/^.\{3\}/#/'
case_ utf8 -E 's/(.)(.)/\2\1/g'
case_ utf8 -E 's/(ä|ö)+/V/g'
case_ utf8 -E 's/.{2,3}$/E/'
case_ utf8 's/ü*/-/3'
case_ utf8 'y/äöü本/aou!/'
case_ utf8 'y/abc/äöü/'
