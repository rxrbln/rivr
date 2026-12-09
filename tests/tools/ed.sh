#!/bin/sh
# rivr - the cases of tests/tools/ed.rv: runs $PROG on scripted sessions in $1
# and prints each case's output, file contents and exit status;
# tests/tools/ed.expect is this output of GNU ed
# (PROG=ed tests/tools/ed.sh DIR > tests/tools/ed.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

run() {
	name=$1
	shift
	printf '== %s\n' "$name"
	"$@" > "$d/out" 2> "$d/err"
	echo "-- exit $?"
	sed "s|$d/||g" "$d/out"
	sed "s|$d/||g; s/^/E: /" "$d/err"
}

# 1. create file with append, write (with byte count), quit
run "create and write" $PROG <<EOF
a
alpha
beta
gamma
.
w $d/f1
q
EOF
echo "-- f1"
cat "$d/f1"

# 2. silent mode, print, numbered print, list, =, bare address, empty line
run "print n l = addressing" $PROG -s "$d/f1" <<'EOF'
1,3n
=
1=
2
-
+
$p
%p
q
EOF

# 3. list escaping
run "list escaping" $PROG -s <<'EOF'
a
foo	bar\baz$end
.
1l
Q
EOF

# 4. insert, change, delete, relative offsets
run "insert change delete" $PROG -s "$d/f1" <<'EOF'
1i
zero
.
2,3c
ONE
TWO
.
$-1d
,n
Q
EOF

# 5. forward /pat/ and backward ?pat? search with wrap
printf 'apple\nbanana\ncherry\ndate\nelderberry\n' > "$d/fruits"
run "search forward and backward" $PROG -s "$d/fruits" <<'EOF'
1
/ch/p
/app/p
?el?p
?ba?p
//p
??p
q
EOF

# 6. substitute: basic regex (^, $, ., *), &, g flag, alternate delimiter, reuse pattern
printf 'foo bar foo\n123 abc 456\nhello world\n' > "$d/sub"
run "substitute" $PROG -s "$d/sub" <<'EOF'
1s/foo/FOO/p
1s/foo/BAR/g
1p
2s/[0-9][0-9]*/[&]/gp
3s|^hello|HI|p
3s/world$/THERE/p
1,3s/ /_/g
%p
Q
EOF

# 7. join, move, copy (transfer)
printf 'a\nb\nc\nd\ne\n' > "$d/jmt"
run "join move transfer" $PROG -s "$d/jmt" <<'EOF'
1,2j
,p
1m$
,p
2,3t0
,n
Q
EOF

# 8. global g// and inverse v//
printf 'keep 1\ndrop 2\nkeep 3\ndrop 4\nkeep 5\n' > "$d/glob"
run "global g and v" $PROG -s "$d/glob" <<'EOF'
g/drop/d
,p
v/3/s/keep/KEEP/
,p
Q
EOF

# 9. undo (single and toggle)
run "undo" $PROG -s "$d/f1" <<'EOF'
2d
,p
u
,p
u
,p
Q
EOF

# 10. read (r), edit (e/E), filename (f), write to new file
printf 'extra1\nextra2\n' > "$d/extra"
run "read edit filename" $PROG "$d/f1" <<EOF
f
1r $d/extra
,p
w $d/f2
f
E $d/extra
,p
q
EOF
echo "-- f2"
cat "$d/f2"

# 11. prompt -p
run "prompt" $PROG -s -p '> ' "$d/extra" <<'EOF'
1p
2p
q
EOF

# 12. errors: invalid command, out-of-range address, dirty quit warning, Q force quit
run "error out of range" $PROG -s "$d/f1" <<'EOF'
99p
EOF
run "error invalid cmd" $PROG -s "$d/f1" <<'EOF'
X
EOF
run "dirty quit warning" $PROG -s "$d/f1" <<'EOF'
1d
q
EOF
run "dirty force quit" $PROG -s "$d/f1" <<'EOF'
1d
Q
EOF

rm -rf "$d"
