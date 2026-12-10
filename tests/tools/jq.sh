#!/bin/sh
# rivr - the cases of tests/tools/jq.rv: runs the program (the command words in
# $PROG) on inputs written into the directory $1 and prints each case's
# output, messages and exit status; tests/tools/jq.expect is this output of
# jq (PROG=jq tests/tools/jq.sh DIR > tests/tools/jq.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

cat > $d/obj.json <<'EOF'
{"z":1,"a":[10,20,30],"nested":{"k":"hello\n\"world\"\t\\","empty_arr":[],"empty_obj":{}},"flag":true,"nil":null,"neg":-42,"pi":3.14}
EOF

cat > $d/users.json <<'EOF'
[
  {"name": "alice", "age": 30, "active": true},
  {"name": "bob", "age": 25, "active": false},
  {"name": "carol", "age": 35, "active": true}
]
EOF

printf '{"u":"\\u0041\\u00e9\\u2603\\ud83d\\ude00","ctrl":"\\b\\f\\r\\u0001"}\n' > $d/esc.json
printf '1\n2\n3\n' > $d/stream.json
printf '{"a":1}\n' > $d/f1.json
printf '{"a":2}\n' > $d/f2.json
printf 'hello\nworld\nfoo bar\n' > $d/lines.txt
: > $d/empty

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
	$PROG "$@" < $d/$in > $d/out 2> $d/err
	echo "-- exit $?"
}
show() {
	sed "s|$d/||g" $d/out
	sed "s|$d/||g; s/^/E: /" $d/err
}
case_() { run "$@"; show; }

# identity, pretty-print, -c, -S
case_ obj.json '.'
case_ obj.json -c '.'
case_ obj.json -S '.'
case_ obj.json -c -S '.'

# escapes and unicode (\uXXXX + surrogate pair)
case_ esc.json -c '.'
case_ esc.json -r '.u'

# field access, quoted key, nested, missing -> null
case_ obj.json '.nested.k'
case_ obj.json -r '.nested.k'
case_ obj.json '."z", .missing, .nil.sub'

# indexing, negative index, slicing, iteration
case_ obj.json -c '.a[0], .a[-1], .a[5]'
case_ obj.json -c '.a[1:3], .a[:2], .a[1:], .a[-2:]'
case_ obj.json -c '.nested.k[0:5], .nested.k[-2:]'
case_ obj.json '.a[]'

# pipe, comma, builtins: keys, keys_unsorted, length, type, empty, not, has
case_ obj.json -c 'keys, keys_unsorted'
case_ obj.json -c 'length, (.a | length), (.nested.k | length), (.nil | length), (.neg | length)'
case_ obj.json -c '.[] | type'
case_ obj.json -c 'empty'
case_ obj.json -c '(.flag | not), (.nil | not), (false | not), (0 | not)'
case_ obj.json -c 'has("a"), has("missing"), (.a | has(1)), (.a | has(9))'

# comparisons & arithmetic (-n)
case_ empty -n -c '1 + 2, 10 - 3, 4 * 5, 5 / 2, 6 / 2, -7'
case_ empty -n -c '"foo" + "bar", [1,2] + [3,4], [1,2,3] - [2], {"a":1} + {"b":2,"a":3}'
case_ empty -n -c '1 == 1, 1 != 2, 1 < 2, 2 <= 2, 3 > 2, 3 >= 4'
case_ empty -n -c 'null < false, false < true, true < 0, 0 < "a", "a" < [], [] < {}'
case_ empty -n -c 'true and false, false or true, null or 42'

# map, select, array & object construction
case_ users.json -c 'map(.name)'
case_ users.json -c '[.[] | select(.active) | .name]'
case_ users.json -c 'map(select(.age >= 30) | {name, senior: (.age > 30)})'
case_ users.json -c '.[] | {(.name): .age}'
case_ empty -n -c '[], {}, [1, 2, 3]'

# -e exit status
case_ empty -n -e 'true'
case_ empty -n -e 'false'
case_ empty -n -e 'null'
case_ empty -n -e 'empty'

# stream and multiple files
case_ stream.json -c '. * 10'
case_ empty -c '.a' @f1.json @f2.json

# --arg, -R, -s
case_ empty -n -c --arg who world '"hello, " + $who'
case_ empty -n -c --arg x foo --arg y bar '{x: $x, $y}'
case_ lines.txt -R -c '.'
case_ lines.txt -R -s -c '.'
case_ stream.json -s -c '.'
case_ empty -s -c 'map(.a)' @f1.json @f2.json

rm -rf $d
