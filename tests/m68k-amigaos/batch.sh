#!/bin/sh
# Run m68k-amigaos programs in AmigaOS in FS-UAE:
#   tests/m68k-amigaos/batch.sh DIR NAME...
# runs DIR/NAME with the words in DIR/NAME.args and writes DIR/NAME.out, .err
# and .code. DIR/disk holds more files for their directory.
# $AMIGA_SYSTEM is the directory of an installed system (3.2 or later, whose
# shell has *>), not written to, $AMIGA_ROM its A1200 Kickstart; exit 77 without.
# A program that ends the system or runs for 120 seconds runs
# again in a new start, for at most AMIGA_TIMEOUT seconds (3000), and gets the code
# 124 the second time.
# Environment: FS_UAE (fs-uae, 3.1), AMIGA_JOBS (emulators at once, 4),
# AMIGA_CPU (68020; 68000: an A600 with 10 MiB, whose Kickstart $AMIGA_ROM is;
# 68040, 68060 with their FPU, no software for the instructions they lack),
# AMIGA_FPU (0: none, 68882), AMIGA_STOCK (an A1200 as sold)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
[ -f "$AMIGA_ROM" ] && [ -d "$AMIGA_SYSTEM/C" ] || { echo "no AmigaOS \$AMIGA_SYSTEM and \$AMIGA_ROM"; exit 77; }
fs=${FS_UAE:-fs-uae}
command -v $fs > /dev/null && command -v Xvfb > /dev/null || { echo "no $fs or Xvfb"; exit 77; }
root=$(cd "$(dirname "$0")/../.." && pwd)
dir=$(cd "$1" && pwd) || exit 1
shift
run=$(mktemp -d "$dir/amiga.XXXXXX") || exit 1
trap 'kill $xv 2> /dev/null; kill -9 $(cat "$run"/*/pid 2> /dev/null) 2> /dev/null; rm -rf "$run"' EXIT
trap 'exit 1' HUP INT TERM
Xvfb -displayfd 3 -screen 0 800x600x24 3> "$run/display" > /dev/null 2>&1 &
xv=$!
i=0
while [ ! -s "$run/display" ] && [ $i -lt 50 ]; do sleep .1; i=$((i+1)); done
export DISPLAY=:$(cat "$run/display") SDL_AUDIODRIVER=dummy LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=1

# one start of the system in directory $1 with the programs of its list
start() {
	w=$1/work
	{
		echo "FailAt 2147483647"
		while read -r n a; do
			echo "p/$n >out/$n.out *>out/$n.err $a"
			echo "Echo >out/$n.code \$RC"
		done < $1/list
		echo 'Echo >done "end"'
	} > $w/run
	rm -rf $w/done $1/home
	mkdir $1/home
	cat > $1/conf.fs-uae <<EOF
[fs-uae]
kickstart_file = $AMIGA_ROM
hard_drive_0 = $1/sys
hard_drive_0_label = System
hard_drive_1 = $w
hard_drive_1_label = Work
warp_mode = 1
uae_cpu_speed = max
floppy_drive_count = 0
base_dir = $1/home
automatic_input_grab = 0
video_sync = 0
EOF
	if [ -n "$AMIGA_STOCK" ]; then echo "amiga_model = A1200"
	elif [ "$AMIGA_CPU" = 68040 ] || [ "$AMIGA_CPU" = 68060 ]; then
		cat <<EOF
amiga_model = A1200/020
uae_cpu_model = $AMIGA_CPU
uae_fpu_model = $AMIGA_CPU
uae_fpu_strict = true
uae_cpu_no_unimplemented = false
uae_fpu_no_unimplemented = false
uae_cpu_24bit_addressing = false
zorro_iii_memory = 131072
EOF
	# without its JIT, whose subx.l loses the overflow (3.1.66)
	elif [ "$AMIGA_CPU" = 68000 ]; then printf '%s\n' "amiga_model = A600" "chip_memory = 2048" "fast_memory = 8192"; else
		cat <<EOF
amiga_model = A1200/020
uae_cpu_model = ${AMIGA_CPU:-68020}
uae_fpu_model = ${AMIGA_FPU:-0}
uae_fpu_strict = true
uae_cpu_24bit_addressing = false
zorro_iii_memory = 131072
EOF
	fi >> $1/conf.fs-uae
	HOME=$1/home $fs $1/conf.fs-uae > $1/log 2>&1 < /dev/null &
	p=$!
	echo $p > $1/pid
	last= quiet=0
	# rarely the emulator stops answering: only a program's second try has the whole time
	while [ ! -e $w/done ] && kill -0 $p 2> /dev/null; do
		t=${AMIGA_TIMEOUT:-3000}
		[ $t -gt 120 ] && { [ -z "$again" ] || [ -e $w/out/$again.code ]; } && t=120
		[ $quiet -lt $((t * 5)) ] || break
		sleep .2
		now=$(ls $w/out | wc -l)
		if [ "$now" = "$last" ]; then quiet=$((quiet+1)); else quiet=0; last=$now; fi
	done
	kill $p 2> /dev/null
	(sleep 1; kill -9 $p 2> /dev/null) &
	wait $p 2> /dev/null
	rm $1/pid
	[ -e $w/done ]
}

# job $1: its list until all have run
job() {
	j=$run/$1
	mkdir -p $j/work/p $j/work/out $j/work/tests $j/work/tmp $j/sys
	cp -al "$AMIGA_SYSTEM"/* $j/sys/ 2> /dev/null || cp -r "$AMIGA_SYSTEM"/* $j/sys/
	rm -rf $j/sys/S
	mkdir -p $j/sys/S $j/sys/T
	printf '%s\n' 'C:SetPatch QUIET' 'C:Assign T: SYS:T' 'C:Stack 65536' 'Work:' 'Execute Work:run' > $j/sys/S/Startup-Sequence
	cp -r "$root/tests/mod" $j/work/tests/
	[ -d "$dir/disk" ] && cp -r "$dir/disk/." $j/work/
	while read -r n a; do ln "$dir/$n" $j/work/p/$n 2> /dev/null || cp "$dir/$n" $j/work/p/$n; done < $j/list
	starts=0 again=
	while [ -s $j/list ] && ! start $j; do
		# the first without a code ended it
		: > $j/rest
		bad=
		while read -r n a; do
			[ -f $j/work/out/$n.code ] && continue
			if [ -z "$bad" ] && [ "$again" = "$n" ]; then bad=$n; echo 124 > $j/work/out/$n.code; else
				[ -n "$bad" ] || { bad=$n again=$n; echo "$n: the system ended or was stopped, once more" >&2; }
				echo "$n $a" >> $j/rest
			fi
		done < $j/list
		mv $j/rest $j/list
		starts=$((starts+1))
		[ $starts -lt 20 ] || { echo "the system ends too often: $(tail -1 $j/log)"; break; }
	done
	for x in $j/work/out/*; do case $x in *.uaem) ;; *) cp $x "$dir/" ;; esac; done
}

jobs=${AMIGA_JOBS:-4} k=0
for n in "$@"; do
	rm -f "$dir/$n.code" "$dir/$n.out" "$dir/$n.err"
	mkdir -p $run/$((k % jobs))
	echo "$n $(cat "$dir/$n.args" 2> /dev/null)" >> $run/$((k % jobs))/list
	k=$((k+1))
done
pids=
k=0
while [ -d $run/$k ]; do job $k & pids="$pids $!"; k=$((k+1)); done
wait $pids
exit 0
