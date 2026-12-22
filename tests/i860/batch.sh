#!/bin/bash
# Run static Linux/i860 programs in one boot of Linux/i860 in MAME (magicst2):
#   tests/i860/batch.sh DIR NAME...
# runs DIR/NAME (argv[0] NAME, no environment, stdin /dev/null) and writes
# DIR/NAME.out, .err (stdout, stderr) and .code (exit code, or 128 + signal; a
# program over the time limit gets SIGKILL with its process group: 137).
# LOG-console.log is the guest console, LOG-mame.log MAME's output,
# LOG-results.txt the code and run time of every program (and "timeout"), for
# LOG I860_LOG or DIR/i860 (batches running at once in DIR need their own).
# Exit 0: the batch completed; 77: MAME, the kernel tree or the toolchain is
# missing (skip the target); other: the batch failed.
# Environment: I860 (~/src/i860), I860_MAME (MAME binary), I860_TIME_LIMIT
# (emulated seconds per program, 150), I860_BOOT_SECONDS (emulated seconds to
# the first program, 120), I860_STALL_SECONDS (emulated seconds without
# progress besides the time limit, 60), I860_WALL_TIMEOUT (host seconds,
# 3600), I860_RAMSIZE (8M, 16M, 32M, 64M), I860_RESULT_MB (result area,
# 256), I860_KEEP=1 keeps the run directory in objs/i860/run.
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
source /etc/profile
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
objs=$root/objs/i860
export I860=${I860:-$HOME/src/i860}
mame=${I860_MAME:-$I860/objs/mame-mame0289/magicst2}
roms=$I860/tmp/mame/roms
nvram=$I860/tmp/mame/nvram/magicst2
limit=${I860_TIME_LIMIT:-150}

skip() { echo "i860 batch: skipped: $*" >&2; exit 77; }
die() { echo "i860 batch: $*" >&2; exit 1; }
[ $# -ge 2 ] || { echo "usage: $0 DIR NAME..." >&2; exit 2; }
dir=$(cd "$1" && pwd) || die "no directory $1"
shift
[ -x "$mame" ] || skip "no MAME binary $mame"
[ -d $roms ] && [ -d $nvram ] || skip "no magicst2 ROMs or NVRAM in $I860/tmp/mame"
for n in "$@"; do
	[ -f "$dir/$n" ] || die "no program $dir/$n"
	rm -f "$dir/$n.out" "$dir/$n.err" "$dir/$n.code"
done
log=${I860_LOG:-$dir/i860}
# MAME runs in the run directory
case $log in /*) ;; *) log=$PWD/$log ;; esac
rm -f "$log-console.log" "$log-mame.log" "$log-results.txt"

mkdir -p $objs
tool=$objs/disktool
(
	flock 9
	if [ ! -x $tool ] || [ $here/disktool.cc -nt $tool ]; then
		${CXX:-c++} -O2 -std=c++17 -Wall -fno-exceptions -fno-rtti -o $tool.new $here/disktool.cc &&
			mv $tool.new $tool
	fi
) 9> $objs/disktool.lock || die "cannot build $tool"
bootdisk=$($here/kernel.sh)
rc=$?
[ $rc = 0 ] || exit $rc

mkdir -p $objs/run
run=$(mktemp -d $objs/run/XXXXXX) || die "cannot create a run directory"
[ "$I860_KEEP" = 1 ] || trap 'rm -rf "$run"' EXIT
mkdir -p $run/nvram $run/cfg $run/home
cp -r $nvram $run/nvram/
nonce=$(printf %08x $(( (RANDOM << 16 | RANDOM) ^ $$ )))
$tool pack $run/disk.img $bootdisk $((limit * 1000)) 0x$nonce ${I860_RESULT_MB:-256} "$dir" "$@" ||
	die "cannot build the disk image"

start=$(date +%s.%N)
(
	cd $run
	# MAME without video does not act on SIGTERM
	SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
	I860_BATCH_NONCE=$nonce I860_STALL_SECONDS=$((limit + ${I860_STALL_SECONDS:-60})) \
	I860_BOOT_SECONDS=${I860_BOOT_SECONDS:-120} \
	exec timeout -s KILL ${I860_WALL_TIMEOUT:-3600} "$mame" magicst2 -rompath $roms \
		-noreadconfig -noplugins -homepath $run/home -cfg_directory $run/cfg \
		-nvram_directory $run/nvram -input_directory $run -state_directory $run \
		-snapshot_directory $run -diff_directory $run -comment_directory $run \
		-share_directory $run -video none -sound none -frameskip 10 -nothrottle \
		-skip_gameinfo -ramsize ${I860_RAMSIZE:-64M} -hard $run/disk.img -serial0 printer -prin "$log-console.log" \
		-autoboot_script $here/batch.lua
) > "$log-mame.log" 2>&1
mrc=$?
wall=$(awk "BEGIN { print $(date +%s.%N) - $start }")
status=$(sed -n 's/^rivr-i860-batch: result: //p' "$log-mame.log")
boot=$(sed -n 's/^rivr-i860-batch: \(booted.*\) emulated seconds/\1/p' "$log-mame.log")
printf "i860 batch: %d programs, MAME ran %.1f s: %s%s\n" $# $wall "${boot:+$boot, }" \
	"${status:-MAME exit $mrc}" >&2

$tool unpack $run/disk.img "$dir" "$@" > "$log-results.txt"
urc=$?
[ $mrc = 124 ] || [ $mrc = 137 ] && die "MAME exceeded the wall time limit of ${I860_WALL_TIMEOUT:-3600} s"
case "$status" in
done*) [ $mrc = 0 ] || die "MAME exit status $mrc" ;;
*)
	last=$(sed -n 's/^rivr-i860: run \([0-9]*\).*/\1/p' "$log-console.log" 2> /dev/null | tail -1)
	[ -n "$last" ] && shift $last && echo "i860 batch: the last program started was $1" >&2
	die "the batch did not complete, see $log-console.log and $log-mame.log" ;;
esac
[ $urc = 0 ] || die "incomplete results"
exit 0
