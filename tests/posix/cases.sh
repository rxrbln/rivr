#!/bin/sh
# POSIX.1-2024, Shell and Utilities. Run on the host or with /boot/sh on krnl.
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
[ "$#" -eq 3 ] && [ -d "$3" ] || exit 2
export LC_ALL=C
bin=$1
shell=$2
dir=$3/posix-$$
"$bin/mkdir" "$dir" || exit 1
failed=0
nl='
'

# Compare files so trailing newlines count. Diagnostics are locale-dependent.
matches() {
	case "$1" in
		nonzero) [ "$status" -gt 0 ] && [ "$status" -lt 126 ] || return 1 ;;
		*) [ "$status" -eq "$1" ] || return 1 ;;
	esac
	[ "$diagnostic" = "$2" ] || return 1
	printf '%s' "$3" > "$dir/want" || exit 1
	cmp -s "$dir/want" "$dir/out"
}

# Each triple gives status, diagnostic presence and stdout. Remove the
# optional known failure once the utility passes on both targets.
check() {
	diagnostic=no
	if [ -s "$dir/err" ]; then diagnostic=yes; fi
	if matches "$2" "$3" "$4"; then
		if [ "$#" -eq 7 ]; then
			echo "XPASS $1"
			failed=1
		else
			echo "PASS $1"
		fi
	elif [ "$#" -eq 7 ] && matches "$5" "$6" "$7"; then
		echo "XFAIL $1"
	else
		echo "FAIL $1 (status=$status diagnostic=$diagnostic)"
		cat "$dir/out" "$dir/err"
		failed=1
	fi
}

run() {
	"$@" > "$dir/out" 2> "$dir/err"
	status=$?
}

# printf, Extended Description: incomplete integer conversion and format reuse.
run "$bin/printf" '%d\n' 08 2
check printf-octal nonzero yes "0${nl}2$nl"

# printf, Extended Description: numbered argument conversions.
run "$bin/printf" '%2$s %1$s\n' one two
check printf-numbered 0 no "two one$nl"

run "$bin/printf" '%2$s:%1$03d:%2$s\n' 3 a 4 b
check printf-numbered-reuse 0 no "a:003:a${nl}b:004:b$nl"

# Shell Command Language 2.9.2: use the rightmost failed stage with pipefail.
run "$shell" -c 'set -o pipefail; false | true'
check sh-pipefail 1 no ''

run "$shell" -o pipefail -c '(exit 7) | (exit 3) | true'
check sh-pipefail-rightmost 3 no ''

run "$shell" -c 'set -o pipefail; ! false | true && set +o pipefail && false | true'
check sh-pipefail-toggle 0 no ''

# xargs, Consequences of Errors: stop and diagnose a child exiting 255.
echo 'first second' > "$dir/in" || exit 1
run "$bin/xargs" -n 1 "$shell" -c 'echo "$1"; exit 255' sh < "$dir/in"
check xargs-exit-255 nonzero yes "first$nl"

printf 'first\nsecond\n' > "$dir/in" || exit 1
run "$bin/xargs" -I {} "$shell" -c 'echo "$1"; exit 255' sh {} < "$dir/in"
check xargs-replace-exit-255 nonzero yes "first$nl"

# printf %b counts bytes after expanding escapes.
run "$bin/printf" '%.3b' 'a\011bZ'
check printf-b-precision 0 no 'a	b'

run "$bin/printf" '[%5.2b][%-4.1b][%.0b]' 'a\011b' '\0101Z' ignored
check printf-b-width 0 no '[   a	][A   ][]'

run "$bin/printf" '%.*b|' 2 '\0101BC' -1 'xyz'
check printf-b-reuse 0 no 'AB|xyz|'

run "$bin/printf" '%.1b:%s' 'ab\c' more
check printf-b-stop-precision 0 no a

run "$bin/printf" '%b:%s' 'stop\chere' more
check printf-b-stop 0 no stop

run "$bin/printf" '%d\n' 12z 3
check printf-partial nonzero yes "12${nl}3$nl"

# Shell Command Language 2.6: preserve quoted empty arguments and split
# adjacent non-whitespace IFS delimiters into distinct fields.
run "$shell" -c 'for x in "$@"; do echo "[$x]"; done' sh 'a b' '' c
check sh-quoted-args 0 no "[a b]${nl}[]${nl}[c]$nl"

run "$shell" -c 'IFS=:; v=a::b; for x in $v; do echo "[$x]"; done'
check sh-ifs 0 no "[a]${nl}[]${nl}[b]$nl"

run "$shell" -c 'v=; echo "${v-default}:${v:-default}"'
check sh-null-default 0 no ":default$nl"

run "$shell" -c 'v=$(echo text; echo); echo "[$v]"'
check sh-substitution 0 no "[text]$nl"

printf '%s\n' 'a\b' > "$dir/in" || exit 1
run "$shell" -c 'read -r v; printf "%s\n" "$v"' < "$dir/in"
check sh-read-raw 0 no "a\b$nl"

# Shell Command Language 2.7.2: noclobber protects an existing regular file.
echo before > "$dir/in" || exit 1
run "$shell" -c 'set -C; echo after > "$1"; rc=$?; read v < "$1"; echo "$v"; exit "$rc"' sh "$dir/in"
check sh-noclobber nonzero yes "before$nl"

