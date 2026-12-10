#!/bin/sh
# rivr - the cases of tests/tools/fmt.rv (PROG=fmt tests/tools/fmt.sh DIR > tests/tools/fmt.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

cat > $d/para <<'EOF'
The quick brown fox
jumps over the lazy dog
in the middle of a sunny afternoon.

Second paragraph starts here
and continues on another line.
EOF

cat > $d/indent <<'EOF'
    indented line one
    indented line two that is somewhat longer than thirty columns
  different indent starts a new paragraph here
EOF

cat > $d/spaces <<'EOF'
alpha   beta    gamma
delta  epsilon
EOF

cat > $d/split <<'EOF'
short one
short two
this is a much longer line that should be split at the requested column width
EOF

cat > $d/prefix <<'EOF'
int x = 1;
// this is a comment
// that spans multiple short lines
// and should be wrapped together
//
// second comment paragraph
int y = 2;
EOF

cat > $d/tagged <<'EOF'
* item one begins here and has
    continuation lines that stay indented
    by four spaces when wrapped
* item two
    also indented nicely
EOF

cat > $d/longword <<'EOF'
a supercalifragilisticexpialidocious word
EOF

run() {
	in=$1
	shift
	printf '== %s <%s\n' "$*" "$in"
	n=$#
	for a; do
		case $a in @*) a=$d/${a#@} ;; esac
		set -- "$@" "$a"
	done
	shift $n
	$PROG "$@" < $d/$in > $d/out 2> $d/err
	echo "-- exit $?"
	sed "s|$d/||g" $d/out
	sed "s|$d/||g; s/^/E: /" $d/err
}

run para -w 35
run indent -w 30
run spaces -w 40
run spaces -u -w 40
run split -s -w 25
run prefix -p // -w 35
run tagged -t -w 30
run longword -w 15
run para -w 40 @spaces -
run para @missing
run para -w 0
rm -rf $d
