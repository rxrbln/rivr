// rivr - PE32+ and PE32 executables for Windows on x86-64 and i386
// (Microsoft PE and COFF Specification): the layout's code and data as
// sections at a fixed image base, the import tables of the functions the
// system calls name, the functions' COFF symbols, DWARF in sections of long
// names as GNU ld writes them; x86-64: the function table (.pdata) with its
// unwind infos (.xdata). Objects (-c) are COFF files of the same sections
// with relocations, the imports as undefined __imp_ symbols. A DLL
// (-shared) is an image with an export directory, entered only for its hooks.
// Images list their address words (.reloc), so the loader places them where
// it likes; x86-64's code needs none, i386's has absolute addresses
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/dwarf.h"
#include "codegen/link.h"
#include <algorithm>
#include <string_view>
#include <sys/stat.h>

namespace {

enum : u32 {
  SCN_CODE = 0x20,
  SCN_DATA = 0x40,
  SCN_BSS = 0x80,
  SCN_INFO = 0x200,
  SCN_REMOVE = 0x800,
  SCN_COMDAT = 0x1000,
  SCN_ALIGN = 1 << 20,  // times 1 + log2 of the bytes
  SCN_MANY_RELOCS = 0x01000000,
  SCN_DISCARDABLE = 0x02000000,
  SCN_EXEC = 0x20000000,
  SCN_READ = 0x40000000,
  SCN_WRITE = 0x80000000,
};
// file header characteristics: not movable, executable, a DLL; PE32+:
// addresses above 2 GiB, PE32: a 32-bit machine
const u32 FILE_FIXED = 0x0001, FILE_EXEC = 0x0002, FILE_DLL = 0x2000, FILE_LARGE = 0x0020, FILE_32BIT = 0x0100;
// DLL characteristics: any 64-bit address, movable, no execution of data pages, no SEH
const u32 DLL_HIGH_VA = 0x20, DLL_MOVABLE = 0x40, DLL_NX = 0x100, DLL_NO_SEH = 0x400;
// the optional header of PE32, PE32+'s wider fields; the headers before it
const u32 OPT_HEADER = 224, OPT_WIDE = 16, DOS_PE_FILE = 64 + 4 + 20;
const u32 FILE_ALIGN = 512, SECT_HEADER = 40, NAME_BYTES = 8, DIRS = 16;
const u32 DIR_EXPORT = 0, DIR_IMPORT = 1, DIR_RESOURCE = 2, DIR_EXCEPTION = 3, DIR_RELOC = 5, DIR_IAT = 12, DIR_ENTRY = 20;
// resources: the type of a manifest, an executable's (WinUser.h: RT_MANIFEST,
// CREATEPROCESS_MANIFEST_RESOURCE_ID); their language, US English as rc's
const u32 RES_MANIFEST = 24, RES_PROCESS = 1, RES_LANGUAGE = 0x409;
// a DLL's manifest (ISOLATIONAWARE_MANIFEST_RESOURCE_ID); an icon's image, the
// group of a file's images (RT_ICON, RT_GROUP_ICON)
const u32 RES_DLL = 2, RES_ICON = 3, RES_ICONS = 14;
// An executable's manifest (Microsoft: "Application manifests", "Enabling
// Visual Styles"): without one Windows runs a program as one from before
// Windows XP and Vista. Run as the user who starts it (no guess of an
// installer by its name), controls of the current style (Common Controls
// 6), drawn at each monitor's resolution instead of scaled as a bitmap (the
// program sizes its windows by their DPI), written for Windows Vista to
// 11. One text for all versions: each takes the settings it knows.
const char MANIFEST[] = R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
<trustInfo xmlns="urn:schemas-microsoft-com:asm.v2"><security><requestedPrivileges xmlns="urn:schemas-microsoft-com:asm.v3">
<requestedExecutionLevel level="asInvoker" uiAccess="false"/>
</requestedPrivileges></security></trustInfo>
<dependency><dependentAssembly>
<assemblyIdentity type="win32" name="Microsoft.Windows.Common-Controls" version="6.0.0.0" processorArchitecture="*" publicKeyToken="6595b64144ccf1df" language="*"/>
</dependentAssembly></dependency>
<compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1"><application>
<supportedOS Id="{e2011457-1546-43c5-a5fe-008deee3d3f0}"/>
<supportedOS Id="{35138b9a-5d96-4fbd-8e2d-a2440225f93a}"/>
<supportedOS Id="{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}"/>
<supportedOS Id="{1f676c76-80e1-4239-95bb-83d0f6d0da78}"/>
<supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>
</application></compatibility>
<application xmlns="urn:schemas-microsoft-com:asm.v3"><windowsSettings>
<dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true/pm</dpiAware>
<dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">PerMonitorV2, PerMonitor</dpiAwareness>
</windowsSettings></application>
</assembly>
)";
// base relocations: of a 32-bit and a 64-bit address word; their blocks' page
const u32 BASED_HIGHLOW = 3, BASED_DIR64 = 10, BASED_PAGE = 4096;
// a DLL's preferred addresses (Microsoft's linker's defaults)
const u64 DLL_BASE = 0x10000000, DLL_BASE64 = 0x180000000;
// unwind operations, the bytes a prologue's code offset reaches
enum : u8 { UWOP_PUSH_NONVOL = 0,
            UWOP_ALLOC_LARGE = 1,
            UWOP_ALLOC_SMALL = 2,
            UWOP_SET_FPREG = 3,
            UWOP_SAVE_NONVOL = 4,
            UWOP_SAVE_NONVOL_FAR = 5,
            UWOP_SAVE_XMM128 = 8,
            UWOP_SAVE_XMM128_FAR = 9 };
const u32 PROLOG_MAX = 255;
// symbols: a function (type), external or static (storage class), COMDAT selection
const u32 SYM_FUNCTION = 0x20, SYM_EXTERNAL = 2, SYM_STATIC = 3;
const u8 COMDAT_SELECT_ANY = 2, COMDAT_SELECT_ASSOCIATIVE = 5;
// an object's relocation types: an address word (IMAGE_REL_AMD64_ADDR64,
// IMAGE_REL_I386_DIR32), x86-64's 32-bit address without the image base, the
// offset in the symbol's section; a relocation's bytes; the most relocations
// a section header counts
const u16 REL_ADDR64 = 1, REL_ADDR32 = 2, REL_DIR32 = 6, REL_ADDR32NB = 3, REL_SECREL = 11;
const u32 RELOC_BYTES = 10, RELOCS_MAX = 0xFFFF;
// what the main thread's stack may grow to: Windows commits a page as its
// guard page is touched (frames of a page or more probe, see the prologue)
const u64 STACK = 8 << 20;

struct Sect {
  const char* name;
  u64 va, vsize;
  const Vec<u8>* raw;
  u32 flags;
};

struct Resource {
  u32 type, id;
  std::string_view data;
};

RIVR_NOINLINE void putU32Dec(Vec<u8>& b, u32 v) {
  StrBuf sb;
  sb.putU64(v);
  putStr(b, sb.sv());
}

RIVR_NOINLINE u32 putCoffSym(Vec<u8>& syms, u32& nsyms, u32 off, u32 value, u32 sect, u32 type, u32 cls, u8 naux = 0) {
  put32(syms, 0);
  put32(syms, off);
  put32(syms, value);
  put16(syms, sect);
  put16(syms, type);
  put8(syms, cls);
  put8(syms, naux);
  return nsyms++;
}

RIVR_NOINLINE u32 putPeSym(Vec<u8>& syms, Vec<u8>& strs, u32& nsyms, std::string_view p1, std::string_view p2,
                           std::string_view name, i32 atVal, u32 value, u32 sect, u32 type, u32 cls, u8 naux = 0) {
  u32 off = strs.n;
  putStr(strs, p1);
  putStr(strs, p2);
  putStr(strs, name);
  if (atVal >= 0) {
    put8(strs, '@');
    putU32Dec(strs, (u32)atVal);
  }
  put8(strs, 0);
  return putCoffSym(syms, nsyms, off, value, sect, type, cls, naux);
}

RIVR_NOINLINE void appendCoffSyms(Vec<u8>& img, Vec<u8>& syms, Vec<u8>& strs) {
  setN(strs.p, strs.n, 4, false);
  appendBytes(img, syms);
  appendBytes(img, strs);
}

