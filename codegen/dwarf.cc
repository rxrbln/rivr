// rivr - DWARF line table, compile unit and call frame information
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// DWARF 4 .debug_line/.debug_info/.debug_abbrev and a .debug_frame with
// one FDE per function, for ELF32 and ELF64 in either byte order. Static
// executables need no relocations, addresses are final here. Inlined code
// is a DW_TAG_inlined_subroutine with .debug_ranges, its variables inside.
#include "codegen/dwarf.h"
#include "codegen/link.h"
#include <algorithm>
#include <unistd.h>

namespace {

enum {
  DW_TAG_compile_unit = 0x11,
  DW_TAG_subprogram = 0x2e,
  DW_AT_name = 0x03,
  DW_AT_stmt_list = 0x10,
  DW_AT_low_pc = 0x11,
  DW_AT_high_pc = 0x12,
  DW_AT_language = 0x13,
  DW_AT_comp_dir = 0x1b,
  DW_AT_producer = 0x25,
  DW_AT_decl_file = 0x3a,
  DW_AT_decl_line = 0x3b,
  DW_AT_external = 0x3f,
  DW_AT_location = 0x02,
  DW_AT_byte_size = 0x0b,
  DW_AT_encoding = 0x3e,
  DW_AT_type = 0x49,
  DW_AT_frame_base = 0x40,
  DW_AT_count = 0x37,
  DW_TAG_formal_parameter = 0x05,
  DW_TAG_pointer_type = 0x0f,
  DW_TAG_array_type = 0x01,
  DW_TAG_subrange_type = 0x21,
  DW_TAG_base_type = 0x24,
  DW_TAG_variable = 0x34,
  DW_TAG_structure_type = 0x13,
  DW_TAG_union_type = 0x17,
  DW_TAG_member = 0x0d,
  DW_AT_data_member_location = 0x38,
  DW_AT_bit_size = 0x0d,
  DW_AT_data_bit_offset = 0x6b,
  DW_AT_declaration = 0x3c,
  DW_TAG_enumeration_type = 0x04,
  DW_TAG_enumerator = 0x28,
  DW_AT_const_value = 0x1c,
  DW_TAG_volatile_type = 0x35,
  DW_TAG_subroutine_type = 0x15,
  DW_AT_prototyped = 0x27,
  DW_TAG_inlined_subroutine = 0x1d,
  DW_AT_inline = 0x20,
  DW_AT_abstract_origin = 0x31,
  DW_AT_ranges = 0x55,
  DW_AT_call_file = 0x58,
  DW_AT_call_line = 0x59,
  DW_INL_inlined = 1,
  DW_FORM_data1 = 0x0b,
  DW_FORM_ref4 = 0x13,
  DW_FORM_exprloc = 0x18,
  DW_OP_addr = 0x03,
  DW_OP_const2u = 0x0a,
  DW_OP_const4u = 0x0c,
  DW_OP_const8u = 0x0e,
  DW_OP_consts = 0x11,
  DW_OP_regx = 0x90,
  DW_OP_fbreg = 0x91,
  DW_OP_piece = 0x93,
  DW_OP_form_tls_address = 0x9b,
  DW_OP_call_frame_cfa = 0x9c,
  DW_OP_implicit_value = 0x9e,
  DW_OP_stack_value = 0x9f,
  DW_FORM_addr = 0x01,
  DW_FORM_data2 = 0x05,
  DW_FORM_data4 = 0x06,
  DW_FORM_string = 0x08,
  DW_FORM_udata = 0x0f,
  DW_FORM_sec_offset = 0x17,
  DW_FORM_flag = 0x0c,
  DW_FORM_flag_present = 0x19,
  DW_FORM_sdata = 0x0d,
  DW_FORM_block1 = 0x0a,
  DW_LANG_C99 = 0x0c,
  DW_LNS_copy = 1,
  DW_LNS_advance_pc = 2,
  DW_LNS_advance_line = 3,
  DW_LNS_set_file = 4,
  DW_LNS_set_prologue_end = 10,
  DW_LNE_end_sequence = 1,
  DW_LNE_set_address = 2,
  DW_CFA_advance_loc1 = 0x02,
  DW_CFA_advance_loc2 = 0x03,
  DW_CFA_advance_loc4 = 0x04,
  DW_CFA_offset_extended = 0x05,
  DW_CFA_restore_extended = 0x06,
  DW_CFA_advance_loc = 0x40,
  DW_CFA_offset = 0x80,
  DW_CFA_restore = 0xc0,
  DW_CFA_remember_state = 0x0a,
  DW_CFA_restore_state = 0x0b,
  DW_CFA_def_cfa = 0x0c,
  DW_CFA_def_cfa_offset = 0x0e,
  DW_CFA_offset_extended_sf = 0x11,
  DW_CFA_register = 0x09,
  DW_CFA_def_cfa_register = 0x0d,
  DW_CFA_GNU_window_save = 0x2d,
  DW_CFA_def_cfa_sf = 0x12,
  DW_CFA_def_cfa_offset_sf = 0x13,
};

struct W {
  Vec<u8>& b;
  bool be;
  u32 asz;
  Vec<DwarfFix>* fix = nullptr;
  const Layout* L = nullptr;
  const Obj* o = nullptr;
  RIVR_NOINLINE void u8_(u64 v) { b.push((u8)v); }
  // addresses in code or data and offsets into debug sections
  RIVR_NOINLINE void ref(u64 v, u32 size, u8 target, i64 addend) {
    if (fix)
      fix->push(DwarfFix{b.n, (u8)size, target, addend});
    putN(b, v, size, be);
  }
  RIVR_NOINLINE void text(u64 off) { ref(L->textVA + off, asz, DS_TEXT, (i64)off); }
  // the address of global g, relocated against its section
  RIVR_NOINLINE void global(u32 g) { ref(dataAddr(*o, *L, g), asz, (u8)(DS_RODATA + o->dataSec[g]), (i64)o->dataOff[g]); }
  // a thread-local variable's place: its offset in each thread's block, on Mach-O its descriptor's address
  RIVR_NOINLINE void threadLocal(u32 g) {
    u8_(asz == 8 ? DW_OP_const8u : asz == 4 ? DW_OP_const4u
                                            : DW_OP_const2u);
    if (o->tlvs.n)
      global((u32)o->ir->tlsAt[g]);
    else {
      if (fix)
        fix->push(DwarfFix{b.n, (u8)asz, DS_TLS, g});
      addr(dataAddr(*o, *L, g) - L->tdataVA);
    }
    u8_(DW_OP_form_tls_address);
  }
  RIVR_NOINLINE void secOff(u32 off, u8 sec) { ref(off, 4, sec, off); }
  RIVR_NOINLINE void u16_(u64 v) { putN(b, v, 2, be); }
  RIVR_NOINLINE void u32_(u64 v) { putN(b, v, 4, be); }
  RIVR_NOINLINE void addr(u64 v) { putN(b, v, asz, be); }
  RIVR_NOINLINE void str(const char* s) { putZStr(b, s); }
  void uleb(u64 v) { putULEB(b, v); }
  void sleb(i64 v) { putSLEB(b, v); }
  // a 32-bit length field, patched once the unit is complete
  RIVR_NOINLINE u32 lengthStart() {
    u32 at = b.n;
    u32_(0);
    return at;
  }
  RIVR_NOINLINE void lengthEnd(u32 at) { setN(&b[at], b.n - at - 4, 4, be); }
};

enum Abbrev : u32 {
  AB_CU = 1,
  AB_SUB,
  AB_SUBT,
  AB_BASE,
  AB_PTR,
  AB_ARRAY,
  AB_RANGE,
  AB_STRUCT,
  AB_STRUCT_DECL,
  AB_UNION_DECL,
  AB_MEMBER,
  AB_BITS,
  AB_GVAR,
  AB_ENUM,
  AB_ENUMERATOR,
  AB_PARAM_LIST,
  AB_PARAM_EXPR,
  AB_PARAM,
  AB_VAR_LIST,
  AB_VAR_EXPR,
  AB_VAR,
  AB_ABSTRACT,
  AB_INLINED,
  AB_VOLATILE,
  AB_SUBR,
  AB_SUBR_T,
  AB_FPARAM,
  AB_UNION,
  AB_GCONST,
  AB_CU_RANGES,
};

void abbrev(Vec<u8>& out, bool be) {
  W w{out, be, 0};
  auto start = [&](u32 code, u32 tag, bool kids) { w.uleb(code); w.uleb(tag); w.u8_(kids); };
  auto attr = [&](u32 at, u32 form) { w.uleb(at); w.uleb(form); };
  auto end = [&]() { w.uleb(0); w.uleb(0); };
  start(AB_CU, DW_TAG_compile_unit, true);
  attr(DW_AT_producer, DW_FORM_string);
  attr(DW_AT_language, DW_FORM_data2);
  attr(DW_AT_name, DW_FORM_string);
  attr(DW_AT_comp_dir, DW_FORM_string);
  attr(DW_AT_low_pc, DW_FORM_addr);
  attr(DW_AT_high_pc, DW_FORM_data4);
  attr(DW_AT_stmt_list, DW_FORM_sec_offset);
  end();
  start(AB_CU_RANGES, DW_TAG_compile_unit, true);
  attr(DW_AT_producer, DW_FORM_string);
  attr(DW_AT_language, DW_FORM_data2);
  attr(DW_AT_name, DW_FORM_string);
  attr(DW_AT_comp_dir, DW_FORM_string);
  attr(DW_AT_ranges, DW_FORM_sec_offset);
  attr(DW_AT_stmt_list, DW_FORM_sec_offset);
  end();
  for (u32 typed = 0; typed < 2; typed++) {
    start(typed ? AB_SUBT : AB_SUB, DW_TAG_subprogram, true);
    attr(DW_AT_name, DW_FORM_string);
    attr(DW_AT_decl_file, DW_FORM_udata);
    attr(DW_AT_decl_line, DW_FORM_udata);
    if (typed)
      attr(DW_AT_type, DW_FORM_ref4);
    attr(DW_AT_low_pc, DW_FORM_addr);
    attr(DW_AT_high_pc, DW_FORM_data4);
    attr(DW_AT_frame_base, DW_FORM_exprloc);
    attr(DW_AT_external, DW_FORM_flag);
    end();
  }
  start(AB_BASE, DW_TAG_base_type, false);
  attr(DW_AT_name, DW_FORM_string);
  attr(DW_AT_encoding, DW_FORM_data1);
  attr(DW_AT_byte_size, DW_FORM_data1);
  end();
  start(AB_PTR, DW_TAG_pointer_type, false);
  attr(DW_AT_byte_size, DW_FORM_data1);
  attr(DW_AT_type, DW_FORM_ref4);
  end();
  start(AB_ARRAY, DW_TAG_array_type, true);
  attr(DW_AT_type, DW_FORM_ref4);
  end();
  start(AB_RANGE, DW_TAG_subrange_type, false);
  attr(DW_AT_count, DW_FORM_udata);
  end();
  for (u32 u = 0; u < 2; u++) {
    start(u ? AB_UNION : AB_STRUCT, u ? DW_TAG_union_type : DW_TAG_structure_type, true);
    attr(DW_AT_name, DW_FORM_string);
    attr(DW_AT_byte_size, DW_FORM_udata);
    end();
    start(u ? AB_UNION_DECL : AB_STRUCT_DECL, u ? DW_TAG_union_type : DW_TAG_structure_type, false);
    attr(DW_AT_name, DW_FORM_string);
    attr(DW_AT_declaration, DW_FORM_flag_present);
    end();
  }
  start(AB_MEMBER, DW_TAG_member, false);
  attr(DW_AT_name, DW_FORM_string);
  attr(DW_AT_type, DW_FORM_ref4);
  attr(DW_AT_data_member_location, DW_FORM_udata);
  end();
  start(AB_BITS, DW_TAG_member, false);
  attr(DW_AT_name, DW_FORM_string);
  attr(DW_AT_type, DW_FORM_ref4);
  attr(DW_AT_bit_size, DW_FORM_udata);
  attr(DW_AT_data_bit_offset, DW_FORM_udata);
  end();
  start(AB_ENUM, DW_TAG_enumeration_type, true);
  attr(DW_AT_name, DW_FORM_string);
  attr(DW_AT_byte_size, DW_FORM_udata);
  end();
  start(AB_ENUMERATOR, DW_TAG_enumerator, false);
  attr(DW_AT_name, DW_FORM_string);
  attr(DW_AT_const_value, DW_FORM_sdata);
  end();
  start(AB_GVAR, DW_TAG_variable, false);
  attr(DW_AT_name, DW_FORM_string);
  attr(DW_AT_decl_file, DW_FORM_udata);
  attr(DW_AT_decl_line, DW_FORM_udata);
  attr(DW_AT_type, DW_FORM_ref4);
  attr(DW_AT_external, DW_FORM_flag);
  attr(DW_AT_location, DW_FORM_exprloc);
  end();
  start(AB_GCONST, DW_TAG_variable, false);
  attr(DW_AT_name, DW_FORM_string);
  attr(DW_AT_decl_file, DW_FORM_udata);
  attr(DW_AT_decl_line, DW_FORM_udata);
  attr(DW_AT_type, DW_FORM_ref4);
  attr(DW_AT_const_value, DW_FORM_block1);
  end();
  start(AB_ABSTRACT, DW_TAG_subprogram, false);
  attr(DW_AT_name, DW_FORM_string);
  attr(DW_AT_decl_file, DW_FORM_udata);
  attr(DW_AT_decl_line, DW_FORM_udata);
  attr(DW_AT_inline, DW_FORM_data1);
  end();
  start(AB_VOLATILE, DW_TAG_volatile_type, false);
  attr(DW_AT_type, DW_FORM_ref4);
  end();
  for (u32 typed = 0; typed < 2; typed++) {
    start(typed ? AB_SUBR_T : AB_SUBR, DW_TAG_subroutine_type, true);
    attr(DW_AT_prototyped, DW_FORM_flag_present);
    if (typed)
      attr(DW_AT_type, DW_FORM_ref4);
    end();
  }
  start(AB_FPARAM, DW_TAG_formal_parameter, false);
  attr(DW_AT_type, DW_FORM_ref4);
  end();
  start(AB_INLINED, DW_TAG_inlined_subroutine, true);
  attr(DW_AT_abstract_origin, DW_FORM_ref4);
  attr(DW_AT_ranges, DW_FORM_sec_offset);
  attr(DW_AT_call_file, DW_FORM_udata);
  attr(DW_AT_call_line, DW_FORM_udata);
  end();
  // parameters and variables with a location list, a fixed location or none
  static const u32 tags[] = {DW_TAG_formal_parameter, DW_TAG_variable};
  for (u32 t = 0; t < countof(tags); t++)
    for (u32 form = 0; form < 3; form++) {
      start((t ? AB_VAR_LIST : AB_PARAM_LIST) + form, tags[t], false);
      attr(DW_AT_name, DW_FORM_string);
      attr(DW_AT_decl_file, DW_FORM_udata);
      attr(DW_AT_decl_line, DW_FORM_udata);
      attr(DW_AT_type, DW_FORM_ref4);
      if (form == 0)
        attr(DW_AT_location, DW_FORM_sec_offset);
      if (form == 1)
        attr(DW_AT_location, DW_FORM_exprloc);
      end();
    }
  w.uleb(0);
}

struct Ctx {
  Obj& o;
  ObjTarget& T;
  const Layout& L;
  bool be;
  u32 asz;

