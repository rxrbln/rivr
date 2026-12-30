#!/bin/sh
# rivr - the cases of tests/tools/tmux.rv: CLI options, PTY command output,
# VT100 screen sequences, input forwarding, pane splits and window management
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

CB=$(printf '\002')

echo "== version and help"
$PROG -V
echo "-- exit $?"
$PROG -h
echo "-- exit $?"

echo "== single pane command and scroll"
$PROG -x 32 -y 5 -s dev -n run -- /bin/sh -c 'printf "line1\nline2\nline3\nline4\nline5\n"' < /dev/null
echo "-- exit $?"

echo "== vt100 cup cursor erase sgr tab cr bs"
$PROG -x 32 -y 5 -s vt -n term -- /bin/sh -c 'printf "XXXX\rAB\010C\tZ\n\033[2;4H\033[1;32mhi\033[0m\033[s!\033[u?\033[3;1HkeepXXXX\033[3;5H\033[K\033[4;1H\033[2Cok"' < /dev/null
echo "-- exit $?"

echo "== input forwarding and literal ctrl-b"
printf '%s%sok\n' "$CB" "$CB" | $PROG new -x 30 -y 4 -s io -n sh -- /bin/sh -c 'IFS= read line; printf "\033[2J\033[Hgot:%s\n" "$line" | tr "\002" "B"'
echo "-- exit $?"

echo "== vertical and horizontal splits"
printf '%s%%%s"%sd' "$CB" "$CB" "$CB" | $PROG new-session -x 30 -y 7 -s work -n sh -- /bin/sh -c 'exec cat'
echo "-- exit $?"

echo "== cycle pane and close pane"
printf '%s%%%so%sx%sd' "$CB" "$CB" "$CB" "$CB" | $PROG -x 30 -y 5 -s work -n sh -- /bin/sh -c 'exec cat'
echo "-- exit $?"

echo "== windows create switch and close"
printf '%sc%sc%sp%s0%sn%sd' "$CB" "$CB" "$CB" "$CB" "$CB" "$CB" | $PROG -x 40 -y 4 -s win -n sh -- /bin/sh -c 'exec cat'
echo "-- exit $?"

printf '%sc%s&%sd' "$CB" "$CB" "$CB" | $PROG -x 40 -y 4 -s win -n sh -- /bin/sh -c 'exec cat'
echo "-- exit $?"

echo "== errors"
$PROG -Z 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
$PROG -x 2 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
$PROG /dev/null badspec 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
echo "== direct /dev serial tty"
python3 - "$PROG" << 'EOF'
import os, pty, select, subprocess, sys, time
m, s = pty.openpty()
sname = os.ttyname(s)
p = subprocess.Popen(
    [sys.argv[1], "-x", "28", "-y", "4", "-s", "ser", "-n", "tty", sname, "115200,cs8,-parenb,-cstopb"],
    stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
p.stdin.write(b"ping\n")
p.stdin.flush()
got = b""
while b"ping\n" not in got:
    r, _, _ = select.select([m], [], [], 2.0)
    if not r:
        break
    got += os.read(m, 256)
os.write(m, b"hello serial\r\nrx:" + got.strip() + b"\r\n")
time.sleep(0.05)
os.close(s)
os.close(m)
out, err = p.communicate(timeout=5)
sys.stdout.buffer.write(out)
sys.stderr.buffer.write(err)
print(f"-- exit {p.returncode}")
EOF
echo "== UTF-8: wide characters, marks, what is no UTF-8"
$PROG -x 12 -y 6 -s ä -n Köln -- /bin/sh -c 'printf "Grüße 日本語\ne\314\201tude\n\377a\303(\n日本\rx"' < /dev/null
echo "-- exit $?"
rm -rf "$d"
