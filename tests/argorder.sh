#!/bin/sh
# rivr - host independence, checked statically (tests/argorder.cc): no call
# or operator of the compiler's sources has two operands that both create IR
# instructions or virtual registers, or that both write one local (a budget
# passed by reference, a captured counter): the result would follow the
# order the C++ compiler evaluates them in. The constant evaluator's own
# lowering is left out: its functions are of a module of their own
# (front/lower.cc).
# Needs clang's libraries (clang-cpp, llvm-config); not part of make test.
# usage: tests/argorder.sh [REPORT OPTION...]  (instead of these conflicts:
#        -w NAME, -x NAME, -e PLACE, -a; -a alone: every conflict, places to
#        read)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

cd "$(dirname "$0")/.." || exit 1
O=tmp/argorder
mkdir -p $O
ulimit -c 0; ulimit -d ${RIVR_MEMLIMIT:-8388608}
# (the libraries are built without RTTI)
[ $O/argorder -nt tests/argorder.cc ] ||
	timeout ${RIVR_TIMEOUT:-300} clang++ -O1 -std=c++17 -fno-rtti $(llvm-config --cppflags) tests/argorder.cc -o $O/argorder \
		$(llvm-config --ldflags) -lclang-cpp $(llvm-config --libs) || exit 1
rm -f $O/*.facts
defs=$(sed -n 's/^ALL_BACKENDS := //p' Makefile | tr a-z A-Z | sed 's/[A-Z0-9]\{1,\}/-DRIVR_BACKEND_&/g')
ls comp/*.cc front/*.cc front/c/*.cc codegen/*.cc codegen/*/*.cc | xargs -P ${JOBS:-$(nproc)} -I{} sh -c \
	"timeout ${RIVR_TIMEOUT:-300} $O/argorder {} -- -std=c++17 -I. -Icomp -fno-exceptions -fno-rtti -resource-dir $(clang++ -print-resource-dir) $defs > $O/\$(echo {} | tr / _).facts" || exit 1
[ $# = 0 ] && set -- -w IRFunc::nextId -w MFunc::nvregs -w local: -x Constants::run
$O/argorder --report "$@" $O/*.facts
