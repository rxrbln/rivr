#!/bin/sh
# rivr - the cases of tests/tools/sh.rv: runs $PROG on POSIX/mksh shell tests
# and compares against /bin/mksh (PROG=/bin/mksh tests/tools/sh.sh DIR > tests/tools/sh.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf $d
mkdir -p $d/sub $d/glob || exit 1
export LC_ALL=C

printf 'alpha\nbeta\ngamma\n' > $d/lines.txt
printf 'hello\n' > $d/file
: > $d/empty
ln -s file $d/link
printf 'a\n' > $d/glob/a.txt
printf 'b\n' > $d/glob/b.txt
printf 'c\n' > $d/glob/ab.txt
printf 'd\n' > $d/glob/.hidden.txt

run() {
	label=$1
	shift
	printf '== %s\n' "$label"
	$PROG -c "$@"
	echo "-- exit $?"
}

run "quoting and comments" '
echo '\''single $x "q"'\''
echo "double \"q\" \$x \\"
echo back\ slash # trailing comment
echo line\
continuation
'

run "variables export unset readonly" '
a=hello
b=world
echo "$a $b"
unset a
echo "a=[$a] b=[$b]"
export EXPVAR=from_parent
printenv EXPVAR
TMPVAR=tempval printenv TMPVAR
echo "after=[$TMPVAR]"
readonly ROVAR=fixed
echo "$ROVAR"
'

run "positional params set shift" '
set -- one "two three" four five six seven eight nine ten eleven
echo "argc=$# 1=$1 2=$2 10=${10}"
shift
echo "after shift: argc=$# 1=$1"
shift 3
echo "after shift 3: argc=$# 1=$1"
'

run "parameter expansions" '
unset U
E=""
V="hello/world/foo.tar.gz"
echo "len=${#V}"
echo "def1=${U:-fb1} def2=${E:-fb2} def3=${U-fb3} def4=${E-fb4}"
echo "alt1=${U:+yes} alt2=${E:+yes} alt3=${V:+yes} alt4=${E+yes}"
echo "asgn=${U:=assigned} now=$U"
echo "p1=${V#*/} p2=${V##*/}"
echo "s1=${V%.*} s2=${V%%.*}"
HOME=/tmp/fakehome
echo "tilde=~ ~/sub"
'

run "arithmetic and let" '
a=10
b=3
echo $((a + b)) $((a - b)) $((a * b)) $((a / b)) $((a % b))
echo $((0x10 + 010)) $((1 << 4)) $((32 >> 2))
echo $((5 & 3)) $((5 | 2)) $((5 ^ 3)) $((~0))
echo $((a > b ? 100 : 200)) $((a == 10 && b == 3)) $((a < b || !0))
echo $((a += 5, a)) $((a++)) $((a)) $((++a)) $((--a))
let "x = 2 + 3 * 4"
echo "x=$x st=$?"
let "0"
echo "zero_st=$?"
'

run "command substitution nested and backticks" '
echo "a=$(echo hello)"
echo "b=$(echo $(echo nested $(echo deep)))"
echo "c=`echo backtick`"
printf "trim=[%s]\n" "$(printf "hi\n\n\n")"
'

run "lists and-or negation pipelines" '
true && echo "and-ok"
false && echo "and-bad"
false || echo "or-ok"
true || echo "or-bad"
! false && echo "neg-ok"
! true || echo "neg-or-ok"
printf "c\na\nb\n" | sort | tr a-z A-Z
! printf "hi\n" | grep -q nomatch && echo "neg-pipe-ok"
'

run "background and wait" "
(echo bg-done > $d/bg.out) &
wait
cat $d/bg.out
"

run "redirections heredoc herestring" "
echo first > $d/redir.txt
echo second >> $d/redir.txt
cat < $d/redir.txt
echo clob >| $d/redir.txt
cat $d/redir.txt
(echo out; echo err >&2) > $d/both.txt 2>&1
cat $d/both.txt
X=42
cat <<EOF
unquoted X=\$X val=$X
EOF
cat <<'EOF'
quoted val=$X
EOF
cat <<-EOF
	tabbed line
		double tabbed
	EOF
cat <<< \"here-string $X\"
"

run "if elif else" '
for n in 1 2 3; do
	if [ "$n" -eq 1 ]; then
		echo one
	elif [ "$n" -eq 2 ]; then
		echo two
	else
		echo other:$n
	fi
done
'

run "while until break continue" '
i=0
while [ $i -lt 6 ]; do
	i=$((i + 1))
	if [ $i -eq 2 ]; then
		continue
	fi
	if [ $i -eq 5 ]; then
		break
	fi
	printf "%d " $i
