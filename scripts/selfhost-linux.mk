# rivr - rebuild the x86-64 Linux compiler with a previous rivr and its own runtime
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
RIVR ?= build/rivr
OUT ?= build/rivr-selfhost
STDINC ?= -nostdinc
MULTIARCH ?= x86_64-linux-gnu

BACKENDS := $(sort $(dir $(wildcard codegen/*/*.cc)))
DEFS := $(addprefix -DRIVR_BACKEND_,$(shell echo $(BACKENDS:codegen/%/=%) | tr a-z A-Z))
SRC := $(sort $(wildcard comp/*.cc front/*.cc front/c/*.cc codegen/*.cc codegen/*/*.cc)) lib/selfhost/linux.cc lib/selfhost/libc.cc
OBJ := $(addprefix $(OUT).objs/,$(SRC:.cc=.o)) $(OUT).objs/start.o $(OUT).objs/math.o
HEADERS := $(wildcard lib/selfhost/* lib/selfhost/sys/* lib/c/* comp/*.h front/*.h front/c/*.h codegen/*.h codegen/*/*.h)

.PHONY: all
all: $(OUT)

$(OUT): $(OBJ) lib/selfhost/linux.ld
	$(RIVR) ld -T lib/selfhost/linux.ld -o $@.new $(OBJ)
	$@.new --host-target
	mv $@.new $@

$(OUT).objs/start.o: lib/selfhost/linux.S $(RIVR)
	@mkdir -p $(@D)
	$(RIVR) as --target=x86-64 -c $< -o $@

$(OUT).objs/math.o: lib/math.rv $(RIVR)
	@mkdir -p $(@D)
	$(RIVR) --target x86-64 -c -O2 $< -o $@

$(OUT).objs/%.o: %.cc $(HEADERS) $(RIVR) scripts/selfhost-linux.mk
	@mkdir -p $(@D)
	$(RIVR) -c -fno-pic -mtls-local-exec -O2 -w -std=c++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics \
		$(STDINC) -I. -Icomp -Ilib/selfhost -Ilib/c -DRIVR_SELFHOST_LINUX -DRIVR_NO_DLOPEN \
		$(DEFS) '-DRIVR_MULTIARCH="$(MULTIARCH)"' '-DRIVR_HOST_TARGET="x86-64"' $< -o $@

.PHONY: check
check: $(OUT) $(OUT).objs/tests/selfhost-runtime.o
	$(OUT) ld -T lib/selfhost/linux.ld -o $(OUT).objs/runtime $(OUT).objs/tests/selfhost-runtime.o \
		$(OUT).objs/start.o $(OUT).objs/math.o $(OUT).objs/lib/selfhost/linux.o $(OUT).objs/lib/selfhost/libc.o
	RIVR_TEST=linux $(OUT).objs/runtime check >$(OUT).objs/runtime.log
	grep -qx 'selfhost: OK' $(OUT).objs/runtime.log
	$(MAKE) -f scripts/selfhost-linux.mk RIVR=$(OUT) OUT=$(OUT).next STDINC=-nostdinc all
	cmp $(OUT) $(OUT).next
	$(OUT).next --target x86-64 -c lib/std.rv -o $(OUT).objs/std.o
