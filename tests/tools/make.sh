#!/bin/sh
# rivr - the cases of tests/tools/make.rv: runs the program (the command words
# in $PROG) on Makefiles in $1 and verifies byte-exact output and exit status
# against host /usr/bin/make (PROG=/usr/bin/make tests/tools/make.sh DIR)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf $d
mkdir -p $d/proj $d/sub || exit 1
export LC_ALL=C

cat > $d/proj/Makefile <<'EOF'
# comment at top
.PHONY: all clean vars auto err

A = hello
B := $(A) world
A = hi
C ?= fallback
D ?= $(A)
LIST = one
LIST += two \
        three

all: out.o

out.o: a.txt b.txt a.txt
	@echo "building $@ from $< (all: $^, stem: $*)"
	cat $^ > $@

a.txt:
	echo alpha > $@

b.txt:
	echo beta > $@

vars:
	@echo "A=$(A) B=${B} C=$(C) D=$(D) LIST=$(LIST) DOLLAR=$$X"

auto:
	@echo "target=$@ stem=$*"

err:
	-false
	@echo after-ignored

fail:
	false
	@echo should-not-run

clean:
	rm -f out.o a.txt b.txt
EOF

cat > $d/proj/alt.mk <<'EOF'
hello:
	@echo "from alt.mk: $(MSG)"
EOF

cat > $d/sub/Makefile <<'EOF'
hi:
	@echo "in sub"
EOF

cat > $d/proj/cycle.mk <<'EOF'
.PHONY: a b
a: b
	@echo a
b: a
	@echo b
EOF

run() {
	label=$1
	shift
	printf '== %s\n' "$label"
	$PROG --no-print-directory "$@"
	echo "-- exit $?"
}

echo "== default build (from scratch)"
run "build all" -C $d/proj
cat $d/proj/out.o

echo "== up to date"
run "up to date" -C $d/proj

echo "== touch target older -> rebuild"
touch -d '2020-01-01 00:00:00' $d/proj/out.o
run "rebuild after touch" -C $d/proj

echo "== -B always make"
run "always make -B" -C $d/proj -B

echo "== -n dry run"
run "dry run -n" -C $d/proj -n clean

echo "== -s silent"
run "silent -s" -C $d/proj -s clean
run "silent build" -C $d/proj -s

echo "== variables, deferred vs simple, ?=, +=, CLI override, env"
C=from_env run "vars with env" -C $d/proj vars
run "vars with cli override" -C $d/proj vars A=override C=cli

echo "== -f alt.mk"
run "alt.mk" -C $d/proj -f alt.mk MSG=works

echo "== -C sub"
run "sub dir" -C $d/sub

echo "== - prefix ignores error"
printf '== ignore error\n'
$PROG --no-print-directory -C $d/proj err 2>/dev/null
echo "-- exit $?"

echo "== failing recipe exits 2"
printf '== fail recipe\n'
$PROG --no-print-directory -C $d/proj fail >/dev/null 2>&1
echo "-- exit $?"

echo "== circular dependency"
printf '== cycle\n'
$PROG --no-print-directory -C $d/proj -f cycle.mk a 2>$d/cyc.err
echo "-- exit $?"
grep -q 'Circular' $d/cyc.err && echo "circular detected"

echo "== missing target exits 2"
printf '== missing target\n'
$PROG --no-print-directory -C $d/proj no_such_target >/dev/null 2>&1
echo "-- exit $?"

echo "== parallel pattern rules and included dependencies"
mkdir -p "$d/proj/src" "$d/proj/build"
for f in b skip a; do echo "$f" > "$d/proj/src/$f.cc"; done
echo header > "$d/proj/input.h"
echo 'build/a.o: input.h' > "$d/proj/build/a.d"
cat > "$d/proj/parallel.mk" <<'MAKE'
S := $(filter-out src/skip.cc,$(wildcard src/*.cc))
O := $(patsubst src/%.cc,build/%.o,$(S))
all: $(O)
	@cat $^
build/%.o: src/%.cc
	@touch $(@D)/$*.started
	@i=0; while [ ! -e build/a.started ] || [ ! -e build/b.started ]; do \
		i=$$((i + 1)); [ "$$i" -lt 100 ] || exit 1; sleep 0.02; done
	@echo "$@ $< $^ $*" > $@
-include build/*.d
MAKE
run "parallel" -C "$d/proj" -j2 -f parallel.mk

# Content checks are a rivr extension. Keep the GNU comparison independent.
if [ "$PROG" != /usr/bin/make ]; then
	cat > "$d/proj/content.mk" <<'MAKE'
all: build/check.o
build/%.o: src/a.cc
	@cat $< input.h > $@
	@echo "$@: $< input.h" > $(@D)/$*.d
	@echo compiled >> log
MAKE
	check_content() {
		$PROG -C "$d/proj" -j 2 --check-content=build/state -f content.mk "$@" >/dev/null
	}
	check_content && check_content && [ "$(cat "$d/proj/log")" = compiled ] ||
		echo "FAIL unchanged build"
	printf 'edited\n' > "$d/proj/input.h"
	touch -d '2020-01-01 00:00:00' "$d/proj/input.h"
	check_content -n && check_content && check_content &&
		[ "$(cat "$d/proj/build/check.o")" = "$(printf 'a\nedited')" ] &&
		[ "$(wc -l < "$d/proj/log")" -eq 2 ] || echo "FAIL content dependency"
fi

rm -rf $d
