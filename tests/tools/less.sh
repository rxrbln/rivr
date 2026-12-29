#!/bin/sh
# rivr - the cases of tests/tools/less.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

printf 'one\n\n\ntwo\nThree\nfour\n' > "$d/a"
printf 'alpha\nbeta\n' > "$d/b"
printf '01234567890123456789012345678901234567890123456789012345678901234567890123456789EXTRA\n' > "$d/long"

echo "== stdin"
printf 'hello\nworld\n' | $PROG
echo "-- exit $?"

echo "== line numbers and squeeze -N -s"
$PROG -N -s "$d/a"
echo "-- exit $?"

echo "== start +4"
$PROG +4 "$d/a"
echo "-- exit $?"

echo "== search -i -p three"
$PROG -i -p three "$d/a"
echo "-- exit $?"

echo "== chop -S"
$PROG -S "$d/long"
echo "-- exit $?"

echo "== multiple files"
$PROG "$d/a" "$d/b"
echo "-- exit $?"

echo "== missing file"
$PROG "$d/nope" > /dev/null 2> "$d/err"
echo "-- exit $?"
sed "s|$d/||g" "$d/err"

echo "== help"
$PROG --help | head -n 1
echo "-- exit $?"

echo "== columns of UTF-8 text"
i=0
while [ $i -lt 30 ]; do printf 'äö日'; i=$((i+1)); done > "$d/wide"
$PROG -S "$d/wide"
echo "-- exit $?"

# keys to a terminal of 4 lines by 20 columns; ESC as ~, CR as $, from the first screen on
term() {
    printf '== %s\n' "$1"
    printf '%s' "$2" | LESS_F="$d/color" LESS_O="$3" script -qec \
        'stty rows 4 cols 20 -onlcr; $PROG -X $LESS_O "$LESS_F"' /dev/null | sed "s|$d/||g" |
        tr '\033\r' '~$' | sed -n '/?25l/,$p' | sed '1s/.*?25l//'
    echo
}
printf '\033[31mred\033[0m line \033[1;44mblue\033[m\ttab, too long\n' > "$d/color"
printf 'a\001b \033[2Jno color\n\033[32mgr\033[1meen\033[m\nlast\n' >> "$d/color"
term "colors -R" q -R
term "without" q
term "a search beside colors" "/green
q" -R
term "from column 8" lq "-R -S"
# (U+009B and a byte that is no UTF-8, both the start of a sequence to some terminals)
printf 'a\302\23331mb\23331mc\n' > "$d/color"
term "control characters of 8 bits" q -R

rm -rf "$d"