  // an object whose linker cannot place thread-local variables for the debugger
  bool noTls() const { return T.object && !T.pe && !o.tlvs.n && !T.elfTlsWord; }
};

// one piece of a location: DW_OP_regx, a frame base offset, a constant or address
RIVR_NOINLINE void piece(W& w, Ctx& c, const VarRange& r, u32 p, u32 size) {
  switch (r.kind[p]) {
  case DK_REG:
    w.u8_(DW_OP_regx);
    w.uleb(c.T.dwarfReg(r.reg[p]));
    break;
  case DK_SPILL:
    w.u8_(DW_OP_fbreg);
    w.sleb(r.val[p]);
    break;
  case DK_CONST:
    w.u8_(DW_OP_consts);
    w.sleb(r.val[p]);
    w.u8_(DW_OP_stack_value);
    break;
  case DK_FCONST: {
    w.u8_(DW_OP_implicit_value);
    w.uleb(size);
    putN(w.b, (u64)r.val[p], size, c.be);
    break;
  }
  case DK_SLOTADDR:
    w.u8_(DW_OP_fbreg);
    w.sleb(r.val[p]);
    w.u8_(DW_OP_stack_value);
    break;
  case DK_GLOBAL: {
    u32 g = (u32)r.val[p];
    if (g < c.o.dataTls.n && c.o.dataTls[g]) {
      w.threadLocal(g);
    } else {
      w.u8_(DW_OP_addr);
      w.global(g);
    }
    w.u8_(DW_OP_stack_value);
    break;
  }
  case DK_FUNC:
    w.u8_(DW_OP_addr);
    w.text(c.o.funcs[(u32)r.val[p]].off);
    w.u8_(DW_OP_stack_value);
    break;
  }
}

// two word pieces in memory order: the high word first on big endian
void location(W& w, Ctx& c, const VarRange& r, u32 size) {
  if (r.pieces == 1) {
    piece(w, c, r, 0, size);
    return;
  }
  u32 psz = c.T.wordBits() / 8;
  for (u32 k = 0; k < countof(r.kind); k++) {
    u32 p = c.be ? 1 - k : k;
    piece(w, c, r, p, psz);
    w.u8_(DW_OP_piece);
    w.uleb(psz);
  }
}

// a function's variables and its inline sites, nested as they were inlined
struct FuncInfo {
  W& w;
  W& lw;
  Ctx& c;
  const IRModule& M;
  const IRFunc& irf;
  ObjFunc& f;
  const Vec<u32>& tref;
  const Vec<u32>& abstractRef;
  W& rw;
  bool split;
  Vec<Vec<Pair<u32, u32>>> ranges;  // by site: text covered, descendants included
  Vec<Vec<u32>> kids;               // by site (0 the function): inner sites
  Vec<Vec<u32>> varRanges;          // by dbgVar: valid indices in f.vars
  Vec<Vec<u32>> siteVars;           // by site: dbgVar indices

