#!/bin/sh
# rivr - the cases of tests/tools/killall.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. tests/tools/driver.sh

# programs with names of their own, no other process has them
short=rvk$$
long=rivr_killall_long_$$
pids=
cleanup() {
	for p in $pids; do kill -9 $p 2>/dev/null; done
	rm -rf "$d"
}
trap cleanup EXIT
sleep=$(IFS=:; for p in $PATH; do [ -x "$p/sleep" ] && echo "$p/sleep" && break; done)
for n in ${short}a ${short}b ${long}_a ${long}_b; do ln -s "$sleep" "$d/$n"; done

# start NAME: its PID in $!, once it is that program
start() {
	"$d/$1" 30 &
	pids="$pids $!"
	for try in 1 2 3 4 5 6 7 8 9 10; do
		grep -aq "$1" /proc/$!/cmdline 2>/dev/null && return
		sleep 0.1
	done
	echo "$1 did not start"
	exit 1
}
state() { if kill -0 $2 2>/dev/null; then echo "$1 runs"; else wait $2 2>/dev/null; echo "$1 ended $?"; fi; }
run() {
	echo "== $*" | sed "s/$long/LONG/g; s/$short/SHORT/g; s/RVK[0-9]*A/SHORTA/g; s/-u $(id -un) /-u USER /"
	$PROG "$@" > $d/out 2>&1
	echo "-- exit $?"
	sed "s/$long/LONG/g; s/$short/SHORT/g; s/([0-9]*)/(PID)/g" $d/out
}

start ${short}a; a1=$!
start ${short}a; a2=$!
start ${short}b; b=$!
run -0 ${short}a
state a1 $a1
run -v -w ${short}a
state a1 $a1
state a2 $a2
state b $b
run ${short}a
run -q ${short}a
run -9 ${short}a ${short}b
state b $b

start ${short}a; a1=$!
run -I -s HUP $(echo ${short}a | tr a-z A-Z)
state a1 $a1
start ${short}a; a1=$!
start ${short}b; b=$!
run -r -SIGINT "^${short}[ab]\$" "^${short}\$"
wait $a1 $b
start ${short}a; a1=$!
echo n | run -i ${short}a
state a1 $a1
echo y | run -i -KILL ${short}a
state a1 $a1

start ${long}_a; a1=$!
start ${long}_b; b=$!
run -v -w ${long}_a
state a $a1
state b $b
run -u $(id -un) -w ${long}_b
state b $b
run -u rivr_no_such_user ${long}_b
run -s NONE ${short}a
run -l
