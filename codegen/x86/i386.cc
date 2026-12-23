// rivr - i386 target: the x86 backend in 32-bit mode, System V i386 ABI
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "x86.h"

namespace x86 {

// The i486 baseline: bswap, xadd, cmpxchg, no cmov. Seven registers: two of
// them (esi, edi) are the allocator's spill scratch registers, five are
// allocated, eax-ebx first (they have byte forms). x87 floats in FP0-FP6,
// FP5 and FP6 the scratch ones.
void X86::init32() {
  m32 = true;
  name = krnl ? "i386-krnl" : "i386";
  is64 = false;
  dwarfSP = 4;
  dwarfRA = 8;
  cfaEntry = 4;
  elfMachine = 3;  // EM_386
  // the x87 converts 64-bit integers (fild, fistp m64) on every level
  // without a vector unit: lanes in integer words
  wordLanes = 5;
  fences = FENCES_TSO;
  features = FT_UITOF | FT_UFTOI | FT_ATOMIC | FT_ATOMIC_NARROW | FT_MUL | FT_DIV | FT_REM | FT_ROT32 | FT_BSWAP | FT_MISALIGNED | FT_FSQRT | FT_FDIV | FT_INDEXED | FT_CARRY |
             FT_CLZ | FT_CLZNZ | FT_FCVT64 | FT_UADDSAT | FT_MULHS | FT_REP_MEM;
  cc = CC_I386;
  elfAbs32 = elfAbsWord = 1;  // R_386_32
  elfRel = true;              // the psABI's REL relocations, GNU ld needs them
  baseAddr = krnl ? 0x10000000u : 0x8048000u;
  // i386 psABI: doubles and long longs 4-byte aligned; Microsoft's compiler: 8
  maxAlign = pe ? 0 : 4;
  excessFloat = true;

  static const u8 order[] = {RCX, RDX, RAX, RBX, RBP};
  initRegs(RC_INT, order, countof(order), 0, RSI, RDI, 3);
  for (u32 r : {RAX, RCX, RDX})
    ri.callerSaved.set(r);
  for (u32 r : {RBX, RSI, RDI, RBP})
    ri.calleeSaved.set(r);
  for (u32 r : {RAX, RCX, RDX, RBX})
    ri.sub[1].set(r);  // byte registers, for setcc and byte stores
  addRange(RC_X87, FP0 + 1, FP0 + 4, true, true, 1);
  addRange(RC_X87, FP0, FP0, true, true, 1);
  addRange(RC_X87, FP0 + 5, FP0 + NFP - 1, false, false, 1);
  setScratch(RC_X87, FP0 + 5, FP0 + 6, 3);
  addRange(RC_FP, XMM0, XMM0 + 5, true, true, 1);
  addRange(RC_FP, XMM0 + 6, XMM0 + 7, false, false, 1);
  setScratch(RC_FP, XMM0 + 6, XMM0 + 7, 3);
  setScratch(RC_VEC, XMM0 + 6, XMM0 + 7, 3);
  addRange(RC_VEC, MM0, MM0 + 7, false, false, 1);
  setRange(ri.allocatable, MM0, MM0 + 7);
}

// cmpxchg8b where CPUID reports it, as the C compilers' code from i586 on
// uses it, else the lock; quadword loads of the x87 are atomic from the
// Pentium on (Intel SDM vol. 3, 8.1.1), without the store of cmpxchg8b
#define I386_CAS64                                                                                           \
  "u8 __rv_cx8 = 0;\n"                                                                                       \
  "fn bool __rv_has_cx8() {\n"                                                                               \
  "    if __rv_cx8 == 0 {\n"                                                                                 \
  "        u32 id = 0, d = 0;\n"                                                                             \
  "        // CPUID exists if EFLAGS.ID toggles: pushf; pushf; xorl $1 << 21, (%esp); popf; pushf;\n"        \
  "        // pop %eax; xor (%esp), %eax; popf\n"                                                            \
  "        asm volatile(0x9c, 0x9c, 0x81, 0x34, 0x24, 0x200000 as u32, 0x9d, 0x9c, 0x58, 0x33,\n"            \
  "            0x04, 0x24, 0x9d : \"eax\"(id) : : \"cc\", \"memory\");\n"                                    \
  "        if (id & 0x200000 != 0)\n"                                                                        \
  "            asm volatile(0x0f, 0xa2 : \"edx\"(d) : \"eax\"(1 as u32) : \"eax\", \"ebx\", \"ecx\");\n"     \
  "        __rv_cx8 = if (d & 0x100 != 0) 1 else 2;\n"                                                       \
  "    }\n"                                                                                                  \
  "    return __rv_cx8 == 1;\n"                                                                              \
  "}\n"                                                                                                      \
  "fn u64 __rv_cas_8(*u64 p, u64 e, u64 d) {\n"                                                              \
  "    if (!__rv_has_cx8())\n"                                                                               \
  "        return __rv_lock_cas_8(p, e, d);\n"                                                               \
  "    u32 lo = 0, hi = 0;\n"                                                                                \
  "    asm volatile(0xf0, 0x0f, 0xc7, 0x0f : \"eax\"(lo), \"edx\"(hi) : \"edi\"(p), \"eax\"(e as u32),\n"    \
  "        \"edx\"((e >> 32) as u32), \"ebx\"(d as u32), \"ecx\"((d >> 32) as u32) : \"cc\", \"memory\");\n" \
  "    return hi as u64 << 32 | lo as u64;\n"                                                                \
  "}\n"                                                                                                      \
  "fn u64 __rv_load_8(*u64 p) {\n"
const char* X86::atomic64() {
  if (krnl)  // no x87 in the kernel
    return I386_CAS64 "    return __rv_cas_8(p, 0, 0);\n}\n";
  return I386_CAS64 "    if (!__rv_has_cx8())\n"
                    "        return __rv_lock_load_8(p);\n"
                    "    u64 v = 0;\n"
                    "    asm volatile(0xdf, 0x2f, 0xdf, 0x3e : : \"edi\"(p), \"esi\"(&v) : \"memory\");\n"
                    "    return v;\n"
                    "}\n";
}

// cmov (P6): word selects and fucomi. The vector units of the CPUs that had
// them, the last one named holding the vectors: MMX (Pentium MMX, 8 bytes
// in mm registers, which alias the x87 stack), 3DNow! (K6-2, MMX with f32
// pairs; 3dnowext: AMD's extensions of the K6-2+, K6-III+ and Athlon,
// without the Athlon's MMX extensions), SSE (Pentium III: f32 scalars in xmm registers, f32 vectors of 16
// bytes; its integer operations work on mm registers only) and SSE2
// (Pentium 4: f64 scalars too, all lane types of 16 bytes as x86-64's
// baseline); SSE3 (Prescott) is SSE2 with fisttp, the x87's truncating
// store to integers; SSSE3 adds pshufb and pabs, SSE4.1 pmulld, pmin/pmax,
// ptest and roundsd/roundss. No 64-bit integer lanes: rivr's words are 32 bits
// here. "all" is SSE4.1 with cmov (and BMI1, BMI2, LZCNT: X86::enableExt).
bool X86::enableExt32(ExtQuery q) {
  bool all = q.name == "all";
  if (q.match("cmov") || all) {
    ext |= EXT_CMOV;
    features |= FT_SELECT | FT_ABS;
    if (!all)
      return true;
  }
  if (q.match("sse3") || all) {
    ext |= EXT_SSE3;
    if (!all)
      return (ext & EXT_SSE2) || enableExt32({"sse2"});
  }
  if (q.match("ssse3") || q.match("sse4.1")) {
    if (!(ext & EXT_SSE2))
      enableExt32({"sse2"});
    ext |= EXT_SSE3 | EXT_SSSE3 | (q.name == "sse4.1" ? (u32)EXT_SSE41 : 0u);
    vec.perm = 16;
    vec.permPart = true;
    vec.permMem = true;
    for (u32 k = 0; k < 3; k++)
      vec.caps[k] |= VC_ABS;
    if (ext & EXT_SSE41) {
      features |= FT_FROUND;
      vec.caps[0] |= VC_SMIN;
      vec.caps[1] |= VC_UMIN;
      vec.caps[2] |= VC_SMIN | VC_UMIN;
    }
    return true;
  }
  bool mm = q.match("mmx") || q.match("3dnow") || q.match("3dnowext"), sse = q.match("sse"), sse2 = q.match("sse2");
  if (!mm && !sse && !sse2 && !all)
    return false;
  for (u32& c : vec.caps)
    c = 0;
  vec.partial = false;
  vec.avg = vec.mulhi16 = false;
  vec.perm = 0;
  vec.permPart = vec.permMem = false;
  vec.cvtBits = 0;
  vec.splatLocal = false;
  features &= ~FT_FROUND;
  if (mm) {
    ext = (ext & ~(u32)(EXT_MMX | EXT_3DNOW | EXT_3DNOWEXT | EXT_SSSE3 | EXT_SSE41)) | (q.name == "mmx" ? EXT_MMX : EXT_3DNOW);
    if (q.name == "3dnowext")
      ext |= EXT_3DNOWEXT;
    vec.bytes = 8;
    vec.regs = 8;
    vec.caps[0] = VC_ADD | VC_LOGIC | VC_USAT;
    vec.caps[1] = VC_INT | VC_MUL | VC_USAT;
    vec.caps[2] = VC_INT;
    vec.caps[4] = q.name == "mmx" ? 0 : (u32)VC_3DNOW;
    vec.cvtBits = q.name == "mmx" ? 0 : CVT_3DNOW;
  } else if (sse) {
    features &= ~FT_MADD;
    ext = (ext & ~(u32)(EXT_MMX | EXT_3DNOW | EXT_3DNOWEXT | EXT_SSSE3 | EXT_SSE41)) | EXT_SSE;
    vec.bytes = 16;
    vec.regs = 8;
    vec.caps[4] = VC_FLOAT | VC_FSQRT | VC_RED;
  } else {
    ext = (ext & ~(u32)(EXT_MMX | EXT_3DNOW | EXT_3DNOWEXT | EXT_SSSE3 | EXT_SSE41)) | EXT_SSE | EXT_SSE2;
    features = (features | FT_FMOVE) & ~(u64)FT_MADD;
    vec.avg = vec.mulhi16 = true;
    vec.bytes = 16;
    vec.regs = 8;
    vec.caps[0] = VC_ADD | VC_LOGIC | VC_CMP | VC_LT | VC_USAT | VC_UMIN | VC_NARROW;
    vec.caps[1] = VC_INT | VC_MUL | VC_CMP | VC_LT | VC_WIDEN | VC_USAT | VC_SMIN | VC_NARROW;
    vec.caps[2] = VC_INT | VC_MUL | VC_CMP | VC_LT | VC_WIDEN | VC_NARROW;
    vec.caps[4] = vec.caps[5] = VC_FLOAT | VC_FSQRT | VC_RED;
    // splats beyond the 8 registers made at each use, as on x86-64
    vec.splatLocal = true;
    if (all) {
      ext |= EXT_SSE3 | EXT_SSSE3 | EXT_SSE41;
      vec.perm = 16;
      vec.permPart = true;
      vec.permMem = true;
      for (u32 k = 0; k < 3; k++)
        vec.caps[k] |= VC_ABS;
      features |= FT_FROUND;
      vec.caps[0] |= VC_SMIN;
      vec.caps[1] |= VC_UMIN;
      vec.caps[2] |= VC_SMIN | VC_UMIN;
    }
  }
  features |= FT_VEC;
  return true;
}

// -mieee: contraction of x87 products as with exact rounding (only there
// does it save a rounding); the extensions are enabled before
bool X86::machineOption(std::string_view name) {
  if (pe && (name == "windows" || name == "console")) {
    peGui = name == "windows";
    return true;
  }
  if (!m32 || (name != "ieee" && name != "no-ieee"))
    return false;
  ieee = name == "ieee";
  excessFloat = !ieee;
  features &= ~FT_MADD;
  if (ieee && !(ext & EXT_SSE))
    features |= FT_MADD;
  return true;
}

u32 X86::poolEntry(IRModule& M, u64 bits, u32 size, u16 top) {
  if (size <= 8)
    return Target::poolEntry(M, bits, size);
  u8 d[sizeof bits + sizeof top];
  for (u32 k = 0; k < sizeof bits; k++)
    d[k] = (u8)(bits >> (8 * k));
  d[sizeof bits] = (u8)top;
  d[sizeof bits + 1] = (u8)(top >> 8);
  return vecPoolEntry(M, d, size);
}

u32 X86::vecPoolEntry(IRModule& M, const u8* d, u32 size) {
  for (u32 g : pool) {
    const Vec<u8>& x = M.globals[g].data;
    bool same = x.n == size;
    for (u32 k = 0; k < size && same; k++)
      same = x.p[k] == d[k];
    if (same)
      return g;
  }
  Global& g = M.globals.add();
  char nm[32];
  snprintf(nm, sizeof nm, ".Lvconst%u", M.globals.n - 1);
  g.name = strtab.intern(nm);
  g.align = 16;
  for (u32 k = 0; k < size; k++)
    g.data.push(d[k]);
  pool.push(M.globals.n - 1);
  return M.globals.n - 1;
}

// call main (argc and argv pushed below 8 bytes of padding: esp stays
// 16-byte aligned at the call), exit(eax) by int 0x80
void X86::emitStart32(Obj& o, u32 mainIdx, u8 mainTy, bool args) {
  o.startOff = o.text.n;
  if (pe) {
    // the loader calls the entry with esp only word aligned and the x87
    // rounding to 53 bits, here to its 64 as elsewhere; argc and argv from
    // the runtime (Target::argsFn), the result to ExitProcess
    put8(o.text, 0x83);
    put8(o.text, 0xE4);
    put8(o.text, 0xF0);  // and esp, -16
    put8(o.text, 0xDB);
    put8(o.text, 0xE3);  // fninit
    if (args) {
      put8(o.text, 0xE8);
      o.relocs.push(Reloc{o.text.n, REL_PC32, RS_FUNC, peArgsFn(o), -4});
      put32(o.text, 0);
      put8(o.text, 0x8D);
      put8(o.text, 0x50);
      put8(o.text, 4);  // lea edx, [eax+4]
      for (int k = 0; k < 3; k++)
        put8(o.text, 0x52);  // push edx
      put8(o.text, 0xFF);
      put8(o.text, 0x30);  // push dword [eax]
    }
    put8(o.text, 0xE8);
    o.relocs.push(Reloc{o.text.n, REL_PC32, RS_FUNC, mainIdx, -4});
    put32(o.text, 0);
    if (mainTy != IT_VOID)
      put8(o.text, 0x50);  // push eax
    else {
      put8(o.text, 0x6A);
      put8(o.text, 0);
    }  // push 0
    put8(o.text, 0xFF);
    put8(o.text, 0x15);
    u32 exit = peExit(o);
    importArgs(o, exit, 4);
    o.relocs.push(Reloc{o.text.n, REL_ABS32, RS_IMPORT, exit, 0});
    put32(o.text, 0);
    put8(o.text, 0xCC);
    o.startSize = o.text.n - o.startOff;
    return;
  }
  if (krnl) {
    // Skip task_init_context's C return address and arg0 to reach the aligned argc/argv frame.
    put8(o.text, 0x83);
    put8(o.text, 0xC4);
    put8(o.text, 8);  // add esp, 8
    if (args) {
      put8(o.text, 0x8D);
      put8(o.text, 0x44);
      put8(o.text, 0x24);
      put8(o.text, 4);  // lea eax, [esp+4]
      for (int k = 0; k < 3; k++)
        put8(o.text, 0x50);  // push eax (argv + alignment)
      put8(o.text, 0xFF);
      put8(o.text, 0x74);
      put8(o.text, 0x24);
      put8(o.text, 12);  // push dword [esp+12] (argc)
    }
    put8(o.text, 0xE8);
    o.relocs.push(Reloc{o.text.n, REL_PC32, RS_FUNC, mainIdx, -4});
    put32(o.text, 0);
    if (mainTy != IT_VOID) {
      put8(o.text, 0x89);
      put8(o.text, 0xC6);  // mov esi, eax
    } else {
      put8(o.text, 0x31);
      put8(o.text, 0xF6);  // xor esi, esi
    }
    static const u8 kKrnlExit32[] = {
        0x83,
        0xE4,
        0xC0,  // and esp, -64
        0x81,
        0xEC,
        0x40,
        0x05,
        0x00,
        0x00,  // sub esp, 0x540 (1344)
        0x89,
        0xE7,  // mov edi, esp
        0x31,
        0xC0,  // xor eax, eax
        0xB9,
        0x50,
        0x01,
        0x00,
        0x00,  // mov ecx, 336 (dwords)
        0xFC,
        0xF3,
        0xAB,  // cld; rep stosd
        0xC7,
        0x44,
        0x24,
        0x04,
        0x01,
        0x00,
        0x00,
        0x00,  // mov dword [esp+4], 1
        0xC7,
        0x44,
        0x24,
        0x10,
        0x10,
        0x00,
        0x00,
        0x00,  // mov dword [esp+16], 16
        0xC7,
        0x44,
        0x24,
        0x14,
        0x0F,
        0x00,
        0x00,
        0x00,  // mov dword [esp+20], 15
        0xC6,
        0x44,
        0x24,
        0x40,
        0x05,  // mov byte  [esp+64], 5 (kExit)
        0x89,
        0x74,
        0x24,
        0x5C,  // mov dword [esp+92], esi (op_flags)
        0x89,
        0xE3,  // mov ebx, esp (ring)
        0x31,
        0xC9,  // xor ecx, ecx (flags=0)
        0xB8,
        0x01,
        0x00,
        0x00,
        0x00,  // mov eax, 1 (kRingEnter)
        0xCD,
        0x80,  // int 0x80
        0xEB,
        0xFE,  // jmp $
    };
    for (u8 b : kKrnlExit32)
      put8(o.text, b);
    o.startSize = o.text.n - o.startOff;
    return;
  }
  if (args) {
    put8(o.text, 0x8D);
    put8(o.text, 0x44);
    put8(o.text, 0x24);
    put8(o.text, 4);  // lea eax, [esp+4]
    for (int k = 0; k < 3; k++)
      put8(o.text, 0x50);  // push eax
    put8(o.text, 0xFF);
    put8(o.text, 0x74);
    put8(o.text, 0x24);
    put8(o.text, 12);  // push dword [esp+12]
  }
  put8(o.text, 0xE8);
  o.relocs.push(Reloc{o.text.n, REL_PC32, RS_FUNC, mainIdx, -4});
  put32(o.text, 0);
  if (mainTy != IT_VOID) {
    put8(o.text, 0x89);
    put8(o.text, 0xC3);
  }  // mov ebx, eax
  else {
    put8(o.text, 0x31);
    put8(o.text, 0xDB);
  }  // xor ebx, ebx
  put8(o.text, 0xB8);
  put32(o.text, 1);  // mov eax, exit
  put8(o.text, 0xCD);
  put8(o.text, 0x80);
  o.startSize = o.text.n - o.startOff;
}

// The PC thunk of register r, a function after the module's (i386 psABI;
// GCC's names), local to the output: rivr's objects have no COMDAT groups
static Sym thunkName(u32 r) {
  static const char* const regs[] = {"ax", "cx", "dx", "bx", "sp", "bp", "si", "di"};
  char nm[32];
  snprintf(nm, sizeof nm, "__x86.get_pc_thunk.%s", regs[r]);
  return strtab.intern(nm);
}

u32 X86::pcThunk(Obj& o, u32 r) {
  Sym s = thunkName(r);
  for (u32 i = o.ir->funcs.n; i < o.funcs.n; i++)
    if (o.funcs[i].name == s)
      return i;
  ObjFunc& t = o.funcs.add();
  t.name = s;
  t.local = true;
  return o.funcs.n - 1;
}

// the thunks the code calls: mov r, [esp]; ret
void X86::finishText(Obj& o) {
  for (u32 i = o.ir->funcs.n; i < o.funcs.n; i++) {
    ObjFunc& t = o.funcs[i];
    u32 r = 0;
    while (thunkName(r) != t.name)
      r++;
    while (o.text.n % 16)
      o.text.push(0xCC);
    t.off = o.text.n;
    // no source line
    if (o.lines.n)
      o.lines.push(LineRow{t.off, 0, 0});
    for (u32 c : {0x8Bu, 0x04u | r << 3, 0x24u, 0xC3u})
      o.text.push((u8)c);
    t.size = o.text.n - t.off;
    t.emitted = true;
  }
}

}  // namespace x86

Target* targetI386() { return new x86::X86(true, false, false); }
Target* targetI386Krnl() { return new x86::X86(true, false, true); }
Target* targetI386Windows() { return new x86::X86(true, false, false, true); }