// the import tables at rva, of the imports the emitted code refers to: the
// address words (of w bytes) the loader fills, a zero-ended run per DLL
// (o.iatSlot: each import's word), their lookup copy, the directory, then
// the hint/name entries and DLL names
RIVR_NOINLINE void buildImports(Vec<u8>& out, Obj& o, u32 rva, u32 w, u32& dir, u32& iat) {
  Vec<std::string_view> dlls;
  Vec<u32> dllOf, first, nameAt, dllAt;
  Vec<u8> str, used;
  used.resize(o.imports.n);
  for (const Reloc& r : o.relocs)
    if (r.skind == RS_IMPORT)
      used[r.sym] = 1;
  for (u32 i = 0; i < o.imports.n; i++) {
    std::string_view n = S(o.imports[i]);
    size_t bang = n.find('!');
    if (used[i] && bang == std::string_view::npos)
      fatal("invalid import name '%s': missing '!'", n.data());
    std::string_view d = bang == std::string_view::npos ? n : svSub(n, 0, bang);
    u32 k = 0;
    while (k < dlls.n && dlls[k] != d)
      k++;
    dllOf.push(used[i] ? k : ~0u);
    nameAt.push(str.n);
    if (!used[i])
      continue;
    if (k == dlls.n)
      dlls.push(d);
    put16(str, 0);
    putZStr(str, svSub(n, bang + 1));
    if (str.n & 1)
      put8(str, 0);
  }
  for (std::string_view d : dlls) {
    dllAt.push(str.n);
    putZStr(str, d);
  }
  o.iatSlot.resize(o.imports.n);
  u32 words = 0;
  for (u32 d = 0; d < dlls.n; d++) {
    first.push(words);
    for (u32 k = 0; k < o.imports.n; k++)
      if (dllOf[k] == d)
        o.iatSlot[k] = w * words++;
    words++;
  }
  iat = w * words;
  dir = 2 * iat;
  u32 names = dir + DIR_ENTRY * (dlls.n + 1);
  for (u32 copy = 0; copy < 2; copy++)
    for (u32 d = 0; d < dlls.n; d++) {
      for (u32 k = 0; k < o.imports.n; k++)
        if (dllOf[k] == d) {
          put32(out, rva + names + nameAt[k]);
          out.resize(out.n + w - 4);
        }
      out.resize(out.n + w);
    }
  for (u32 d = 0; d < dlls.n; d++) {
    put32(out, rva + iat + w * first[d]);
    put32(out, 0);
    put32(out, 0);
    put32(out, rva + names + dllAt[d]);
    put32(out, rva + w * first[d]);
  }
  out.resize(out.n + DIR_ENTRY);
  appendBytes(out, str);
}

// Microsoft x64 unwind data ("x64 exception handling", Microsoft Learn)
// from the call frame events: a function table entry is a range of code of
// one frame (the CFA's offset from rsp), its saved registers complete at the
// start, in a function's first range those of the next bytes as its prologue.
// The other ranges chain to the first (a jump between them is none out of
// the function, which the unwinder takes for an epilogue's) with what they
// save more. Epilogues of the form the unwinder knows from the code stay in
// their range; other code with the return address at rsp is a leaf without
// an entry, as from another epilogue's stack release on
struct Unwind {
  struct Range {
    u32 begin, end, info;
  };
  struct Saved {
    u16 reg;
    i32 val;
  };
  // an operation at off, its operand in slots more 16-bit words
  struct Code {
    u32 off;
    u8 op, info;
    u32 arg;
    u8 slots;
  };
  // a range of the function at hand: its saves from s and codes from c on
  struct Part {
    u32 begin, end;
    i64 cfa;
    u8 fpReg;
    u32 s, ns, c, nc;
  };
  u32 textRva, rva;
  Vec<Range> ranges;
  Vec<u8> infos;
  Vec<Saved> saves, kept, all;
  Vec<i64> marks;  // remembered states: the CFA, frame register and count of each one's saves in kept
  Vec<Code> codes;
  Vec<Part> parts;
  Vec<u32> own;     // the infos of the function at hand, one after the other
  Vec<u32> chains;  // where infos name the range they chain to
  i64 cfa = 8;
  u8 fpReg = 0;
  bool open = false;

  static u8 x64Reg(u16 dwarf) {
    static const u8 gp[] = {0, 2, 1, 3, 6, 7, 5, 4};
    return dwarf < countof(gp) ? gp[dwarf] : (u8)dwarf;
  }

