#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
mkdir -p tmp
dir=$(mktemp -d "$PWD/tmp/posix.XXXXXXXX")
trap 'rm -rf "$dir"' EXIT
for tool in cat cp cut grep head ln mkdir printf rm sed sh sort tail test tr uniq xargs; do
	timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" "${OPT:--O2}" "tests/tools/$tool.rv" -o "$dir/$tool"
done
timeout -k 5 "${RIVR_TIMEOUT:-300}" sh tests/posix/cases.sh "$dir" "$dir/sh" "$dir"

# Keep stdin open until the first output arrives. A buffered cat or an
# xargs waiting for physical EOF will block until the timeout.
mkfifo "$dir/feed"
for tool in cat xargs; do
	case "$tool" in
		cat) set -- "$dir/cat" -u ;;
		xargs) set -- "$dir/xargs" -E STOP "$dir/printf" '%s\n' ;;
	esac
	timeout -k 1 10 sh -ec '
		feed=$1
		shift
		"$@" < "$feed" | {
			exec 3> "$feed"
			printf "ready\nSTOP\n" >&3
			read -r reply
			[ "$reply" = ready ]
		}
	' sh "$dir/feed" "$@" || { echo "FAIL $tool pipe"; exit 1; }
	echo "PASS $tool pipe"
done
