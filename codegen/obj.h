// rivr - object model, relocations, debug metadata and object target interface
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "ir.h"

static constexpr u32 DBG_PIECES = 2;
enum DbgKind : u8 { DK_NONE,
                    DK_REG,
                    DK_SPILL,
                    DK_CONST,
                    DK_FCONST,
                    DK_SLOTADDR,
                    DK_GLOBAL,
                    DK_FUNC };

// call frame information recorded by finalize for .debug_frame
enum CfiFlag : u8 {
  CFI_DEF = 1u << 0,       // after: CFA = SP + coff
  CFI_SAVE = 1u << 1,      // after: creg saved at CFA + coff
  CFI_RESTORE = 1u << 2,   // after: creg holds its value again
  CFI_REMEMBER = 1u << 3,  // before: the state of the function body, an epilogue starts
  CFI_RESTATE = 1u << 4,   // after: back to the remembered body state
  CFI_WINDOW = 1u << 5,    // after: SPARC save, CFA = creg + its offset, the window saved, RA in coff
  CFI_REG = 1u << 6,       // after: creg in register coff (IA-64: b0 and ar.pfs in stacked registers)
  CFI_CFAREG = 1u << 7,    // after: CFA = creg + coff (a frame pointer)
};

struct CfiEvent {
  u32 off;
  u8 kind;
  u16 reg;
  i32 val;
};

// relocation kinds are target specific, interpreted by ObjTarget::applyReloc
enum SymKind : u8 { SYM_NONE,
                    SYM_BLOCK,
                    SYM_FUNC,
                    SYM_DATA };
// RS_FDESC: the function descriptor of a function (IA-64 function values);
// RS_LAYOUT: an address of the image's layout, LayoutSym (startup code);
// RS_IMPORT: the address word of an imported function (Obj::imports)
// RS_TEXT: an offset in the text (a call stub of compile.cc's islands)
enum RelocSym : u8 { RS_FUNC,
                     RS_DATA,
                     RS_FDESC,
                     RS_LAYOUT,
                     RS_IMPORT,
                     RS_TEXT };
// the load address of the data image in the code memory (Harvard targets),
// the start of the data, of the zeroed data and its end; LS_GP: the gp of
// position-independent code (DT_PLTGOT, ppc64's TOC pointer), the start of the text
enum LayoutSym : u32 { LS_LOAD,
                       LS_DATA,
                       LS_BSS,
                       LS_END,
                       LS_GP };

struct Reloc {
  u32 off;
  u16 kind;
  u8 skind;
  u32 sym;
  i64 addend;
};

// an ELF relocation for a Reloc: the addend adds to the Reloc addend and
// the referenced function or data; atLabel refers to a local label at the
// Reloc offset instead (the low part of a RISC-V PC-relative pair); relax: a
// mark for linkers that shorten code, without a symbol (ObjTarget::linkRelax)
struct ElfReloc {
  u32 off;
  u32 type;
  i64 addend;
  bool atLabel;
  bool relax = false;
  bool named = false;  // use the named symbol even for data defined in this object
};

// A field that relocations of a kind fill, for both linkers: its ELF type and the
// bits of the word that the own linker sets to (relocValue + round) >> shift
enum RelocRowFlag : u8 { RR_HALF = 1,     // ELF counts the 16-bit field's bytes, not the word's
                         RR_LABEL = 2,    // ElfReloc::atLabel
                         RR_RELAX = 4 };  // ElfReloc::relax, for kinds with a bit over the low 8
struct RelocRow {
  u8 kind, at;   // Reloc::kind, bytes after Reloc::off
  u16 elf;       // 0: no ELF relocation of its own
  u32 mask = 0;  // 0: ELF only
  u8 shift = 0;
  u16 round = 0;  // the carry of the signed 16-bit parts below shift
  i8 addend = 0;  // ElfReloc::addend
  u8 flags = 0;
};

// a PC-relative branch or jump within a function, from and to text offsets
struct ElfBranch {
  u32 off, to, type;
};

