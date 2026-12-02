// rivr - CPU models: the ISA extensions they imply and their machine
// description for the list scheduler
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/cpu.h"

// Costs by OpClass: NONE, ALU, SHIFT, MUL, MUL64, DIV, DIV64, LOAD, FLOAD,
// STORE, BRANCH, FADD, FMUL, FDIV, VALU, VMUL, VFP. A documented range
// takes its upper end; {} where the CPU has no such unit.

// Intel486 Programmer's Reference Manual (1992), appendix E, tables 10.1
// and 10.3; FPU operations hold the integer unit for clocks minus their
// concurrent execution; AGI: note 4 of the clock count assumptions
enum { I4_IU = 1,
       I4_FPU = 2 };
static const OpCost i486[OC_COUNT] = {
    {},
    {1, 1, 1, I4_IU},
    {2, 2, 2, I4_IU},
    {42, 42, 42, I4_IU},
    {42, 42, 42, I4_IU},
    {43, 43, 43, I4_IU},
    {43, 43, 43, I4_IU},
    {1, 1, 1, I4_IU},
    {3, 3, 3, I4_IU},
    {1, 1, 1, I4_IU},
    {3, 3, 3, I4_IU},
    {10, 10, 3, I4_FPU},
    {16, 16, 3, I4_FPU},
    {73, 73, 3, I4_FPU},
    {},
    {},
    {},
};

// Pentium Pro: Intel Architecture MMX Technology Developer's Guide, table
// 2-2 (P6-family execution units by port); division and branches from Agner
// Fog's instruction tables (Pentium Pro, II and III)
enum { P6_P0 = 1,
       P6_P1 = 2,
       P6_P2 = 4,
       P6_P34 = 8 };
static const OpCost p6[OC_COUNT] = {
    {},
    {1, 1, 1, P6_P0 | P6_P1},
    {1, 1, 1, P6_P0},
    {4, 1, 1, P6_P0},
    {4, 1, 1, P6_P0},
    {39, 37, 1, P6_P0},
    {39, 37, 1, P6_P0},
    {3, 1, 1, P6_P2},
    {3, 1, 1, P6_P2},
    {1, 1, 1, P6_P34},
    {1, 1, 1, P6_P1},
    {3, 1, 1, P6_P0},
    {5, 2, 1, P6_P0},
    {38, 37, 1, P6_P0},
    {1, 1, 1, P6_P0 | P6_P1},
    {3, 1, 1, P6_P0},
    {},
};

// Atom (Bonnell): Agner Fog's instruction tables (Intel Atom) and
// microarchitecture manual, chapter 14: two ports, integer loads of one
// cycle, three after a pointer was written, SSE loads four
enum { AT_P0 = 1,
       AT_P1 = 2 };
static const OpCost atom[OC_COUNT] = {
    {},
    {1, 1, 1, AT_P0 | AT_P1},
    {1, 1, 1, AT_P0},
    {5, 2, 1, AT_P0},
    {13, 11, 1, AT_P0},
    {61, 61, 1, AT_P0},
    {207, 207, 1, AT_P0},
    {1, 1, 1, AT_P0},
    {4, 1, 1, AT_P0},
    {1, 1, 1, AT_P0},
    {1, 1, 1, AT_P1},
    {5, 1, 1, AT_P1},
    {5, 2, 1, AT_P0},
    {60, 60, 1, AT_P0},
    {1, 1, 1, AT_P0 | AT_P1},
    {5, 2, 1, AT_P0},
    {5, 1, 1, AT_P1},
};

// MPC603e RISC Microprocessor User's Manual, chapter 6, tables 6-4 to 6-6:
// one integer execute stage, dispatch of two plus a branch
enum { G2_IU = 1,
       G2_LSU = 2,
       G2_FPU = 4,
       G2_BPU = 8 };
static const OpCost g2[OC_COUNT] = {
    {},
    {1, 1, 1, G2_IU},
    {1, 1, 1, G2_IU},
    {5, 5, 1, G2_IU},
    {5, 5, 1, G2_IU},
    {20, 20, 1, G2_IU},
    {20, 20, 1, G2_IU},
    {2, 1, 1, G2_LSU},
    {2, 1, 1, G2_LSU},
    {2, 1, 1, G2_LSU},
    {1, 1, 1, G2_BPU},
    {3, 1, 1, G2_FPU},
    {4, 2, 1, G2_FPU},
    {33, 33, 1, G2_FPU},
    {},
    {},
    {},
};

// MPC7400 RISC Microprocessor User's Manual, chapter 6, tables 6-6 to 6-9:
// IU1 multiplies and divides, the VALU (VSIU, VCIU, VFPU) takes one per cycle
enum { G4_IU1 = 1,
       G4_IU2 = 2,
       G4_LSU = 4,
       G4_FPU = 8,
       G4_BPU = 16,
       G4_VALU = 32 };
