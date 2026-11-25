// rivr - DWARF line table, compile unit and call frame information
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

struct DebugSection {
  const char* name = "";
  Vec<u8> data;
};

// sections for the linked text at textVA
void buildDwarf(Obj& o, Target& T, u64 textVA, u64 roVA, Vec<DebugSection>& out);
