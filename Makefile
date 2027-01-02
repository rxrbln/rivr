# rivr - minimal compiler and code generator
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

CXX ?= g++
CXXFLAGS ?= -O2 -g
# The compiler's own arithmetic and the code it writes must not depend on
# fused multiply-add, in native and self-hosted builds alike.
RIVR_FP_FLAGS := -ffp-contract=off
RIVR_BASE_CXXFLAGS := $(CXXFLAGS) -I. -Icomp -std=c++17 -Wall -Wextra -Wno-unused-parameter -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-asynchronous-unwind-tables $(RIVR_FP_FLAGS)

ALL_BACKENDS := alpha arm arm32 avr avr32 bfin bpf hppa i860 ia64 m68k mips ppc riscv sh sparc x86
BACKENDS ?= $(ALL_BACKENDS)
RIVR_CXXFLAGS := $(RIVR_BASE_CXXFLAGS) $(addprefix -DRIVR_BACKEND_,$(shell echo $(BACKENDS) | tr a-z A-Z))

HOST_MACHINE := $(shell $(CXX) $(CXXFLAGS) -dumpmachine 2>/dev/null)
HOST_BACKEND ?= $(if $(filter x86_64% i386% i486% i586% i686%,$(HOST_MACHINE)),x86,$(if $(filter aarch64% arm64%,$(HOST_MACHINE)),arm,$(if $(filter arm%,$(HOST_MACHINE)),arm32,$(if $(filter riscv%,$(HOST_MACHINE)),riscv,$(if $(filter powerpc% ppc%,$(HOST_MACHINE)),ppc,$(if $(filter mips%,$(HOST_MACHINE)),mips,$(if $(filter sparc%,$(HOST_MACHINE)),sparc,$(if $(filter alpha%,$(HOST_MACHINE)),alpha,$(if $(filter ia64%,$(HOST_MACHINE)),ia64,$(if $(filter m68k%,$(HOST_MACHINE)),m68k,$(if $(filter hppa%,$(HOST_MACHINE)),hppa,$(if $(filter sh4%,$(HOST_MACHINE)),sh,$(BACKENDS)))))))))))))
HOST_BACKEND_DEFS := $(addprefix -DRIVR_BACKEND_,$(shell echo $(HOST_BACKEND) | tr a-z A-Z))