  // a range whose value is the address of data the program left out, or empty
  RIVR_NOINLINE bool gone(const VarRange& r) {
    if (!r.pieces)
      return true;
    bool any = false;
    for (u32 p = 0; p < r.pieces; p++) {
      if (r.kind[p] == DK_NONE)
        continue;
      any = true;
      if (r.kind[p] == DK_GLOBAL) {
        u32 g = (u32)r.val[p];
        if (c.o.dataSec[g] == Global::NONE || (c.noTls() && g < c.o.dataTls.n && c.o.dataTls[g]))
          return true;
      }
    }
    return !any;
  }

  RIVR_NOINLINE void var(u32 vi) {
    const DbgVar& v = irf.dbgVars[vi];
    u32 size = M.dbgTypes[v.type].size;
    u32 base = v.param ? AB_PARAM_LIST : AB_VAR_LIST;
    bool any = varRanges[vi].n != 0;
    w.uleb(v.slot >= 0 ? base + 1 : any ? base
                                        : base + 2);
    w.str(S(v.name));
    w.uleb(v.loc.file + 1);
    w.uleb(v.loc.line);
    w.u32_(tref[v.type]);
    if (v.slot >= 0) {
      // a stack slot, the same address in the whole function
      Vec<u8> e;
      W ew{e, c.be, c.asz};
      ew.u8_(DW_OP_fbreg);
      ew.sleb(f.slotFb[(u32)v.slot]);
      w.uleb(e.n);
      for (u8 b : e)
        w.u8_(b);
    } else if (any) {
      // DWARF 4 location list, addresses relative to the CU base (or function base when code is split)
      Vec<u8>& loc = lw.b;
      w.secOff(loc.n, DS_LOC);
      if (split) {
        lw.addr(~0ull);
        lw.text(f.off);
      }
      u32 baseOff = split ? f.off : 0;
      for (u32 ri : varRanges[vi]) {
        VarRange& r = f.vars[ri];
        lw.addr(r.start - baseOff);
        lw.addr(r.end - baseOff);
        u32 at = loc.n;
        lw.u16_(0);
        location(lw, c, r, size);
        setN(&loc[at], loc.n - at - 2, 2, c.be);
      }
      lw.addr(0);
      lw.addr(0);
    }
  }

