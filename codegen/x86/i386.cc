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
  // set_thread_area of a free entry, a segment of all pages, its selector to gs
  if (!pe && !dos)
    tls = {R"RIVR([4]u32 seg = [0xffffffff, tp as u32, 0xfffff, 0x51];
syscall(243, &seg);
asm volatile(0x8e, 0xe8 : : "eax"(seg[0] * 8 + 3));)RIVR",
           krnl ? 0u : 192u, -1};
  if (pe)
    tls.get = "asm(0x64, 0xa1, 0x2c, 0, 0, 0 : \"eax\"(tp));\ntp = (tp as *usize)[*index];";  // mov eax, fs:[0x2c]
  is64 = false;
  dwarfSP = 4;
  dwarfRA = 8;
  cfaEntry = 4;
  elfMachine = 3;  // EM_386
  // the x87 converts 64-bit integers (fild, fistp m64) on every level
  // without a vector unit: lanes in integer words
  wordLanes = 5;
  fences = FENCES_TSO;
  features = FT_UITOF | FT_UFTOI | FT_ATOMIC | FT_ATOMIC_NARROW | FT_MUL | FT_DIV | FT_REM | FT_ROT32 | FT_BSWAP | FT_MISALIGNED | FT_FSQRT | FT_FDIV | FT_INDEXED | FT_CARRY | FT_CARRY_SIGN |
             FT_CLZ | FT_CLZNZ | FT_CTZ | FT_FCVT64 | FT_UADDSAT | FT_MULHS | FT_REP_MEM;
  cc = CC_I386;
  elfAbs32 = elfAbsWord = 1;  // R_386_32
  elfTlsWord = 32;            // R_386_TLS_LDO_32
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
// ptest and roundsd/roundss, SSE4.2 crc32 and popcnt. No 64-bit integer lanes: rivr's words are 32 bits
// here. "all" is SSE4.2 with cmov (and BMI1, BMI2, LZCNT: X86::enableExt).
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
  // the levels beyond SSE2, which another unit replaces
  const u32 units = EXT_MMX | EXT_3DNOW | EXT_3DNOWEXT | EXT_SSSE3 | EXT_SSE41 | EXT_SSE42;
  if (q.match("ssse3") || q.match("sse4.1") || q.match("sse4.2")) {
    if (!(ext & EXT_SSE2))
      enableExt32({"sse2"});
    ext |= EXT_SSE3 | EXT_SSSE3 | (q.name != "ssse3" ? (u32)EXT_SSE41 : 0u) | (q.name == "sse4.2" ? EXT_SSE42 : 0u);
    if (ext & EXT_SSE42)
      features |= FT_CRC32C;
    vec.mulhrs = VecUnit::WRAPS;
    vec.perm = 16;
    vec.permPart = true;
    vec.permMem = true;
    for (u32 k = 0; k < 3; k++)
      vec.caps[k] |= VC_ABS;
    if (ext & EXT_SSE41) {
      vec.widen = false;
      vec.mulhs = 2 | 4;
      features |= FT_FROUND | FT_FSELECT;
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
  vec.avg = vec.dotw = vec.widen = false;
  vec.mulhi = vec.mulhs = vec.zip[0] = vec.zip[1] = 0;
  vec.mulhrs = VecUnit::NO_ROUND;
  vec.perm = 0;
  vec.permPart = vec.permMem = false;
  vec.cvtBits = 0;
  vec.packSat = vec.casts = vec.halves = sse2 || all;
  vec.splatLocal = false;
  features &= ~(FT_FROUND | FT_FSELECT | FT_CRC32C);
  if (mm) {
    ext = (ext & ~units) | (q.name == "mmx" ? EXT_MMX : EXT_3DNOW);
    if (q.name == "3dnowext")
      ext |= EXT_3DNOWEXT;
    vec.bytes = 8;
    vec.regs = 8;
    vec.mulhs = 2;
    vec.caps[0] = VC_ADD | VC_LOGIC | VC_USAT;
    vec.caps[1] = VC_INT | VC_MUL | VC_USAT;
    vec.caps[2] = VC_INT;
    vec.caps[4] = q.name == "mmx" ? 0 : (u32)VC_3DNOW;
    vec.cvtBits = q.name == "mmx" ? 0 : CVT_3DNOW;
  } else if (sse) {
    features &= ~FT_MADD;
    ext = (ext & ~units) | EXT_SSE;
    vec.bytes = 16;
    vec.regs = 8;
    vec.caps[4] = VC_FLOAT | VC_FSQRT | VC_RED;
  } else {
    ext = (ext & ~units) | EXT_SSE | EXT_SSE2;
    features = (features | FT_FMOVE | FT_FMINMAX) & ~(u64)FT_MADD;
    fminmaxModes = 1u << FMM_ORD;
    excessFloat = false;
    vec.avg = vec.dotw = vec.widen = true;
    vec.mulhi = 2 | 4;
    vec.zip[0] = 1 | 2 | 4 | 8;
    vec.zip[1] = 4 | 8;
    vec.mulhs = 2;
    vec.bytes = 16;
    vec.regs = 8;
    vec.caps[0] = VC_ADD | VC_LOGIC | VC_CMP | VC_LT | VC_USAT | VC_UMIN | VC_NARROW;
    vec.caps[1] = VC_INT | VC_MUL | VC_CMP | VC_LT | VC_WIDEN | VC_USAT | VC_SMIN | VC_NARROW;
    vec.caps[2] = VC_INT | VC_MUL | VC_CMP | VC_LT | VC_WIDEN | VC_NARROW | VC_DOTB;
    vec.caps[4] = vec.caps[5] = VC_FLOAT | VC_FSQRT | VC_RED;
    vec.caps[4] |= VC_FTOI | VC_CVT;
    // splats beyond the 8 registers made at each use, as on x86-64
    vec.splatLocal = true;
    if (all) {
      ext |= EXT_SSE3 | EXT_SSSE3 | EXT_SSE41 | EXT_SSE42;
      vec.mulhs = 2 | 4;
      vec.mulhrs = VecUnit::WRAPS;
      vec.widen = false;
      vec.perm = 16;
      vec.permPart = true;
      vec.permMem = true;
      for (u32 k = 0; k < 3; k++)
        vec.caps[k] |= VC_ABS;
      features |= FT_FROUND | FT_FSELECT | FT_CRC32C;
      vec.caps[0] |= VC_SMIN;
      vec.caps[1] |= VC_UMIN;
      vec.caps[2] |= VC_SMIN | VC_UMIN;
    }
  }
  if (!(ext & EXT_SSE2)) {
    features &= ~FT_FMINMAX;
    excessFloat = !ieee;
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
  if (!m32) {
    if (name == "no-red-zone")
      noRedZone = true;
    else if (name == "no-stack-arg-probe" && pe)
      noStackProbe = true;
    else if (name == "tls-local-exec" && !pe && !macho)
      localExecTLS = true;
    else if (name == "no-mmx")
      ext &= ~(EXT_MMX | EXT_3DNOW | EXT_3DNOWEXT);
    else if (name == "no-sse" || name == "no-sse2" || name == "soft-float" || name == "general-regs-only") {
      // The x86-64 vector unit requires SSE2. Keep all compiler-generated
      // code in integer registers, including bulk copies and scalar FP.
      softFloat = true;
      features &= ~(FT_VEC | FT_FSQRT | FT_FDIV | FT_FROUND | FT_FRINT | FT_FMINMAX | FT_FMA | FT_FMOVE);
      vec = VecUnit();
    } else
      return false;
    return true;
  }
  if (name != "ieee" && name != "no-ieee")
    return false;
  ieee = name == "ieee";
  excessFloat = !ieee && !(ext & EXT_SSE2);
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
  bool mainRet = mainTy != IT_VOID;
  StartCode c{o};
  if (pe || dos) {
    // the loader calls the entry with esp only word aligned and the x87
    // rounding to 53 bits, here to its 64 as elsewhere; argc and argv from
    // the runtime (Target::argsFn), the result to ExitProcess
    c.put({0x83, 0xE4, 0xF0, 0xDB, 0xE3});  // and esp, -16; fninit
    if (args) {
      c.call(startFn(o));
      if (dos)
        c.put({0x89, 0xC4});                        // mov esp, eax: the stack below them
      c.put({0x8D, 0x50, 0x04, 0x52, 0x52, 0x52});  // lea edx, [eax+4]; push edx, 3 times
      c.put({0xFF, 0x30});                          // push dword [eax]
    }
    c.call(mainIdx);
    if (dos) {
      if (!mainRet)
        c.put({0x31, 0xC0});            // xor eax, eax
      c.put({0xB4, 0x4C, 0xCD, 0x21});  // mov ah, 0x4c; int 0x21
      o.startSize = o.text.n - o.startOff;
      return;
    }
    if (mainRet)
      c.put({0x50});  // push eax
    else
      c.put({0x6A, 0x00});  // push 0
    c.put({0xFF, 0x15});
    u32 exit = peExit(o);
    importArgs(o, exit, 4);
    c.word(Reloc{0, REL_ABS32, RS_IMPORT, exit, 0});
    c.put({0xCC});
  } else {
    if (krnl)
      c.put({0x83, 0xC4, 0x08});  // add esp, 8: task_init_context's return address and argument
    if (args) {
      c.put({0x8D, 0x44, 0x24, 0x04, 0x50, 0x50, 0x50});  // lea eax, [esp+4]; push eax, 3 times
      c.put({0xFF, 0x74, 0x24, 0x0C});                    // push dword [esp+12]
    }
    c.call(mainIdx);
    if (krnl) {
      c.result(mainRet, 6);  // mov esi, eax or xor esi, esi
      // the 64-bit start's IoRing with a kExit SQE (emit.cc)
      c.put({0x83, 0xE4, 0xC0});                    // and esp, -64
      c.put({0x81, 0xEC, 0x40, 0x05, 0x00, 0x00});  // sub esp, 1344
      c.put({0x89, 0xE7, 0x31, 0xC0});              // mov edi, esp; xor eax, eax
      c.put({0xB9, 0x50, 0x01, 0x00, 0x00});        // mov ecx, 336
      c.put({0xFC, 0xF3, 0xAB});                    // cld; rep stosd
      c.exitRing();
      c.put({0x89, 0x74, 0x24, 0x5C});  // mov [esp+92], esi
      c.put({0x89, 0xE3, 0x31, 0xC9});  // mov ebx, esp; xor ecx, ecx
      c.enterRing();
    } else {
      c.result(mainRet, 3);                               // mov ebx, eax or xor ebx, ebx
      c.put({0xB8, 0x01, 0x00, 0x00, 0x00, 0xCD, 0x80});  // mov eax, exit; int 0x80
    }
  }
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
Target* targetI386Dos() { return new x86::X86(true, false, false, false, false, true); }