SRC := $(shell find comp front -name "*.cc" | sort) \
       $(sort $(wildcard codegen/*.cc)) \
       $(sort $(foreach b,$(BACKENDS),$(wildcard codegen/$(b)/*.cc)))
# the build tree: build, or objs/cross/T for other hosts
BUILD ?= build
OBJ := $(SRC:%.cc=$(BUILD)/%.o)

RIVR_VERSION := $(or $(if $(wildcard .git),$(shell git log -1 --format='%H %cs' HEAD 2>/dev/null)),unknown)
RIVR_VERSION_FLAG := '-DRIVR_VERSION="$(RIVR_VERSION)"'

# Match the ABI of the compiler we build, including cross builds and -m32.
# Clang exposes its multiarch directory in the header search list.
MULTIARCH := $(shell $(CXX) $(CXXFLAGS) -print-multiarch 2>/dev/null || \
             $(CXX) $(CXXFLAGS) -E -v -x c++ /dev/null 2>&1 | \
             sed -n 's,^ /usr/include/\([[:alnum:]_.+-]*-linux-[[:alnum:]_.+-]*\)$$,\1,p' | head -1)
ifneq ($(MULTIARCH),)
$(BUILD)/comp/compile.o: private override CXX += -DRIVR_MULTIARCH='"$(MULTIARCH)"'
endif

all: $(BUILD)/rivr

$(BUILD)/comp/main.o: private override CXX += $(RIVR_VERSION_FLAG)
$(BUILD)/comp/main.o: $(BUILD)/.version

# Update each stamp only when its command changes, including removed backends.
.PHONY: FORCE
$(BUILD)/.compile: export RIVR_COMMAND := $(CXX) $(RIVR_CXXFLAGS)
$(BUILD)/.compile-host: export RIVR_COMMAND := $(CXX) $(RIVR_BASE_CXXFLAGS) $(HOST_BACKEND_DEFS)
$(BUILD)/.link: export RIVR_COMMAND := $(CXX) $(LDFLAGS) $(OBJ)
$(BUILD)/.version: export RIVR_COMMAND := $(RIVR_VERSION)
$(BUILD)/.compile $(BUILD)/.compile-host $(BUILD)/.link $(BUILD)/.tools $(BUILD)/.version: FORCE
	@mkdir -p $(BUILD)
	@printf '%s\n' "$$RIVR_COMMAND" >$@.tmp && \
		if cmp -s $@.tmp $@; then rm $@.tmp; else mv $@.tmp $@; fi

AR ?= ar
LIB_SRC := $(filter-out comp/main.cc comp/compile.cc comp/prelude.cc,$(sort $(wildcard comp/*.cc))) \
           $(sort $(wildcard codegen/*.cc)) \
           $(sort $(foreach b,$(BACKENDS),$(wildcard codegen/$(b)/*.cc)))
LIB_OBJ := $(LIB_SRC:%.cc=$(BUILD)/%.o) $(BUILD)/lib/comp/compile.o

$(BUILD)/lib/comp/compile.o: comp/compile.cc $(BUILD)/.compile
	@mkdir -p $(dir $@)
	$(CXX) $(RIVR_CXXFLAGS) -DRIVR_NO_FRONT -MMD -MP -c -o $@ $<

$(BUILD)/librivr.a: $(LIB_OBJ)
	rm -f $@
	$(AR) rcs $@ $(LIB_OBJ)

.PHONY: librivr
librivr: $(BUILD)/librivr.a

HOST_BACKEND_SRC := codegen/emit.cc
LIB_HOST_SRC := $(filter-out comp/main.cc comp/compile.cc comp/prelude.cc,$(sort $(wildcard comp/*.cc))) \
                $(filter-out $(HOST_BACKEND_SRC),$(sort $(wildcard codegen/*.cc))) \
                $(sort $(foreach b,$(HOST_BACKEND),$(wildcard codegen/$(b)/*.cc)))
LIB_HOST_OBJ := $(LIB_HOST_SRC:%.cc=$(BUILD)/%.o) \
                $(HOST_BACKEND_SRC:%.cc=$(BUILD)/lib-host/%.o) \
                $(BUILD)/lib/comp/compile.o

$(BUILD)/lib-host/%.o: %.cc $(BUILD)/.compile-host
	@mkdir -p $(dir $@)
	$(CXX) $(RIVR_BASE_CXXFLAGS) $(HOST_BACKEND_DEFS) -MMD -MP -c -o $@ $<

$(BUILD)/librivr-host.a: $(LIB_HOST_OBJ)
	rm -f $@
	$(AR) rcs $@ $(LIB_HOST_OBJ)

.PHONY: librivr-host
librivr-host: $(BUILD)/librivr-host.a

$(BUILD)/rivr: $(OBJ) $(BUILD)/.link
	$(CXX) $(LDFLAGS) -o $@ $(OBJ)

# rivr for DOS, compiled by itself with the C library of lib/selfhost: run it as
# BIN\RIVR.EXE beside LIB, with a DPMI host
DOS_SRC := $(filter comp/% front/% codegen/x86/%,$(SRC)) $(sort $(wildcard codegen/*.cc)) \
           lib/selfhost/libc.cc lib/selfhost/i386.rv lib/math.rv lib/sys/i386-dos.rv
$(BUILD)/rivr.exe: $(BUILD)/rivr $(DOS_SRC) $(wildcard lib/selfhost/* lib/selfhost/sys/*)
	$(BUILD)/rivr --target i386-dos -mieee -O2 $(RIVR_FP_FLAGS) -w -std=c++17 -I . -I comp -I lib/selfhost -DRIVR_NO_DLOPEN \
		-DRIVR_NO_THREADS -Dthread_local= -DRIVR_BACKEND_X86 '-DRIVR_HOST_TARGET="i386-dos"' $(RIVR_VERSION_FLAG) -o $@ $(DOS_SRC)

# and for Windows: rivr9x.exe for 95, 98 and Me, rivrxp.exe from XP on; the JIT
# loads DLLs through lib/selfhost/dl.rv
WIN_SRC := $(filter-out lib/sys/%,$(DOS_SRC)) lib/selfhost/dl.rv lib/sys/i386-windows.rv
$(BUILD)/rivr9x.exe: OS_VERSION := 4.0
$(BUILD)/rivrxp.exe: OS_VERSION := 5.1
$(BUILD)/rivr9x.exe $(BUILD)/rivrxp.exe: $(BUILD)/rivr $(WIN_SRC) $(wildcard lib/selfhost/* lib/selfhost/sys/*)
	$(BUILD)/rivr --target i386-windows --os-version $(OS_VERSION) -mieee -O2 $(RIVR_FP_FLAGS) -w -std=c++17 -I . -I comp -I lib/selfhost \
		-DRIVR_NO_DLOPEN -Dthread_local= -DRIVR_BACKEND_X86 '-DRIVR_HOST_TARGET="i386-windows"' \
		'-DRIVR_HOST_OS_VERSION="$(OS_VERSION)"' $(RIVR_VERSION_FLAG) -o $@ $(WIN_SRC)

# and for Mac OS X on PowerPC
MACPPC_SRC := $(filter comp/% front/% codegen/ppc/%,$(SRC)) $(sort $(wildcard codegen/*.cc)) \
              lib/selfhost/libc.cc lib/selfhost/ppc.rv lib/math.rv lib/sys/ppc-macos.rv
$(BUILD)/rivr-ppc-macos: $(BUILD)/rivr $(MACPPC_SRC) $(wildcard lib/selfhost/* lib/selfhost/*/*)
	$(BUILD)/rivr --target ppc-macos -O2 $(RIVR_FP_FLAGS) -w -std=c++17 -I . -I comp -I lib/selfhost -DRIVR_NO_DLOPEN \
		-DRIVR_NO_THREADS -Dthread_local= -DRIVR_BACKEND_PPC '-DRIVR_HOST_TARGET="ppc-macos"' $(RIVR_VERSION_FLAG) -o $@ $(MACPPC_SRC)

# and for AmigaOS, without an FPU
AMIGA_SRC := $(filter comp/% front/% codegen/m68k/%,$(SRC)) $(sort $(wildcard codegen/*.cc)) \
             lib/selfhost/libc.cc lib/selfhost/m68k.rv lib/math.rv lib/sys/m68k-amigaos.rv
$(BUILD)/rivr-m68k-amigaos: $(BUILD)/rivr $(AMIGA_SRC) $(wildcard lib/selfhost/* lib/selfhost/*/*)
	$(BUILD)/rivr --target m68k-amigaos --cpu -fpu -O2 $(RIVR_FP_FLAGS) -w -std=c++17 -I . -I comp -I lib/selfhost -DRIVR_NO_DLOPEN \
		-DRIVR_NO_THREADS -Dthread_local= -DRIVR_BACKEND_M68K '-DRIVR_HOST_TARGET="m68k-amigaos"' $(RIVR_VERSION_FLAG) -o $@ $(AMIGA_SRC)

$(BUILD)/%.o: %.cc $(BUILD)/.compile
	@mkdir -p $(dir $@)
	$(CXX) $(RIVR_CXXFLAGS) -MMD -MP -c -o $@ $<

.PHONY: test-build
test-build:
	tests/check-build.sh

RUNNERS := test test-all test-tools test-posix fuzz ulp bench bench-deflate
$(RUNNERS): $(BUILD)/rivr
$(RUNNERS): private export RIVR := $(BUILD)/rivr
# Simulators and fuzz generators still live in build/ with a custom BUILD.
test test-all fuzz: | build
build:
	@mkdir -p $@

# -O2 in every mode; test-all also -O0, -O1 and -O3 (before releases)
test:
	tests/run.sh

test-all:
	ALL=1 tests/run.sh

# the same code whatever C++ compiler built rivr: the suite's programs by
# $(BUILD)/rivr and by a build of HOST_CXX in objs/host (TARGETS, OPT)
HOST_CXX ?= $(if $(findstring clang,$(CXX)),g++,clang++)
.PHONY: test-host
test-host: $(BUILD)/rivr
	@mkdir -p objs && ln -sfn ../lib objs/lib  # as beside build/
	$(MAKE) BUILD=objs/host CXX="$(HOST_CXX)" objs/host/rivr
	RIVR=$(BUILD)/rivr RIVR2=objs/host/rivr tests/hostdiff.sh $(TARGETS)

# Build the host utilities independently of the recorded-output tests.
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
TOOL_OPT = $(or $(OPT),-O2)
TOOL_SRC := $(sort $(wildcard tests/tools/*.rv))
TOOL_BIN := $(TOOL_SRC:tests/tools/%.rv=$(BUILD)/tools/%)
TOOL_LIB := $(foreach dir,$(wildcard lib tests/tools/lib),$(shell find $(dir) -name '*.rv'))
$(BUILD)/.tools: export RIVR_COMMAND := $(TOOL_OPT)
.PHONY: tools install-tools test-tools-self
tools: $(TOOL_BIN)

$(BUILD)/tools/%: tests/tools/%.rv $(BUILD)/rivr $(BUILD)/.tools $(TOOL_LIB)
	@mkdir -p $(@D)
	@ulimit -d $${RIVR_MEMLIMIT:-2097152}; \
	timeout -k 5 $${RIVR_TIMEOUT:-300} $(BUILD)/rivr $(TOOL_OPT) \
	    $$(sed -n 's,^// flags: *,,p' $<) $< -o $@.tmp && mv $@.tmp $@

install-tools: tools
	install -d "$(DESTDIR)$(BINDIR)"
	install -m 755 $(TOOL_BIN) "$(DESTDIR)$(BINDIR)/"

.PHONY: tools-matrix
tools-matrix: tools
	RIVR=$(BUILD)/rivr sh tests/tools/matrix.sh "$(BUILD)"

test-tools-self: tools
	RIVR=$(BUILD)/rivr tests/tools/run.sh "$(abspath $(BUILD)/tools)"

# the Unix tool ports (cut, sort, tr) against GNU's output, on the host
test-tools:
	tests/tools/run.sh

test-posix:
	sh tests/posix/run.sh

# random programs with the same output at every level and on every target
# (differential tests: FIRST seed, COUNT programs, CFGS=TARGET/-ON ...)
fuzz:
	tests/fuzz/run.sh $(FIRST) $(COUNT)

# the math library's errors in ulps against the host's libm (TARGET=i386: x87)
ulp:
	tests/libm/ulp.sh

# SHA-256 of lib/std/crypto/sha.rv against C (cc -O2, tcc), Dhrystone
# and the kernel suites against gcc and tcc (where installed) on the host
BENCH_OPT ?= -O2
# REMOTE=user@host runs them on that machine (PIN=cpu for one core)
bench:
ifdef REMOTE
	BENCH_OPT="$(BENCH_OPT)" REMOTE=$(REMOTE) PIN=$(PIN) tests/bench/remote.sh
else
	@mkdir -p build/bench
	BENCH_OPT="$(BENCH_OPT)" tests/bench/sha256.sh
	BENCH_OPT="$(BENCH_OPT)" tests/bench/dhrystone.sh
	BENCH_OPT="$(BENCH_OPT)" tests/bench/kernels.sh
endif

bench-deflate:
	@mkdir -p build/bench
	BENCH_OPT="$(BENCH_OPT)" tests/bench/deflate.sh

.PHONY: test-pgo
test test-all: test-pgo
test-pgo: $(BUILD)/rivr
	RIVR=$< tests/pgo/run.sh

.PHONY: test-jit-api
test test-all: test-jit-api
test-jit-api: $(BUILD)/librivr.a tests/jit_api.cc
	@mkdir -p tmp
	$(CXX) $(RIVR_CXXFLAGS) -o $(BUILD)/jit_api tests/jit_api.cc $(BUILD)/librivr.a $(LDFLAGS)
	$(BUILD)/jit_api

# Scripts run on several threads, which can be the first ones in a function at the same time
VM_CXXFLAGS := $(RIVR_BASE_CXXFLAGS) -fthreadsafe-statics
WASM_SRCS := examples/vm/wasm/wasm_parse.cc examples/vm/wasm/wasm_types.cc examples/vm/wasm/wasm_gc.cc examples/vm/wasm/wasm_rt.cc \
	examples/vm/wasm/wasm_simd.cc examples/vm/wasm/wasm_base.cc examples/vm/wasm/wasm_jit.cc
WASM_OBJS := $(patsubst %.cc,$(BUILD)/%.o,$(WASM_SRCS))
$(BUILD)/examples/vm/wasm/%.o: examples/vm/wasm/%.cc $(BUILD)/.compile-host
	@mkdir -p $(dir $@)
	$(CXX) $(VM_CXXFLAGS) -Iexamples/vm $(HOST_BACKEND_DEFS) -MMD -MP -c -o $@ $<
$(BUILD)/libwasmjit.a: $(WASM_OBJS)
	rm -f $@
	$(AR) rcs $@ $^

.PHONY: libwasmjit
libwasmjit: $(BUILD)/libwasmjit.a

VM_PROGS := $(BUILD)/luajit $(BUILD)/jsjit $(BUILD)/jvm $(BUILD)/wasmjit
$(BUILD)/examples/vm/%.o: examples/vm/%.cc $(BUILD)/.compile-host
	@mkdir -p $(dir $@)
	$(CXX) $(VM_CXXFLAGS) $(HOST_BACKEND_DEFS) -MMD -MP -c -o $@ $<
# The JavaScript engine; jsjit.cc has its program and tests
JS_SRCS := $(sort $(wildcard examples/vm/js_*.cc))
JS_OBJS := $(JS_SRCS:%.cc=$(BUILD)/%.o)
$(JS_OBJS) $(BUILD)/examples/vm/jsjit.o: VM_CXXFLAGS += -fasynchronous-unwind-tables -DRIVR_JS_WASM
$(BUILD)/luajit $(BUILD)/jvm: $(BUILD)/%: $(BUILD)/examples/vm/%.o $(BUILD)/librivr-host.a
	$(CXX) -o $@ $< $(BUILD)/librivr-host.a $(LDFLAGS)
$(BUILD)/jsjit: $(BUILD)/examples/vm/jsjit.o $(JS_OBJS) $(BUILD)/libwasmjit.a $(BUILD)/librivr-host.a
	$(CXX) -o $@ $^ $(LDFLAGS)
$(BUILD)/wasmjit: $(BUILD)/examples/vm/wasm/wasm_main.o $(BUILD)/examples/vm/wasm/wasm_spec.o $(BUILD)/examples/vm/wasm/wasm_text.o $(BUILD)/libwasmjit.a $(BUILD)/librivr-host.a
	$(CXX) -o $@ $^ $(LDFLAGS)

.PHONY: examples-vm test-vm bench-lua bench-js bench-jvm
examples-vm: $(VM_PROGS)
test-vm: $(VM_PROGS)
	$(BUILD)/luajit --test --verify-ir
	$(BUILD)/jsjit --test --verify-ir
	$(BUILD)/jvm --test --verify-ir
	$(BUILD)/wasmjit --test --verify-ir
	$(BUILD)/wasmjit --spec --verify-ir tests/wasm

bench-lua: $(BUILD)/luajit
	RIVR_LUAJIT=$(BUILD)/luajit examples/vm/bench/run.sh

bench-js: $(BUILD)/jsjit
	RIVR_JSJIT=$(BUILD)/jsjit examples/vm/bench-js/run.sh

bench-jvm: $(BUILD)/jvm
	RIVR_JVM=$(BUILD)/jvm examples/vm/bench-jvm/run.sh

.PHONY: test-codegen
test test-all: test-codegen
test-codegen: $(BUILD)/rivr
	RIVR=$< tests/codegen/run.sh

.PHONY: test-opt-stats
test test-all: test-opt-stats
test-opt-stats: $(BUILD)/rivr
	RIVR=$< tests/opt-stats.sh

.PHONY: test-fences
test test-all: test-fences
test-fences: $(BUILD)/rivr
	RIVR=$< tests/fences.sh

.PHONY: test-sparc
test test-all: test-sparc
test-sparc: $(BUILD)/rivr
	RIVR=$< tests/sparc.sh

.PHONY: test-rv32
test test-all: test-rv32
test-rv32: $(BUILD)/rivr
	RIVR=$< tests/rv32.sh

.PHONY: test-sections
test test-all: test-sections
test-sections: $(BUILD)/rivr
	RIVR=$< tests/sections.sh

.PHONY: test-scaling
test test-all: test-scaling
test-scaling: $(BUILD)/rivr
	RIVR=$< tests/scaling.sh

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
# i386: the host compiler in 32-bit mode
CROSS_i386 ?= $(CXX) -m32
# x32: needs the C and C++ libraries for -mx32, so not in CROSS_TARGETS
CROSS_x32 ?= $(CXX) -mx32
CROSS_TARGETS ?= arm64 rv64 ppc64be ia64 arm mips64 i386
cross:
	@mkdir -p objs/cross && ln -sfn ../../lib objs/cross/lib  # as beside build/
	$(foreach t,$(CROSS_TARGETS),$(MAKE) BUILD=objs/cross/$(t) CXX="$(CROSS_$(t))" CXXFLAGS="-O2 -g -DRIVR_NO_DLOPEN" LDFLAGS=-static objs/cross/$(t)/rivr &&) true

# Model predictions build on every host. Native probes run on Linux x86-64, arm64 and rv64.
.PHONY: calibrate test-calibrate
calibrate: $(BUILD)/calibrate

$(BUILD)/calibrate: $(BUILD)/tests/bench/calibrate.o $(BUILD)/codegen/cpu.o $(BUILD)/comp/util.o
	$(CXX) $(LDFLAGS) -o $@ $^

-include $(BUILD)/tests/bench/calibrate.d

test-calibrate: $(BUILD)/calibrate
	tests/bench/calibrate.sh $<

# UNICODE_SOURCE=icu/source: the unpacked ICU that lib/unicode/data is made from, for the tests against its files
.PHONY: test-unicode
test-unicode:
	@mkdir -p $(BUILD)
	python3 scripts/make-unicode.py --check $(addsuffix /data/unidata,$(UNICODE_SOURCE))
ifneq ($(UNICODE_SOURCE),)
	$(CXX) -std=c++20 -O2 -Wall -Wextra -Werror -Ilib tests/unicode.cc -o $(BUILD)/test-unicode
	@$(BUILD)/test-unicode $(UNICODE_SOURCE)
endif

# INTL_SOURCE=icu/source: the unpacked ICU that lib/intl/data is made from, for a comparison with its data
.PHONY: test-intl
test-intl:
	@mkdir -p $(BUILD)
	python3 scripts/make-intl.py --check $(INTL_SOURCE)
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Werror -Ilib tests/intl.cc -o $(BUILD)/test-intl
	@$(BUILD)/test-intl
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Werror -DLIB_INTL_CURRENCIES=0 -DLIB_INTL_UNITS=0 -DLIB_INTL_CALENDARS=0 -DLIB_INTL_LANGUAGES=0 -DLIB_INTL_REGIONS=0 -DLIB_INTL_ZONES=0 -DLIB_INTL_IDEOGRAPHS=0 -Ilib tests/intl.cc -o $(BUILD)/test-intl
	@$(BUILD)/test-intl

.PHONY: test-deflate
test-deflate:
	@mkdir -p $(BUILD)
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Werror -I. tests/deflate.cc -o $(BUILD)/test-deflate
	@$(BUILD)/test-deflate

clean:
	rm -rf build

.PHONY: all test test-all test-tools test-posix fuzz ulp bench bench-deflate cross clean

-include $(OBJ:.o=.d) $(BUILD)/lib/comp/compile.d $(HOST_BACKEND_SRC:%.cc=$(BUILD)/lib-host/%.d) $(wildcard $(BUILD)/examples/vm/*.d) $(wildcard $(BUILD)/examples/vm/wasm/*.d)

.PHONY: test-runners
test test-all: test-runners
test-runners:
	tests/check-runners.sh
