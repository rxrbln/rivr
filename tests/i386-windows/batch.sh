#!/bin/bash
# Run i386-windows programs in Windows 98 (OS_VERSION=4.0) or XP (5.1) in QEMU, many in one boot:
#   tests/i386-windows/batch.sh DIR NAME...
# runs DIR/NAME with the words in DIR/NAME.args and writes DIR/NAME.out, .err and .code (run.rv).
# DIR/disk holds more files for their directory D:\ .
# $WIN98_IMAGE and $WINXP_IMAGE are installed systems' disk images (not
# written to) that start D:\RUN.EXE at their logon (win.ini: run=); exit 77
# without one.
# Environment: WIN98_JOBS (machines at once, 4), WIN98_WALL_TIMEOUT (seconds a
# boot may take, 1500), RIVR (build/rivr)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
# the machine, and the seconds without a write after which it is off
if [ "${OS_VERSION:-4.0}" = 4.0 ]; then
	image=$WIN98_IMAGE machine="-M pc,acpi=off -cpu pentium2,-apic -m 128" quiet=6
else
	image=$WINXP_IMAGE machine="-M pc -cpu pentium3 -m 256" quiet=100
fi
[ -f "$image" ] || { echo "no image of Windows ${OS_VERSION:-4.0}"; exit 77; }
for t in qemu-system-i386 mcopy mkfs.fat; do command -v $t > /dev/null || { echo "no $t"; exit 77; }; done
dir=$(cd "$1" && pwd) || exit 1
shift
# at least 40 programs a machine, every job-th of the list
jobs=$((($# + 39) / 40))
[ $jobs -gt ${WIN98_JOBS:-4} ] && jobs=${WIN98_JOBS:-4}
if [ $jobs -gt 1 ]; then
	pids=
	for ((j = 0; j < jobs; j++)); do
		share=()
		for ((k = j + 1; k <= $#; k += jobs)); do share+=("${!k}"); done
		WIN98_JOBS=1 "$0" "$dir" "${share[@]}" &
		pids="$pids $!"
	done
	rc=0
	for p in $pids; do wait $p || rc=$?; done
	exit $rc
fi
cd "$(dirname "$0")/../.." || exit 1
run=$(mktemp -d "$dir/win98.XXXXXX") || exit 1
trap 'kill $pid 2> /dev/null; rm -rf "$run"' EXIT
${RIVR:-build/rivr} --target i386-windows --os-version ${OS_VERSION:-4.0} -O2 lib/sys/i386-windows.rv lib/std.rv tests/i386-windows/run.rv -o "$run/RUN.EXE" || exit 1

# the disk D: one FAT32 partition of 255 heads and 63 sectors a track
cyl=64 sect=$((64 * 255 * 63)) d=$run/d.img
truncate -s $((sect * 512)) $d
le() { for k in 0 8 16 24; do printf "\\\\x%02x" $(($1 >> k & 255)); done; }
printf "\x00\x01\x01\x00\x0c\xfe\x3f\x3f$(le 63)$(le $((sect - 63)))" | dd of=$d bs=1 seek=446 conv=notrunc status=none
printf '\x55\xaa' | dd of=$d bs=1 seek=510 conv=notrunc status=none
mkfs.fat -F 32 -s 8 -g 255/63 -h 63 --offset 63 $d $(((sect - 63) / 2)) > /dev/null || exit 1
export MTOOLS_SKIP_CHECK=1
fat="$d@@$((63 * 512))"
mkdir "$run/in" "$run/in/tmp" "$run/out"
for n in "$@"; do rm -f "$dir/$n.code"; ln "$dir/$n" "$run/in/$n.EXE" 2> /dev/null || cp "$dir/$n" "$run/in/$n.EXE"; done
for n in "$@"; do echo "$n $(cat "$dir/$n.args" 2> /dev/null)"; done | sed 's/ *$//' > "$run/in/LIST"
[ -d "$dir/disk" ] && cp -r "$dir/disk/." "$run/in/"
cp "$run/RUN.EXE" "$run/in/"
(cd "$run/in" && mcopy -s -Q -i "$fat" * ::) || exit 1

qemu-system-i386 $machine -vga cirrus -nic none -rtc base=localtime -display none -snapshot \
	-drive file="$image",if=ide,index=0 -drive file=$d,format=raw,if=ide,index=1,snapshot=off \
	-serial file:"$run/serial" -monitor none 2> /dev/null &
pid=$!
end=$((SECONDS + ${WIN98_WALL_TIMEOUT:-1500}))
while [ $SECONDS -lt $end ] && kill -0 $pid 2> /dev/null && ! grep -q "rivr-batch: done" "$run/serial" 2> /dev/null; do sleep 1; done
# the shutdown writes the disk's cache: until the machine is off or nothing more is written
for ((k = 0; k < 60; k++)); do kill -0 $pid 2> /dev/null || break; sleep 2; [ $(($(date +%s) - $(stat -c %Y $d))) -ge $quiet ] && break; done
grep -q "rivr-batch: done" "$run/serial" 2> /dev/null; rc=$?
log=$dir/win98-$1.log
tr -d '\r' < "$run/serial" > "$log" 2> /dev/null
kill $pid 2> /dev/null; wait $pid 2> /dev/null
mcopy -n -Q -i "$fat" '::*.out' '::*.err' '::*.cod' "$run/out/" 2> /dev/null
for n in "$@"; do
	for x in out err; do [ -f "$run/out/$n.$x" ] && cp "$run/out/$n.$x" "$dir/$n.$x"; done
	[ -s "$run/out/$n.cod" ] && cp "$run/out/$n.cod" "$dir/$n.code"
done
[ $rc = 0 ] || echo "the batch did not complete: $(tail -1 "$log")"
exit $rc
