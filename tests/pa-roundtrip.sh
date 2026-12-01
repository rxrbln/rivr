#!/bin/sh
# rivr - encoding check of PA-RISC executables against GNU binutils: every
# instruction word of .text as objdump decodes it, assembled again by GNU
# as, must give the same word (jump table entries stay words). Needs the
# cross binutils (PA_CROSS, default hppa64-linux-gnu-; they take 32-bit
# code with .level 1.1 too).
# usage: tests/pa-roundtrip.sh [-l LEVEL] EXE...  (LEVEL 2.0w default)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
X=${PA_CROSS:-hppa64-linux-gnu-}
level=2.0w
[ "$1" = -l ] && { level=$2; shift 2; }
d=$(dirname "$0")/../tmp/roundtrip.$$
mkdir -p $d || exit 1
bad=0
for exe in "$@"; do
	${X}objdump -d --no-show-raw-insn "$exe" > $d/dis || { bad=1; continue; }
	${X}objdump -d "$exe" | awk -F'\t' '/^ *[0-9a-f]+:\t/ { gsub(/ /, "", $2); print $2 }' > $d/want
	# labels at every address; registers with %, immediates hex except the
	# bit positions, lengths and shifts of the field instructions
	awk -v level=$level '
	BEGIN { print "\t.level " level; print "\t.text" }
	/^ *[0-9a-f]+:\t/ {
		split($0, f, "\t"); a = f[1]; sub(/^ */, "", a); sub(/:$/, "", a)
		ins = f[2]; ops = ""
		if (i = index(ins, " ")) { ops = substr(ins, i + 1); ins = substr(ins, 1, i - 1) }
		printf "L%s:\n", a
		if (ins ~ /^#/) { printf "\t.word 0x%s\n", substr(ins, 2); next }
		if (ins == "be,l" && ops ~ /,sr0,r31$/) { ins = "ble"; sub(/,sr0,r31$/, "", ops) }
		if (ins == "addil") sub(/,r1$/, "", ops)
		# a branch target: an address and its symbol (generics hold <>)
		if (match(ops, /[0-9a-f]+ <.*>(,|$)/)) {
			t = substr(ops, RSTART, RLENGTH); e = t ~ /,$/ ? "," : ""; sub(/ .*/, "", t)
			ops = substr(ops, 1, RSTART - 1) "L" t e substr(ops, RSTART + RLENGTH)
		}
		field = ins ~ /^(extr|dep|shrp|hshl|hshr|permh|vextr|vdep|vshd|shd|zdep|zvdep)/
		n = split(ops, p, ",")
		out = ""
		for (k = 1; k <= n; k++) {
			s = p[k]
			if (s !~ /^L[0-9a-f]+$/) {
				s = gensub(/(^|[(])(r[0-9]+|rp|sp|dp|ret0|ret1|sar|fr[0-9]+[LR]?|sr[0-7])([()]|$)/, "\\1%\\2\\3", "g", s)
				s = gensub(/(^|[(])(r[0-9]+|rp|sp|dp|ret0|ret1|sar|fr[0-9]+[LR]?|sr[0-7])([()]|$)/, "\\1%\\2\\3", "g", s)
				if (!(field && !(ins ~ /^dep.*i/ && k == 1)))
					s = gensub(/(^|[L%R%(-]|[LR]%-?)([0-9a-f]+)($|[(])/, "\\10x\\2\\3", "g", s)
				if (s ~ /^-?[0-9a-f]+$/ && !field) s = gensub(/^(-?)([0-9a-f]+)$/, "\\10x\\2", 1, s)
			}
			out = out (k > 1 ? "," : "") s
		}
		printf "\t%s %s\n", ins, out
	}' $d/dis > $d/src.s
	if ! ${X}as -o $d/src.o $d/src.s 2> $d/as.err; then
		echo "$exe: GNU as rejects:"; head -10 $d/as.err; bad=1; continue
	fi
	${X}objdump -d $d/src.o | awk -F'\t' '/^ *[0-9a-f]+:\t/ { gsub(/ /, "", $2); print $2 }' > $d/got
	# the texts, branch targets left out (other addresses)
	for f in "$exe" $d/src.o; do
		${X}objdump -d --no-show-raw-insn $f | awk -F'\t' '/^ *[0-9a-f]+:\t/ { s = $2; sub(/[0-9a-f]+ <.*>(,|$)/, "T,", s); print s }'
	done > $d/texts
	n=$(wc -l < $d/want)
	head -n $n $d/texts > $d/wtext
	tail -n +$((n + 1)) $d/texts > $d/gtext
	paste -d'\t' $d/want $d/got $d/wtext $d/gtext > $d/all
	same=$(awk -F'\t' '$1 == $2' $d/all | wc -l)
	alt=$(awk -F'\t' '$1 != $2 && $3 == $4' $d/all | wc -l)
	diff=$(awk -F'\t' '$3 != $4' $d/all | wc -l)
	echo "$exe: $n words: $same identical, $alt the same instruction in another encoding, $diff differ"
	# another encoding: GNU as picks the short displacement forms where they fit
	awk -F'\t' '$1 != $2 && $3 == $4 { split($3, m, " "); print "  " m[1] " (" substr($1, 1, 2) " vs " substr($2, 1, 2) ")" }' $d/all | sort | uniq -c
	if [ "$diff" != 0 ]; then
		awk -F'\t' '$3 != $4' $d/all | head -10 | sed 's/^/  /'
		bad=1
	fi
done
[ -n "$KEEP" ] && echo "kept $d" || rm -rf $d
exit $bad
