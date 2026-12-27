#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
build=$1
target=${KRNL_TARGET:-x86-64-krnl}
case $target in
	*-krnl) ;;
	*) echo "expected a krnl target, got $target" >&2; exit 1 ;;
esac
dir=$(mktemp -d "$build/matrix.XXXXXXXX")
trap 'rm -rf "$dir"' EXIT
compile() {
	timeout -k 5 "${RIVR_TIMEOUT:-300}" "$RIVR" --target "$target" ${OPT:--O2} \
		$(sed -n 's,^// flags: *,,p' "$1") "$1" -o "$dir/probe"
}

# A missing backend must not turn the entire column into failed builds.
compile tests/tools/cat.rv
host=$("$RIVR" --host-target)
failed=0
{
	echo "# Unix tool builds"
	echo
	echo "Build results only. Options come from std.args tables or summaries for custom parsers."
	echo "A dash means no options are listed. Each failure shows the first compiler error."
	echo
	echo "| Tool | $host | $target | Options |"
	echo "| --- | --- | --- | --- |"
	for src in tests/tools/*.rv; do
		name=${src##*/}
		name=${name%.rv}
		test -x "$build/tools/$name"
		if compile "$src" > "$dir/$name.log" 2>&1; then
			result=built
		else
			case $? in
				124|137) result=timeout ;;
				*) result=failed
				   reason=$(sed -n '/: error: /{s/.*: error: //;p;q;}' "$dir/$name.log" | tr '|' '/')
				   if [ -n "$reason" ]; then result="failed ($reason)"; fi ;;
			esac
			echo "$name ($target): $result" >&2
			failed=1
		fi
		printf '| %s | built | %s | ' "$name" "$result"
		awk -v tool="$name" -f tests/tools/options.awk "$src"
	done
} > "$dir/report"
mv "$dir/report" "$build/tools.md"
echo "Wrote $build/tools.md"
test "$failed" = 0