// debug info: a line table row and a call frame event, at text offsets
struct LineRow {
  u32 off, file, line;
  bool body = false;  // the first instruction behind the prologue
};
// text covered by the code of an inline site (IRFunc::sites, 1-based)
struct SiteRange {
  u32 site, start, end;
};
// a variable location over [start, end): per piece a DbgKind and its register
// (DWARF number), frame base offset, constant or global index
struct VarRange {
  u32 var, start, end;
  u8 pieces;
  u8 kind[DBG_PIECES];
  u32 reg[DBG_PIECES];
  i64 val[DBG_PIECES];
};

struct EhSite {
  static const u32 TERM = ~0u;  // lp: an exception ends the program
  u32 start, len, lp, action;
};

struct ObjFunc {
  static constexpr bool relocatable = true;
  static constexpr bool zeroInit = true;
  Sym name = 0;
  Sym section = 0;
  u32 off = 0, size = 0;
  u32 align = 0;  // the placing of its loops relies on its offset modulo this, 0: unknown
  bool emitted = false;
  bool local = false;  // not exported from an object, like built-in helpers
  bool weak = false;   // STB_WEAK linkage
  Sym alias = 0;       // Func::alias
  u8 other = 0;        // ELF st_other bits beyond the visibility (ELFv2: the local entry point)
  u32 line = 0, file = 0;
  Vec<CfiEvent> cfi;
  Vec<VarRange> vars;
  Vec<SiteRange> sites;
  Vec<i64> slotFb;  // frame base offset of each stack slot
  Vec<EhSite> ehSites;
  Vec<i32> ehTypes;
  Vec<Pair<i32, i32>> ehActions;
};

// an address word in a data section (Global::Sect) at off
struct DataReloc {
  u8 sect;
  u64 off;
  u8 skind;
  u32 sym;
  i64 addend;
};

const u32 SECT_ALIGN = 16;  // of the zeroed data after the writable data

struct SafepointLoc {
  u8 kind;  // 0: physical register (reg), 1: stack slot (slotOff relative to SP)
  u8 reg;
  i32 slotOff;
};
struct SafepointEntry {
  u32 off;     // offset in Obj::text
  u32 id;      // user safepoint/deopt ID
  u32 locOff;  // start index in Obj::safepointLocs
  u32 locCnt;  // count in Obj::safepointLocs
};

struct PatchSite {
  u32 codeOff;  // byte offset in Obj::text of patchable branch (E9 rel32 / b imm26)
  u32 tag;      // user-defined tag from Op::PatchJmp aux
};

struct TrapSite {
  u32 faultOff;    // byte offset in Obj::text of faulting load/store instruction
  u32 handlerOff;  // byte offset in Obj::text of trap handler block
};