done
echo ""
j=3
until [ $j -le 0 ]; do
	printf "%d " $j
	j=$((j - 1))
done
echo ""
'

run "for loop default args" '
set -- alpha beta gamma
for x; do
	printf "[%s]" "$x"
done
echo ""
'

run "case glob matching" '
for w in foo.c bar.h baz.txt 7 other; do
	case "$w" in
		*.c|*.h) echo "code:$w" ;;
		[0-9]) echo "digit:$w" ;;
		b?z.*) echo "baz:$w" ;;
		*) echo "other:$w" ;;
	esac
done
'

run "brace group vs subshell" '
v=outer
{ v=brace; echo "in-brace:$v"; }
echo "after-brace:$v"
( v=sub; echo "in-sub:$v" )
echo "after-sub:$v"
'

run "functions local return recursion" '
greet() {
	local msg="hi $1 ($#)"
	echo "$msg"
	return 7
}
msg=global
greet world
echo "ret=$? msg=$msg"

function fact {
	local n=$1
	if [ "$n" -le 1 ]; then
		echo 1
		return 0
	fi
	local prev=$(fact $((n - 1)))
	echo $((n * prev))
}
echo "fact5=$(fact 5)"
'

run "test and bracket" "
[ -f $d/file ] && echo f-ok
[ -d $d/sub ] && echo d-ok
[ -s $d/file ] && echo s-ok
[ ! -s $d/empty ] && echo empty-ok
[ -L $d/link ] && echo link-ok
[ -z '' -a -n 'x' ] && echo str-ok
[ '(' 3 -lt 5 -o 1 -eq 2 ')' -a 'ab' != 'cd' ] && echo expr-ok
"

run "ksh extended test [[" "
s=foobar123
[[ \$s == foo* && \$s != *xyz ]] && echo glob-ok
[[ abc < def && xyz > def ]] && echo cmp-ok
[[ ! ( 1 -eq 2 ) && -f $d/file ]] && echo nest-ok
[[ \$s == 'foo*' ]] || echo literal-ok
"

run "printf and echo options" '
echo -n "no-nl:"
echo -e "a\tb\nc"
printf "%s=%04d hex=%x %%\n" val 42 255
printf "[%-5s][%5s]\n" hi ok
'