  // a scaled 16-bit operand, or the far form's 32 bits
  RIVR_NOINLINE void code(u32 off, u8 op, u8 info, i64 v, u32 scale) {
    bool far = v % scale || v / scale > 0xFFFF;
    if (op == UWOP_ALLOC_LARGE)
      info = far;
    else
      op += far;
    codes.push(Code{off, op, info, (u32)(far ? v : v / scale), (u8)(far ? 2 : 1)});
  }
  void alloc(i64 n, u32 off = 0) {
    if (n > 0 && n <= 128)
      codes.push(Code{off, UWOP_ALLOC_SMALL, (u8)(n / 8 - 1), 0, 0});
    else if (n > 0)
      code(off, UWOP_ALLOC_LARGE, 0, n, 8);
  }
  bool inPrologue(u32 off) const { return open && parts.n == 1 && off - parts[0].begin <= PROLOG_MAX; }
  // pushes and the stack allocation of the first range's prologue
  RIVR_NOINLINE bool grow(const CfiEvent& e, const CfiEvent* next) {
    if (fpReg || marks.n || e.val <= cfa ||
        (open ? !inPrologue(e.off) || codes.back().op > UWOP_ALLOC_SMALL : parts.n || saves.n || cfa != 8))
      return false;
    if (!open)
      parts.push(Part{e.off, e.off, 0, 0, 0, 0, 0, 0});
    open = true;
    Part& p = parts[0];
    u32 at = e.off - p.begin;
    bool push = next && next->kind == CFI_SAVE && next->off == e.off && next->val == -e.val && e.val == cfa + 8;
    if (push) {
      Saved s{next->reg, next->val};
      codes.push(Code{at, UWOP_PUSH_NONVOL, x64Reg(s.reg), 0, 0});
      saves.push(s);
      all.push(s);
      p.ns++;
    } else {
      alloc(e.val - cfa, at);
    }
    p.cfa = cfa = e.val;
    return push;
  }
  // the end of an epilogue from event k on in the form the unwinder knows from
  // its code (the stack's release, pops, a return or direct jump), or k
  static u32 epilogueEnd(const Vec<u8>& text, const Vec<CfiEvent>& cfi, u32 k) {
    u32 at = 0;
    for (u32 j = k + 1; j < cfi.n; j++) {
      const CfiEvent& e = cfi[j];
      if (e.kind == CFI_RESTATE)
        return at && at < text.n && (text[at] == 0xC3 || text[at] == 0xE9) ? j : k;
      if (e.kind == CFI_DEF) {
        if (at && !(e.off > at && e.off - at <= 2 && e.off <= text.n && (text[e.off - 1] & 0xF8) == 0x58))
          return k;
        at = e.off;
      } else if (e.kind != CFI_RESTORE && e.kind != CFI_CFAREG) {
        return k;
      }
    }
    return k;
  }
  // DWARF's rax rdx rcx rbx rsi rdi rbp rsp and xmm0 at 17 as the machine's
  // numbers; the slot's offset from rsp of a frame with the CFA at frame
  void save(const Saved& s, u32 off, i64 frame) {
    if (s.reg < 16)
      code(off, UWOP_SAVE_NONVOL, x64Reg(s.reg), frame + s.val, 8);
    else if (s.reg >= 17 && s.reg < 33)
      code(off, UWOP_SAVE_XMM128, (u8)(s.reg - 17), frame + s.val, 16);
  }
  RIVR_NOINLINE void add(const Saved& s, u32 off) {
    save(s, off, cfa);
    all.push(s);
    parts.back().ns++;
  }
  RIVR_NOINLINE void start(u32 at) {
    if (cfa == 8 && !saves.n && !fpReg)
      return;
    open = true;
    parts.push(Part{at, at, cfa, fpReg, all.n, 0, codes.n, 0});
    alloc(cfa - 8);
    for (const Saved& s : saves)
      add(s, 0);
    if (fpReg)
      codes.push(Code{0, UWOP_SET_FPREG, 0, 0, 0});
  }
  RIVR_NOINLINE void close(u32 end) {
    if (!open)
      return;
    open = false;
    Part& p = parts.back();
    p.end = end;
    p.nc = codes.n - p.c;
    if (end > p.begin)
      return;
    codes.resize(p.c);
    all.resize(p.s);
    parts.pop();
  }
  RIVR_NOINLINE void turn(u32 at) {
    close(at);
    start(at);
  }
  // an unwind info of the codes from c on, last first; chained to range to
  RIVR_NOINLINE u32 info(u32 c, u8 fp, const Range* to) {
    u32 at = infos.n;
    put8(infos, to ? 1 | 4 << 3 : 1);  // version 1, UNW_FLAG_CHAININFO
    put8(infos, codes.n > c ? (u8)codes.back().off : 0);
    put8(infos, 0);
    put8(infos, fp);  // frame register (low 4 bits), scaled offset 0 (high 4 bits)
    for (u32 k = codes.n; k-- > c;) {
      const Code& x = codes[k];
      put8(infos, (u8)x.off);
      put8(infos, (u8)(x.op | x.info << 4));
      if (x.slots == 2)
        put32(infos, x.arg);
      else if (x.slots)
        put16(infos, (u16)x.arg);
    }
    u32 ncodes = (infos.n - at - 4) / 2;
    if (ncodes > 255)
      fatal("PE unwind info overflow (%u unwind codes)", ncodes);
    infos[at + 2] = (u8)ncodes;
    if (infos.n % 4)
      put16(infos, 0);
    if (to) {
      put32(infos, to->begin);
      put32(infos, to->end);
      put32(infos, to->info);
    }
    // one of the function's earlier ones again
    u32 n = infos.n - at;
    for (u32 k = 0; k < own.n; k++)
      if ((k + 1 < own.n ? own[k + 1] : at) - own[k] == n && std::equal(&infos[at], &infos[at] + n, &infos[own[k]])) {
        infos.resize(at);
        return rva + own[k];
      }
    own.push(at);
    if (to)
      chains.push(infos.n - 12);
    return rva + at;
  }
  bool has(const Part& p, const Saved& s) {
    for (u32 k = 0; k < p.ns; k++)
      if (all[p.s + k].reg == s.reg && all[p.s + k].val == s.val)
        return true;
    return false;
  }
  // the function's ranges: the first with its codes, a later one of that
  // frame and more chained to it, of another frame by itself
  RIVR_NOINLINE void emit() {
    own.clear();
    for (u32 j = 0; j < parts.n; j++) {
      const Part p = parts[j], &first = parts[0];
      u32 c = p.c, n = codes.n;
      bool chain = j && !first.fpReg && !p.fpReg && p.cfa >= first.cfa;
      for (u32 k = 0; k < first.ns; k++)
        chain = chain && has(p, all[first.s + k]);
      if (chain) {
        c = n;
        alloc(p.cfa - first.cfa);
        for (u32 k = 0; k < p.ns; k++)
          if (!has(first, all[p.s + k]))
            save(all[p.s + k], 0, p.cfa);
      } else if (p.c + p.nc < n) {
        // its own codes last
        for (u32 k = 0; k < p.nc; k++)
          codes.push(codes[p.c + k]);
        c = n;
      }
      Range r{textRva + p.begin, textRva + p.end, 0};
      r.info = info(c, p.fpReg, chain ? &ranges[ranges.n - j] : nullptr);
      ranges.push(r);
      codes.resize(n);
    }
    parts.clear();
    codes.clear();
    all.clear();
  }
  RIVR_NOINLINE void function(const Vec<u8>& text, u32 off, u32 size, const Vec<CfiEvent>& cfi) {
    cfa = 8;
    fpReg = 0;
    open = false;
    saves.clear();
    kept.clear();
    marks.clear();
    for (u32 i = 0; i < cfi.n; i++) {
      const CfiEvent& e = cfi[i];
      switch (e.kind) {
      case CFI_DEF:
        if (grow(e, i + 1 < cfi.n ? &cfi[i + 1] : nullptr))
          i++;
        if (cfa == e.val)
          break;
        cfa = e.val;
        // popped registers: their slots are below rsp
        for (u32 k = 0; k < saves.n && !fpReg;)
          if (cfa + saves[k].val < 0)
            saves.erase(k);
          else
            k++;
        turn(e.off);
        break;
      case CFI_CFAREG: {
        u8 nr = (e.reg < 16 && e.reg != 7) ? x64Reg(e.reg) : 0;
        cfa = e.val;
        if (nr && !fpReg && open && (e.off == parts.back().begin || inPrologue(e.off))) {
          fpReg = nr;
          parts.back().fpReg = nr;
          codes.push(Code{e.off - parts.back().begin, UWOP_SET_FPREG, 0, 0, 0});
        } else {
          fpReg = nr;
          turn(e.off);
        }
        break;
      }
      case CFI_SAVE: {
        Saved s{e.reg, e.val};
        u32 k = 0;
        while (k < saves.n && saves[k].reg != e.reg)
          k++;
        bool fresh = k == saves.n;
        if (fresh)
          saves.push(s);
        else
          saves[k] = s;
        // the first range's prologue
        if (open && fresh && (e.off == parts.back().begin || inPrologue(e.off)))
          add(s, e.off - parts.back().begin);
        else
          turn(e.off);
        break;
      }
      // an epilogue's loads leave the slots as they are
      case CFI_RESTORE:
        for (u32 k = 0; k < saves.n; k++)
          if (saves[k].reg == e.reg)
            saves.erase(k--);
        if (!marks.n)
          turn(e.off);
        break;
      case CFI_REMEMBER:
        if (u32 end = epilogueEnd(text, cfi, i); end != i) {
          i = end;
          break;
        }
        marks.push(cfa);
        marks.push(fpReg);
        marks.push(saves.n);
        for (const Saved& s : saves)
          kept.push(s);
        break;
      case CFI_RESTATE: {
        u32 n = (u32)marks.back();
        marks.pop();
        fpReg = (u8)marks.back();
        marks.pop();
        cfa = marks.back();
        marks.pop();
        saves.clear();
        for (u32 k = kept.n - n; k < kept.n; k++)
          saves.push(kept[k]);
        kept.resize(kept.n - n);
        turn(e.off);
        break;
      }
      default: break;
      }
    }
    close(off + size);
    emit();
  }
};

}  // namespace

void buildUnwind(Vec<u8>& infos, Vec<u8>& table, const Obj& o, u32 textRva, u32 rva, Vec<u32>* chains) {
  Unwind u;
  u.textRva = textRva;
  u.rva = rva;
  for (const ObjFunc& f : o.funcs)
    if (f.emitted)
      u.function(o.text, f.off, f.size, f.cfi);
  if (o.startSize)
    u.function(o.text, o.startOff, o.startSize, o.startCfi);
  msort(u.ranges, [](const Unwind::Range& a, const Unwind::Range& b) { return a.begin < b.begin; });
  appendBytes(infos, u.infos);
  for (u32 c : u.chains)
    if (chains)
      chains->push(c);
  for (const Unwind::Range& r : u.ranges) {
    put32(table, r.begin);
    put32(table, r.end);
    put32(table, r.info);
  }
}

