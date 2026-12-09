#!/bin/sh
# rivr - the cases of tests/tools/bc.rv (PROG=bc tests/tools/bc.sh DIR > tests/tools/bc.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

run() {
	label=$1
	shift
	printf '== %s\n' "$label"
	$PROG "$@" < $d/in > $d/out 2> $d/err
	echo "-- exit $?"
	cat $d/out
}

cat << 'EOF' > $d/in
2 + 3 * 4
(2 + 3) * 4
17 / 5
17 % 5
2 ^ 10
scale = 4
10 / 3
1 / 4
sqrt(2)
EOF
run "basic arithmetic and scale"

cat << 'EOF' > $d/in
obase = 16
255
obase = 2
42
obase = 10
ibase = 16
FF + 1
EOF
run "ibase and obase"

cat << 'EOF' > $d/in
x = 10
if (x > 5) print "big\n" else print "small\n"
s = 0
for (i = 1; i <= 10; i++) s += i
s
i = 5
while (i > 0) {
    if (i == 2) break
    i--
}
i
EOF
run "control flow"

cat << 'EOF' > $d/in
define fact(n) {
    if (n <= 1) return 1
    return n * fact(n - 1)
}
fact(6)
define sum_to(n) {
    auto i, t
    t = 0
    for (i = 1; i <= n; i++) t += i
    return t
}
i = 99
sum_to(5)
i
quit
999
EOF
run "functions and quit"

cat << 'EOF' > $d/in
scale = 6
s(0)
c(0)
a(1) * 4
e(1)
l(e(2))
EOF
run "mathlib" -l

rm -rf $d