static const OpCost g4[OC_COUNT] = {
    {},
    {1, 1, 1, G4_IU1 | G4_IU2},
    {1, 1, 1, G4_IU1 | G4_IU2},
    {5, 5, 1, G4_IU1},
    {5, 5, 1, G4_IU1},
    {19, 19, 1, G4_IU1},
    {19, 19, 1, G4_IU1},
    {2, 1, 1, G4_LSU},
    {2, 1, 1, G4_LSU},
    {2, 1, 1, G4_LSU},
    {1, 1, 1, G4_BPU},
    {3, 1, 1, G4_FPU},
    {3, 1, 1, G4_FPU},
    {31, 31, 1, G4_FPU},
    {1, 1, 1, G4_VALU},
    {3, 1, 1, G4_VALU},
    {4, 1, 1, G4_VALU},
};

// POWER8 Processor User's Manual for the Single-Chip Module v1.3, table
// 10-16: two FX pipes (dividers beside them), two LS and two load pipes, two VSU
enum { P8_FX = 3,
       P8_DIV = 12,
       P8_LS = 48,
       P8_LU = 192,
       P8_VS = 768,
       P8_BR = 1024 };
static const OpCost p8[OC_COUNT] = {
    {},
    {2, 1, 1, P8_FX},
    {2, 1, 1, P8_FX},
    {5, 1, 1, P8_FX},
    {5, 1, 1, P8_FX},
    {15, 15, 1, P8_DIV},
    {23, 23, 1, P8_DIV},
    {3, 1, 1, P8_LS | P8_LU},
    {5, 1, 1, P8_LU},
    {1, 1, 1, P8_LS},
    {1, 1, 1, P8_BR},
    {6, 1, 1, P8_VS},
    {6, 1, 1, P8_VS},
    {32, 26, 1, P8_VS},
    {2, 1, 1, P8_VS},
    {7, 1, 1, P8_VS},
    {6, 1, 1, P8_VS},
};

// MIPS R4000 Microprocessor User's Manual, 2nd ed. (Heinrich, 1994):
// section 3.3 (two-cycle load delay), tables 2-2 (multiply and divide:
// total and overlapped cycles) and 6-16 (FPU latency and repeat rate)
enum { R4_IU = 1,
       R4_MD = 2,
       R4_FA = 4,
       R4_FM = 8,
       R4_FD = 16 };
static const OpCost r4k[OC_COUNT] = {
    {},
    {1, 1, 1, R4_IU},
    {1, 1, 1, R4_IU},
    {12, 12, 2, R4_MD},
    {20, 20, 2, R4_MD},
    {75, 75, 75, R4_MD},
    {139, 139, 139, R4_MD},
    {3, 1, 1, R4_IU},
    {3, 1, 1, R4_IU},
    {1, 1, 1, R4_IU},
    {1, 1, 1, R4_IU},
    {4, 3, 1, R4_FA},
    {8, 4, 1, R4_FM},
    {36, 35, 1, R4_FD},
    {},
    {},
    {},
};

// MIPS R10000 Microprocessor User's Manual v1.1, table 1-2 (latency and
// repeat rate of user instructions)
enum { R10_ALU1 = 1,
       R10_ALU2 = 2,
       R10_LS = 4,
       R10_FA = 8,
       R10_FM = 16 };
static const OpCost r10k[OC_COUNT] = {
    {},
    {1, 1, 1, R10_ALU1 | R10_ALU2},
    {1, 1, 1, R10_ALU1},
    {6, 6, 1, R10_ALU2},
    {10, 10, 1, R10_ALU2},
    {35, 35, 1, R10_ALU2},
    {67, 67, 1, R10_ALU2},
    {2, 1, 1, R10_LS},
    {3, 1, 1, R10_LS},
    {1, 1, 1, R10_LS},
    {1, 1, 1, R10_ALU1},
    {2, 1, 1, R10_FA},
    {2, 1, 1, R10_FM},
    {19, 21, 1, R10_FM},
    {},
    {},
    {},
};

// AMD Bulldozer family (Family 15h) with the Bulldozer's values: Agner
// Fog's instruction tables (AMD Bulldozer, FX-6100) and microarchitecture
// manual, chapter 21;
// two ALUs (EX1 multiplies and jumps, EX0 divides), two AGLUs, one store
// per cycle, FP pipes P0/P1 (float, vector multiply) and P2/P3 (vector integer)
enum { BD_EX0 = 1,
       BD_EX1 = 2,
       BD_AG = 12,
       BD_ST = 16,
       BD_P0 = 32,
       BD_P1 = 64,
       BD_P23 = 384 };
