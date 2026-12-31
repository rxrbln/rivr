// rivr - placement and relocation of compiled code, shared by the static
// executable writer and the JIT
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/obj.h"

// addresses of the code, the read-only data following it (relocated data
// last), the writable data on the next page and the zeroed data after that
// (Harvard targets: the data from roVA in its own address space, its image
// loaded at loadVA after the text)
struct Layout {
  u64 textVA = 0, roVA = 0, relroVA = 0, dataVA = 0, bssVA = 0, loadVA = 0;
  u64 tdataVA = 0, tbssVA = 0, tlsMemsz = 0;
  u64 tlvVA = 0;  // Mach-O: the descriptors of thread-local variables
  u64 iatVA = 0;  // PE: the import address table
};

// maximum alignment of any global in section sec (at least minAl)
inline u64 sectAlign(const Obj& o, u8 sec, u64 minAl = 16) {
  u64 al = minAl;
  if (o.ir)
    for (u32 g = 0; g < o.ir->globals.n; g++)
      if (o.dataSec[g] == sec && o.ir->globals[g].align > al)
        al = o.ir->globals[g].align;
  return al;
}
// the pages of an image whose data may be aligned to more than one
inline u64 imagePage(const Obj& o, u64 page) {
  for (u8 sec : {Global::RODATA, Global::RELRO, Global::DATA, Global::BSS})
    page = sectAlign(o, sec, page);
  return page;
}
// bytes of read-only data, the relocated ones included
inline u64 roBytes(const Obj& o) {
  return o.relro.n ? alignUp(o.rodata.n, sectAlign(o, Global::RELRO)) + o.relro.n : o.rodata.n;
}
inline bool hasTlsData(const Obj& o) {
  if (o.tdata.n || o.tbss)
    return true;
  for (u8 t : o.dataTls)
    if (t)
      return true;
  return false;
}
// The sections of an object next to the usual ones: those of the section
// attribute and, each its own (comdat), of the weak functions and globals
struct OwnSection {
  static constexpr bool relocatable = true;
  Sym name = 0;  // 0: as the usual section of its kind
  u8 kind = 0;   // Global::Sect of its first member, NONE: code
  bool comdat = false, written = false;
  u32 align = 1, number = 0;  // number, va: the object writer's
  u64 size = 0, va = 0;
  Vec<u8> bytes;  // none: zeroed ones
};
// what was at from to end of a usual section is at 'at' of secs[sect]
struct OwnSpan {
  u64 from, end, at;
  u32 sect, idx;
  u8 kind;
};
struct OwnSections {
  Vec<OwnSection> secs;
  Vec<OwnSpan> spans;       // by kind and place
  Vec<u32> funcs, globals;  // 1 + the span of each, 0: in the usual section
  const OwnSpan* find(u8 kind, u64 off) const;
  const OwnSpan* func(u32 i) const { return funcs.n && funcs[i] ? &spans[funcs[i] - 1] : nullptr; }
  const OwnSpan* global(u32 g) const { return globals.n && globals[g] ? &spans[globals[g] - 1] : nullptr; }
};
void ownSections(const Obj& o, bool comdat, OwnSections& own);

// the thread-local image and the zeroed data after the writable data
void layoutTls(const Obj& o, Layout& L, u64 bssAl);
Layout layoutAt(const Obj& o, u64 textVA, u64 page);
Layout harvardLayout(const Obj& o, u64 textVA, u64 dataVA, u32 align);
inline u64 layoutAddr(const Obj& o, const Layout& L, u32 sym) {
  return sym == LS_LOAD ? L.loadVA : sym == LS_DATA ? L.roVA
                                 : sym == LS_BSS    ? L.bssVA
                                 : sym == LS_GP     ? (o.nearGp ? L.dataVA + o.nearOff : L.textVA)
                                                    : L.bssVA + o.bss;
}
inline u64 funcAddr(const Obj& o, const Layout& L, u32 idx) { return L.textVA + o.funcs[idx].off; }
inline u64 sectAddr(const Layout& L, u8 sect) {
  return sect == Global::RODATA ? L.roVA : sect == Global::DATA ? L.dataVA
                                       : sect == Global::RELRO  ? L.relroVA
                                       : sect == Global::TDATA  ? L.tdataVA
                                       : sect == Global::TBSS   ? L.tbssVA
                                       : sect == Global::TLV    ? L.tlvVA
                                                                : L.bssVA;
}
// undefined data are at 0: weak references, and what a loader fills in
inline u64 dataAddr(const Obj& o, const Layout& L, u32 g) {
  return o.dataSec[g] == Global::NONE ? 0 : sectAddr(L, o.dataSec[g]) + o.dataOff[g];
}
// what the code adds to the thread pointer for the thread-local data at va
inline u64 tpOffset(const Obj& o, const TlsAbi& t, u64 va) {
  return va - o.tdataVA + (t.head < 0 ? 0 - alignUp(o.tlsMemsz, o.tlsAlign) : alignUp((u64)t.head, o.tlsAlign) - t.bias);
}
inline u64 symAddr(const Obj& o, const Layout& L, u8 skind, u32 sym) {
  return skind == RS_FUNC ? funcAddr(o, L, sym) : skind == RS_FDESC ? L.relroVA + (u64)o.fdesc[sym]
                                              : skind == RS_LAYOUT  ? layoutAddr(o, L, sym)
                                              : skind == RS_IMPORT  ? L.iatVA + o.iatSlot[sym]
                                              : skind == RS_TEXT    ? L.textVA + sym
                                                                    : dataAddr(o, L, sym);
}
// rejects undefined external RS_FUNC/RS_FDESC/RS_DATA relocations in final images, but weak data
void checkDefined(const Obj& o, const ObjTarget& T);
// resolves all relocations of o for the layout
void link(Obj& o, ObjTarget& T, const Layout& L);
// the dynamic relocation of a PLT stub's word, 0: no imported functions in dynamic ELF
u32 pltRelocType(const ObjTarget& T);
// eager-bound PLT stub size (0 if unsupported) and emitter: jumps indirect through gotSlotVA
u32 pltStubSize(const ObjTarget& T);
bool emitPltStub(Vec<u8>& plt, const ObjTarget& T, u64 pltVA, u64 gotSlotVA);
u32 elfHash(const char* s);
bool writeFile(const char* path, const Vec<u8>& img, bool exec);
void putULEB(Vec<u8>& b, u64 v);
void putSLEB(Vec<u8>& b, i64 v);
void mergeRodata(const Obj& o, Vec<u8>& ro, u64 relroOff);
u32 putSymName(Vec<u8>& tab, const ObjTarget& T, const char* s);

