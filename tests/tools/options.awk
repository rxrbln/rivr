# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

# Summaries for tools with their own option parsers.
BEGIN {
	custom["arp"] = "-a -n -i"
	custom["env"] = "-i --ignore-environment -u --unset -0 --null"
	custom["getent"] = "passwd group hosts"
	custom["ifconfig"] = "-a up down mtu"
	custom["ip"] = "addr link route neigh show set add del"
	custom["route"] = "-n add del"
	custom["stty"] = "-a size rows cols raw sane echo icanon isig onlcr"
	custom["taskset"] = "-c -p"
	custom["awk"] = "-F -v -f"
	custom["dd"] = "if= of= bs= ibs= obs= count= skip= seek= status= conv="
	custom["echo"] = "-n -e -E"
	custom["find"] = "-name -iname -type -size -empty -mindepth -maxdepth -print -print0 -delete -exec -a -and -o -or -not"
	custom["host"] = "-t -p -W -h --help"
	custom["kill"] = "-s --signal -l --list -h --help"
	custom["make"] = "-n -s -B -f -C --no-print-directory"
	custom["nc"] = "-l -u -z -p -w -h --help"
	custom["nice"] = "-n --adjustment -h --help"
	custom["nohup"] = "-h --help"
	custom["nslookup"] = "-type= -port= -h --help"
	custom["pkill"] = "-s --signal -f -x -i -v -c -n -o -u --euid -h --help"
	custom["ps"] = "-e -A -f -a -x -u -o -p --no-headers -h --help"
	custom["re2rv"] = "-r -m -s"
	custom["seq"] = "-w --equal-width -s --separator -f --format"
	custom["sh"] = "-c -o -s -e -x -u -f -C"
	custom["tar"] = "-c -x -t -v -f -C --strip-components"
	custom["time"] = "-p --portability -h --help"
	custom["timeout"] = "-s --signal -k --kill-after --preserve-status -h --help"
	custom["tmux"] = "-V -h --help -s -n -x -y"
	custom["watch"] = "-n --interval -t --no-title -e --errexit -g --chgexit -c --count -h --help"
	custom["xargs"] = "-0 --null -r --no-run-if-empty -t --verbose -n --max-args -E -I --replace -d --delimiter --help"
	options = custom[tool]
}
function add(flag) {
	options = options (options ? " " : "") flag
}
/\[[0-9]*\]Opt [a-zA-Z_]+ = \[/ { table = 1; sub(/^.*= \[/, "") }
table && /^[ \t]*\];/ { table = 0 }
table && /^[ \t]*\{ (0|'.'), / {
	if ($2 != "0,") add("-" substr($2, 2, 1))
	if ($3 != "null,") add("--" substr($3, 2, length($3) - 3))
}
table && /\];$/ { table = 0 }
/Args [a-zA-Z_]+\(/ { args = 1 }
/\.version = / { version = 1 }
END {
	if (args) add("--help")
	if (version) add("--version")
	print (options ? "`" options "`" : "—") " |"
}
