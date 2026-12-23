# rivr - hit rates of the static branch heuristics against profiles: the
# lines "bh WEIGHT SHARE name:dir ..." of rivr -fprofile-use=F --branch-stats
# (dir 1 predicts the first successor, whose share of the branch's runs is SHARE)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
$1 == "bh" { w = $2; q = $3; W += w; N++; best += w * (q > 0.5 ? 1 - q : q)
	for (i = 4; i <= NF; i++) { split($i, e, ":"); if (!e[2]) continue
		r = e[2] > 0 ? q : 1 - q; hw[e[1]] += w; hh[e[1]] += w * r; hn[e[1]]++; hu[e[1]] += r } }
END { for (h in hw) printf "%-6s branches %6d  weight %5.1f%%  hit %5.1f%% weighted, %5.1f%% by branch\n", h, hn[h], 100 * hw[h] / W, hw[h] ? 100 * hh[h] / hw[h] : 0, 100 * hu[h] / hn[h]
	printf "all    branches %6d  a perfect static prediction misses %.1f%%\n", N, W ? 100 * best / W : 0 }