static const OpCost bd[OC_COUNT] = {
    {},
    {1, 1, 1, BD_EX0 | BD_EX1},
    {1, 1, 1, BD_EX0 | BD_EX1},
    {4, 2, 1, BD_EX1},
    {6, 4, 1, BD_EX1},
    {48, 43, 1, BD_EX0},
    {79, 75, 1, BD_EX0},
    {4, 1, 1, BD_AG},
    {6, 1, 1, BD_AG},
    {1, 1, 1, BD_ST},
    {1, 2, 1, BD_EX1},
    {6, 1, 1, BD_P0 | BD_P1},
    {6, 1, 1, BD_P0 | BD_P1},
    {27, 22, 1, BD_P0 | BD_P1},
    {2, 1, 1, BD_P23},
    {5, 2, 1, BD_P0},
    {6, 1, 1, BD_P0 | BD_P1},
};

// Loop alignment only where the model's documentation gives it: the
// Pentium Pro's loop entries at 16 bytes when less than 8 bytes away
// (Intel Architecture Optimization Manual, 242816-003, 1997, section 3.4.1);
// Bulldozer's hot loops at 32 bytes, its fetch block (AMD Software
// Optimization Guide for Family 15h, 47414 rev. 3.08, sections 1.6.4, 7.1.1);
// i486 and Atom (Bonnell) by GCC's -falign-loops=16 for them (16.2,
// x86-tune-costs.h, i486_cost and atom_cost), not measured.
// i686 is the Pentium Pro: cmov, no MMX (that came with the Pentium II);
// Atom (Bonnell) has MMX to SSSE3; Bulldozer to AVX, no AVX2 and no 3DNow!
// (Agner Fog, microarchitecture, 21.9); the 7400 AltiVec; RVA23U64 makes C, B
// (Zba, Zbb, Zbs), Zicclsm, V and Zvbb mandatory (RVA23 Profiles 1.0)
static const CpuModel models[] = {
    {"i486", "i386", "", false, 1, 1, false, i486, 16, 15},
    {"i686", "i386", "cmov", true, 3, 0, false, p6, 16, 7},
    {"atom", "i386", "cmov,sse2", false, 2, 2, true, atom, 16, 15},
    {"atom", "x86-64", "ssse3", false, 2, 2, true, atom, 16, 15},
    {"bulldozer", "i386", "cmov,sse2", true, 4, 0, true, bd, 32, 31},
    {"bulldozer", "x86-64", "avx", true, 4, 0, true, bd, 32, 31},
    {"603", "ppc", "", false, 2, 0, false, g2, 0, 0},
    {"7400", "ppc", "altivec", false, 2, 0, false, g4, 0, 0},
    {"power8", "ppc64 ppc64be", "", true, 8, 0, true, p8, 0, 0},
    {"r4000", "mips mipsel", "", false, 1, 0, false, r4k, 0, 0},
    {"r10000", "mips mipsel mips64 mips64el", "", true, 4, 0, false, r10k, 0, 0},
    {"generic", "rv64", "", false, 1, 0, false, nullptr, 0, 0},
    {"rva23", "rv64", "c,zba,zbb,zbs,zicclsm,v,zvbb", false, 1, 0, false, nullptr, 0, 0},
};

static bool inList(std::string_view list, std::string_view w) {
  while (!list.empty()) {
    size_t s = list.find(' ');
    if (list.substr(0, s) == w)
      return true;
    list = s == std::string_view::npos ? std::string_view() : list.substr(s + 1);
  }
  return false;
}

const CpuModel* cpuModel(std::string_view name, std::string_view target, std::string& why) {
  std::string fits;
  for (const CpuModel& c : models) {
    if (name != c.name)
      continue;
    if (inList(c.targets, target))
      return &c;
    fits += fits.empty() ? "" : " ";
    fits += c.targets;
  }
  why = fits.empty() ? "unknown CPU '" + std::string(name) + "'"
                     : "CPU '" + std::string(name) + "' does not fit target '" + std::string(target) + "' (only " + fits + ")";
  return nullptr;
}

// d signed digits take d shifts and d - 1 adds, a chain d deep: the most
// digits whose cycles on the ALUs stay below the multiplier's latency
u8 CpuModel::mulDigits() const {
  if (!cost)
    return 0;
  const OpCost& a = of(OC_ALU);
  // the word multiply: 64-bit targets multiply 32-bit values with it too
  u32 units = (u32)__builtin_popcount(a.units), lat = of(OC_MUL).lat;
  if (units > width)
    units = width;
  u8 best = 0;
  for (u32 d = 1; d <= 4; d++) {
    u32 ops = 2 * d - 1, cyc = (ops + units - 1) / units;
    if ((cyc > d * a.lat ? cyc : d * a.lat) < lat)
      best = (u8)d;
  }
  return best;
}