run "$shell" -C -c 'echo new > "$1" && echo more >> "$1" && echo forced >| "$1" && read v < "$1" && echo "$v"' sh "$dir/new"
check sh-noclobber-override 0 no "forced$nl"

run "$shell" -c 'set -o noclobber; echo after > "$1"' sh "$dir/in"
check sh-noclobber-named nonzero yes ''

run "$shell" -C -c 'echo discarded > /dev/null'
check sh-noclobber-device 0 no ''

run "$shell" -c 'set -C; set +C; echo after > "$1" && read v < "$1" && echo "$v"' sh "$dir/in"
check sh-noclobber-off 0 no "after$nl"

printf 'first\nSTOP\nlast\n' > "$dir/in" || exit 1
run "$bin/xargs" -E STOP "$bin/printf" '%s\n' < "$dir/in"
check xargs-eof 0 no "first$nl"

printf '%s\n' 'one "STOP" two' > "$dir/in" || exit 1
run "$bin/xargs" -ESTOP "$bin/printf" '%s\n' < "$dir/in"
check xargs-quoted-eof 0 no "one$nl"

run "$bin/xargs" -E '' "$bin/printf" '%s\n' < "$dir/in"
check xargs-disable-eof 0 no "one${nl}STOP${nl}two$nl"

printf 'one two\nSTOP\nlast\n' > "$dir/in" || exit 1
run "$bin/xargs" -E STOP -I {} "$bin/printf" '[%s]\n' {} < "$dir/in"
check xargs-replace-eof 0 no "[one two]$nl"

printf '%s\n' '"a b" "" c' > "$dir/in" || exit 1
run "$bin/xargs" "$bin/printf" '[%s]\n' < "$dir/in"
check xargs-quoted 0 no "[a b]${nl}[]${nl}[c]$nl"

printf 'b\na\na\n' > "$dir/in" || exit 1
run "$bin/cat" -u "$dir/in"
check cat-unbuffered 0 no "b${nl}a${nl}a$nl"

run "$bin/cat" - "$dir/in" - < "$dir/in"
check cat-stdin 0 no "b${nl}a${nl}a${nl}b${nl}a${nl}a$nl"

run "$bin/sort" -u "$dir/in"
check sort-unique 0 no "a${nl}b$nl"

run "$bin/sort" -C "$dir/in"
check sort-check-disorder 1 no ''

run "$bin/sort" -C -r "$dir/in"
check sort-check-reverse 0 no ''

run "$bin/sort" -C -r -u "$dir/in"
check sort-check-duplicate 1 no ''

run "$bin/sort" -c "$dir/in"
check sort-check-diagnostic 1 yes ''

# uniq, Output Files specifies "%d %s" with no field width.
run "$bin/uniq" -c "$dir/in"
check uniq-count 0 no "1 b${nl}2 a$nl"

run "$bin/uniq" -cd "$dir/in"
check uniq-count-repeated 0 no "2 a$nl"

run "$bin/head" -n 1 "$dir/in"
check head-lines 0 no "b$nl"

run "$bin/tail" -n +2 "$dir/in"
check tail-from-line 0 no "a${nl}a$nl"

run "$bin/sed" -n '2,3p' "$dir/in"
check sed-range 0 no "a${nl}a$nl"

run "$bin/grep" -qs a "$dir/missing" "$dir/in"
check grep-quiet-match 0 no ''

run "$bin/grep" -Fx "a${nl}z" "$dir/in"
check grep-pattern-list 0 no "a${nl}a$nl"

run "$bin/grep" -v '[ab]' "$dir/in"
check grep-no-selection 1 no ''

printf 'aaabaa\n' > "$dir/in" || exit 1
run "$bin/tr" -s a < "$dir/in"
check tr-squeeze 0 no "aba$nl"

printf 'a:b:c\nplain\n' > "$dir/in" || exit 1
run "$bin/cut" -d : -f 3,1,1 "$dir/in"
check cut-field-order 0 no "a:c${nl}plain$nl"

run "$bin/cut" -s -d : -f 2 "$dir/in"
check cut-suppress 0 no "b$nl"

printf '1 red\n2 red\n3 blue\n' > "$dir/in" || exit 1
run "$bin/uniq" -f 1 "$dir/in"
check uniq-skip-field 0 no "1 red${nl}3 blue$nl"

printf '10\n-1\n2\n' > "$dir/in" || exit 1
run "$bin/sort" -n "$dir/in"
check sort-numeric 0 no "-1${nl}2${nl}10$nl"

run "$bin/mkdir" -p "$dir/tree/sub" "$dir/tree/sub"
check mkdir-parents 0 no ''

run "$bin/cp" "$dir/in" "$dir/tree/sub/copy"
check cp-file 0 no ''

run "$bin/cat" "$dir/tree/sub/copy"
check cp-content 0 no "10${nl}-1${nl}2$nl"

run "$bin/ln" -s missing "$dir/link"
check ln-dangling 0 no ''

run "$bin/test" -L "$dir/link"
check test-dangling 0 no ''

run "$bin/rm" "$dir/link"
check rm-link 0 no ''

run "$bin/rm" -f "$dir/missing"
check rm-force-missing 0 no ''

"$bin/rm" -r "$dir" || exit 1
[ "$failed" -eq 0 ] && echo "POSIX checks complete"
exit "$failed"
