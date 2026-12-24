#!/bin/sh
# rivr - the cases of tests/tools/grep.rv: runs the program (the command words in
# $PROG) on inputs written into the directory $1 and prints each case's
# output, messages and exit status; tests/tools/grep.expect is this output of GNU
# grep (PROG=/bin/grep tests/tools/grep.sh DIR > tests/tools/grep.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

printf 'Hello, World!\nhello again\nabc 123\naaab\nx*y\n(a|b)\na+b?\ndone.\n\n{2}\n\tTab\n' > $d/text
printf 'one\ntwo\nthree\n' > $d/nums
printf 'last line without newline' > $d/nonl
printf '\001\377x\n\200abc\n' > $d/bin
: > $d/empty
mkdir -p $d/dir
mkdir -p $d/tree/sub
printf 'alpha\nbeta gamma\n' > $d/tree/a.txt
printf 'delta alpha\n' > $d/tree/b.txt
printf 'alpha_1\nalpha\n' > $d/tree/sub/c.txt
ln -s ../a.txt $d/tree/sub/link.txt
printf 'foo foobar barfoo foo_bar\nbar foo\n' > $d/words
printf 'one\ntwo\nthree\nfour\nfive\nsix\nseven\n' > $d/ctx
printf 'two\nfive\n' > $d/pats
: > $d/emptypats
# a line longer than the reader's block (64 KB)
awk 'BEGIN { for (i = 1; i <= 15000; i++) printf "%d,", i; print "end"; print "short" }' > $d/long

# the input file, then the arguments (@name: the file name in $d); the
# output into $d/out, or into the file $to
run() {
	: > $d/out
	case_run "$@"
}
show() { sed "s|$d/||" $d/out; sed "s|$d/||; s|^[^ :]*grep:|grep:|; s/^/E: /" $d/err; }
case_() { run "$@"; show; }
case_od() { run "$@"; od -An -c $d/out; sed 's/^/E: /' $d/err; }
case_sum() { run "$@"; cksum < $d/out; sed 's/^/E: /' $d/err; }

case_ text hello
case_ text -i hello
case_ text -v a
case_ text -c a
case_ text -n o
case_ text -x 'aaab'
case_ text -x 'aaa'
case_ text '^a'
case_ text '\.$'
case_ text '^$'
case_ text 'a*b'
case_ text '*y'
case_ text 'x\*y'
case_ text '\(a\)\(b\)'
case_ text 'a\{3\}'
case_ text 'a\{2,\}b'
case_ text '(a|b)'
case_ text 'a+b?'
case_ text '{2}'
case_ text '[[:digit:]]'
case_ text '[[:upper:]][[:lower:]]'
case_ text '[^[:alnum:][:space:]]$'
case_ text '[]x]'
case_ text '[\]'
case_ text 'l\{2\}o'
case_ text '	'
case_ text ''
case_ text -E 'a|1'
case_ text -E '(a|b)\)'
case_ text -E 'a+b?$'
case_ text -E 'l{2}'
case_ text -E '^[a-c]{3} [0-9]+'
case_ text -E 'x{1'
case_ text -E '\(a\|b\)'
case_ text -F 'a+b?'
case_ text -F '(a|b)'
case_ text -F -x 'x*y'
case_ text -F -i 'HELLO'
case_ text -F ''
case_ text -e one -e Tab
case_ text -e 'xyz
done'
case_ text 'hello
\.$'
case_ text -E -e 'a{4}' -e '^h'
case_ text -i -E '^[A-C]+ '
case_ text -ivc 'h'
case_ text -l hello
case_ text -q World
case_ text -q nothing
case_ text -c nothing
case_ text -n -v '[a-z]'
case_ nums o @text -
case_ nums -h o @text -
case_ nums -H three
case_ nums -c e - @text
case_ nums -l o @text - @empty
case_ nums -n e @nonl
case_ nums line @nonl
case_ nums -v . @empty
case_ nums -x -e two -e thre
case_od bin x
case_od bin -v '^.x'
case_sum long -e end
case_ long -c '[0-9],15000,'
case_ long -E '^s.{3}t$'
case_ nums o @missing @text
case_ nums -s o @missing @text
case_ nums -q o @missing
case_ nums -q one @missing
case_ nums o @dir
case_ nums -s o @dir
case_ nums -l o @dir @text
case_ nums '\('
case_ nums -E '('
case_ nums '\)'
case_ nums '[a'
case_ nums 'a\'
case_ nums '[[:foo:]]'
case_ nums 'a\{1'
case_ nums 'a\{2,1\}'
case_ nums -E 'a{1,x}'
case_ nums -E 'a{32768}'
case_ nums -E -F a
case_ words -o 'foo'
case_ words -o -n 'foo'
case_ words -w 'foo'
case_ words -w -o 'foo'
case_ ctx -A 1 'two'
case_ ctx -B 1 'five'
case_ ctx -C 1 -e 'two' -e 'six'
case_ ctx -n -C 1 -e 'two' -e 'four'
case_ ctx -A 1 -B 1 'two' @ctx @nums
case_ ctx -f @pats
case_ ctx -f @emptypats
case_ ctx -m 2 'e'
case_ ctx -m 1 -A 1 'two'
case_ ctx -m 0 'two'
case_ nums -L 'o' @text @empty @nums
case_ nums -L 'zzz' @text @nums
case_ nums -r 'alpha' @tree
case_ nums -R 'alpha' @tree
case_ nums -r -h -c 'alpha' @tree
to=/dev/full
case_ nums o
to=
# characters of UTF-8, as GNU's in a UTF-8 locale
export LC_ALL=C.UTF-8
printf 'Grüße aus Köln\n日本語 text\nabc äöü xyz\ne\314\201tude\n' > $d/utf8
case_ utf8 -o 'r.'
case_ utf8 -o '[äöü]'
case_ utf8 -o '[^a-z ]*'
case_ utf8 '^.\{8\}$'
case_ utf8 -n 'ö'
case_ utf8 -F 'üß'
rm -rf $d