struct Obj {
  Vec<u8> text;
  Vec<u32> literalWords;  // offsets of inline data words for ELF mapping symbols
  Vec<Reloc> relocs;
  // compile.cc's branch islands: the calls waiting for a stub (indices of
  // relocs) and the relocations looked at
  Vec<u32> farWait;
  u32 farSeen = 0;
  Vec<DataReloc> dataRelocs;
  Vec<ObjFunc> funcs;
  // the imported functions (IRModule::imports, for PE also the start code's),
  // the offset of each one's word in the import address table (ppc-macos:
  // after them that of the words libSystem.dylib looks up, programWords)
  Vec<Sym> imports;
  Vec<u32> iatSlot;
  // i386: the bytes of arguments each one's calls pass, -1 no call, -2 not all the same
  Vec<i32> importArgs;
  u32 startOff = 0, startSize = 0, textAlign = 64;
  // PE: the start code's call frame
  Vec<CfiEvent> startCfi;
  Vec<u8> rodata, data;  // read-only and writable data
  Vec<u8> relro;         // read-only data with addresses, after rodata
  Vec<u8> tdata;         // initialized thread-local data (.tdata)
  Vec<u32> tlvs;         // Mach-O: by descriptor (Global::TLV) the data its variable starts with
  u64 bss = 0;           // zeroed bytes after the writable data
  u64 tbss = 0;          // zeroed thread-local bytes (.tbss)
  u32 tlsAlign = 1;      // max alignment of TLS globals
  // a shared object's hooks: the globals with their addresses
  i32 initArray = -1, finiArray = -1;
  i32 dllMain = -1;  // PE: the function a DLL is entered at
  i32 initFn = -1;   // Global::INITS
  // per global: Global::Sect, offset in that section, size, exported
  Vec<u8> dataSec;
  Vec<u64> dataOff, dataSize;
  Vec<u8> dataExport;
  Vec<u8> dataHidden;  // STV_HIDDEN
  Vec<u8> dataTls;
  Vec<Sym> dataName;
  Vec<Sym> dataSection;
  Vec<LineRow> lines;
  Vec<SafepointEntry> safepoints;
  Vec<SafepointLoc> safepointLocs;
  Vec<PatchSite> patchSites;
  Vec<TrapSite> trapTable;
  Vec<i64> fdesc;                 // per function: its descriptor in relro, -1 none
  bool importWords = false;       // IRModule::dynamic: words of imported functions' addresses hold these, not the PLT stubs'
  i32 got = -1;                   // ObjTarget::mipsDynamic: the global of the GOT's reserved words, its entries after
  u32 usedAlign = 4;              // the largest alignment the code placed relies on
  u8 padByte = 0;                 // padding byte between functions (Emitter::padByte)
  bool shrinks = false;           // the linker may shorten the text so far (ObjTarget::linkRelax)
  bool nearGp = false;            // gp points into the writable data, nearOff bytes from its start
  u64 nearOff = 0, gpVA = 0;      // gpVA: its address once linked
  u64 tdataVA = 0, tlsMemsz = 0;  // linked TLS image base and total memory size
  i64 ehSyms = -1;                // relro offset of the frame table's word of the symbols' image, -1 none
  bool emitEhFrame = false;       // emit standard ELF .eh_frame section in object files (C++ exceptions)
  const IRModule* ir = nullptr;   // debug descriptions
  // ELF objects: a section for each function, for each datum
  bool funcSections = false, dataSections = false;
};

enum ElfMachine : u16 {
  EM_SPARC = 2,
  EM_386 = 3,
  EM_68K = 4,
  EM_MIPS = 8,
  EM_PARISC = 15,
  EM_SPARC32PLUS = 18,
  EM_PPC = 20,
  EM_PPC64 = 21,
  EM_ARM = 40,
  EM_SH = 42,
  EM_SPARCV9 = 43,
  EM_IA_64 = 50,
  EM_X86_64 = 62,
  EM_AARCH64 = 183,
  EM_RISCV = 243,
  EM_BPF = 247,
  EM_ALPHA = 0x9026,
};

// Object-format, relocation, DWARF and linking view of a target (inherited by Target).
// Thread-local variables of ELF at offsets from a thread pointer (each psABI):
// the image of a program behind head bytes of the thread's block or, for -1, before
// its end, the pointer bias bytes behind the block's start or at that end
struct TlsAbi {
  bool any() const { return set || get; }
  // whether programs without a C library set it up; otherwise it is for objects only (krnl)
  bool start() const { return mmap || !set; }
  // the statement that sets the thread pointer to tp and mmap's number (0: none) and flags, for that
  // setup (preludeTls)
  const char* set = nullptr;
  u32 mmap = 0;
  i8 head = 0;
  u32 bias = 0, flags = 34;
  // where a function reads it once (a system call, a trap, a loop over blocks): the statement for that;
  // without set the module's block, whose number is at index (Windows)
  const char* get = nullptr;
};

