// rivr - DWARF line table, types, variables and call frame information
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

// the debug sections in order, then the sections they may refer to
// fixes also refer to the code and the data sections, in Global::Sect order
enum DwarfSec : u8 { DS_ABBREV,
                     DS_INFO,
                     DS_LOC,
                     DS_LINE,
                     DS_FRAME,
                     DS_RANGES,
                     DS_COUNT,
                     DS_TEXT = DS_COUNT,
                     DS_RODATA,
                     DS_DATA,
                     DS_BSS,
                     DS_RELRO };

// an address or section offset at off: the target section plus addend,
// a relocation in an object file
struct DwarfFix {
  u32 off;
  u8 size, target;
  i64 addend;
};

struct DebugSection {
  const char* name = "";
  Vec<u8> data;
  Vec<DwarfFix> fixes;
};

// sections for code at textVA and read-only data at roVA, DS_COUNT entries
struct Layout;
void buildDwarf(Obj& o, Target& T, const Layout& L, Vec<DebugSection>& out);
