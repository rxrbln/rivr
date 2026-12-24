#!/bin/sh
# Run ppc-macos programs in Mac OS X 10.4 in QEMU, all in one start:
#   tests/ppc-macos/batch.sh DIR NAME...
# runs DIR/NAME with the words in DIR/NAME.args and writes DIR/NAME.out, .err
# and .code. DIR/disk holds more files for their directory.
# $TIGER_IMAGE is an installed system's disk image (not written to) whose
# /etc/rc reads tests/ppc-macos/rc.job, copied to /etc/rc.job, by a line
# '. /etc/rc.job' at its top; exit 77 without it.
# Environment: QEMU_SYSTEM_PPC (qemu-system-ppc), TIGER_TIMEOUT (seconds, 900)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
[ -f "$TIGER_IMAGE" ] || { echo "no Mac OS X image \$TIGER_IMAGE"; exit 77; }
qemu=${QEMU_SYSTEM_PPC:-qemu-system-ppc}
command -v $qemu > /dev/null || { echo "no $qemu"; exit 77; }
root=$(cd "$(dirname "$0")/../.." && pwd)
dir=$(cd "$1" && pwd) || exit 1
shift
run=$(mktemp -d "$dir/tiger.XXXXXX") || exit 1
trap 'rm -rf "$run"' EXIT
mkdir -p "$run/in/p" "$run/in/tmp" "$run/in/tests"
cp -r "$root/tests/mod" "$run/in/tests/"
[ -d "$dir/disk" ] && cp -r "$dir/disk/." "$run/in/"
for n in "$@"; do
	rm -f "$dir/$n.code"
	ln "$dir/$n" "$run/in/p/$n" 2> /dev/null || cp "$dir/$n" "$run/in/p/$n"
	echo "$n $(cat "$dir/$n.args" 2> /dev/null)"
done > "$run/in/list"
cat > "$run/in/run.sh" <<'EOF'
while read n a; do
	perl -e 'alarm 60; exec @ARGV' ./p/$n $a > out/$n.out 2> out/$n.err < /dev/null
	echo $? > out/$n.code
done < list
EOF

# the second disk: a tar of the programs, at 256 MB the one of the results
d=$run/d.img
tar --format=ustar -cf "$d" -C "$run/in" . || exit 1
[ $(stat -c %s "$d") -le $((256 << 20)) ] || { echo "the programs take more than 256 MB"; exit 1; }
truncate -s 512M "$d"
timeout ${TIGER_TIMEOUT:-900} $qemu -M mac99,via=pmu -cpu g4 -m 512 -display none -serial none -monitor none \
	-prom-env 'auto-boot?=true' -no-reboot -boot c \
	-drive file="$TIGER_IMAGE",format=raw,if=ide,media=disk,snapshot=on \
	-drive file="$d",format=raw,if=ide,media=disk
rc=$?
dd if="$d" bs=1M skip=256 2> /dev/null | tar xf - -C "$run" 2> /dev/null
[ -d "$run/out" ] || { echo "no results, $qemu ended with $rc"; exit 1; }
for n in "$@"; do
	for x in out err code; do [ -f "$run/out/$n.$x" ] && cp "$run/out/$n.$x" "$dir/"; done
done
exit 0
