#!/bin/sh
# POSIX.1-2024, Shell and Utilities. Run on the host or with /boot/sh on krnl.
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
[ "$#" -eq 3 ] && [ -d "$3" ] || exit 2
export LC_ALL=C
bin=$1
shell=$2
dir=$3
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

# printf, Extended Description: incomplete integer conversion and format reuse.
"$bin/printf" '%d\n' 08 2 > "$dir/out" 2> "$dir/err"
status=$?
check printf-octal nonzero yes "0${nl}2$nl"

# printf, Extended Description: numbered argument conversions.
"$bin/printf" '%2$s %1$s\n' one two > "$dir/out" 2> "$dir/err"
status=$?
check printf-numbered 0 no "two one$nl"

"$bin/printf" '%2$s:%1$03d:%2$s\n' 3 a 4 b > "$dir/out" 2> "$dir/err"
status=$?
check printf-numbered-reuse 0 no "a:003:a${nl}b:004:b$nl"

# Shell Command Language 2.9.2: use the rightmost failed stage with pipefail.
"$shell" -c 'set -o pipefail; false | true' > "$dir/out" 2> "$dir/err"
status=$?
check sh-pipefail 1 no ''

"$shell" -o pipefail -c '(exit 7) | (exit 3) | true' > "$dir/out" 2> "$dir/err"
status=$?
check sh-pipefail-rightmost 3 no ''

"$shell" -c 'set -o pipefail; ! false | true && set +o pipefail && false | true' > "$dir/out" 2> "$dir/err"
status=$?
check sh-pipefail-toggle 0 no ''

# xargs, Consequences of Errors: stop and diagnose a child exiting 255.
echo 'first second' > "$dir/in" || exit 1
"$bin/xargs" -n 1 "$shell" -c 'echo "$1"; exit 255' sh < "$dir/in" > "$dir/out" 2> "$dir/err"
status=$?
check xargs-exit-255 nonzero yes "first$nl"

printf 'first\nsecond\n' > "$dir/in" || exit 1
"$bin/xargs" -I {} "$shell" -c 'echo "$1"; exit 255' sh {} < "$dir/in" > "$dir/out" 2> "$dir/err"
status=$?
check xargs-replace-exit-255 nonzero yes "first$nl"

[ "$failed" -eq 0 ] && echo "POSIX checks complete"
exit "$failed"