namespace {

RIVR_NOINLINE void putSectName(Vec<u8>& img, Vec<u8>& strs, std::string_view name) {
  u32 at = img.n;
  if (name.size() > NAME_BYTES) {
    put8(img, '/');
    putU32Dec(img, strs.n);
    putZStr(strs, name);
  } else {
    putStr(img, name);
  }
  padTo(img, at + NAME_BYTES);
}

// the export directory at rva of the DLL name: the exported functions' and
// data's addresses, their names in ascending order (the loader searches
// them) with each one's index, ordinals from 1
RIVR_NOINLINE void buildExports(Vec<u8>& out, const Obj& o, const Layout& L, u64 base, u32 rva, std::string_view name) {
  struct Export {
    std::string_view name;
    u32 rva;
  };
  Vec<Export> ex;
  for (const ObjFunc& f : o.funcs)
    if (f.emitted && !f.local)
      ex.push(Export{S(f.name), (u32)(L.textVA + f.off - base)});
  for (u32 g = 0; g < o.dataOff.n; g++)
    if (o.dataExport[g] && o.dataSec[g] != Global::NONE)
      ex.push(Export{S(o.dataName[g]), (u32)(symAddr(o, L, RS_DATA, g) - base)});
  msort(ex, [](const Export& a, const Export& b) { return a.name < b.name; });
  const u32 DIRECTORY = 40;
  u32 funcs = rva + DIRECTORY, names = funcs + 4 * ex.n, ords = names + 4 * ex.n, strs = ords + 2 * ex.n;
  for (u32 v : {0u, 0u, 0u, strs, 1u, ex.n, ex.n, funcs, names, ords})
    put32(out, v);
  for (const Export& e : ex)
    put32(out, e.rva);
  strs += name.size() + 1;
  for (const Export& e : ex) {
    put32(out, strs);
    strs += e.name.size() + 1;
  }
  for (u32 k = 0; k < ex.n; k++)
    put16(out, k);
  putZStr(out, name);
  for (const Export& e : ex)
    putZStr(out, e.name);
}

// the resource section at rva: a table of the types, one of each type's
// ids and one of each resource's language (16 bytes, then 8 for an entry:
// the number and where its table, marked, or its data entry is), ascending;
// the data entries (address, size) and the resources' bytes
void buildResources(Vec<u8>& out, Vec<Resource>& rs, u32 rva) {
  const u32 TABLE = 16, ENTRY = 8, DATA = 16, IS_TABLE = 0x80000000;
  msort(rs, [](const Resource& a, const Resource& b) { return a.type != b.type ? a.type < b.type : a.id < b.id; });
  auto same = [&](u32 k) {
    u32 n = 1;
    while (k + n < rs.n && rs[k + n].type == rs[k].type)
      n++;
    return n;
  };
  u32 types = 0;
  for (u32 k = 0; k < rs.n; k += same(k))
    types++;
  auto table = [&](u32 entries) {
    padTo(out, out.n + TABLE - 2);
    put16(out, entries);
  };
  u32 ids = TABLE + ENTRY * types, langs = ids + TABLE * types + ENTRY * rs.n, entries = langs + (TABLE + ENTRY) * rs.n;
  u32 bytes = entries + DATA * rs.n;
  table(types);
  for (u32 k = 0; k < rs.n; k += same(k)) {
    put32(out, rs[k].type);
    put32(out, IS_TABLE | ids);
    ids += TABLE + ENTRY * same(k);
  }
  for (u32 k = 0; k < rs.n; k++) {
    if (!k || rs[k].type != rs[k - 1].type)
      table(same(k));
    put32(out, rs[k].id);
    put32(out, IS_TABLE | (langs + (TABLE + ENTRY) * k));
  }
  for (u32 k = 0; k < rs.n; k++) {
    table(1);
    put32(out, RES_LANGUAGE);
    put32(out, entries + DATA * k);
  }
  for (const Resource& r : rs) {
    for (u32 v : {rva + bytes, (u32)r.data.size(), 0u, 0u})
      put32(out, v);
    bytes = alignUp(bytes + r.data.size(), 4);
  }
  for (const Resource& r : rs) {
    putStr(out, r.data);
    padTo(out, alignUp(out.n, 4));
  }
}

// The images of an icon file as resources, and the group that names them,
// which Windows shows for the file: the file's directory (6 bytes, then 16
// for an image: 12 of its description, its bytes and where they are) with
// each image's resource id in place of its place (Microsoft: "Resource File
// Formats", NEWHEADER and RESDIR)
void iconResources(Vec<Resource>& rs, Vec<u8>& group, std::string_view ico) {
  const u32 HEADER = 6, IMAGE = 16, DESC = 12;
  auto field = [&](u32 at, u32 n) { return (u32)getN((const u8*)ico.data() + at, n, false); };
  u32 n = ico.size() >= HEADER && field(0, 2) == 0 && field(2, 2) == 1 ? field(4, 2) : 0;
  if (!n || (ico.size() - HEADER) / IMAGE < n)
    fatal("--win-icon: not an icon file (.ico)");
  for (u32 k = 0; k < HEADER; k++)
    put8(group, (u8)ico[k]);
  for (u32 k = 0; k < n; k++) {
    u32 e = HEADER + IMAGE * k, bytes = field(e + 8, 4), at = field(e + DESC, 4);
    if (at > ico.size() || bytes > ico.size() - at)
      fatal("--win-icon: image %u is not in the file", k + 1);
    for (u32 j = 0; j < DESC; j++)
      put8(group, (u8)ico[e + j]);
    put16(group, k + 1);
    rs.push(Resource{RES_ICON, k + 1, svSub(ico, at, bytes)});
  }
  rs.push(Resource{RES_ICONS, 1, std::string_view((const char*)group.p, group.n)});
}

// the base relocations of the address words at sites (RVAs): a block for
// each page with them, its address, its bytes and an entry of type and
// offset for each word, the block padded to four bytes by an entry of
// type 0
void buildBaseRelocs(Vec<u8>& out, Vec<u32>& sites, u32 type) {
  msort(sites, [](u32 a, u32 b) { return a < b; });
  for (u32 k = 0; k < sites.n;) {
    u32 at = out.n, page = sites[k] & ~(BASED_PAGE - 1);
    put32(out, page);
    put32(out, 0);
    for (; k < sites.n && (sites[k] & ~(BASED_PAGE - 1)) == page; k++)
      put16(out, type << 12 | (sites[k] - page));
    padTo(out, alignUp(out.n, 4));
    setN(&out[at + 4], out.n - at, 4, false);
  }
}

// a section of an object: its bytes (null: zeroed ones), its relocations
struct ObjSect {
  static constexpr bool relocatable = true;
  const char* name = "";
  Vec<u8>* raw = nullptr;
  u32 size = 0, flags = 0, sym = 0, nrel = 0, auxOff = 0;
  u16 assoc = 0;
  Vec<u8> rel;
};

RIVR_NOINLINE u32 addObjSect(Vec<ObjSect>& secs, const char* name, Vec<u8>* raw, u64 size, u32 flags, u64 align) {
  if (size >> 32)
    fatal("section %s of %llu bytes: a COFF object has 32-bit sizes", name, (unsigned long long)size);
  u32 log = 0;
  while (log < 13 && (1ull << log) < align)
    log++;
  ObjSect& s = secs.add();
  s.name = name;
  s.raw = raw;
  s.size = (u32)size;
  s.flags = flags | SCN_ALIGN * (log + 1);
  return secs.n;
}

RIVR_NOINLINE void addObjReloc(Vec<ObjSect>& secs, u32 s, u64 off, u32 sym, u16 type) {
  ObjSect& x = secs[s - 1];
  put32(x.rel, (u32)off);
  put32(x.rel, sym);
  put16(x.rel, type);
  x.nrel++;
}

RIVR_NOINLINE void addPeSect(Vec<Sect>& secs, const char* name, u64 va, u64 vsize, const Vec<u8>* raw, u32 flags) {
  secs.push(Sect{name, va, vsize, raw, flags});
}

RIVR_NOINLINE void addPeCoreSections(Vec<Sect>& secs, const Obj& o, const Layout& L, const Vec<u8>& ro,
                                     const Vec<u8>& idata, u32 idataFlags, const Vec<u8>& esyms, u64 esymVA,
                                     const Vec<u8>& xdata, u64 xdataVA, const Vec<u8>& pdata, u64 pdataVA,
                                     const Vec<u8>& edata, u64 edataVA, const Vec<u8>& rsrc, u64 rsrcVA,
                                     const Vec<u8>& moves, u64 movesVA, Vec<DebugSection>& dbg, u64 page, u64& end) {
  addPeSect(secs, ".text", L.textVA, o.text.n, &o.text, SCN_CODE | SCN_EXEC | SCN_READ);
  if (ro.n)
    addPeSect(secs, ".rdata", L.roVA, ro.n, &ro, SCN_DATA | SCN_READ);
  if (o.data.n || o.bss)
    addPeSect(secs, ".data", L.dataVA, L.bssVA - L.dataVA + o.bss, &o.data, SCN_DATA | SCN_READ | SCN_WRITE);
  if (idata.n)
    addPeSect(secs, ".idata", L.iatVA, idata.n, &idata, idataFlags);
  if (esyms.n)
    addPeSect(secs, ".elfsym", esymVA, esyms.n, &esyms, SCN_DATA | SCN_READ);
  if (pdata.n) {
    addPeSect(secs, ".xdata", xdataVA, xdata.n, &xdata, SCN_DATA | SCN_READ);
    addPeSect(secs, ".pdata", pdataVA, pdata.n, &pdata, SCN_DATA | SCN_READ);
  }
  if (edata.n)
    addPeSect(secs, ".edata", edataVA, edata.n, &edata, SCN_DATA | SCN_READ);
  if (rsrc.n)
    addPeSect(secs, ".rsrc", rsrcVA, rsrc.n, &rsrc, SCN_DATA | SCN_READ);
  if (moves.n)
    addPeSect(secs, ".reloc", movesVA, moves.n, &moves, SCN_DATA | SCN_READ | SCN_DISCARDABLE);
  end = alignUp(secs.back().va + secs.back().vsize, page);
  // not needed to run: the loader maps them on demand only
  for (DebugSection& d : dbg)
    if (d.data.n) {
      addPeSect(secs, d.name, end, d.data.n, &d.data, SCN_DATA | SCN_READ | SCN_DISCARDABLE);
      end = alignUp(end + d.data.n, page);
    }
}

}  // namespace

