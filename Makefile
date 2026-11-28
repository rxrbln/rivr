# rivr - minimal compiler and code generator
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

CXX ?= g++
CXXFLAGS ?= -O2 -g
CXXFLAGS += -I. -Icomp -std=c++17 -Wall -Wextra -Wno-unused-parameter -fno-exceptions -fno-rtti

SRC := $(shell find comp front codegen -name "*.cc" | sort)
OBJ := $(SRC:%.cc=build/%.o)

all: build/rivr

build/rivr: $(OBJ)
	$(CXX) $(LDFLAGS) -o $@ $^

build/%.o: %.cc
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -MMD -MP -c -o $@ $<

test: build/rivr
	tests/run.sh

# SHA-256 of tests/lib/sha256.rv against C (cc -O2) and OpenSSL, Dhrystone
# and the kernel suites (UTF-8, Adler-32, image) against gcc on the host
BENCH_OPT ?= -O1
# REMOTE=user@host runs them on that machine (PIN=cpu for one core)
bench: build/rivr
ifdef REMOTE
	RIVR=build/rivr BENCH_OPT="$(BENCH_OPT)" REMOTE=$(REMOTE) PIN=$(PIN) tests/bench/remote.sh
else
	@mkdir -p build/bench
	build/rivr -c $(BENCH_OPT) tests/lib/sha256.rv -o build/bench/sha256-rv.o
	$(CC) -O2 -Wall -o build/bench/sha256 tests/bench/sha256.c build/bench/sha256-rv.o -lcrypto
	build/bench/sha256
	RIVR=build/rivr BENCH_OPT="$(BENCH_OPT)" tests/bench/dhrystone.sh
	RIVR=build/rivr BENCH_OPT="$(BENCH_OPT)" tests/bench/kernels.sh
endif

clean:
	rm -rf build tmp

.PHONY: all test bench clean

-include $(OBJ:.o=.d)
