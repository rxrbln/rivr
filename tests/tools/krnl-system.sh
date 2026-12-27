#!/bin/sh
# Run as root in a disposable two-CPU krnl guest with the rivr commands on PATH.
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
# checks: nproc taskset env which id getent ping script
set -eu
test -e /dev/net/interfaces
test "$(nproc)" = 2
test "$(nproc --ignore=5)" = 1
test "$(taskset -c 0 nproc)" = 1
test "$(taskset 2 nproc --all)" = 2
taskset -pc 0 | grep -q 'current affinity list: 0-1'
taskset -p 2 0 | grep -q 'new affinity mask: 2'
if taskset -c 9 nproc 2>/dev/null; then exit 1; fi
test "$(env -i HELLO=krnl printenv HELLO)" = krnl
env -i which sh | grep -q '/bin/sh$'
test "$(id -u)" = 0
test "$(id -g)" = 0
getent hosts localhost | grep -q '^127.0.0.1 '
if test -e /etc/passwd || test -e /ext2/etc/passwd; then
    getent passwd 0 | grep -q '^root:'
    getent group 0 | grep -q '^root:'
    test "$(id -un)" = root
    test "$(id -u root)" = 0
fi
ping -q -c 2 -W 2 127.0.0.1 | grep -q '2 received'
ping -6 ::1 | grep -q '^pong6 ::1 '
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
if script -qec 'echo recorded; exit 7' "$d/log" > "$d/out"; then exit 1; else test "$?" = 7; fi
grep -q recorded "$d/log"
cmp "$d/out" "$d/log"
script -qec 'seq 1 3000' "$d/log" > "$d/out"
cmp "$d/out" "$d/log"
test "$(wc -l < "$d/log")" -eq 3000
echo ok
