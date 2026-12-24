#!/bin/sh
# rivr - the cases of tests/tools/awk.rv (PROG=awk tests/tools/awk.sh DIR > tests/tools/awk.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

cat << 'EOF' > $d/data
alice 10 red
bob 25 blue
carol 15 red
dave 30 green
EOF

cat << 'EOF' > $d/csv
one,two,three
four,five,six
EOF

cat << 'EOF' > $d/prog.awk
BEGIN { sum = 0 }
{ sum += $2 }
END { printf "total=%d count=%d\n", sum, NR }
EOF

run() {
	label=$1
	in=$2
	shift 2
	printf '== %s\n' "$label"
	$PROG "$@" < $d/$in > $d/out 2> $d/err
	echo "-- exit $?"
	cat $d/out
}

run "fields and NR/NF" data '{ print NR, NF, $1, $3 }'
run "-F csv" csv -F, '{ print $3 ":" $1 }'
run "-v and BEGIN/END" data -v scale=2 'BEGIN { print "start" } { s += $2 * scale } END { print s }'
run "-f progfile" data -f $d/prog.awk
run "regex pattern" data '/red/ { print $1 }'
run "range pattern" data '/bob/,/carol/ { print $1 }'
run "cond and next" data '$2 < 20 { next } { print $1, $2 }'
run "arrays and delete" data '{ c[$3] += $2 } END { print ("red" in c), c["red"], c["blue"]; delete c["blue"]; print ("blue" in c) }'
printf '== for-in\n'
$PROG '{ a[$3] += 1 } END { for (k in a) print k, a[k] }' < $d/data | sort
echo "-- exit $?"
run "string builtins" data 'NR == 1 { print length($1), substr($1, 2, 3), index($1, "ic"), toupper($1), tolower("XYZ") }'
run "split and sub/gsub" data 'NR == 1 { n = split("a:b:c", p, ":"); print n, p[2]; s = "foo bar foo"; sub(/foo/, "[&]", s); print s; gsub(/foo/, "X", s); print s }'
run "match" data 'NR <= 2 { print match($0, /[0-9]+/), RSTART, RLENGTH; print match($1, "z"), RSTART, RLENGTH }'
run "undefined function" data 'NR == 1 { print nosuch(1) } END { print "end" }'
run "name, space, (: concatenation" data 'NR == 1 { x = "a"; print x (1) }'
run "math and sprintf" data 'BEGIN { print int(3.9), sqrt(16), sprintf("%.2f", sin(0) + cos(0)) }'
run "redirect > and >>" data -v f=$d/redir '{ if (NR == 1) print $1 > f; else print $1 >> f }'
echo "== redir file"
cat $d/redir
run "exit code" data 'NR == 2 { print $1; exit 7 } END { print "done" }'

# characters of UTF-8, as GNU's in a UTF-8 locale
export LC_ALL=C.UTF-8
printf 'Grüße aus Köln\n日本語 text\nabc äöü xyz\ne\314\201tude\n' > $d/utf8
run "characters" utf8 '{ print length, length($1), substr($0, 3, 4), index($0, "ö"), match($0, /[äöü]/), RSTART, RLENGTH }'
run "character widths" utf8 '{ printf "%-8s|%6.2s|%c|\n", $1, $1, $1 }'
run "characters as fields" utf8 'BEGIN { FS = ""; print split("äöü", a, ""), a[2]; printf "%c%c\n", 228, 8364 } { print NF, $3 }'
run "empty matches" utf8 '{ gsub(/ü*/, "-"); print }'
rm -rf $d
