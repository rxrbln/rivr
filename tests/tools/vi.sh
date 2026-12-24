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
CF=$(printf '\006')
CB=$(printf '\002')
CD=$(printf '\004')
CU=$(printf '\025')

run() {
	name=$1
	file=$2
	keys=$3
	printf '== %s\n' "$name"
	printf '%s' "$keys" | $PROG "$file" > "$d/out" 2> "$d/err"
	echo "-- exit $?"
	sed "s|$d|<dir>|g" "$d/out"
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

# 9. e, W, B, E motions
printf 'foo.bar-baz qux_1 a+b c\n' > "$d/f9"
run "word and WORD motions" "$d/f9" \
	"er1Wr2Er3Br42er5:wq
"

# 10. f, F, t, T, ;, , inline find/till
printf 'a_b_c_d_e\n' > "$d/f10"
run "find till repeat" "$d/f10" \
	"f_lr1;lr2,hr3\$F_hr40t_r5;r6\$T_r7:wq
"

# 11. % bracket matching (same line, scan forward, across lines)
printf 'call(a, [1, 2])\nif {\n  inner(x)\n}\n' > "$d/f11"
run "bracket match" "$d/f11" \
	"%a!${ESC}0f[%a@${ESC}j%a#${ESC}0%a\$${ESC}:wq
"

# 12. H, M, L and Ctrl-F, Ctrl-B, Ctrl-D, Ctrl-U paging
i=1
: > "$d/f12"
while [ "$i" -le 40 ]; do
	printf '  row%02d\n' "$i" >> "$d/f12"
	i=$((i + 1))
done
run "screen HML and paging" "$d/f12" \
	"HrHMreLrL${CF}rF${CB}rB${CD}rD${CU}rU:wq
"

# 13. ? backward search and N opposite direction
printf 'alpha one\nbeta two\nalpha three\ngamma four\nalpha five\n' > "$d/f13"
run "backward search and N" "$d/f13" \
	"G?alpha
wr1nwr2Nwr3/alpha
wr4Nwr5:wq
"

# 14. operator+motion: dw, 2dw, d2w, cw, d$, y$, df, dt, d%, >j, <G, cc
printf 'one two three four five\nalpha beta gamma\nkeep tail here\ncopy this end\naxbxcxd\nprefix(mid\nbody)suffix\nind1\nind2\nind3\nreplace me\n' > "$d/f14"
run "operator and motion" "$d/f14" \
	"dw2dwjcwdone${ESC}jwd\$j0wy\$A | ${ESC}pj0dfxdtdj0d%j>2jj<j2jccnew line${ESC}:wq
"

# 15. shortcuts: D, C, s, S, ~, R
printf 'hello world\nchange rest\nabcd\nwhole line\nAbCdEf\n123456\n' > "$d/f15"
run "shortcuts D C s S tilde R" "$d/f15" \
	"wDj0wCNEW${ESC}j0lsXY${ESC}jSFRESH${ESC}j04~j02lR98765${BS}Z${ESC}:wq
"

# 16. dot repeat (.) including count override
printf 'a b c d e f\nfoo bar baz\nhello world\nxx yy zz\n' > "$d/f16"
run "dot repeat" "$d/f16" \
	"dw.2.jcwOK${ESC}w.j3~l.j>>j.:wq
"

# 17. marks: ma, mb, `a, 'b, '' and ``
printf '  line one here\n  line two here\n  line three here\n  line four here\n' > "$d/f17"
run "marks and jump back" "$d/f17" \
	"2G5lmajmbG\`arA'brB''rC\`\`rD:wq
"

# 18. multi-level undo (u)
printf 'orig\n' > "$d/f18"
run "multi-level undo" "$d/f18" \
	"A 1${ESC}A 2${ESC}A 3${ESC}u:w $d/f18_u1
u:w $d/f18_u2
u:wq
"
echo "-- f18_u1"
cat "$d/f18_u1"
echo "-- f18_u2"
cat "$d/f18_u2"

# 19. ex ranges (:N,Md, :N,My, :.,$d, :N,Ms///g), :r, :!cmd, :f
printf 'ins1\nins2\n' > "$d/f19_ins"
printf 'top\n' > "$d/f19_top"
printf 'a foo\nb foo\nc foo\nd foo\ne foo\nf foo\n' > "$d/f19"
run "ex ranges read shell fileinfo" "$d/f19" \
	":f
:2,3s/foo/BAR/g
:4,5d
:1,2y
Gp
:2r $d/f19_ins
:0r $d/f19_top
:6,\$d
:!printf 'shell ok\n' > $d/f19_sh
:f
:wq
"
echo "-- f19_sh"
cat "$d/f19_sh"

# 20. PageDown/PageUp/Home/End/Delete escape sequences
seq 1 40 | awk '{ printf "L%02d abc\n", $1 }' > "$d/f20"
run "pgdn pgup home end del" "$d/f20" \
	"${ESC}[6~${ESC}[FrZ${ESC}[H${ESC}[3~${ESC}[5~${ESC}[3~:wq
"

# 21. characters of UTF-8: insert, backspace, motions, x, r, f, t, ~, R, p, e
printf 'Grüße aus Köln\nnaïve café\n日本語 text\nabc äöü xyz\n' > "$d/f21"
run "characters" "$d/f21" \
	"llx\$XfüiüÄ${BS}${ESC}j0fïrîeaß${ESC}jlxp0Rä${ESC}j0fäctxÖÜ ${ESC}AéÉ${BS}${ESC}:1s/./X/g
:3s/[日本]/<&>/g
/ïv\|é
~:wq
"

rm -rf "$d"
