# rivr - minimal compiler and code generator
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

CXX ?= g++
CXXFLAGS ?= -O2 -g
CXXFLAGS += -I. -Icomp -std=c++17 -Wall -Wextra -Wno-unused-parameter -fno-exceptions -fno-rtti

SRC := $(shell find comp front codegen -name "*.cc" | sort)
# the build tree: build, or objs/cross/T for other hosts
BUILD ?= build
OBJ := $(SRC:%.cc=$(BUILD)/%.o)

all: $(BUILD)/rivr

$(BUILD)/rivr: $(OBJ)
	$(CXX) $(LDFLAGS) -o $@ $^

$(BUILD)/%.o: %.cc
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -MMD -MP -c -o $@ $<

# -O2 in every mode; test-all also -O0, -O1 and -O3 (before releases)
test: build/rivr
	tests/run.sh

test-all: build/rivr
	ALL=1 tests/run.sh

# SHA-256 of tests/lib/sha256.rv against C (cc -O2) and OpenSSL, Dhrystone
# and the kernel suites (UTF-8, Adler-32, image) against gcc on the host
BENCH_OPT ?= -O2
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

# rivr built statically for other hosts: tests/run.sh runs their JIT under
# qemu (objs/cross/T/rivr --jit); T2's cross toolchains by default
T2 ?= /srv/t2/build
CROSS_arm64 ?= $(T2)/arm64-desktop-26.9-desktop-arm64-linux/TOOLCHAIN/cross/bin/aarch64-t2-linux-gnu-g++
CROSS_rv64 ?= $(T2)/riscv64-rva23-desktop-26.9-desktop-riscv64-rva23-linux/TOOLCHAIN/cross/bin/riscv64-t2-linux-gnu-g++
CROSS_ppc64be ?= $(T2)/ppc64-desktop-26.9-desktop-powerpc64-power4-linux/TOOLCHAIN/cross/bin/powerpc64-t2-linux-gnu-g++
CROSS_ppc ?= $(CROSS_ppc64be) -m32 -mcpu=750
CROSS_ia64 ?= $(T2)/ia64-desktop-26.8-desktop-ia64-itanium2-linux/TOOLCHAIN/cross/bin/ia64-t2-linux-gnu-g++
CROSS_mips64 ?= $(T2)/mips64-desktop-26.10-desktop-mips64-EB-r5000-linux/TOOLCHAIN/cross/bin/mips64-t2-linux-gnuabi64-g++
# (ppc is left out: T2's 32-bit libstdc++ needs POWER4 instructions, fcfid,
# which no qemu-ppc CPU has; ppc64 has no little-endian toolchain)
CROSS_arm ?= $(T2)/armv7-desktop-26.8.15-desktop-arm-gnueabi-armv7-a-linux/TOOLCHAIN/cross/bin/armv7-t2-linux-gnueabihf-g++ -marm
CROSS_TARGETS ?= arm64 rv64 ppc64be ia64 arm mips64
cross:
	$(foreach t,$(CROSS_TARGETS),$(MAKE) BUILD=objs/cross/$(t) CXX="$(CROSS_$(t))" LDFLAGS=-static objs/cross/$(t)/rivr &&) true

clean:
	rm -rf build tmp

.PHONY: all test test-all bench cross clean

-include $(OBJ:.o=.d)