// The sections as they are, each with a symbol the relocations of data and
// debug information count from; functions, exported data and the start code
// (mainCRTStartup, the linker's default entry) by name, an imported
// function as the __imp_ symbol of its address word, which the DLL's import
// library defines (.drectve names it: /DEFAULTLIB). The fields hold the
// addends. i386: C's names with an underscore, a function that pops its
// arguments (stdcall, all but 'fn cdecl') with @ and their bytes, without
// the address of a result in memory (as Microsoft's compiler counts). An
// import's convention is unknown: named as stdcall by the bytes its calls
// pass, with the C name as the linker's alternative (/ALTERNATENAME).
// @feat.00 says that no exception handler is in the code (/SAFESEH)
bool writePeObject(const char* path, Obj& o, ObjTarget& T, bool debug) {
  if (hasTlsData(o))
    fatal("TLS is not supported on PE/COFF (%s)", T.name);
  bool w64 = T.is64;
  u32 w = w64 ? 8 : 4;
  const char* pre = w64 ? "" : "_";
  Vec<DebugSection> dbg;
  Layout L0;
  if (debug)
    buildDwarf(o, T, L0, dbg);
  Vec<u8> xdata, pdata, drectve, esyms;
  Vec<u32> chains, values;
  if (w64)
    buildUnwind(xdata, pdata, o, 0, 0, &chains);
  if (o.ehSyms >= 0)
    buildSyms(esyms, o, T, L0, &values);
  Vec<u8> impUsed;
  impUsed.resize(o.imports.n);
  for (const Reloc& r : o.relocs)
    if (r.skind == RS_IMPORT && r.sym < impUsed.n)
      impUsed[r.sym] = 1;
  // each DLL's import library once; a program's stack as an executable's
  for (u32 k = 0; k < o.imports.n; k++) {
    if (!impUsed[k])
      continue;
    std::string_view dll = S(o.imports[k]);
    dll = svSub(dll, 0, dll.find('!'));
    bool seen = false;
    for (u32 j = 0; j < k && !seen; j++) {
      if (!impUsed[j])
        continue;
      std::string_view prev = S(o.imports[j]);
      seen = prev.size() > dll.size() && svSub(prev, 0, dll.size()) == dll && prev[dll.size()] == '!';
    }
    if (seen)
      continue;
    putStr(drectve, " /DEFAULTLIB:");
    putStr(drectve, svSub(dll, 0, dll.rfind('.')));
    putStr(drectve, ".lib");
  }
  if (o.startSize) {
    putStr(drectve, " /STACK:");
    putU32Dec(drectve, (u32)STACK);
    if (T.peGui)
      putStr(drectve, " /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup");
  }
  Vec<i32> popped;
  for (u32 k = 0; k < o.imports.n; k++) {
    popped.push(!w64 && k < o.importArgs.n ? o.importArgs[k] : -1);
    if (!impUsed[k] || popped[k] < 0)
      continue;
    std::string_view f = S(o.imports[k]);
    size_t bang = f.find('!');
    std::string_view fn = bang == std::string_view::npos ? f : svSub(f, bang + 1);
    putStr(drectve, " /ALTERNATENAME:__imp_");
    putStr(drectve, pre);
    putStr(drectve, fn);
    put8(drectve, '@');
    putU32Dec(drectve, (u32)popped[k]);
    putStr(drectve, "=__imp_");
    putStr(drectve, pre);
    putStr(drectve, fn);
  }

  Vec<ObjSect> secs;
  auto section = [&](const char* name, Vec<u8>* raw, u64 size, u32 flags, u64 align) {
    return addObjSect(secs, name, raw, size, flags, align);
  };
  u32 text = section(".text", &o.text, o.text.n, SCN_CODE | SCN_EXEC | SCN_READ, o.textAlign);
  u32 sec[Global::NONE] = {}, dsec[DS_COUNT] = {}, xsec = 0, psec = 0, esec = 0;
  if (o.rodata.n)
    sec[Global::RODATA] = section(".rdata", &o.rodata, o.rodata.n, SCN_DATA | SCN_READ, sectAlign(o, Global::RODATA));
  if (o.data.n)
    sec[Global::DATA] = section(".data", &o.data, o.data.n, SCN_DATA | SCN_READ | SCN_WRITE, sectAlign(o, Global::DATA));
  if (o.bss)
    sec[Global::BSS] = section(".bss", nullptr, o.bss, SCN_BSS | SCN_READ | SCN_WRITE, sectAlign(o, Global::BSS));
  if (o.relro.n)
    sec[Global::RELRO] = section(".rdata", &o.relro, o.relro.n, SCN_DATA | SCN_READ, sectAlign(o, Global::RELRO));
  // COMDAT sections for weak exported functions and globals
  u32 nComdatBufs = 0;
  for (u32 i = 0; i < o.funcs.n; i++)
    if (o.funcs[i].emitted && !o.funcs[i].local && o.funcs[i].weak && o.funcs[i].name)
      nComdatBufs++;
  for (u32 g = 0; g < o.dataOff.n; g++)
    if (o.dataSec[g] != Global::NONE && g < o.dataExport.n && o.dataExport[g] == 2 && o.dataName[g] &&
        o.dataSec[g] != Global::BSS)
      nComdatBufs++;
  Vec<Vec<u8>> comdatBufs;
  comdatBufs.resize(nComdatBufs);
  u32 nextBuf = 0;
  Vec<u32> funcSec, dataComdatSec;
  funcSec.assign(o.funcs.n, 0);
  dataComdatSec.assign(o.dataOff.n, 0);
  struct WeakSpan {
    u64 off, end;
    u32 idx, sect;
    u8 kind;
  };
  Vec<WeakSpan> weakFnSpans, weakDataSpans;
  for (u32 i = 0; i < o.funcs.n; i++) {
    if (!o.funcs[i].emitted || o.funcs[i].local || !o.funcs[i].weak || !o.funcs[i].name)
      continue;
    Vec<u8>& buf = comdatBufs[nextBuf++];
    buf.resize(o.funcs[i].size);
    if (o.funcs[i].size)
      memcpy(buf.p, &o.text[o.funcs[i].off], o.funcs[i].size);
    u32 si = section(".text", &buf, buf.n, SCN_CODE | SCN_EXEC | SCN_READ | SCN_COMDAT, o.textAlign);
    funcSec[i] = si;
    weakFnSpans.push(WeakSpan{o.funcs[i].off, o.funcs[i].off + o.funcs[i].size, i, si, 0});
  }
  if (weakFnSpans.n)
    std::sort(weakFnSpans.p, weakFnSpans.p + weakFnSpans.n,
              [](const WeakSpan& a, const WeakSpan& b) { return a.off < b.off; });
  for (u32 g = 0; g < o.dataOff.n; g++) {
    if (o.dataSec[g] == Global::NONE || g >= o.dataExport.n || o.dataExport[g] != 2 || !o.dataName[g])
      continue;
    u8 gs = o.dataSec[g];
    u64 al = (o.ir && g < o.ir->globals.n && o.ir->globals[g].align) ? o.ir->globals[g].align : 1;
    const char* sname = gs == Global::DATA ? ".data" : gs == Global::BSS ? ".bss"
                                                                         : ".rdata";
    u32 sflags = (gs == Global::DATA  ? (SCN_DATA | SCN_READ | SCN_WRITE)
                  : gs == Global::BSS ? (SCN_BSS | SCN_READ | SCN_WRITE)
                                      : (SCN_DATA | SCN_READ)) |
                 SCN_COMDAT;
    Vec<u8>* raw = nullptr;
    if (gs != Global::BSS) {
      Vec<u8>& buf = comdatBufs[nextBuf++];
      const Vec<u8>& src = gs == Global::DATA ? o.data : gs == Global::RELRO ? o.relro
                                                                             : o.rodata;
      buf.resize((u32)o.dataSize[g]);
      if (o.dataSize[g])
        memcpy(buf.p, &src[(u32)o.dataOff[g]], (size_t)o.dataSize[g]);
      raw = &buf;
    }
    u32 si = section(sname, raw, o.dataSize[g], sflags, al);
    dataComdatSec[g] = si;
    if (o.dataSize[g])
      weakDataSpans.push(WeakSpan{o.dataOff[g], o.dataOff[g] + o.dataSize[g], g, si, gs});
  }
  if (weakDataSpans.n)
    std::sort(weakDataSpans.p, weakDataSpans.p + weakDataSpans.n, [](const WeakSpan& a, const WeakSpan& b) {
      return a.kind != b.kind ? a.kind < b.kind : a.off < b.off;
    });
  Vec<Vec<u8>> weakPdataBufs;
  Vec<u32> weakPdataSecs, weakPdataText;
  Vec<u8> mainPdata;
  if (pdata.n) {
    xsec = section(".xdata", &xdata, xdata.n, SCN_DATA | SCN_READ, 4);
    if (!weakFnSpans.n) {
      psec = section(".pdata", &pdata, pdata.n, SCN_DATA | SCN_READ, 4);
    } else {
      weakPdataBufs.resize(weakFnSpans.n);
      weakPdataSecs.assign(weakFnSpans.n, 0);
      weakPdataText.assign(weakFnSpans.n, 0);
      for (u32 at = 0; at < pdata.n; at += PE_FUNCTION) {
        u32 beg = (u32)getN(&pdata[at], 4, false);
        u32 lo = (u32)(std::lower_bound(weakFnSpans.p, weakFnSpans.p + weakFnSpans.n, (u64)beg,
                                        [](const WeakSpan& ws, u64 v) { return ws.end <= v; }) -
                       weakFnSpans.p);
        if (lo < weakFnSpans.n && beg >= weakFnSpans[lo].off && beg < weakFnSpans[lo].end) {
          Vec<u8>& wb = weakPdataBufs[lo];
          u32 end = (u32)getN(&pdata[at + 4], 4, false);
          u32 info = (u32)getN(&pdata[at + 8], 4, false);
          put32(wb, (u32)(beg - weakFnSpans[lo].off));
          put32(wb, (u32)(end - weakFnSpans[lo].off));
          put32(wb, info);
          weakPdataText[lo] = weakFnSpans[lo].sect;
        } else {
          appendBytes(mainPdata, &pdata[at], PE_FUNCTION);
        }
      }
      if (mainPdata.n)
        psec = section(".pdata", &mainPdata, mainPdata.n, SCN_DATA | SCN_READ, 4);
      for (u32 i = 0; i < weakFnSpans.n; i++)
        if (weakPdataBufs[i].n) {
          u32 ps = section(".pdata", &weakPdataBufs[i], weakPdataBufs[i].n, SCN_DATA | SCN_READ | SCN_COMDAT, 4);
          secs[ps - 1].assoc = (u16)weakPdataText[i];
          weakPdataSecs[i] = ps;
        }
    }
  }
  if (esyms.n)
    esec = section(".elfsym", &esyms, esyms.n, SCN_DATA | SCN_READ, 8);
  for (u32 k = 0; k < dbg.n; k++)
    if (dbg[k].data.n)
      dsec[k] = section(dbg[k].name, &dbg[k].data, dbg[k].data.n, SCN_DATA | SCN_READ | SCN_DISCARDABLE, 1);
  if (drectve.n)
    section(".drectve", &drectve, drectve.n, SCN_INFO | SCN_REMOVE, 1);

  // symbols: name (in the string table), value, section (0: undefined, -1:
  // absolute), type, class
  Vec<u8> syms, strs, img;
  u32 nsyms = 0;
  put32(strs, 0);
  auto symPre = [&](std::string_view p1, std::string_view p2, std::string_view name, i32 atVal,
                    u32 value, u32 sect, u32 type, u32 cls, u8 naux = 0) {
    return putPeSym(syms, strs, nsyms, p1, p2, name, atVal, value, sect, type, cls, naux);
  };
  auto symbol = [&](std::string_view name, u32 value, u32 sect, u32 type, u32 cls, u8 naux = 0) {
    return symPre("", "", name, -1, value, sect, type, cls, naux);
  };
  for (u32 k = 0; k < secs.n; k++) {
    bool comdat = (secs[k].flags & SCN_COMDAT) != 0;
    secs[k].sym = symbol(secs[k].name, 0, k + 1, 0, SYM_STATIC, comdat ? 1 : 0);
    if (comdat) {
      secs[k].auxOff = syms.n;
      put32(syms, secs[k].size);
      put16(syms, 0);              // NumberOfRelocations, patched below
      put16(syms, 0);              // NumberOfLinenumbers
      put32(syms, 0);              // CheckSum
      put16(syms, secs[k].assoc);  // Number
      put8(syms, secs[k].assoc ? COMDAT_SELECT_ASSOCIATIVE : COMDAT_SELECT_ANY);
      put8(syms, 0);
      put8(syms, 0);
      put8(syms, 0);
      nsyms++;
    }
  }
  if (!w64)
    symbol("@feat.00", 1, 0xFFFF, 0, SYM_STATIC);
  Vec<u32> funcSym, extDataSym, impSym;
  funcSym.assign(o.funcs.n, ~0u);
  extDataSym.assign(o.dataSec.n, ~0u);
  for (u32 i = 0; i < o.funcs.n; i++)
    if (o.funcs[i].emitted) {
      i32 atVal = !w64 && o.ir && i < o.ir->funcs.n && !o.ir->funcs[i]->cConv
                      ? (i32)o.ir->funcs[i]->abi.named
                      : -1;
      u32 fsec = funcSec[i] ? funcSec[i] : text;
      u32 foff = funcSec[i] ? 0 : o.funcs[i].off;
      funcSym[i] = symPre(pre, "", S(o.funcs[i].name), atVal, foff, fsec, SYM_FUNCTION,
                          o.funcs[i].local ? SYM_STATIC : SYM_EXTERNAL);
    }
  if (o.startSize)
    symPre(pre, "", "mainCRTStartup", -1, o.startOff, text, SYM_FUNCTION, SYM_EXTERNAL);
  for (u32 g = 0; g < o.dataOff.n; g++)
    if (o.dataExport[g] && o.dataSec[g] != Global::NONE) {
      u32 dsi = dataComdatSec[g] ? dataComdatSec[g] : sec[o.dataSec[g]];
      u32 doff = dataComdatSec[g] ? 0 : (u32)o.dataOff[g];
      u32 sidx = symPre(pre, "", S(o.dataName[g]), -1, doff, dsi, 0, SYM_EXTERNAL);
      if (dataComdatSec[g])
        extDataSym[g] = sidx;
    }
  impSym.assign(o.imports.n, ~0u);
  for (u32 k = 0; k < o.imports.n; k++) {
    if (!impUsed[k])
      continue;
    std::string_view f = S(o.imports[k]);
    size_t bang = f.find('!');
    std::string_view fn = bang == std::string_view::npos ? f : svSub(f, bang + 1);
    impSym[k] = symPre("__imp_", pre, fn, popped[k], 0, 0, 0, SYM_EXTERNAL);
  }
  Vec<u32> undefs;  // by name: 1 + symbol index (for undecorated external symbols)
  auto internUndef = [&](::Sym name, u16 type) {
    if (undefs.n <= name)
      undefs.resize(name + 1);
    if (!undefs[name])
      undefs[name] = symPre(pre, "", S(name), -1, 0, 0, type, SYM_EXTERNAL) + 1;
    return undefs[name] - 1;
  };
  auto ensureUndef = [&](u8 skind, u32 sym) {
    if (skind == RS_FUNC) {
      if (o.funcs[sym].emitted || funcSym[sym] != ~0u)
        return;
      i32 atVal = !w64 && o.ir && sym < o.ir->funcs.n && !o.ir->funcs[sym]->cConv
                      ? (i32)o.ir->funcs[sym]->abi.named
                      : -1;
      funcSym[sym] = atVal >= 0 ? symPre(pre, "", S(o.funcs[sym].name), atVal, 0, 0, SYM_FUNCTION, SYM_EXTERNAL)
                                : internUndef(o.funcs[sym].name, SYM_FUNCTION);
    } else if (skind == RS_DATA && o.dataSec[sym] == Global::NONE && extDataSym[sym] == ~0u)
      extDataSym[sym] = internUndef(o.dataName[sym], 0);
  };
  for (const Reloc& r : o.relocs)
    ensureUndef(r.skind, r.sym);
  for (const DataReloc& r : o.dataRelocs)
    ensureUndef(r.skind, r.sym);

  // relocations: offset, symbol, type
  auto reloc = [&](u32 s, u64 off, u32 sym, u16 type) { addObjReloc(secs, s, off, sym, type); };
  auto dataSym = [&](u32 g) {
    return (o.dataSec[g] == Global::NONE || dataComdatSec[g]) ? extDataSym[g] : secs[sec[o.dataSec[g]] - 1].sym;
  };
  for (const Reloc& r : o.relocs) {
    if (r.skind != RS_FUNC && r.skind != RS_DATA && r.skind != RS_IMPORT)
      fatal("internal: %s: a layout relocation in an object", T.name);
    bool ownData = r.skind == RS_DATA && (o.dataSec[r.sym] == Global::NONE || dataComdatSec[r.sym]);
    i64 a = r.addend + (r.skind == RS_DATA && !ownData ? (i64)o.dataOff[r.sym] : 0);
    u16 type = T.coffReloc(r, a);
    if (!type)
      fatal("internal: %s: a relocation without a COFF type", T.name);
    u32 dstSec = text;
    u64 dstOff = r.off;
    Vec<u8>* dstBuf = &o.text;
    if (weakFnSpans.n) {
      u32 lo = (u32)(std::lower_bound(weakFnSpans.p, weakFnSpans.p + weakFnSpans.n, (u64)r.off,
                                      [](const WeakSpan& s, u64 v) { return s.end <= v; }) -
                     weakFnSpans.p);
      if (lo < weakFnSpans.n && r.off >= weakFnSpans[lo].off && r.off < weakFnSpans[lo].end) {
        dstSec = weakFnSpans[lo].sect;
        dstOff = r.off - weakFnSpans[lo].off;
        dstBuf = secs[dstSec - 1].raw;
      }
    }
    setN(&(*dstBuf)[(u32)dstOff], (u64)a, 4, false);
    reloc(dstSec, dstOff, r.skind == RS_FUNC ? funcSym[r.sym] : r.skind == RS_IMPORT ? impSym[r.sym]
                                                                                     : dataSym(r.sym),
          type);
  }
  for (const DataReloc& r : o.dataRelocs) {
    bool fn = r.skind != RS_DATA;
    bool ownData = !fn && (o.dataSec[r.sym] == Global::NONE || dataComdatSec[r.sym]);
    i64 a = r.addend + (!fn && !ownData ? (i64)o.dataOff[r.sym] : 0);
    u32 dstSec = sec[r.sect];
    u64 dstOff = r.off;
    Vec<u8>* dstBuf = &(r.sect == Global::RELRO ? o.relro : o.data);
    if (weakDataSpans.n) {
      u32 lo = (u32)(std::lower_bound(weakDataSpans.p, weakDataSpans.p + weakDataSpans.n, r.off,
                                      [&](const WeakSpan& s, u64 v) {
                                        return s.kind < r.sect || (s.kind == r.sect && s.end <= v);
                                      }) -
                     weakDataSpans.p);
      if (lo < weakDataSpans.n && weakDataSpans[lo].kind == r.sect && r.off >= weakDataSpans[lo].off &&
          r.off < weakDataSpans[lo].end) {
        dstSec = weakDataSpans[lo].sect;
        dstOff = r.off - weakDataSpans[lo].off;
        dstBuf = secs[dstSec - 1].raw;
      }
    }
    setN(&(*dstBuf)[(u32)dstOff], (u64)a, w, false);
    reloc(dstSec, dstOff, fn ? funcSym[r.sym] : dataSym(r.sym), w64 ? REL_ADDR64 : REL_DIR32);
  }
  auto routeWeakFn = [&](u64 off, u32& outSec, u64& outOff) -> bool {
    if (!weakFnSpans.n)
      return false;
    u32 lo = (u32)(std::lower_bound(weakFnSpans.p, weakFnSpans.p + weakFnSpans.n, off,
                                    [](const WeakSpan& ws, u64 v) { return ws.end <= v; }) -
                   weakFnSpans.p);
    if (lo < weakFnSpans.n && off >= weakFnSpans[lo].off && off < weakFnSpans[lo].end) {
      outSec = weakFnSpans[lo].sect;
      outOff = off - weakFnSpans[lo].off;
      return true;
    }
    return false;
  };
  auto routeWeakData = [&](u8 kind, u64 off, u32& outSec, u64& outOff) -> bool {
    if (!weakDataSpans.n)
      return false;
    u32 lo = (u32)(std::lower_bound(weakDataSpans.p, weakDataSpans.p + weakDataSpans.n, off,
                                    [&](const WeakSpan& ws, u64 v) {
                                      return ws.kind < kind || (ws.kind == kind && ws.end <= v);
                                    }) -
                   weakDataSpans.p);
    if (lo < weakDataSpans.n && weakDataSpans[lo].kind == kind && off >= weakDataSpans[lo].off &&
        off < weakDataSpans[lo].end) {
      outSec = weakDataSpans[lo].sect;
      outOff = off - weakDataSpans[lo].off;
      return true;
    }
    return false;
  };
  // a backtrace's names: the image's addresses, the frame table's word of it
  for (u32 v : values) {
    u32 tSec = text;
    u64 off = getN(&esyms[v], w, false), remOff = off;
    if (routeWeakFn(off, tSec, remOff))
      setN(&esyms[v], remOff, w, false);
    reloc(esec, v, secs[tSec - 1].sym, w64 ? REL_ADDR64 : REL_DIR32);
  }
  if (esec)
    reloc(sec[Global::RELRO], (u64)o.ehSyms, secs[esec - 1].sym, w64 ? REL_ADDR64 : REL_DIR32);
  // a table entry: where its code begins and ends, its unwind info
  auto entry = [&](u32 s, u32 at) {
    u32 csym = secs[text - 1].sym;
    if (weakFnSpans.n) {
      Vec<u8>& buf = s == psec ? pdata : xdata;
      u32 beg = (u32)getN(&buf[at], 4, false);
      u32 tSec = 0;
      u64 remBeg = 0;
      if (routeWeakFn(beg, tSec, remBeg)) {
        u32 end = (u32)getN(&buf[at + 4], 4, false);
        setN(&buf[at], remBeg, 4, false);
        setN(&buf[at + 4], end - (beg - remBeg), 4, false);
        csym = secs[tSec - 1].sym;
      }
    }
    reloc(s, at, csym, REL_ADDR32NB);
    reloc(s, at + 4, csym, REL_ADDR32NB);
    reloc(s, at + 8, secs[xsec - 1].sym, REL_ADDR32NB);
  };
  for (u32 c : chains)
    entry(xsec, c);
  if (psec) {
    u32 pn = weakFnSpans.n ? mainPdata.n : pdata.n;
    for (u32 at = 0; at < pn; at += PE_FUNCTION) {
      reloc(psec, at, secs[text - 1].sym, REL_ADDR32NB);
      reloc(psec, at + 4, secs[text - 1].sym, REL_ADDR32NB);
      reloc(psec, at + 8, secs[xsec - 1].sym, REL_ADDR32NB);
    }
  }
  for (u32 i = 0; i < weakPdataSecs.n; i++) {
    u32 ps = weakPdataSecs[i];
    if (!ps)
      continue;
    u32 csym = secs[weakPdataText[i] - 1].sym;
    for (u32 at = 0; at < weakPdataBufs[i].n; at += PE_FUNCTION) {
      reloc(ps, at, csym, REL_ADDR32NB);
      reloc(ps, at + 4, csym, REL_ADDR32NB);
      reloc(ps, at + 8, secs[xsec - 1].sym, REL_ADDR32NB);
    }
  }
  // DWARF: an offset in a debug section, the address of code or data
  for (u32 k = 0; k < dbg.n; k++)
    for (const DwarfFix& f : dbg[k].fixes) {
      bool addr = f.target >= DS_COUNT;
      if (addr && f.size != w)
        fatal("internal: a %u-byte address in %s", f.size, dbg[k].name);
      u32 tSec = f.target == DS_TEXT ? text : addr ? sec[f.target - DS_RODATA]
                                                   : dsec[f.target];
      u64 add = (u64)f.addend;
      if (f.target == DS_TEXT)
        routeWeakFn(add, tSec, add);
      else if (addr)
        routeWeakData((u8)(f.target - DS_RODATA), add, tSec, add);
      setN(&dbg[k].data[f.off], add, f.size, false);
      reloc(dsec[k], f.off, secs[tSec - 1].sym, !addr ? REL_SECREL : w64 ? REL_ADDR64
                                                                         : REL_DIR32);
    }

  for (const ObjSect& s : secs)
    if (s.auxOff)
      setN(&syms[s.auxOff + 4], s.nrel > RELOCS_MAX ? RELOCS_MAX : s.nrel, 2, false);

  // the file: header, section headers, each section's bytes and
  // relocations (more than its header counts: their number in a first
  // one), the symbols, the strings
  u32 off = 20 + SECT_HEADER * secs.n;
  put16(img, w64 ? 0x8664 : 0x14C);
  put16(img, secs.n);
  put32(img, 0);
  for (ObjSect& s : secs)
    off += (s.raw ? s.size : 0) + (s.nrel + (s.nrel > RELOCS_MAX)) * RELOC_BYTES;
  put32(img, off);
  put32(img, nsyms);
  put16(img, 0);
  put16(img, 0);
  off = 20 + SECT_HEADER * secs.n;
  for (ObjSect& s : secs) {
    u32 raw = s.raw ? s.size : 0;
    bool many = s.nrel > RELOCS_MAX;
    putSectName(img, strs, s.name);
    u32 w[] = {0, 0, s.size, raw ? off : 0, s.nrel ? off + raw : 0, 0,
               many ? RELOCS_MAX : s.nrel, s.flags | SCN_MANY_RELOCS * many};
    putWords(img, w);
    off += raw + (s.nrel + many) * RELOC_BYTES;
  }
  for (ObjSect& s : secs) {
    if (s.raw && s.size)
      appendBytes(img, s.raw->p, s.size);
    if (s.nrel > RELOCS_MAX) {
      put32(img, s.nrel + 1);
      put32(img, 0);
      put16(img, 0);
    }
    appendBytes(img, s.rel);
  }
  appendCoffSyms(img, syms, strs);
  return writeFile(path, img, false);
}

