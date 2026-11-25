# rivr - minimal compiler and code generator
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

CXX ?= g++
CXXFLAGS ?= -O2 -g
CXXFLAGS += -Isrc -std=c++17 -Wall -Wextra -Wno-unused-parameter -fno-exceptions -fno-rtti

SRC := $(shell find src -name "*.cc" | sort)
OBJ := $(SRC:src/%.cc=build/%.o)

all: build/rivr

build/rivr: $(OBJ)
	$(CXX) $(LDFLAGS) -o $@ $^

build/%.o: src/%.cc
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -MMD -MP -c -o $@ $<

test: build/rivr
	tests/run.sh

clean:
	rm -rf build tmp

.PHONY: all test clean

-include $(OBJ:.o=.d)