struct ObjTarget {
  const char* name = "";
  u16 elfMachine = 0;
  u32 elfFlags = 0;
  Vec<u8> riscvAttributes;  // .riscv.attributes of objects
  Vec<char> riscvArch;      // the extensions with their versions, as rv32i2p1_m2p0
  u64 pageSize = 4096;
  bool bigEndian = false;
  // --- identity and ABI ---
  bool is64 = true;     // general registers of 64 bits; pointers and ELF class too without ptr32
  bool word16 = false;  // words and pointers of 16 bits (AVR), in an ELF32
  // pointers of 32 bits in 64-bit registers (ILP32), in an ELF32; a register
  // holds them zero extended, with ptrSigned sign extended (as MIPS n32)
  bool ptr32 = false, ptrSigned = false;
  // the width of a register (spills, frames, argument words) and of an address in memory
  u32 wordBits() const { return word16 ? 16 : is64 ? 64
                                                   : 32; }
  u32 ptrBits() const { return ptr32 ? 32 : wordBits(); }
  bool elf64() const { return is64 && !ptr32; }
  // --- DWARF call frame ---
  // DWARF call frame description: stack pointer and return address columns,
  // CFA = SP + cfaEntry at entry; x86 keeps the return address at CFA - 8
  u32 dwarfSP = 0, dwarfRA = 0;
  i32 cfaEntry = 0;
  bool raOnStack = false;
  // the stack grows upward (PA-RISC): the prologue adds the frame to SP
  bool stackUp = false;
  // --- ELF, relocations and linking ---
  u64 baseAddr = 0x10000;
  // where the image loads, for absolute address forms: the executable's
  // base, objects at the system linker's (baseAddr), the JIT anywhere (~0)
  u64 loadAddr = ~0ull;
  u32 elfAbs32 = 0, elfAbsWord = 0;  // data relocations of debug sections
  u32 elfTlsWord = 0;                // of a thread-local variable: its offset in the block (0: none for debug sections)
  i64 elfTlsBias = 0;                // that the relocation takes from it
  const char* codeMap = nullptr;     // a mapping symbol at the text start (ARM: $a, AAELF 5.5.5)
  // Reloc kinds (bits) that static programs keep, with the data's address words, for a loader that moves them
  // (krnl without address translation); 0: none
  u32 keepRelocs = 0;
  bool elfRel = false;       // objects carry REL relocations, the addends in the fields (i386, ARM)
  bool relaInField = false;  // RELA ones too, zero in the entries (SH)
  // a relocation of type at p with the addend there: its addend into the field (default: the size bytes)
  virtual void relAddend(u32 type, u8* p, i64 addend, u32 size) { setN(p, (u64)addend, size, bigEndian); }
  // function values are descriptors (entry, gp), in data by elfFptrWord
  bool funcDesc = false;
  bool regStack = false;  // registers to flush for an unwinder (IA-64 stack, SPARC windows): register_stack()
  bool framePtr = false;  // CFAs may be based on a frame pointer (RISC-V s0 below vector spills): frame_pointer()
  u32 elfFptrWord = 0;
  u32 fdescEntry = 0;  // offset of (entry, gp) in a descriptor (PA-RISC 64-bit: 16)
  u8 elfOsabi = 0;     // EI_OSABI (PA-RISC: ELFOSABI_GNU, which BFD needs to tell Linux from HP-UX)
  // shared objects: R_*_RELATIVE, 0 where the code is not position
  // independent yet; pic asks for position-independent code where the
  // target's is not always (i386)
  u32 elfRelative = 0;
  bool pic = false;
  bool fixedLow = false;  // the code runs where it is linked, at addresses of 31 bits
  bool dynRel = false;    // shared objects carry REL relocations (ARM; i386 by elfRel)
  u32 elfDynWord = 0;     // their symbolic word relocation where it is not elfAbsWord
  u8 hashEnt = 4;         // DT_HASH entry bytes (Alpha: 8, as BFD and glibc)
  bool dynGp = false;     // DT_PLTGOT: the gp (LS_GP) of descriptors the loader makes (IA-64, PA-RISC)
  // relocations by the load address are elfRelative against a local section
  // symbol of the text (hppa64: BFD's __text_seg), not without a symbol
  bool relSegSym = false;
  bool picObjects = true;  // --pic objects (-c) can express the PIC code (IA-64's descriptors cannot yet)
  bool object = false;     // the output is a relocatable object (-c)
  TlsAbi tls;              // thread-local storage of ELF (set null: none)
  bool macho = false;      // Mach-O output and Darwin ABI/syscalls (macOS)
  bool pe = false;         // PE output, system calls are calls of imported DLL functions (Windows)
  bool libCalls = false;   // system calls by name call functions of shared libraries (macOS; pe: always)
  bool hunk = false;       // an AmigaOS load file, moved by its loader (m68k-amigaos)
  bool dos = false;        // a DOS loader before the ELF image, main's result to int 21h (i386-dos)
  // the oldest system the program runs on (major << 8 | minor) and the oldest that --os-version takes; 0: no versions
  u16 osVersion = 0, minOsVersion = 0;
  bool peGui = false;  // a windowed program: Windows gives it no console (-mwindows)
  // Windows: the image's manifest in place of the default (--win-manifest; empty: none), an icon file's bytes (--win-icon)
  bool peOwnManifest = false;
  std::string_view peManifest, peIcon;
  const char* gpSym = nullptr;  // objects: the linker's symbol of LS_GP (ppc64: .TOC.)
  // the MIPS dynamic ABI: a GOT (Obj::got) of two reserved words and one
  // global entry per exported data symbol, which the loader fills, DT_MIPS_*
  // entries, no DT_RELCOUNT (glibc ignores MIPS relative relocations by it)
  bool mipsDynamic = false;
  u32 elfFlagsShared = 0;           // e_flags of shared objects beyond elfFlags (MIPS: PIC, CPIC)
  const char* startSym = "_start";  // the entry point symbol (objects: weak)
  const char* symPrefix = "";       // before the names of functions, data and the entry (GNU C's for bfin-elf: _)
  u32 maxAlign = 0;                 // the C ABI's largest scalar alignment (m68k 2), 0: their size
  // Harvard targets: the data runs at this address, its image loads into
  // the code memory after the text (0: one address space)
  u64 dataVA = 0;
  u64 codeMem = 0, dataMem = 0;  // the device's bytes for each, 0: no limit