// an executable or a DLL (shared) at base; fixed: not to be moved
static bool writeImage(const char* path, Obj& o, ObjTarget& T, u64 base, bool debug, bool fixed, bool shared) {
  if (hasTlsData(o))
    fatal("TLS is not supported on PE (%s)", T.name);
  checkDefined(o, T);
  u64 page = T.pageSize;
  bool w64 = T.is64;
  u32 w = w64 ? 8 : 4, optHeader = OPT_HEADER + (w64 ? OPT_WIDE : 0);
  Layout L = layoutAt(o, base + page, page);
  L.iatVA = alignUp(L.bssVA + o.bss, page);
  Vec<u8> idata, ro, esyms, edata, rsrc, moves;
  // the image's address words (RVAs), for the loader to move it
  Vec<u32> sites, values;
  u32 dir = 0, iat = 0;
  if (o.imports.n)
    buildImports(idata, o, (u32)(L.iatVA - base), w, dir, iat);
  // code with absolute addresses: i386's are moved, x86-64's 32-bit ones
  // cannot be
  for (const Reloc& r : o.relocs) {
    i64 a = 0;
    u16 type = T.coffReloc(r, a);
    if (!w64 && type == REL_DIR32)
      sites.push((u32)(L.textVA - base) + r.off);
    else if (w64 && type == REL_ADDR32) {
      if (shared)
        fatal("%s: code with a 32-bit absolute address cannot be in a DLL", T.name);
      fixed = true;
    }
  }
  link(o, T, L);
  for (const DataReloc& r : o.dataRelocs)
    if (r.skind != RS_DATA || o.dataSec[r.sym] != Global::NONE)
      sites.push((u32)((r.sect == Global::RELRO ? L.relroVA : L.dataVA) - base + r.off));
  // a program with a frame table: its word of the symbols' image
  u64 esymVA = alignUp(L.iatVA + idata.n, page);
  if (o.ehSyms >= 0) {
    buildSyms(esyms, o, T, L, &values);
    setN(&o.relro[(u32)o.ehSyms], esymVA, w, false);
    sites.push((u32)(L.relroVA - base + o.ehSyms));
    for (u32 v : values)
      sites.push((u32)(esymVA - base) + v);
  }
  Vec<u8> xdata, pdata;
  u64 xdataVA = alignUp(esymVA + esyms.n, page);
  if (w64)
    buildUnwind(xdata, pdata, o, (u32)(L.textVA - base), (u32)(xdataVA - base));
  u64 pdataVA = alignUp(xdataVA + xdata.n, page), edataVA = alignUp(pdataVA + pdata.n, page);
  if (shared) {
    std::string_view name = path;
    buildExports(edata, o, L, base, (u32)(edataVA - base), svSub(name, name.find_last_of("/\\") + 1));
  }
  // an executable's manifest, or the one given (empty: none); the icon
  Vec<Resource> res;
  Vec<u8> group;
  if (T.peOwnManifest ? !T.peManifest.empty() : !shared)
    res.push(Resource{RES_MANIFEST, shared ? RES_DLL : RES_PROCESS, T.peOwnManifest ? T.peManifest : std::string_view(MANIFEST)});
  if (!T.peIcon.empty())
    iconResources(res, group, T.peIcon);
  u64 rsrcVA = alignUp(edataVA + edata.n, page);
  if (res.n)
    buildResources(rsrc, res, (u32)(rsrcVA - base));
  u64 movesVA = alignUp(rsrcVA + rsrc.n, page);
  if (!fixed)
    buildBaseRelocs(moves, sites, w64 ? BASED_DIR64 : BASED_HIGHLOW);
  Vec<DebugSection> dbg;
  if (debug)
    buildDwarf(o, T, L, dbg);

  // the read-only data with its relocated part as one section
  mergeRodata(o, ro, L.relroVA - L.roVA);
  Vec<Sect> secs;
  u64 end = 0;
  u32 idataFlags = SCN_DATA | SCN_READ | (T.osVersion < 0x0500 ? (u32)SCN_WRITE : 0u);
  addPeCoreSections(secs, o, L, ro, idata, idataFlags, esyms, esymVA, xdata, xdataVA, pdata, pdataVA, edata, edataVA, rsrc, rsrcVA,
                    moves, movesVA, dbg, page, end);
  if ((end - base) >> 32 || (!w64 && end >> 32))
    fatal("image of %llu bytes at 0x%llx: a PE image has 32-bit offsets, PE32 32-bit addresses", (unsigned long long)(end - base),
          (unsigned long long)base);

  // the file: headers, each section's bytes, the string table of the
  // names of more than eight characters
  u32 hdr = (u32)alignUp(DOS_PE_FILE + optHeader + SECT_HEADER * secs.n, FILE_ALIGN), off = hdr, codeBytes = 0, dataBytes = 0;
  Vec<u32> offs;
  for (const Sect& s : secs) {
    u32 n = (u32)alignUp(s.raw->n, FILE_ALIGN);
    offs.push(n ? off : 0);
    off += n;
    (s.flags & SCN_CODE ? codeBytes : dataBytes) += n;
  }
  // symbols of the functions, section 1's, their names in the string table
  Vec<u8> strs, syms, img;
  u32 nsyms = 0;
  put32(strs, 0);
  auto sym = [&](const char* name, u32 at, u32 cls) {
    putPeSym(syms, strs, nsyms, "", "", name, -1, at, 1, SYM_FUNCTION, cls);
  };
  u32 entry = o.startSize ? (u32)(L.textVA + o.startOff - base) : 0;
  if (o.dllMain >= 0)
    entry = (u32)(L.textVA + o.funcs[(u32)o.dllMain].off - base);
  if (o.startSize)
    sym(T.startSym, o.startOff, SYM_EXTERNAL);
  for (const ObjFunc& f : o.funcs)
    if (f.emitted)
      sym(S(f.name), f.off, f.local ? SYM_STATIC : SYM_EXTERNAL);
  put16(img, 0x5A4D);  // MZ, at 0x3C the offset of the PE header
  padTo(img, 0x3C);
  {
    u32 ch = FILE_EXEC | (fixed ? FILE_FIXED : 0) | (shared ? FILE_DLL : 0) | (w64 ? FILE_LARGE : FILE_32BIT);
    u32 hw[] = {0x40, 0x4550, (w64 ? 0x8664u : 0x14Cu) | (secs.n << 16), 0, off, nsyms,
                optHeader | (ch << 16), w64 ? 0x20Bu : 0x10Bu, codeBytes, dataBytes, 0,
                entry, (u32)(L.textVA - base)};
    putWords(img, hw);
  }
  // PE32 only: the start of the data; then the fields of the word's size
  auto word = [&](u64 v) {
    put32(img, (u32)v);
    if (w64)
      put32(img, (u32)(v >> 32));
  };
  if (!w64)
    put32(img, secs.n > 1 ? secs[1].va - base : 0);
  word(base);
  {
    u32 sub = (T.peGui ? 2u : 3u) |
              ((DLL_NX | (w64 ? 0u : DLL_NO_SEH) | (fixed ? 0u : DLL_MOVABLE | (w64 ? DLL_HIGH_VA : 0u))) << 16);
    // operating system, image and subsystem versions
    u32 ver = T.osVersion >> 8 | (T.osVersion & 255) << 16;
    u32 ow[] = {(u32)page, FILE_ALIGN, ver, 0, ver, 0, (u32)(end - base), hdr, 0, sub};
    putWords(img, ow);
  }
  // the stack's and the heap's reserved and committed bytes
  word(STACK);
  word(page);
  word(1 << 20);
  word(page);
  {
    u32 dw[] = {0, DIRS};
    putWords(img, dw);
  }
  // the data directories, address and size: the import directory and
  // the address table
  u32 dirs[DIRS][2] = {};
  if (idata.n) {
    dirs[DIR_IMPORT][0] = (u32)(L.iatVA - base) + dir;
    dirs[DIR_IMPORT][1] = idata.n - dir;
    dirs[DIR_IAT][0] = (u32)(L.iatVA - base);
    dirs[DIR_IAT][1] = iat;
  }
  if (pdata.n) {
    dirs[DIR_EXCEPTION][0] = (u32)(pdataVA - base);
    dirs[DIR_EXCEPTION][1] = pdata.n;
  }
  if (edata.n) {
    dirs[DIR_EXPORT][0] = (u32)(edataVA - base);
    dirs[DIR_EXPORT][1] = edata.n;
  }
  if (rsrc.n) {
    dirs[DIR_RESOURCE][0] = (u32)(rsrcVA - base);
    dirs[DIR_RESOURCE][1] = rsrc.n;
  }
  if (moves.n) {
    dirs[DIR_RELOC][0] = (u32)(movesVA - base);
    dirs[DIR_RELOC][1] = moves.n;
  }
  for (auto& d : dirs) {
    put32(img, d[0]);
    put32(img, d[1]);
  }
  for (u32 k = 0; k < secs.n; k++) {
    const Sect& s = secs[k];
    putSectName(img, strs, s.name);
    u32 sw[] = {(u32)s.vsize, (u32)(s.va - base), (u32)alignUp(s.raw->n, FILE_ALIGN), offs[k], 0, 0, 0, s.flags};
    putWords(img, sw);
  }
  for (u32 k = 0; k < secs.n; k++) {
    padTo(img, offs[k] ? offs[k] : img.n);
    appendBytes(img, *secs[k].raw);
  }
  padTo(img, off);
  appendCoffSyms(img, syms, strs);

  return writeFile(path, img, true);
}

bool writePeExec(const char* path, Obj& o, ObjTarget& T, u64 base, bool debug, bool fixed) {
  return writeImage(path, o, T, base, debug, fixed, false);
}

bool writePeShared(const char* path, Obj& o, ObjTarget& T, bool debug) {
  return writeImage(path, o, T, T.is64 ? DLL_BASE64 : DLL_BASE, debug, false, true);
}
