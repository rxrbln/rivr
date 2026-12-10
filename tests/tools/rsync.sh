#!/bin/sh
# rivr - the cases of tests/tools/rsync.rv (PROG=rsync tests/tools/rsync.sh DIR > tests/tools/rsync.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
umask 022
mkdir -p "$d/src/sub" || exit 1
printf 'hello world\n' > "$d/src/a.txt"
printf 'second file\n' > "$d/src/b.txt"
printf 'nested data\n' > "$d/src/sub/c.txt"
chmod 750 "$d/src/a.txt"
touch -d @1700000000 "$d/src/a.txt"
touch -d @1700000100 "$d/src/b.txt"
touch -d @1700000200 "$d/src/sub/c.txt"
ln -s a.txt "$d/src/link.txt"
export LC_ALL=C

echo "== single file"
$PROG "$d/src/a.txt" "$d/single.txt"
echo "-- exit $? content=$(cat "$d/single.txt")"

echo "== -a archive with trailing slash (src/ -> dst1/)"
$PROG -av "$d/src/" "$d/dst1/"
echo "-- exit $? a=$(cat "$d/dst1/a.txt") c=$(cat "$d/dst1/sub/c.txt") mode=$(stat -c %a "$d/dst1/a.txt") mtime=$(stat -c %Y "$d/dst1/a.txt") link=$(readlink "$d/dst1/link.txt")"

echo "== -a archive without trailing slash (src -> dst2/)"
$PROG -av "$d/src" "$d/dst2/"
echo "-- exit $? a=$(cat "$d/dst2/src/a.txt") c=$(cat "$d/dst2/src/sub/c.txt") link=$(readlink "$d/dst2/src/link.txt")"

echo "== quick-check idempotence"
$PROG -av --stats "$d/src/" "$d/dst1/"
echo "-- exit $?"

echo "== -c checksum detects same-size same-mtime change"
printf 'HELLO world\n' > "$d/src/a.txt"
chmod 750 "$d/src/a.txt"
touch -d @1700000000 "$d/src/a.txt"
$PROG -av --stats "$d/src/" "$d/dst1/"
echo "-- without -c dst1/a.txt=$(cat "$d/dst1/a.txt")"
$PROG -avc --stats "$d/src/" "$d/dst1/"
echo "-- exit $? with -c dst1/a.txt=$(cat "$d/dst1/a.txt")"

echo "== -n dry-run makes no changes"
printf 'extra\n' > "$d/src/new.txt"
printf 'stale\n' > "$d/dst1/stale.txt"
mkdir -p "$d/dst1/stale_dir"
printf 'gone\n' > "$d/dst1/stale_dir/old.txt"
$PROG -avn --delete "$d/src/" "$d/dst1/"
echo "-- exit $? new_exists=$(test -e "$d/dst1/new.txt" && echo yes || echo no) stale_exists=$(test -e "$d/dst1/stale.txt" && echo yes || echo no) dir_exists=$(test -d "$d/dst1/stale_dir" && echo yes || echo no)"

echo "== --delete removes extraneous file and subdir"
$PROG -av --delete "$d/src/" "$d/dst1/"
echo "-- exit $? new=$(cat "$d/dst1/new.txt") stale_exists=$(test -e "$d/dst1/stale.txt" && echo yes || echo no) dir_exists=$(test -d "$d/dst1/stale_dir" && echo yes || echo no)"

echo "== rolling-checksum delta sync (128 KiB, 37-byte insert + 16-byte edit)"
awk 'BEGIN {
    x = 1234567
    for (i = 0; i < 2048; i++) {
        x = (x * 1103515245 + 12345) % 2147483648
        printf "%08d:%010d:ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789abcdefg\n", i, x
    }
}' > "$d/delta_src.bin"
touch -d @1700001000 "$d/delta_src.bin"
$PROG -a --stats "$d/delta_src.bin" "$d/delta_dst.bin"
{
    dd if="$d/delta_src.bin" bs=1 count=100 2>/dev/null
    printf 'INSERTED_37_BYTES_FOR_ROLLING_DELTA!!'
    dd if="$d/delta_src.bin" bs=1 skip=100 count=924 2>/dev/null
    dd if="$d/delta_src.bin" bs=1024 skip=1 count=63 2>/dev/null
    printf 'MODIFIED16BYTES!'
    dd if="$d/delta_src.bin" bs=1 skip=65552 count=1008 2>/dev/null
    dd if="$d/delta_src.bin" bs=1024 skip=65 2>/dev/null
} > "$d/delta_mod.bin"
touch -d @1700002000 "$d/delta_mod.bin"
stats_out=$($PROG -a --stats "$d/delta_mod.bin" "$d/delta_dst.bin")
rc=$?
printf '%s\n' "$stats_out"
cmp -s "$d/delta_mod.bin" "$d/delta_dst.bin"
cmp_rc=$?
lit=$(printf '%s\n' "$stats_out" | awk '/^literal bytes:/ { print $3 }')
mat=$(printf '%s\n' "$stats_out" | awk '/^matched bytes:/ { print $3 }')
mat_ok=$(test "$mat" -gt 102400 && echo yes || echo no)
lit_ok=$(test "$lit" -lt 8192 && echo yes || echo no)
echo "-- exit $rc cmp=$cmp_rc matched_gt_100k=$mat_ok literal_lt_8k=$lit_ok"

echo "== -B 4096 custom block size delta sync"
cp "$d/delta_src.bin" "$d/delta_b4k.bin"
touch -d @1700001000 "$d/delta_b4k.bin"
$PROG -a -B 4096 --stats "$d/delta_mod.bin" "$d/delta_b4k.bin"
rc=$?
cmp -s "$d/delta_mod.bin" "$d/delta_b4k.bin"
echo "-- exit $rc cmp=$?"

echo "== -W whole-file disables delta"
cp "$d/delta_src.bin" "$d/delta_whole.bin"
touch -d @1700001000 "$d/delta_whole.bin"
$PROG -aW --stats "$d/delta_mod.bin" "$d/delta_whole.bin"
rc=$?
cmp -s "$d/delta_mod.bin" "$d/delta_whole.bin"
echo "-- exit $rc cmp=$?"

echo "== CLI error cases"
$PROG 2>/dev/null
r1=$?
$PROG "$d/src/a.txt" 2>/dev/null
r2=$?
$PROG -B 0 "$d/src/a.txt" "$d/err.txt" 2>/dev/null
r3=$?
$PROG "$d/nonexistent" "$d/err.txt" 2>/dev/null
r4=$?
$PROG --unknown-flag "$d/src/a.txt" "$d/err.txt" 2>/dev/null
r5=$?
$PROG "$d/src" "$d/nodir" 2>/dev/null
r6=$?
echo "-- exits $r1,$r2,$r3,$r4,$r5,$r6 nodir_exists=$(test -e "$d/nodir" && echo yes || echo no)"

rm -rf "$d"
