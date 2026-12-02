#!/bin/sh
# rivr - test runner helper: runs an executable on $REMOTE (user@host),
# all runs over one shared ssh connection; prints the remote machine with -m
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
ssh_() {
	ssh -o BatchMode=yes -o ControlMaster=auto -o ControlPath="$HOME/.ssh/rivr-%r@%h:%p" -o ControlPersist=120 "$REMOTE" "$@"
}
[ "$1" = -m ] && { ssh_ uname -m; exit; }
# the program's arguments are plain words, the remote shell splits them
exe=$1
shift
ssh_ 'd=$(mktemp -d ~/.rivr-XXXXXX) || exit 125; cat > $d/x && chmod +x $d/x && (cd $d && ./x '"$*"'); r=$?; rm -rf $d; exit $r' < "$exe"