  RIVR_NOINLINE void scope(u32 s) {
    for (u32 vi : siteVars[s])
      var(vi);
    for (u32 k : kids[s]) {
      if (!ranges[k].n)
        continue;  // no code left
      const InlineSite& is = irf.sites[k - 1];
      w.uleb(AB_INLINED);
      w.u32_(abstractRef[is.callee]);
      w.secOff(rw.b.n, DS_RANGES);
      if (split) {
        rw.addr(~0ull);
        rw.text(f.off);
      }
      u32 baseOff = split ? f.off : 0;
      for (auto& r : ranges[k]) {
        rw.addr(r.first - baseOff);
        rw.addr(r.second - baseOff);
      }
      rw.addr(0);
      rw.addr(0);
      w.uleb(is.call.file + 1);
      w.uleb(is.call.line);
      scope(k);
      w.u8_(0);
    }
  }

  RIVR_NOINLINE void run() {
    u32 ns = irf.sites.n + 1;
    ranges.resize(ns);
    kids.resize(ns);
    varRanges.resize(irf.dbgVars.n);
    for (u32 ri = 0; ri < f.vars.n; ri++) {
      VarRange& r = f.vars[ri];
      if (r.var < irf.dbgVars.n && r.end > r.start && !gone(r))
        varRanges[r.var].push(ri);
    }
    siteVars.resize(ns);
    for (u32 vi = 0; vi < irf.dbgVars.n; vi++)
      if (irf.dbgVars[vi].name)
        siteVars[irf.dbgVars[vi].site].push(vi);
    for (u32 k = 1; k < ns; k++)
      kids[irf.sites[k - 1].parent].push(k);
    for (SiteRange& r : f.sites)
      for (u32 s = r.site; s; s = irf.sites[s - 1].parent) {
        auto& v = ranges[s];
        if (v.n && v.back().second == r.start)
          v.back().second = r.end;
        else
          v.push(makePair(r.start, r.end));
      }
    scope(0);
  }
};

static bool isSplitCode(const Obj& o) {
  for (const ObjFunc& f : o.funcs)
    if (f.emitted && (f.section || (f.name && (o.funcSections || (!f.local && f.weak)))))
      return true;
  return false;
}

void info(DebugSection& in, DebugSection& lc, DebugSection& rg, Ctx& c) {
  Obj& o = c.o;
  Vec<u8>& loc = lc.data;
  W w{in.data, c.be, c.asz, &in.fixes, &c.L, &c.o}, lw{loc, c.be, c.asz, &lc.fixes, &c.L, &c.o};
  W rw{rg.data, c.be, c.asz, &rg.fixes, &c.L, &c.o};
  const IRModule& M = *o.ir;
  bool split = isSplitCode(o);
  u32 len = w.lengthStart();
  w.u16_(4);
  w.secOff(0, DS_ABBREV);
  w.u8_(w.asz);
  w.uleb(split ? AB_CU_RANGES : AB_CU);
  w.str("rivr");
  w.u16_(DW_LANG_C99);
  w.str(srcFiles.n ? srcFiles.back().name : "");
  char* cwd = getcwd(nullptr, 0);
  w.str(cwd ? cwd : ".");
  free(cwd);
  if (split) {
    w.secOff(rw.b.n, DS_RANGES);
    if (o.startSize) {
      rw.addr(~0ull);
      rw.text(o.startOff);
      rw.addr(0);
      rw.addr(o.startSize);
    }
    for (const ObjFunc& f : o.funcs)
      if (f.emitted && f.size) {
        rw.addr(~0ull);
        rw.text(f.off);
        rw.addr(0);
        rw.addr(f.size);
      }
    rw.addr(0);
    rw.addr(0);
  } else {
    w.text(0);
    w.u32_(o.text.n);
  }
  w.secOff(0, DS_LINE);

  // types first; references are patched afterwards, as a struct may point
  // back to itself
  Vec<u32> tref;
  Vec<Pair<u32, u32>> refs;  // position, type index
  auto ref = [&](u32 type) { refs.push(makePair(w.b.n, type)); w.u32_(0); };
  for (const DbgType& t : M.dbgTypes) {
    tref.push(w.b.n - len);
    switch (t.kind) {
    case DbgType::Base:
      w.uleb(AB_BASE);
      w.str(S(t.name));
      w.u8_(t.encoding);
      w.u8_(t.size);
      break;
    case DbgType::Pointer:
      w.uleb(AB_PTR);
      w.u8_(t.size);
      ref(t.elem);
      break;
    case DbgType::Volatile:
      w.uleb(AB_VOLATILE);
      ref(t.elem);
      break;
    case DbgType::Function:
      w.uleb(t.count ? AB_SUBR_T : AB_SUBR);
      if (t.count)
        ref(t.elem);
      for (const DbgMember& mb : t.members) {
        w.uleb(AB_FPARAM);
        ref(mb.type);
      }
      w.u8_(0);
      break;
    case DbgType::Array:
      w.uleb(AB_ARRAY);
      ref(t.elem);
      w.uleb(AB_RANGE);
      w.uleb(t.count);
      w.u8_(0);
      break;
    case DbgType::Enum:
      w.uleb(AB_ENUM);
      w.str(S(t.name));
      w.uleb(t.size);
      for (const DbgMember& mb : t.members) {
        w.uleb(AB_ENUMERATOR);
        w.str(S(mb.name));
        w.sleb((i64)mb.off);
      }
      w.u8_(0);
      break;
    case DbgType::Struct:
    case DbgType::Union:
      if (t.count) {
        w.uleb(t.kind == DbgType::Union ? AB_UNION_DECL : AB_STRUCT_DECL);
        w.str(S(t.name));
        break;
      }
      w.uleb(t.kind == DbgType::Union ? AB_UNION : AB_STRUCT);
      w.str(S(t.name));
      w.uleb(t.size);
      for (const DbgMember& mb : t.members) {
        w.uleb(mb.bits ? AB_BITS : AB_MEMBER);
        w.str(S(mb.name));
        ref(mb.type);
        if (mb.bits)
          w.uleb(mb.bits);
        w.uleb(mb.off);
      }
      w.u8_(0);
      break;
    }
  }
  for (auto& r : refs)
    setN(&w.b[r.first], tref[r.second], 4, w.be);

  // globals at their addresses, constants left out as their values
  for (const DbgGlobal& g : M.dbgGlobals) {
    if (o.dataSec[g.global] == Global::NONE) {
      if (!g.constSize)
        continue;
      w.uleb(AB_GCONST);
      w.str(S(g.name));
      w.uleb(g.loc.file + 1);
      w.uleb(g.loc.line);
      w.u32_(tref[g.type]);
      w.u8_(g.constSize);
      putN(w.b, g.value, g.constSize, w.be);
      continue;
    }
    bool tls = g.global < o.dataTls.n && o.dataTls[g.global];
    if (tls && c.noTls())
      continue;
    w.uleb(AB_GVAR);
    w.str(S(g.name));
    w.uleb(g.loc.file + 1);
    w.uleb(g.loc.line);
    w.u32_(tref[g.type]);
    w.u8_(M.globals[g.global].exported);
    if (tls) {
      w.uleb(2 + w.asz);
      w.threadLocal(g.global);
    } else {
      w.uleb(1 + w.asz);
      w.u8_(DW_OP_addr);
      w.global(g.global);
    }
  }

  // the functions inlined into emitted code, inlined subroutines refer to them
  Vec<u32> abstractRef;
  abstractRef.resize(M.funcs.n);
  // (functions beyond the module's are target code without a description)
  for (u32 fi = 0; fi < M.funcs.n; fi++)
    if (o.funcs[fi].emitted)
      for (const InlineSite& s : M.funcs[fi]->sites) {
        if (abstractRef[s.callee])
          continue;
        const IRFunc& g = *M.funcs[s.callee];
        abstractRef[s.callee] = w.b.n - len;
        w.uleb(AB_ABSTRACT);
        w.str(S(g.name));
        w.uleb(g.loc.file + 1);
        w.uleb(g.loc.line);
        w.u8_(DW_INL_inlined);
      }

  for (u32 fi = 0; fi < M.funcs.n; fi++) {
    ObjFunc& f = o.funcs[fi];
    if (!f.emitted)
      continue;
    const IRFunc& irf = *M.funcs[fi];
    w.uleb(irf.dbgRet >= 0 ? AB_SUBT : AB_SUB);
    w.str(S(f.name));
    w.uleb(f.file + 1);
    w.uleb(f.line);
    if (irf.dbgRet >= 0)
      w.u32_(tref[(u32)irf.dbgRet]);
    w.text(f.off);
    w.u32_(f.size);
    w.uleb(1);
    w.u8_(DW_OP_call_frame_cfa);
    w.u8_(irf.exported);
    FuncInfo fn{w, lw, c, M, irf, f, tref, abstractRef, rw, split, {}, {}, {}, {}};
    fn.run();
    w.u8_(0);
  }
  w.u8_(0);
  w.lengthEnd(len);
}

void line(DebugSection& s, Obj& o, ObjTarget& T, const Layout& L) {
  W w{s.data, T.bigEndian, T.elf64() ? 8u : 4u, &s.fixes, &L, &o};
  constexpr i64 lineBase = -5;
  constexpr u32 lineRange = 14;
  u32 len = w.lengthStart();
  w.u16_(4);
  u32 hdr = w.lengthStart();
  w.u8_(1);  // minimum_instruction_length
  w.u8_(1);  // maximum_operations_per_instruction
  w.u8_(1);  // default_is_stmt
  w.u8_((u8)lineBase);
  w.u8_(lineRange);
  // the operand counts of the standard opcodes 1 .. opcode_base - 1
  static const u8 lengths[] = {0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1};
  w.u8_(countof(lengths) + 1);  // opcode_base
  for (u8 c : lengths)
    w.u8_(c);
  w.u8_(0);  // no include directories, names are relative to comp_dir
  for (SrcFile& f : srcFiles) {
    w.str(f.name);
    w.uleb(0);
    w.uleb(0);
    w.uleb(0);
  }
  w.u8_(0);
  w.lengthEnd(hdr);
  // one sequence for the text, or with custom code sections (section("..."))
  // or COMDAT functions one per function, each from its own address
  struct Span {
    u32 off, end;
  };
  Vec<Span> spans;
  if (isSplitCode(o)) {
    for (const ObjFunc& f : o.funcs)
      if (f.emitted && f.size)
        spans.push(Span{f.off, f.off + f.size});
    std::sort(spans.p, spans.p + spans.n, [](const Span& a, const Span& b) { return a.off < b.off; });
  } else
    spans.push(Span{0, o.text.n});
  u64 addr = 0;
  auto advance = [&](u64 to) {
    if (to != addr) {
      w.u8_(DW_LNS_advance_pc);
      w.uleb(to - addr);
      addr = to;
    }
  };
  u32 k = 0;
  for (const Span& sp : spans) {
    while (k < o.lines.n && o.lines[k].off < sp.off)
      k++;  // outside any function (start code)
    if (k == o.lines.n || o.lines[k].off >= sp.end)
      continue;
    w.u8_(0);
    w.uleb(1 + w.asz);
    w.u8_(DW_LNE_set_address);
    w.text(sp.off);
    addr = sp.off;
    u32 file = 1;
    i64 ln = 1;
    for (; k < o.lines.n && o.lines[k].off < sp.end; k++) {
      const LineRow& r = o.lines[k];
      if (r.file + 1 != file) {
        file = r.file + 1;
        w.u8_(DW_LNS_set_file);
        w.uleb(file);
      }
      i64 dl = (i64)r.line - ln;
      if (!r.body && dl >= lineBase && dl < lineBase + (i64)lineRange) {
        u64 op = (u64)(dl - lineBase) + lineRange * (r.off - addr) + countof(lengths) + 1;
        if (op < 256) {
          w.u8_((u8)op);
          ln = r.line;
          addr = r.off;
          continue;
        }
      }
      if (dl) {
        w.u8_(DW_LNS_advance_line);
        w.sleb(dl);
        ln = r.line;
      }
      advance(r.off);
      if (r.body)
        w.u8_(DW_LNS_set_prologue_end);
      w.u8_(DW_LNS_copy);
    }
    advance(sp.end);
    w.u8_(0);
    w.uleb(1);
    w.u8_(DW_LNE_end_sequence);
  }
  w.lengthEnd(len);
}

void pad(W& w, u32 start, u32 align = 0) {
  u32 al = align ? align : w.asz;
  while ((w.b.n - start) % al)
    w.u8_(0);  // DW_CFA_nop
}

void advance(W& w, u64 d) {
  if (!d)
    return;
  if (d < 64) {
    w.u8_((u8)(DW_CFA_advance_loc | d));
  } else if (d < 0x100) {
    w.u8_(DW_CFA_advance_loc1);
    w.u8_(d);
  } else if (d < 0x10000) {
    w.u8_(DW_CFA_advance_loc2);
    w.u16_(d);
  } else {
    w.u8_(DW_CFA_advance_loc4);
    w.u32_(d);
  }
}

// one CIE with the entry state, then an FDE per function from its events
// (DWARF 4, 6.4 Call Frame Information); eh: the layout of .eh_frame (LSB
// 5.0, "Exception Frames"), the functions' start words at eh's offsets.
// Uses data alignment factor -1 so negative save offsets use compact 1-byte
// DW_CFA_offset + ULEB128.
static i64 chooseDataAlign(const Obj& o, const ObjTarget& T, u32 asz) {
  if (T.stackUp || T.word16 || asz <= 1 || (T.cfaEntry % (i32)asz) != 0)
    return -1;
  for (u32 fi = 0; fi < o.funcs.n; fi++) {
    if (!o.funcs[fi].emitted)
      continue;
    for (const CfiEvent& e : o.funcs[fi].cfi)
      if ((e.kind == CFI_SAVE || ((e.kind == CFI_DEF || e.kind == CFI_CFAREG) && e.val < 0)) &&
          (e.val % (i64)asz) != 0)
        return -1;
  }
  return -(i64)asz;
}

static u32 chooseCodeAlign(const Obj& o, const ObjTarget& T) {
  switch (T.elfMachine) {
  case EM_AARCH64:
  case EM_PPC:
  case EM_PPC64:
  case EM_SPARC:
  case EM_SPARC32PLUS:
  case EM_SPARCV9:
  case EM_MIPS:
  case EM_ALPHA:
  case EM_PARISC:
  case EM_ARM: break;
  default: return 1;
  }
  for (u32 fi = 0; fi < o.funcs.n; fi++) {
    if (!o.funcs[fi].emitted)
      continue;
    u64 at = o.funcs[fi].off;
    for (const CfiEvent& e : o.funcs[fi].cfi) {
      if ((e.off - at) & 3)
        return 1;
      at = e.off;
    }
  }
  return 4;
}

static void emitCfiEvents(W& w, const ObjTarget& T, const ObjFunc& f, u32 cAlign, i64 dAlign) {
  u64 at = f.off;
  for (const CfiEvent& e : f.cfi) {
    advance(w, (e.off - at) / cAlign);
    at = e.off;
    switch (e.kind) {
    case CFI_DEF:
      if (e.val < 0) {
        w.u8_(DW_CFA_def_cfa_offset_sf);
        w.sleb(e.val / dAlign);
      } else {
        w.u8_(DW_CFA_def_cfa_offset);
        w.uleb((u64)e.val);
      }
      break;
    case CFI_SAVE:
      if (e.val <= 0 && e.reg < 64) {
        w.u8_((u8)(DW_CFA_offset | e.reg));
        w.uleb((u64)(e.val / dAlign));
      } else if (e.val <= 0) {
        w.u8_(DW_CFA_offset_extended);
        w.uleb(e.reg);
        w.uleb((u64)(e.val / dAlign));
      } else {
        w.u8_(DW_CFA_offset_extended_sf);
        w.uleb(e.reg);
        w.sleb(e.val / dAlign);
      }
      break;
    case CFI_RESTORE:
      if (e.reg < 64) {
        w.u8_((u8)(DW_CFA_restore | e.reg));
      } else {
        w.u8_(DW_CFA_restore_extended);
        w.uleb(e.reg);
      }
      break;
    case CFI_REMEMBER: w.u8_(DW_CFA_remember_state); break;
    case CFI_RESTATE: w.u8_(DW_CFA_restore_state); break;
    case CFI_WINDOW:
      w.u8_(DW_CFA_def_cfa_register);
      w.uleb(e.reg);
      w.u8_(DW_CFA_GNU_window_save);
      w.u8_(DW_CFA_register);
      w.uleb(T.dwarfRA);
      w.uleb((u64)e.val);
      break;
    case CFI_REG:
      w.u8_(DW_CFA_register);
      w.uleb(e.reg);
      w.uleb((u64)e.val);
      break;
    case CFI_CFAREG:
      if (e.val < 0) {
        w.u8_(DW_CFA_def_cfa_sf);
        w.uleb(e.reg);
        w.sleb(e.val / dAlign);
      } else {
        w.u8_(DW_CFA_def_cfa);
        w.uleb(e.reg);
        w.uleb((u64)e.val);
      }
      break;
    }
  }
}

RIVR_NOINLINE void frame(W& w, Obj& o, ObjTarget& T, Vec<Pair<u32, u32>>* eh) {
  u32 cAlign = chooseCodeAlign(o, T);
  i64 dAlign = chooseDataAlign(o, T, T.wordBits() / 8);
  u32 cie = w.lengthStart();
  w.u32_(eh ? 0 : 0xffffffff);  // CIE id
  bool v1 = eh && T.dwarfRA < 256;
  w.u8_(v1 ? 1 : 3);  // version: .eh_frame's where the column fits its byte
  w.u8_(0);           // no augmentation
  w.uleb(cAlign);     // code alignment factor
  w.sleb(dAlign);     // data alignment
  if (v1)
    w.u8_(T.dwarfRA);
  else
    w.uleb(T.dwarfRA);
  w.u8_(DW_CFA_def_cfa);
  w.uleb(T.dwarfSP);
  w.uleb((u64)T.cfaEntry);
  if (T.raOnStack) {
    u64 raFact = (u64)(-(i64)T.cfaEntry / dAlign);
    if (T.dwarfRA < 64) {
      w.u8_((u8)(DW_CFA_offset | T.dwarfRA));
      w.uleb(raFact);
    } else {
      w.u8_(DW_CFA_offset_extended);
      w.uleb(T.dwarfRA);
      w.uleb(raFact);
    }
  }
  pad(w, cie);
  w.lengthEnd(cie);
  for (u32 fi = 0; fi < o.funcs.n; fi++) {
    ObjFunc& f = o.funcs[fi];
    if (!f.emitted)
      continue;
    u32 fde = w.lengthStart();
    if (eh) {
      w.u32_(w.b.n - cie);
      eh->push(makePair(w.b.n, fi));
      w.addr(0);
    } else {
      w.secOff(cie, DS_FRAME);
      w.text(f.off);
    }
    w.addr(f.size);
    emitCfiEvents(w, T, f, cAlign, dAlign);
    pad(w, fde);
    w.lengthEnd(fde);
  }
  if (eh) {
    w.addr(0);
    w.addr(0);
  }
}

}  // namespace