// options for dynamic ELF output: shared objects (-shared), PIE executables (-pie),
// and dynamically linked executables (-l, --dynamic-linker)
struct ElfDynOpts {
  bool pie = false;                          // ET_DYN executable with PT_INTERP and DF_1_PIE
  bool shared = false;                       // ET_DYN shared object
  u64 base = 0;                              // ET_EXEC load address (0 for ET_DYN)
  const char* soname = nullptr;              // DT_SONAME (-shared)
  const char* interp = nullptr;              // PT_INTERP path (nullptr: target default)
  const Vec<const char*>* needed = nullptr;  // DT_NEEDED library names
};

// a linked ELF image: executable with its _start stub, or a symbol file of
// JIT code at its run time addresses
void buildElf(Vec<u8>& img, Obj& o, ObjTarget& T, const Layout& L, bool debug);
// the functions' symbols as a minimal ELF64 image (gABI: header, symbol
// and string table, their section headers), which the unwinder of a program
// in another format reads for a backtrace's names as it reads the JIT's
// (lib/std/unwind.rv; it takes either class, so 32-bit targets have this one
// too); values: where the image holds the addresses (an object's relocations)
void buildSyms(Vec<u8>& out, const Obj& o, const ObjTarget& T, const Layout& L, Vec<u32>* values = nullptr);
// an AmigaOS load file
bool writeHunk(const char* path, Obj& o, ObjTarget& T);
bool writeElfExec(const char* path, Obj& o, ObjTarget& T, u64 base, bool debug);
// the start of a DOS executable (ObjTarget::dos): the loader of the ELF image after it
void dosStub(Vec<u8>& out);
// a relocatable object of unlinked code, with RELA relocations
void buildElfObject(Vec<u8>& img, Obj& o, ObjTarget& T, bool debug);
bool writeElfObject(const char* path, Obj& o, ObjTarget& T, bool debug);
// a dynamic ELF image: shared object, PIE executable, or dynamically linked executable
void buildElfDynamic(Vec<u8>& img, Obj& o, ObjTarget& T, const ElfDynOpts& opt, bool debug);
bool writeElfDynamic(const char* path, Obj& o, ObjTarget& T, const ElfDynOpts& opt, bool debug);
// a shared object of position-independent code (ObjTarget::elfRelative), DT_SONAME soname if not null
void buildElfShared(Vec<u8>& img, Obj& o, ObjTarget& T, const char* soname, bool debug,
                    const Vec<const char*>* needed = nullptr);
bool writeElfShared(const char* path, Obj& o, ObjTarget& T, const char* soname, bool debug,
                    const Vec<const char*>* needed = nullptr);

// Mach-O 64-bit output for macOS (arm64-macos): PIE executable with ad-hoc
// code signature, relocatable object, and shared library (.dylib)
// (undefined symbols are those of the shared libraries needed)
#define MACHO_LIBC "/usr/lib/libSystem.B.dylib"
bool writeMachoExec(const char* path, Obj& o, ObjTarget& T, u64 base, bool debug, const Vec<const char*>& needed);
bool writeMachoObject(const char* path, Obj& o, ObjTarget& T, bool debug);
bool writeMachoShared(const char* path, Obj& o, ObjTarget& T, const char* soname, bool debug, const Vec<const char*>& needed);

// PE32+ or PE32 executable for Windows (x86-64-windows, i386-windows): fixed base, an import
// table of the functions the system calls name
// fixed: at base only (--image-base), else the loader may move the image
bool writePeExec(const char* path, Obj& o, ObjTarget& T, u64 base, bool debug, bool fixed);
// a DLL (-shared): the exported functions and data by name
bool writePeShared(const char* path, Obj& o, ObjTarget& T, bool debug);
// a COFF object of unlinked code for the system linker (link.exe, lld-link)
bool writePeObject(const char* path, Obj& o, ObjTarget& T, bool debug);
// x86-64: the unwind infos at rva and the function table of the code at
// textRva; chains: where the infos hold a table entry of their own (an
// object's relocations)
void buildUnwind(Vec<u8>& infos, Vec<u8>& table, const Obj& o, u32 textRva, u32 rva, Vec<u32>* chains = nullptr);
const u32 PE_FUNCTION = 12;  // bytes of a function table entry (RUNTIME_FUNCTION)
