#!/bin/sh
# rivr - check each function's allocated instructions and code generation budgets
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/../.."
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
out=tmp/tests/codegen
mkdir -p "$out"
[ "$#" -gt 0 ] || set -- tests/codegen/*.rv $(grep -l "^// codegen:" tests/c/*.c)
count=0
for src do
	base=$out/$(basename "$src" .rv)
	# Compile each target and CPU once, even with several functions to check.
	awk '$1 == "//" && $2 == "codegen:" {
		if (NF < 6) { print FILENAME ":" FNR ": incomplete codegen check" > "/dev/stderr"; exit 1 }
		if (!seen[$3,$4]++) print $3, $4
	}' "$src" > "$base.cases"
	[ -s "$base.cases" ] || { echo "FAIL $src (no codegen checks)"; exit 1; }
	while read -r target cpu; do
		if [ -n "${CODEGEN_TARGETS:-}" ]; then
			case " $CODEGEN_TARGETS " in *" $target "*) ;; *) continue ;; esac
		fi
		file=$base.$target.$cpu
		flags=
		[ "$cpu" = - ] || flags="--cpu $cpu"
		if ! timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" -O2 -c -S --opt-stats \
			--target "$target" $flags "$src" -o "$file.o" > "$file.s" 2> "$file.stats"; then
			echo "FAIL $src $target $cpu (compile)"
			cat "$file.stats"
			exit 1
		fi
		awk -v target="$target" -v cpu="$cpu" -f tests/codegen/check.awk "$file.s" "$file.stats" "$src"
		count=$((count+1))
	done < "$base.cases"
done
[ "$count" -gt 0 ] || { echo "FAIL no codegen checks for $CODEGEN_TARGETS"; exit 1; }
echo "codegen: $count configurations passed"
