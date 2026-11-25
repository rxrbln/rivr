// rivr - DWARF line table, compile unit and call frame information
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// DWARF 4 .debug_line/.debug_info/.debug_abbrev and a .debug_frame with
// one FDE per function, for ELF32 and ELF64 in either byte order. Static
// executables need no relocations, addresses are final here.
#include "codegen/dwarf.h"
#include <unistd.h>

namespace {

enum {
  DW_TAG_compile_unit = 0x11, DW_TAG_subprogram = 0x2e,
  DW_AT_name = 0x03, DW_AT_stmt_list = 0x10, DW_AT_low_pc = 0x11, DW_AT_high_pc = 0x12,
  DW_AT_language = 0x13, DW_AT_comp_dir = 0x1b, DW_AT_producer = 0x25, DW_AT_decl_file = 0x3a,
  DW_AT_decl_line = 0x3b, DW_AT_external = 0x3f,
  DW_FORM_addr = 0x01, DW_FORM_data2 = 0x05, DW_FORM_data4 = 0x06, DW_FORM_string = 0x08,
  DW_FORM_udata = 0x0f, DW_FORM_sec_offset = 0x17, DW_FORM_flag_present = 0x19,
  DW_LANG_C99 = 0x0c,
  DW_LNS_copy = 1, DW_LNS_advance_pc = 2, DW_LNS_advance_line = 3, DW_LNS_set_file = 4,
  DW_LNE_end_sequence = 1, DW_LNE_set_address = 2,
  DW_CFA_advance_loc1 = 0x02, DW_CFA_advance_loc2 = 0x03, DW_CFA_advance_loc4 = 0x04,
  DW_CFA_restore_extended = 0x06, DW_CFA_remember_state = 0x0a, DW_CFA_restore_state = 0x0b,
  DW_CFA_def_cfa = 0x0c, DW_CFA_def_cfa_offset = 0x0e, DW_CFA_offset_extended_sf = 0x11,
};

struct W {
  Vec<u8>& b;
  bool be;
  u32 asz;
  void u8_(u64 v) { b.push((u8)v); }
  void u16_(u64 v) { putN(b, v, 2, be); }
  void u32_(u64 v) { putN(b, v, 4, be); }
  void addr(u64 v) { putN(b, v, asz, be); }
  void str(const char* s) { while (*s) b.push((u8)*s++); b.push((u8)0); }
  void uleb(u64 v) {
    do { u8 c = v & 0x7f; v >>= 7; b.push((u8)(c | (v ? 0x80 : 0))); } while (v);
  }
  void sleb(i64 v) {
    for (;;) {
      u8 c = v & 0x7f;
      v >>= 7;
      bool done = (v == 0 && !(c & 0x40)) || (v == -1 && (c & 0x40));
      b.push((u8)(c | (done ? 0 : 0x80)));
      if (done) return;
    }
  }
  // a 32-bit length field, patched once the unit is complete
  u32 lengthStart() { u32 at = b.n; u32_(0); return at; }
  void lengthEnd(u32 at) { setN(&b[at], b.n - at - 4, 4, be); }
};

void abbrev(Vec<u8>& out, bool be) {
  W w{out, be, 0};
  w.uleb(1); w.uleb(DW_TAG_compile_unit); w.u8_(1);
  w.uleb(DW_AT_producer); w.uleb(DW_FORM_string);
  w.uleb(DW_AT_language); w.uleb(DW_FORM_data2);
  w.uleb(DW_AT_name); w.uleb(DW_FORM_string);
  w.uleb(DW_AT_comp_dir); w.uleb(DW_FORM_string);
  w.uleb(DW_AT_low_pc); w.uleb(DW_FORM_addr);
  w.uleb(DW_AT_high_pc); w.uleb(DW_FORM_data4);
  w.uleb(DW_AT_stmt_list); w.uleb(DW_FORM_sec_offset);
  w.uleb(0); w.uleb(0);
  w.uleb(2); w.uleb(DW_TAG_subprogram); w.u8_(0);
  w.uleb(DW_AT_name); w.uleb(DW_FORM_string);
  w.uleb(DW_AT_decl_file); w.uleb(DW_FORM_udata);
  w.uleb(DW_AT_decl_line); w.uleb(DW_FORM_udata);
  w.uleb(DW_AT_low_pc); w.uleb(DW_FORM_addr);
  w.uleb(DW_AT_high_pc); w.uleb(DW_FORM_data4);
  w.uleb(DW_AT_external); w.uleb(DW_FORM_flag_present);
  w.uleb(0); w.uleb(0);
  w.uleb(0);
}

void info(Vec<u8>& out, Obj& o, Target& T, u64 textVA) {
  W w{out, T.bigEndian, T.is64 ? 8u : 4u};
  u32 len = w.lengthStart();
  w.u16_(4);
  w.u32_(0);               // .debug_abbrev offset
  w.u8_(w.asz);
  w.uleb(1);
  w.str("rivr");
  w.u16_(DW_LANG_C99);
  w.str(srcFiles.n ? srcFiles.back().name : "");
  char* cwd = getcwd(nullptr, 0);
  w.str(cwd ? cwd : ".");
  free(cwd);
  w.addr(textVA);
  w.u32_(o.text.n);
  w.u32_(0);               // .debug_line offset
  for (ObjFunc& f : o.funcs) {
    if (!f.emitted) continue;
    w.uleb(2);
    w.str(S(f.name));
    w.uleb(f.file + 1);
    w.uleb(f.line);
    w.addr(textVA + f.off);
    w.u32_(f.size);
  }
  w.u8_(0);
  w.lengthEnd(len);
}

void line(Vec<u8>& out, Obj& o, Target& T, u64 textVA) {
  W w{out, T.bigEndian, T.is64 ? 8u : 4u};
  u32 len = w.lengthStart();
  w.u16_(4);
  u32 hdr = w.lengthStart();
  w.u8_(1);                // minimum_instruction_length
  w.u8_(1);                // maximum_operations_per_instruction
  w.u8_(1);                // default_is_stmt
  w.u8_((u8)-5);           // line_base
  w.u8_(14);               // line_range
  w.u8_(13);               // opcode_base
  static const u8 lengths[12] = {0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1};
  for (u8 c : lengths) w.u8_(c);
  w.u8_(0);                // no include directories, names are relative to comp_dir
  for (SrcFile& f : srcFiles) { w.str(f.name); w.uleb(0); w.uleb(0); w.uleb(0); }
  w.u8_(0);
  w.lengthEnd(hdr);
  w.u8_(0); w.uleb(1 + w.asz); w.u8_(DW_LNE_set_address); w.addr(textVA);
  u64 addr = 0;
  u32 file = 1;
  i64 ln = 1;
  for (LineRow& r : o.lines) {
    if (r.file + 1 != file) { file = r.file + 1; w.u8_(DW_LNS_set_file); w.uleb(file); }
    if ((i64)r.line != ln) { w.u8_(DW_LNS_advance_line); w.sleb((i64)r.line - ln); ln = r.line; }
    if (r.off != addr) { w.u8_(DW_LNS_advance_pc); w.uleb(r.off - addr); addr = r.off; }
    w.u8_(DW_LNS_copy);
  }
  if (o.text.n > addr) { w.u8_(DW_LNS_advance_pc); w.uleb(o.text.n - addr); }
  w.u8_(0); w.uleb(1); w.u8_(DW_LNE_end_sequence);
  w.lengthEnd(len);
}

void pad(W& w, u32 start) {
  while ((w.b.n - start) % w.asz) w.u8_(0);  // DW_CFA_nop
}

void advance(W& w, u64 d) {
  if (!d) return;
  if (d < 0x100) { w.u8_(DW_CFA_advance_loc1); w.u8_(d); }
  else if (d < 0x10000) { w.u8_(DW_CFA_advance_loc2); w.u16_(d); }
  else { w.u8_(DW_CFA_advance_loc4); w.u32_(d); }
}

// one CIE with the entry state, then an FDE per function from its events
void frame(Vec<u8>& out, Obj& o, Target& T, u64 textVA) {
  W w{out, T.bigEndian, T.is64 ? 8u : 4u};
  u32 cie = w.lengthStart();
  w.u32_(0xffffffff);      // CIE id
  w.u8_(3);                // version
  w.u8_(0);                // no augmentation
  w.uleb(1);               // code alignment, offsets are in bytes
  w.sleb(1);               // data alignment
  w.uleb(T.dwarfRA);
  w.u8_(DW_CFA_def_cfa); w.uleb(T.dwarfSP); w.uleb((u64)T.cfaEntry);
  if (T.raOnStack) { w.u8_(DW_CFA_offset_extended_sf); w.uleb(T.dwarfRA); w.sleb(-(i64)T.cfaEntry); }
  pad(w, cie);
  w.lengthEnd(cie);
  for (ObjFunc& f : o.funcs) {
    if (!f.emitted) continue;
    u32 fde = w.lengthStart();
    w.u32_(0);             // CIE offset
    w.addr(textVA + f.off);
    w.addr(f.size);
    u64 at = f.off;
    for (CfiEvent& e : f.cfi) {
      advance(w, e.off - at);
      at = e.off;
      switch (e.kind) {
      case CFI_DEF: w.u8_(DW_CFA_def_cfa_offset); w.uleb((u64)e.val); break;
      case CFI_SAVE: w.u8_(DW_CFA_offset_extended_sf); w.uleb(e.reg); w.sleb(e.val); break;
      case CFI_RESTORE: w.u8_(DW_CFA_restore_extended); w.uleb(e.reg); break;
      case CFI_REMEMBER: w.u8_(DW_CFA_remember_state); break;
      case CFI_RESTATE: w.u8_(DW_CFA_restore_state); break;
      }
    }
    pad(w, fde);
    w.lengthEnd(fde);
  }
}

} // namespace

void buildDwarf(Obj& o, Target& T, u64 textVA, Vec<DebugSection>& out) {
  DebugSection& ab = out.add();
  ab.name = ".debug_abbrev";
  abbrev(ab.data, T.bigEndian);
  DebugSection& in = out.add();
  in.name = ".debug_info";
  info(in.data, o, T, textVA);
  DebugSection& ln = out.add();
  ln.name = ".debug_line";
  line(ln.data, o, T, textVA);
  DebugSection& fr = out.add();
  fr.name = ".debug_frame";
  frame(fr.data, o, T, textVA);
}
