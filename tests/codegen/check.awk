# rivr - // codegen: TARGET CPU FUNCTION mnemonic|alternative !forbidden key<=limit ...
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
function fail(msg) {
	print "FAIL " FILENAME ":" FNR, target, cpu, fn, msg
	failed = 1
}
FILENAME == ARGV[1] {
	if (/^[^\t].*:\t# frame /) {
		fn = $1
		sub(/:$/, "", fn)
		headers[fn]++
	} else if (/^\t[^.#]/) {
		ops[fn,$1]++
		body[fn]++
	}
	next
}
FILENAME == ARGV[2] {
	if ($1 == "opt-stats") {
		stats[$2]++
		for (i = 3; i <= NF; i++)
			if (split($i, pair, "=") == 2)
				value[$2,pair[1]] = pair[2]
	}
	next
}
$1 == "//" && $2 == "codegen:" && $3 == target && $4 == cpu {
	fn = $5
	checks++
	if (headers[fn] != 1 || !body[fn] || stats[fn] != 1) {
		fail("missing or ambiguous assembly or statistics")
		next
	}
	for (i = 6; i <= NF; i++) {
		if ($i ~ /^[a-z_]+<=[0-9]+$/) {
			split($i, limit, "<=")
			n = value[fn,limit[1]]
			if (n !~ /^[0-9]+$/)
				fail("missing statistic " limit[1])
			else if (n+0 > limit[2]+0)
				fail($i " exceeded, got " n)
		} else if ($i ~ /^!?[[:alnum:]_.]+([|][[:alnum:]_.]+)*$/) {
			op = $i
			neg = sub(/^!/, "", op)
			n = split(op, names, "[|]")
			found = 0
			for (j = 1; j <= n; j++)
				if (ops[fn,names[j]]) found = 1
			if (found == neg)
				fail((neg ? "unexpected " : "missing ") op)
		} else
			fail("invalid assertion " $i)
	}
}
END { exit (failed || !checks) }