void buildEhFrame(Obj& o, ObjTarget& T, Vec<u8>& out, Vec<Pair<u32, u32>>& starts) {
  W w{out, T.bigEndian, T.elf64() ? 8u : 4u};
  frame(w, o, T, &starts);
}

void buildObjEh(Obj& o, ObjTarget& T, Vec<u8>& ehFrame, Vec<EhReloc>& ehRelocs,
                Vec<u8>& exceptTab, Vec<EhReloc>& exceptRelocs,
                Vec<Pair<u32, u32>>* lsdaSpan, bool abs) {
  W ew{ehFrame, T.bigEndian, T.elf64() ? 8u : 4u};
  W xw{exceptTab, T.bigEndian, T.elf64() ? 8u : 4u};
  u32 ptr = abs ? ew.asz : 4;  // bytes of an address, its encodings: DW_EH_PE_absptr or relative
  u8 encRef = abs ? 0 : 0x9b, encPc = abs ? 0 : 0x1b;
  auto address = [&](W& w, u64 v) { putN(w.b, v, ptr, w.be); };
  Vec<i32> lsdaOff;
  lsdaOff.assign(o.funcs.n, -1);
  if (lsdaSpan)
    lsdaSpan->assign(o.funcs.n, makePair(0u, 0u));
  bool anyLsda = false;
  for (u32 fi = 0; fi < o.funcs.n; fi++) {
    ObjFunc& f = o.funcs[fi];
    if (!f.emitted || !f.ehSites.n)
      continue;
    anyLsda = true;
    while (exceptTab.n & (ptr - 1))
      xw.u8_(0);
    lsdaOff[fi] = (i32)exceptTab.n;
    // Build action table with fixed-point iteration for SLEB128 relative displacements
    Vec<u8> actBuf;
    W aw{actBuf, T.bigEndian, 4};
    Vec<u32> actOff, prevOff;
    actOff.assign(f.ehActions.n, 0);
    prevOff.assign(f.ehActions.n, 0);
    for (u32 pass = 0; pass < 16; pass++) {
      for (u32 ai = 0; ai < actOff.n; ai++)
        prevOff[ai] = actOff[ai];
      actBuf.clear();
      for (u32 ai = 0; ai < f.ehActions.n; ai++) {
        actOff[ai] = actBuf.n;
        aw.sleb(f.ehActions[ai].first);
        i32 nxt = f.ehActions[ai].second;
        if (!nxt) {
          aw.sleb(0);
        } else {
          i64 disp = pass ? (i64)prevOff[(u32)(nxt - 1)] - (i64)actBuf.n : 0;
          aw.sleb(disp);
        }
      }
      if (pass > 0 && actOff.n == prevOff.n) {
        bool same = true;
        for (u32 ai = 0; ai < actOff.n; ai++)
          if (actOff[ai] != prevOff[ai]) {
            same = false;
            break;
          }
        if (same)
          break;
      }
    }
    // the call-site table covers [0, f.size): the personality routine terminates in a gap
    Vec<u8> csBuf;
    W cw{csBuf, T.bigEndian, 4};
    u32 cur = 0;
    for (const EhSite& s : f.ehSites) {
      if (s.start > cur) {
        cw.uleb(cur);
        cw.uleb(s.start - cur);
        cw.uleb(0);
        cw.uleb(0);
      }
      if (s.lp != EhSite::TERM) {
        cw.uleb(s.start);
        cw.uleb(s.len);
        cw.uleb(s.lp);
        cw.uleb(s.action ? actOff[s.action - 1] + 1 : 0);
      }
      cur = s.start + s.len;
    }
    if (cur < f.size) {
      cw.uleb(cur);
      cw.uleb(f.size - cur);
      cw.uleb(0);
      cw.uleb(0);
    }
    // Emit LSDA header: LPStart = omit (0xff)
    xw.u8_(0xff);
    bool hasTypes = f.ehTypes.n > 0;
    // TType encoding: DW_EH_PE_indirect | DW_EH_PE_pcrel | DW_EH_PE_sdata4 (0x9b)
    xw.u8_(hasTypes ? encRef : 0xff);
    Vec<u8> csLenBuf;
    W clw{csLenBuf, T.bigEndian, 4};
    clw.uleb(csBuf.n);
    u32 bodyBeforeTtype = 1 + csLenBuf.n + csBuf.n + actBuf.n;
    if (hasTypes) {
      // Compute ULEB128 size of ttypeBaseOff (including alignment padding to ptr bytes)
      auto ulebLen = [](u32 v) {
        u32 n = 1;
        while (v >= 0x80) {
          v >>= 7;
          n++;
        }
        return n;
      };
      u32 padBytes = 0, ttOff = 0;
      for (u32 ulebBytes = 1;; ulebBytes++) {
        u32 ttypeStart = exceptTab.n + ulebBytes + bodyBeforeTtype;
        padBytes = (ptr - (ttypeStart & (ptr - 1))) & (ptr - 1);
        ttOff = bodyBeforeTtype + padBytes + f.ehTypes.n * ptr;
        u32 need = ulebLen(ttOff);
        if (need == ulebBytes)
          break;
        if (need < ulebBytes) {
          padBytes += ptr;
          ttOff += ptr;
          break;
        }
      }
      xw.uleb(ttOff);
      xw.u8_(0x01);  // call-site encoding: uleb128
      appendBytes(exceptTab, csLenBuf);
      appendBytes(exceptTab, csBuf);
      appendBytes(exceptTab, actBuf);
      for (u32 p = 0; p < padBytes; p++)
        xw.u8_(0);
      // TType table in reverse order: 1-based index k is at ttypeEnd - ptr*k
      for (u32 k = f.ehTypes.n; k-- > 0;) {
        i32 gi = f.ehTypes[k];
        if (gi >= 0)
          exceptRelocs.push(EhReloc{exceptTab.n, 3, (u32)gi, (i64)fi});
        address(xw, 0);
      }
    } else {
      xw.u8_(0x01);  // call-site encoding: uleb128
      appendBytes(exceptTab, csLenBuf);
      appendBytes(exceptTab, csBuf);
      appendBytes(exceptTab, actBuf);
    }
    if (lsdaSpan)
      (*lsdaSpan)[fi] = makePair((u32)lsdaOff[fi], exceptTab.n - (u32)lsdaOff[fi]);
  }
  u32 cAlign = chooseCodeAlign(o, T);
  i64 dAlign = chooseDataAlign(o, T, T.wordBits() / 8);
  auto emitCie = [&](bool withPers) -> u32 {
    u32 cie = ew.lengthStart();
    bool v3 = T.dwarfRA >= 256;
    ew.u32_(0);            // CIE id
    ew.u8_(v3 ? 3u : 1u);  // version 1 (or 3 for uleb128 RA reg)
    if (withPers) {
      ew.u8_('z');
      ew.u8_('P');
      ew.u8_('L');
      ew.u8_('R');
      ew.u8_(0);
    } else {
      ew.u8_('z');
      ew.u8_('R');
      ew.u8_(0);
    }
    ew.uleb(cAlign);  // code alignment factor
    ew.sleb(dAlign);  // data alignment factor
    if (v3)
      ew.uleb(T.dwarfRA);
    else
      ew.u8_(T.dwarfRA);
    if (withPers) {
      ew.uleb(3 + ptr);  // augmentation data length
      ew.u8_(encRef);    // personality encoding: indirect | pcrel | sdata4
      ehRelocs.push(EhReloc{ehFrame.n, 2, 0, 0});
      address(ew, 0);
      ew.u8_(encPc);  // LSDA encoding: pcrel | sdata4
      ew.u8_(encPc);  // FDE encoding: pcrel | sdata4
    } else {
      ew.uleb(1);
      ew.u8_(encPc);  // FDE encoding: pcrel | sdata4
    }
    ew.u8_(DW_CFA_def_cfa);
    ew.uleb(T.dwarfSP);
    ew.uleb((u64)T.cfaEntry);
    if (T.raOnStack) {
      u64 raFact = (u64)(-(i64)T.cfaEntry / dAlign);
      if (T.dwarfRA < 64) {
        ew.u8_((u8)(DW_CFA_offset | T.dwarfRA));
        ew.uleb(raFact);
      } else {
        ew.u8_(DW_CFA_offset_extended);
        ew.uleb(T.dwarfRA);
        ew.uleb(raFact);
      }
    }
    pad(ew, cie, ptr);
    ew.lengthEnd(cie);
    return cie;
  };
  u32 cie0 = emitCie(false);
  u32 cie1 = anyLsda ? emitCie(true) : 0;
  for (u32 fi = 0; fi < o.funcs.n; fi++) {
    ObjFunc& f = o.funcs[fi];
    if (!f.emitted)
      continue;
    bool hasL = lsdaOff[fi] >= 0;
    u32 cie = hasL ? cie1 : cie0;
    u32 fde = ew.lengthStart();
    ew.u32_(ehFrame.n - cie);
    ehRelocs.push(EhReloc{ehFrame.n, 0, fi, 0});
    address(ew, 0);       // pc_begin (PC32)
    address(ew, f.size);  // pc_range
    if (hasL) {
      ew.uleb(ptr);
      ehRelocs.push(EhReloc{ehFrame.n, 1, fi, lsdaOff[fi]});
      address(ew, 0);
    } else {
      ew.uleb(0);
    }
    emitCfiEvents(ew, T, f, cAlign, dAlign);
    pad(ew, fde, ptr);
    ew.lengthEnd(fde);
  }
}

void buildDwarf(Obj& o, ObjTarget& T, const Layout& L, Vec<DebugSection>& out) {
  Ctx c{o, T, L, T.bigEndian, T.elf64() ? 8u : 4u};
  // sized up front, references stay valid
  out.resize(DS_COUNT);
  static const char* const names[DS_COUNT] = {".debug_abbrev", ".debug_info", ".debug_loc", ".debug_line", ".debug_frame", ".debug_ranges"};
  for (u32 k = 0; k < DS_COUNT; k++)
    out[k].name = names[k];
  abbrev(out[DS_ABBREV].data, T.bigEndian);
  info(out[DS_INFO], out[DS_LOC], out[DS_RANGES], c);
  line(out[DS_LINE], o, T, L);
  W fw{out[DS_FRAME].data, T.bigEndian, T.elf64() ? 8u : 4u, &out[DS_FRAME].fixes, &L, &o};
  frame(fw, o, T, nullptr);
}