  virtual ~ObjTarget() {}
  // the backend's fields of relocations; a target without overrides both
  const RelocRow* relocs = nullptr;
  u32 nRelocs = 0;
  template <u32 N>
  void setRelocs(const RelocRow (&rows)[N]) {
    relocs = rows;
    nRelocs = N;
  }
  // what the fields of r at P with the target S are cut from, range checked
  virtual u64 relocValue(const Obj& o, const Reloc& r, u64 P, u64 S) { return S; }
  virtual void applyReloc(Obj& o, const Reloc& r, u64 P, u64 S);
  // A direct call reaches callReach bytes either way (0: any distance).
  // nearCall: r is such a call; emitCallStub: code at the text's end that
  // jumps to function f over any distance, without touching the call's
  // registers (the islands of compile.cc)
  u32 callReach = 0;
  virtual bool nearCall(const Reloc& r) const { return false; }
  virtual void emitCallStub(Obj& o, u32 f) {}
  // ELF relocations of r in a relocatable object, see ElfReloc
  virtual void elfRelocs(const Reloc& r, Vec<ElfReloc>& out);
  // the linker shortens accesses of data and moves the code after them
  // (RISC-V): marked by elfRelocs, with relocations for the branches over
  // them; globals of at most smallData bytes go to .sdata and .sbss
  bool linkRelax = false;
  u32 smallData = 0;
  // executables: the bytes around gp one instruction reaches, for the small
  // globals of the program (0: none)
  u32 gpWindow = 0;
  // the instruction that ends the program with a signal: trapBytes of the
  // word trap, repeated (0: none, an endless loop)
  u32 trap = 0, trapBytes = 0;
  virtual void elfBranches(const Obj& o, u32 start, u32 end, Vec<ElfBranch>& out) {}
  // the COFF relocation type of r in an object; its field holds the addend
  // (changed here by what the type implies)
  virtual u16 coffReloc(const Reloc& r, i64& addend) { return 0; }
  // r_info of a relocation to symbol sym (MIPS64 little endian differs)
  virtual u64 elfRelInfo(u32 sym, u32 type) { return elf64() ? (u64)sym << 32 | type : sym << 8 | (type & 0xff); }
  // an address word in data of address S (AVR: functions as word addresses)
  virtual u64 addrWord(u64 S, u8 skind) { return S; }
  virtual u32 dwarfReg(u32 r) = 0;
};

void putWords(Vec<u8>& buf, const u32* w, u32 n, bool be = false);
template <u32 N>
inline void putWords(Vec<u8>& buf, const u32 (&w)[N], bool be = false) {
  putWords(buf, w, N, be);
}
