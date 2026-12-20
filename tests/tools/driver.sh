# rivr - what the drivers of the tool tests share (sourced): the case
# directory $d (the driver's argument) and the ways a case runs $PROG
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p $d || exit 1
export LC_ALL=C

# a case: $PROG on the arguments after the first (@NAME: the file NAME of
# $d), its standard input the file $1 of $d (none if empty), its output in
# ${to:-$d/out}, its messages in $d/err; prints the case and its exit status
case_run() {
	in=$1
	shift
	if [ -n "$in" ]; then printf '== %s <%s\n' "$*" "$in"; else printf '== %s\n' "$*"; fi
	n=$#
	for a; do
		case $a in @*) a=$d/${a#@} ;; esac
		set -- "$@" "$a"
	done
	shift $n
	if [ -n "$in" ]; then $PROG "$@" < $d/$in > ${to:-$d/out} 2> $d/err; else $PROG "$@" > ${to:-$d/out} 2> $d/err; fi
	echo "-- exit $?"
}

# a case's output and messages, the case directory taken out of names
show() {
	sed "s|$d/||g" $d/out
	sed "s|$d/||g; s/^/E: /" $d/err
}

# a case without input, its arguments as they are, with its output and messages
run_words() {
	printf '== %s\n' "$*"
	$PROG "$@" > $d/out 2> $d/err
	echo "-- exit $?"
	cat $d/out
	sed 's/^/E: /' $d/err
}