run "cd pwd OLDPWD" "
orig=\$(pwd)
cd $d/sub
pwd | sed \"s|\$orig/$d|ROOT/DIR|; s|\$orig|ROOT|\"
cd - | sed \"s|\$orig/$d|ROOT/DIR|; s|\$orig|ROOT|\"
[ \"\$(pwd)\" = \"\$orig\" ] && echo back-ok
"

run "read and IFS splitting" '
IFS=:
x="a:b:c"
for p in $x; do
	printf "(%s)" "$p"
done
echo ""
IFS=" :"
read a b c <<EOF
one:two three four
EOF
echo "a=[$a] b=[$b] c=[$c]"
read -r raw <<EOF
keep\slash
EOF
echo "raw=[$raw]"
'

run "eval and source" "
cmd='echo eval-works'
eval \"\$cmd\"
printf 'SOURCED=yes\necho from-source\n' > $d/inc.sh
. $d/inc.sh
echo \"SOURCED=\$SOURCED\"
"

run "set -e and set -u" '
$PROG -e -c "echo step1; false; echo step2"
echo "errexit=$?"
$PROG -e -c "if false; then echo no; fi; false || echo ok; echo done"
echo "errexit-guarded=$?"
$PROG -u -c "echo \$UNSET_VAR" 2>/dev/null
echo "nounset=$?"
'

run "umask alias command-v" '
umask 0027
umask
alias hi="echo aliased"
hi arg1
unalias hi
command -v echo
command -v true
'

run "globbing" "
cd $d/glob
echo *.txt
echo ?.txt
echo [ab].txt
echo *.nomatch
"

run "set -x and exec and type" "
$PROG -x -c 'x=1; echo hi' 2>&1 | sed 's/^+ */+ /'
$PROG -c 'exec > $d/exec.out; echo via-exec'
cat $d/exec.out
$PROG -c 'exec echo replaced'
$PROG -c 'type echo' | grep -q builtin && echo type-builtin-ok
"

run "fd dup and close and both-out" "
$PROG -c '(echo out1; echo err1 >&2) &> $d/both2.out'
cat $d/both2.out
$PROG -c 'exec 3>&1; echo via-fd3 >&3; exec 3>&-'
$PROG -c 'echo \${UNSET_ERR:?custom msg}' 2>$d/uerr.txt
echo \"uerr_exit=\$?\"
grep -q 'custom msg' $d/uerr.txt && echo uerr-msg-ok
"

run "script file and stdin -s and 127" "
printf 'echo script \$1 \$2 argc=\$#\n' > $d/scr.sh
$PROG $d/scr.sh foo bar
echo 'echo from-stdin \$1' | $PROG -s baz
$PROG -c 'no_such_cmd_xyz_123' 2>/dev/null
echo \"notfound=\$?\"
"

run "assignment cmdsub status" '
x=$(exit 7); echo "st1=$?"
false; x=$(true); echo "st2=$?"
y=$(false); echo "st3=$?"
false; z=plain; echo "st4=$?"
a=$(exit 3) b=$(exit 5); echo "st5=$?"
'

run "arithmetic short-circuit" '
x=0
echo $((0 && (x=1))) $((1 || (x=2))) $x
echo $((0 && (x++))) $((1 || (++x))) $x
echo $((0 && (1 / 0))) $((1 || (1 / 0)))
echo $((1 ? 10 : (x=5))) $((0 ? (x=5) : 20)) $((0 ? (1 / 0) : 7)) $x
'

run "return inside dot source" "
printf 'x=99; return 4; x=100\n' > $d/ret.sh
. $d/ret.sh
echo \"ret=\$?:\$x\"
"

run "set -f noglob" "
cd $d/glob
set -f
echo *.txt
set +f
echo *.txt
set -o noglob
echo ?.txt
set +o noglob
"

run "ansi-c quoting" '
printf "[%s]\n" $'\''a\tb\nc'\''
printf "[%s][%s][%s][%s]\n" $'\''\'\''\"\\'\'' $'\''\041'\'' $'\''\101'\'' $'\''\x42'\''
set -- $'\''a b'\'' $'\''*.txt'\''
echo "argc=$# 1=$1 2=$2"
'

run "trap EXIT and subshells" '
$PROG -c "trap '\''echo bye:\$?'\'' EXIT; exit 5"
echo "rc1=$?"
$PROG -c "trap '\''echo outer'\'' EXIT; (trap '\''echo inner'\'' EXIT; echo sub); echo after"
$PROG -c "trap '\''echo nope'\'' EXIT; trap - EXIT; echo reset-ok"
$PROG -c "trap '\''echo nope'\'' 0; trap '\'''\'' 0; echo ignore-ok"
'

run "deferred traps" '
trap "echo caught" TERM
kill -TERM $$
trap "" TERM
kill -TERM $$
echo alive
'

run "getopts" '
set -- -ab -cval -d sep -- rest1 rest2
while getopts "abc:d:" o; do
	echo "o=$o arg=$OPTARG"
done
shift $((OPTIND - 1))
echo "rem=$*"
OPTIND=1
while getopts ":a:b" o -b -z -a; do
	echo "s=$o arg=$OPTARG"
done
'

echo "== noclobber"
$PROG -C -c 'echo first > "$1" && echo second >> "$1"' sh "$d/new"
$PROG -c 'set -o noclobber; echo lost > "$1"' sh "$d/new" 2> "$d/err" || echo protected
[ -s "$d/err" ] && echo diagnosed
cat "$d/new"
$PROG -c 'set -C; echo forced >| "$1"; set +C; echo normal > "$2"' sh "$d/new" "$d/file"
cat "$d/new" "$d/file"

run "characters of UTF-8" '
v=Grüße
echo ${#v} ${v#Gr?} ${v%?e} ${v##*[ä-ü]} ${v%%[ä-ü]*}
case ä in ?) echo one;; *) echo more;; esac
case 日本 in [日-語]?) echo two;; *) echo no;; esac
case x5 in [[:alpha:]][[:digit:]]) echo classes;; *) echo no;; esac
case "a]" in a[]b]) echo bracket;; *) echo no;; esac
case "[a" in [a) echo open;; *) echo no;; esac
: > "$1/glob/ä.txt"
cd "$1/glob"
echo ?.txt
' sh "$d"

echo "== editing a line of UTF-8"
export PROG
BS=$(printf '\177')
LEFT=$(printf '\033[D')
DEL=$(printf '\033[3~')
printf 'echo Grüx%sße 日本%s語 ab%s%s%sö%s\nexit\n' "$BS" "$BS" "$LEFT" "$LEFT" "$LEFT" "$DEL" > "$d/keys"
(sleep 1; cat "$d/keys"; sleep 1) | script -qec 'stty -onlcr; PS1="$ " $PROG' /dev/null | tr -d '\r' | grep '^Gr'

rm -rf $d
