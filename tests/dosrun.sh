#!/bin/sh
# rivr - test runner of i386-dos programs: DOSBox-X without a window, a DPMI
# host in $CWSDPMI (CWSDPMI.EXE); the output through a file, stderr from the log of the console, the exit status
# by the batch file's errorlevel
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
host=${CWSDPMI:-objs/dos/CWSDPMI.EXE}
[ -f "$host" ] || { echo "no DPMI host $host" >&2; exit 125; }
mkdir -p tmp/dos
d=$(mktemp -d tmp/dos/XXXXXX) || exit 125
trap 'rm -rf "$d"' EXIT
mkdir $d/TMP; cp "$1" $d/P.EXE && cp "$host" $d/CWSDPMI.EXE || exit 125
shift
{
	printf '@echo off\r\nP.EXE %s > OUT.TXT\r\nset E=0\r\n' "$*"
	i=1
	while [ $i -lt 256 ]; do printf 'if errorlevel %d set E=%d\r\n' $i $i; i=$((i+1)); done
	printf 'echo %%E%% > CODE.TXT\r\nexit\r\n'
} > $d/RUN.BAT
cat > $d/box.conf <<END
[sdl]
output = surface
[dosbox]
memsize = 64
startbanner = false
fastbioslogo = true
[cpu]
cputype = ${DOSCPU:-486}
core = ${DOSCORE:-normal}
cycles = max
[dos]
ver = ${DOSVER:-7.1}
END
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy timeout -k 1 ${DOSTIME:-300} dosbox-x -conf $d/box.conf -nogui -nomenu -log-con -fastlaunch \
	-c "mount c $d" -c "c:" -c "RUN.BAT" -c "exit" < /dev/null > $d/log 2>&1
# the console has the program's stderr
sed -n "1,/>RUN.BAT/d; s,^.*LOG: DOS CON: ,,p" $d/log | tr -d "\r" >&2
[ -f $d/OUT.TXT ] && cat $d/OUT.TXT
[ -f $d/CODE.TXT ] || { tail -5 $d/log >&2; exit 124; }
exit $(tr -dc 0-9 < $d/CODE.TXT)
