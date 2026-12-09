#!/bin/sh
# rivr - the cases of tests/tools/vi.rv: feeds scripted normal, insert and ex
# keystrokes to $PROG on files in $1 and verifies resulting files and exit codes
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

ESC=$(printf '\033')
BS=$(printf '\177')

run() {
	name=$1
	file=$2
	keys=$3
	printf '== %s\n' "$name"
	printf '%s' "$keys" | $PROG "$file" > "$d/out" 2> "$d/err"
	echo "-- exit $?"
	cat "$d/out"
	sed "s/^/E: /" "$d/err"
	if [ -f "$file" ]; then
		cat "$file"
	else
		echo "(no file)"
	fi
}

# 1. create new file: i, typing, CR, backspace (char + line join), ESC, :wq
run "create and insert" "$d/f1" \
	"ihello worlx${BS}d
second line
temp${BS}${BS}${BS}${BS}${BS} joined${ESC}:wq
"

# 2. motions (j, k, h, l, 0, $, ^, w, b, G, gg, counts, arrows) and i/I/a/A/o/O/r/x/X/p/P
printf '  alpha beta gamma\none two three\nfour five six\nseven eight nine\n' > "$d/f2"
run "motions and edits" "$d/f2" \
	"^rAwrB\$rX2j0w3x2lXkhbxpa!${ESC}ggOheader${ESC}Gofooter${ESC}2G${ESC}[C${ESC}[CI>> ${ESC}A <<${ESC}ZZ"

# 3. dd, 2dd, yy, p, P, char put, J (join)
printf 'line1\nline2\nline3\nline4\nline5\n' > "$d/f3"
run "delete yank put join" "$d/f3" \
	"yyGp2G2ddGPggJ:wq
"

# 4. undo (u)
printf 'first\nsecond\nthird\n' > "$d/f4"
run "undo" "$d/f4" \
	"2Gdd:w $d/f4_after_dd
u:wq
"
echo "-- f4_after_dd"
cat "$d/f4_after_dd"

# 5. search (/pat) and repeat (n) + replace
printf 'cat dog\nbird dog fish\ndog end\n' > "$d/f5"
run "search and n" "$d/f5" \
	"/dog
rDnrX:wq
"

# 6. ex mode: :N, :s///, :%s///g, :set number/nonumber, :x
printf 'foo bar foo\nfoo baz foo\nkeep me\n' > "$d/f6"
run "ex substitute and goto" "$d/f6" \
	":set number
:2
:s/foo/ONE/
:%s/foo/ALL/g
:set nonumber
:x
"

# 7. dirty :q blocked, then :q! discards changes
printf 'untouched\n' > "$d/f7"
run "dirty q and q!" "$d/f7" \
	"dd:q
:q!
"

# 8. :e switch file and :w newfile
printf 'source line\n' > "$d/f8a"
run "ex edit and write new" "$d/f8b" \
	":e $d/f8a
A edited${ESC}:w $d/f8b
:q
"

rm -rf "$d"
