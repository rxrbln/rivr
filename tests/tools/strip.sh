#!/bin/sh
# rivr - the cases of tests/tools/strip.rv (PROG=strip tests/tools/strip.sh DIR > tests/tools/strip.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

RIVR_BIN=${RIVR:-build/rivr}
[ -x "$RIVR_BIN" ] || RIVR_BIN=/home/ai/src/rivr/build/rivr

cat > $d/hello.rv <<'EOF'
import std;
fn isize main() {
    printf("stripped-ok\n");
    0
}
EOF

$RIVR_BIN -g -O2 $d/hello.rv -o $d/hello64 || exit 1
$RIVR_BIN --target ppc -g -O2 $d/hello.rv -o $d/hello32be || exit 1

has_sec() {
	readelf -S -W "$1" 2>/dev/null | grep -q " $2 " && echo "yes" || echo "no"
}

sz() {
	wc -c < "$1" | tr -d ' '
}

echo "== orig64"
echo "symtab=$(has_sec $d/hello64 .symtab) debug_info=$(has_sec $d/hello64 .debug_info)"
$d/hello64

echo "== strip -g -o (ELF64 LE)"
$PROG -g -o $d/hello64.g $d/hello64
echo "-- exit $?"
echo "symtab=$(has_sec $d/hello64.g .symtab) debug_info=$(has_sec $d/hello64.g .debug_info)"
[ "$(sz $d/hello64.g)" -lt "$(sz $d/hello64)" ] && echo "smaller=yes" || echo "smaller=no"
$d/hello64.g

echo "== strip -s -o (ELF64 LE)"
$PROG -s -o $d/hello64.s $d/hello64
echo "-- exit $?"
echo "symtab=$(has_sec $d/hello64.s .symtab) debug_info=$(has_sec $d/hello64.s .debug_info)"
[ "$(sz $d/hello64.s)" -lt "$(sz $d/hello64.g)" ] && echo "smaller=yes" || echo "smaller=no"
$d/hello64.s

echo "== strip in-place (ELF64 LE)"
cp $d/hello64 $d/hello64.ip
$PROG $d/hello64.ip
echo "-- exit $?"
echo "symtab=$(has_sec $d/hello64.ip .symtab) debug_info=$(has_sec $d/hello64.ip .debug_info)"
[ -x $d/hello64.ip ] && echo "exec=yes" || echo "exec=no"
$d/hello64.ip

echo "== strip -g and -s (ELF32 BE)"
echo "orig: symtab=$(has_sec $d/hello32be .symtab) debug_info=$(has_sec $d/hello32be .debug_info)"
$PROG -g -o $d/hello32be.g $d/hello32be
echo "-- -g exit $?"
echo "after -g: symtab=$(has_sec $d/hello32be.g .symtab) debug_info=$(has_sec $d/hello32be.g .debug_info)"
[ "$(sz $d/hello32be.g)" -lt "$(sz $d/hello32be)" ] && echo "smaller=yes" || echo "smaller=no"
$PROG -s -o $d/hello32be.s $d/hello32be
echo "-- -s exit $?"
echo "after -s: symtab=$(has_sec $d/hello32be.s .symtab) debug_info=$(has_sec $d/hello32be.s .debug_info)"
[ "$(sz $d/hello32be.s)" -lt "$(sz $d/hello32be.g)" ] && echo "smaller=yes" || echo "smaller=no"

echo "== errors"
printf 'not an elf file\n' > $d/bad
$PROG $d/bad 2> $d/err
echo "-- bad exit $?"
sed "s|$d/||g; s/^/E: /" $d/err
printf '\177ELF\002\001' > "$d/truncated"
printf '\177ELF\003\001' > "$d/class"
for bad in truncated class; do
	head -c 46 /dev/zero >> "$d/$bad"
	$PROG "$d/$bad" 2> "$d/err"
	echo "-- $bad exit $?"
	sed "s|$d/||g; s/^/E: /" "$d/err"
done
$PROG $d/missing 2> $d/err
echo "-- missing exit $?"
sed "s|$d/||g; s/^/E: /" $d/err

rm -rf $d
