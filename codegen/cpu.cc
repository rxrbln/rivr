// rivr - CPU models: the ISA extensions they imply and their machine
// description for the list scheduler
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/cpu.h"

// Costs by OpClass: NONE, ALU, SHIFT, MUL, MUL64, DIV, DIV64, LOAD, FLOAD,
// STORE, BRANCH, FADD, FMUL, FDIV, VALU, VMUL, VFP, MULI, LOADEXT. A documented range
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

// Pentium (P5, P54C): Agner Fog's instruction tables (Pentium and Pentium
// MMX) and microarchitecture manual, chapter 4: U and V pipes, pairable in
// either (ALU, loads, stores), in U only (shifts by an immediate), in V only
// (jumps); multiply 9 and divide 46 not pairable, holding the issue; x87
// operations not paired (but with fxch) on the FPU, fadd and fmul 3, fmul
// every 2 cycles, fdiv 39 of which integer work overlaps 38, FP work 2;
// MMX 1, multiplies 3, in either pipe
enum { P5_U = 1,
       P5_V = 2,
       P5_FPU = 4 };
static const OpCost p5[OC_COUNT] = {
    {},
    {1, 1, 1, P5_U | P5_V},
    {1, 1, 1, P5_U},
    {9, 9, 9, P5_U, true},
    {9, 9, 9, P5_U, true},
    {46, 46, 46, P5_U, true},
    {46, 46, 46, P5_U, true},
    {1, 1, 1, P5_U | P5_V},
    {1, 1, 1, P5_FPU, true},
    {1, 1, 1, P5_U | P5_V},
    {1, 1, 1, P5_V},
    {3, 1, 1, P5_FPU, true},
    {3, 2, 1, P5_FPU, true},
    {39, 37, 1, P5_FPU, true},
    {1, 1, 1, P5_U | P5_V},
    {3, 1, 1, P5_U | P5_V},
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

// POWER4: Tendler et al., "POWER4 System Microarchitecture", IBM J. Res.
// Dev. 46(1), 2002 (two FX, LS and FP units, groups of five, dependent FX
// ops a cycle apart, FP six cycles pipelined); loads, multiplication,
// division and branches from GCC's power4.md (IBM's POWER4 Redbook); FX2 divides
enum { P4_FX1 = 1,
       P4_FX2 = 2,
       P4_LS = 12,
       P4_FP = 48,
       P4_BR = 64 };
static const OpCost p4[OC_COUNT] = {
    {},
    {2, 1, 1, P4_FX1 | P4_FX2},
    {2, 1, 1, P4_FX1 | P4_FX2},
    {5, 4, 1, P4_FX1 | P4_FX2},
    {7, 6, 1, P4_FX1 | P4_FX2},
    {36, 35, 1, P4_FX2},
    {68, 67, 1, P4_FX2},
    {4, 1, 1, P4_LS},
    {6, 1, 1, P4_LS},
    {1, 1, 1, P4_LS},
    {2, 1, 1, P4_BR},
    {6, 1, 1, P4_FP},
    {6, 1, 1, P4_FP},
    {33, 28, 1, P4_FP},
    {},
    {},
    {},
};

// 970 (G5): the POWER4 core with a VMX unit (GCC's power4.md for both:
// vector simple 2, complex 5, float 8)
enum { G5_VX = 128 };
static const OpCost g5[OC_COUNT] = {
    {},
    {2, 1, 1, P4_FX1 | P4_FX2},
    {2, 1, 1, P4_FX1 | P4_FX2},
    {5, 4, 1, P4_FX1 | P4_FX2},
    {7, 6, 1, P4_FX1 | P4_FX2},
    {36, 35, 1, P4_FX2},
    {68, 67, 1, P4_FX2},
    {4, 1, 1, P4_LS},
    {6, 1, 1, P4_LS},
    {1, 1, 1, P4_LS},
    {2, 1, 1, P4_BR},
    {6, 1, 1, P4_FP},
    {6, 1, 1, P4_FP},
    {33, 28, 1, P4_FP},
    {2, 1, 1, G5_VX},
    {5, 1, 1, G5_VX},
    {8, 1, 1, G5_VX},
};

// POWER6: in order, two FX, LS and FP units and a branch unit, GCC's
// power6.md: FX 1, loads 2 (floats 1), multiply 16 and divide 44 and 56
// unpipelined (GCC holds both FX units), FP 6, divide 32; VMX on the FP
// units, simple 3, complex and float 7
enum { P6_FX = 3,
       P6_LS = 12,
       P6_FP = 48,
       P6_BR = 64 };
static const OpCost p6s[OC_COUNT] = {
    {},
    {1, 1, 1, P6_FX},
    {1, 1, 1, P6_FX},
    {16, 16, 1, P6_FX},
    {16, 16, 1, P6_FX},
    {44, 44, 1, P6_FX},
    {56, 56, 1, P6_FX},
    {2, 1, 1, P6_LS},
    {1, 1, 1, P6_LS},
    {1, 1, 1, P6_LS},
    {2, 1, 1, P6_BR},
    {6, 1, 1, P6_FP},
    {6, 1, 1, P6_FP},
    {32, 1, 1, P6_FP},
    {3, 1, 1, P6_FP},
    {7, 1, 1, P6_FP},
    {7, 1, 1, P6_FP},
};

// e5500: the e5500 Core Reference Manual (e5500RM rev. 1) as LLVM's
// PPCScheduleE5500.td and GCC's e5500.md give it: two simple units, the
// complex one multiplies and divides, one LSU, FPU and branch unit, two per cycle
enum { E55_SFX = 3,
       E55_CFX = 4,
       E55_LSU = 8,
       E55_FPU = 16,
       E55_BU = 32 };
static const OpCost e55[OC_COUNT] = {
    {},
    {1, 1, 1, E55_SFX},
    {2, 2, 1, E55_SFX},
    {4, 1, 1, E55_CFX},
    {7, 4, 1, E55_CFX},
    {16, 16, 1, E55_CFX},
    {26, 26, 1, E55_CFX},
    {3, 1, 1, E55_LSU},
    {4, 1, 1, E55_LSU},
    {3, 1, 1, E55_LSU},
    {1, 1, 1, E55_BU},
    {7, 1, 1, E55_FPU},
    {7, 1, 1, E55_FPU},
    {35, 31, 1, E55_FPU},
    {},
    {},
    {},
};

// e6500: GCC's e6500.md, the e5500's units and an AltiVec unit (simple 1,
// complex 4, float 6); 64-bit multiply 5 every 2, fdiv 35 not pipelined
enum { E65_VEC = 64 };
static const OpCost e65[OC_COUNT] = {
    {},
    {1, 1, 1, E55_SFX},
    {2, 2, 1, E55_SFX},
    {4, 1, 1, E55_CFX},
    {5, 2, 1, E55_CFX},
    {16, 16, 1, E55_CFX},
    {26, 26, 1, E55_CFX},
    {3, 1, 1, E55_LSU},
    {4, 1, 1, E55_LSU},
    {3, 1, 1, E55_LSU},
    {1, 1, 1, E55_BU},
    {7, 1, 1, E55_FPU},
    {7, 1, 1, E55_FPU},
    {35, 35, 1, E55_FPU},
    {1, 1, 1, E65_VEC},
    {4, 1, 1, E65_VEC},
    {6, 1, 1, E65_VEC},
};

// Cell BE PPE: GCC's cell.md (from IBM's PPU Book IV, DD3.0), one thread;
// in-order, two per cycle; FXU multiply and divide unpipelined, stall issue
// (all units reserved); fdiv holds only the FPU; FP 10, 1 per cycle (its
// comment); a result as an address 5 cycles; VMX simple 4, complex 10, float 12;
// mulli 6 cycles, unpipelined (cell-imul23), against mullw's 9
enum { CE_FXU = 1,
       CE_LSU = 2,
       CE_BRU = 4,
       CE_VSU1 = 8,
       CE_VSU2 = 16 };
static const OpCost cell[OC_COUNT] = {
    {},
    {2, 1, 1, CE_FXU},
    {2, 1, 1, CE_FXU},
    {9, 9, 9, CE_FXU},
    {15, 15, 15, CE_FXU},
    {32, 32, 32, CE_FXU},
    {64, 64, 64, CE_FXU},
    {2, 1, 1, CE_LSU},
    {2, 1, 1, CE_LSU},
    {1, 1, 1, CE_LSU},
    {1, 1, 1, CE_BRU},
    {10, 1, 1, CE_VSU1},
    {10, 1, 1, CE_VSU1},
    {74, 74, 1, CE_VSU1},
    {4, 1, 1, CE_VSU1 | CE_VSU2},
    {10, 1, 1, CE_VSU1},
    {12, 1, 1, CE_VSU1},
    {6, 6, 6, CE_FXU},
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

// x86-64-v2, the Nehalem class: Agner Fog's instruction tables (Nehalem) and
// microarchitecture manual, tables 8.1 and 8.3: ALUs on ports 0, 1 and 5
// (shifts and vector adds on two), multiplier on 1, divider on 0, loads 4
// on 2, stores on 3 and 4, jumps on 5; fadd 3 on 1, fmul 5 and divsd 22 on
// 0; pmulld 6 every 2
enum { NH_P0 = 1,
       NH_P1 = 2,
       NH_P5 = 4,
       NH_P2 = 8,
       NH_P34 = 16 };
static const OpCost nhm[OC_COUNT] = {
    {},
    {1, 1, 1, NH_P0 | NH_P1 | NH_P5},
    {1, 1, 1, NH_P0 | NH_P5},
    {3, 1, 1, NH_P1},
    {3, 1, 1, NH_P1},
    {28, 17, 1, NH_P0},
    {100, 86, 1, NH_P0},
    {4, 1, 1, NH_P2},
    {4, 1, 1, NH_P2},
    {1, 1, 1, NH_P34},
    {1, 1, 1, NH_P5},
    {3, 1, 1, NH_P1},
    {5, 1, 1, NH_P0},
    {22, 22, 1, NH_P0},
    {1, 1, 1, NH_P0 | NH_P5},
    {6, 2, 1, NH_P1},
    {5, 1, 1, NH_P0 | NH_P1},
};

// x86-64-v3, the Haswell class: Agner Fog's instruction tables (Haswell)
// and microarchitecture manual, tables 10.1 and 10.2: ALUs on ports 0, 1,
// 5 and 6 (shifts on 0 and 6, branches on 6), multiplier on 1, divider on
// 0, loads 4 on 2 and 3, store data on 4; fadd 3 on 1, fmul and fma 5 on 0
// and 1, divsd 20 every 14; vector ALU on 0, 1 and 5, pmulld 10 every 2
enum { HW_P0 = 1,
       HW_P1 = 2,
       HW_P5 = 4,
       HW_P6 = 8,
       HW_P23 = 48,
       HW_P4 = 64 };
static const OpCost hsw[OC_COUNT] = {
    {},
    {1, 1, 1, HW_P0 | HW_P1 | HW_P5 | HW_P6},
    {1, 1, 1, HW_P0 | HW_P6},
    {3, 1, 1, HW_P1},
    {3, 1, 1, HW_P1},
    {29, 11, 1, HW_P0},
    {103, 81, 1, HW_P0},
    {4, 1, 1, HW_P23},
    {4, 1, 1, HW_P23},
    {1, 1, 1, HW_P4},
    {1, 1, 1, HW_P6},
    {3, 1, 1, HW_P1},
    {5, 1, 1, HW_P0 | HW_P1},
    {20, 14, 1, HW_P0},
    {1, 1, 1, HW_P0 | HW_P1 | HW_P5},
    {10, 2, 1, HW_P0},
    {5, 1, 1, HW_P0 | HW_P1},
};

// x86-64-v4, the Skylake-X class: Agner Fog's instruction tables (Skylake-X)
// and microarchitecture manual, tables 11.1 and 11.2: Haswell's ports;
// idiv 26 every 6 (64 bits 95 every 90), FP add, multiply and fma 4 on 0
// and 1, divsd 14 every 4; 512-bit vectors on 0 and 5, pmulld 10 every 2
static const OpCost skx[OC_COUNT] = {
    {},
    {1, 1, 1, HW_P0 | HW_P1 | HW_P5 | HW_P6},
    {1, 1, 1, HW_P0 | HW_P6},
    {3, 1, 1, HW_P1},
    {3, 1, 1, HW_P1},
    {26, 6, 1, HW_P0},
    {95, 90, 1, HW_P0},
    {4, 1, 1, HW_P23},
    {4, 1, 1, HW_P23},
    {1, 1, 1, HW_P4},
    {1, 1, 1, HW_P6},
    {4, 1, 1, HW_P0 | HW_P1},
    {4, 1, 1, HW_P0 | HW_P1},
    {14, 4, 1, HW_P0},
    {1, 1, 1, HW_P0 | HW_P5},
    {10, 2, 1, HW_P0},
    {4, 1, 1, HW_P0 | HW_P5},
};

// ARMv7-A, the Cortex-A9: Cortex-A9 FPU TRM (ARM DDI 0408I) table 2-1 and
// NEON MPE TRM (DDI 0409G) tables 3-2 to 3-8 (issue cycles, result cycle);
// the integer core by GCC's cortex-a9.md (ARM's): two ALU pipes, the
// multiplier in P0's slot, loads 4, loads, stores, VFP and NEON issue
// multiplexed (one unit); vmul.f64 issues over 2 cycles, vdiv.f64 over 20
enum { A9_P0 = 1,
       A9_P1 = 2,
       A9_LS = 4,
       A9_BR = 8 };
static const OpCost a9[OC_COUNT] = {
    {},
    {1, 1, 1, A9_P0 | A9_P1},
    {2, 1, 1, A9_P0 | A9_P1},
    {4, 2, 1, A9_P0},
    {5, 3, 1, A9_P0},
    {},
    {},
    {4, 1, 1, A9_LS},
    {4, 1, 1, A9_LS},
    {1, 1, 1, A9_LS},
    {1, 1, 1, A9_BR},
    {4, 1, 1, A9_LS},
    {6, 2, 1, A9_LS},
    {25, 20, 1, A9_LS},
    {4, 1, 1, A9_LS},
    {7, 2, 1, A9_LS},
    {6, 2, 1, A9_LS},
};

// UltraSPARC III (IIIi, IV): GCC's ultra3.md (Sun's UltraSPARC III Cu
// User's Manual was not at hand): groups of four, two symmetric ALUs, the MS
// pipe for loads, stores and the multiplier, a branch pipe, FP add and FP
// multiply pipes; lduw and ldx deliver after 2 cycles, other integer loads
// after 3; imul 7 cycles and single-issue groups over the next 4, divides
// alike (ultrasparc3_costs: idiv 40, idivX 71 plus issue); VIS FGA 3, FGM 4
enum { U3_A0 = 1,
       U3_A1 = 2,
       U3_MS = 4,
       U3_BR = 8,
       U3_FPA = 16,
       U3_FPM = 32 };
static const OpCost us3[OC_COUNT] = {
    {},
    {1, 1, 1, U3_A0 | U3_A1},
    {1, 1, 1, U3_A0 | U3_A1},
    {7, 1, 5, U3_MS},
    {7, 1, 5, U3_MS},
    {40, 1, 38, U3_MS},
    {72, 1, 70, U3_MS},
    {2, 1, 1, U3_MS},
    {2, 1, 1, U3_MS},
    {1, 1, 1, U3_MS},
    {1, 1, 1, U3_BR},
    {4, 1, 1, U3_FPA},
    {4, 1, 1, U3_FPM},
    {20, 18, 1, U3_FPM},
    {3, 1, 1, U3_FPA},
    {4, 1, 1, U3_FPM},
    {},
    {},
    {3, 1, 1, U3_MS},
};

// SPARC T4: GCC's niagara4.md (Oracle's SPARC T4 Supplement was not at
// hand): two per cycle and thread, out of order; integer on two slots,
// multiply 12, divide 35, FP and most VIS 11 (logicals 3), fdivd 37 in
// the second; loads 5 and stores in the load-store unit
enum { N4_S0 = 1,
       N4_S1 = 2,
       N4_LS = 4 };
static const OpCost n4[OC_COUNT] = {
    {},
    {1, 1, 1, N4_S0 | N4_S1},
    {1, 1, 1, N4_S0 | N4_S1},
    {12, 1, 1, N4_S1},
    {12, 1, 1, N4_S1},
    {35, 1, 1, N4_S1},
    {35, 1, 1, N4_S1},
    {5, 1, 1, N4_LS},
    {5, 1, 1, N4_LS},
    {1, 1, 1, N4_LS},
    {1, 1, 1, N4_S1},
    {11, 1, 1, N4_S1},
    {11, 1, 1, N4_S1},
    {37, 1, 1, N4_S1},
    {11, 1, 1, N4_S1},
    {11, 1, 1, N4_S1},
    {},
};

// Alpha 21164 (EV5, EV56): four-issue in order to two integer pipes and
// two FP pipes (E0, E1, FA, FM), integer pipeline of seven stages, FP of
// ten; GCC's ev5.md: shifts, byte operations, stores and multiplies on E0,
// branches on E1, loads 2 cycles; the multiplier not pipelined (mull 8
// cycles holding it 4, mulq and umulh 12 and 8), the divider neither (divt
// 22); FP add and multiply 4
enum { EV5_E0 = 1,
       EV5_E1 = 2,
       EV5_FA = 4,
       EV5_FM = 8,
       EV5_IMUL = 16,
       EV5_FDIV = 32 };
static const OpCost ev5[OC_COUNT] = {
    {},
    {1, 1, 1, EV5_E0 | EV5_E1},
    {1, 1, 1, EV5_E0},
    {8, 4, 1, EV5_IMUL},
    {12, 8, 1, EV5_IMUL},
    {},
    {},
    {2, 1, 1, EV5_E0 | EV5_E1},
    {2, 1, 1, EV5_E0 | EV5_E1},
    {1, 1, 1, EV5_E0},
    {1, 1, 1, EV5_E1},
    {4, 1, 1, EV5_FA},
    {4, 1, 1, EV5_FM},
    {22, 22, 1, EV5_FDIV},
    {},
    {},
    {},
};

// RISC-V generic: an in-order dual-issue core, GCC's sifive-7.md (the U74):
// pipe A loads, stores, B branches, multiplies, divides and FP, the ALU
// either; ALU 2 with a bypass of 1 to ALU, branch and store data, so ALU 1
// and 1 more as an address (agi); loads 3 to all (their bypass of 1 to the
// ALU not folded); divider busy 6 cycles; FP 5/7 SF/DF, divide 27/56 with
// its unit busy 6, conversions, compares and moves 3; no vector unit
enum { U7_A = 1,
       U7_B = 2,
       U7_IDIV = 4,
       U7_FDIV = 8 };
static const OpCost rvio[OC_COUNT] = {
    {},
    {1, 1, 1, U7_A | U7_B},
    {1, 1, 1, U7_A | U7_B},
    {3, 1, 1, U7_B},
    {3, 1, 1, U7_B},
    {16, 6, 1, U7_IDIV},
    {16, 6, 1, U7_IDIV},
    {3, 1, 1, U7_A},
    {2, 1, 1, U7_A},
    {1, 1, 1, U7_A},
    {1, 1, 1, U7_B},
    {7, 1, 1, U7_B},
    {7, 1, 1, U7_B},
    {56, 6, 1, U7_FDIV},
    {},
    {},
    {},
};

// RISC-V rva23: an out-of-order core, GCC's generic-ooo.md and
// generic-vector-ooo.md (which issue six: five integer and FP, one vector;
// rivr's is four wide): four ALUs, multiply 4 over two cycles of one,
// divide 16 holding the divider 4; loads 4, FP loads 6; FP add and
// multiply 4, fma 6, divide 12/16 SF/DF, conversions and moves 3, transfers
// 4; vector ALU 3, multiply 4, reductions 8 (the multi-cycle unit), float
// add 4, multiply and fma 6, loads and stores 6, divide 16
enum { OOO_IXU = 15,
       OOO_FXU = 48,
       OOO_DIV = 64,
       OOO_VXU = 128,
       OOO_VMC = 256 };
static const OpCost rvooo[OC_COUNT] = {
    {},
    {1, 1, 1, OOO_IXU},
    {1, 1, 1, OOO_IXU},
    {4, 2, 1, OOO_IXU},
    {4, 2, 1, OOO_IXU},
    {16, 4, 1, OOO_DIV},
    {16, 4, 1, OOO_DIV},
    {4, 1, 1, OOO_IXU},
    {6, 1, 1, OOO_IXU | OOO_VXU},
    {6, 1, 1, OOO_IXU | OOO_FXU | OOO_VXU},
    {1, 1, 1, OOO_IXU},
    {4, 1, 1, OOO_FXU},
    {6, 1, 1, OOO_FXU},
    {16, 4, 1, OOO_DIV | OOO_VMC},
    {3, 1, 1, OOO_VXU},
    {8, 1, 1, OOO_VXU | OOO_VMC},
    {6, 1, 1, OOO_VXU},
};

// Loop alignment only where the model's documentation gives it: the
// Pentium Pro's loop entries at 16 bytes when less than 8 bytes away
// (Intel Architecture Optimization Manual, 242816-003, 1997, section 3.4.1);
// Bulldozer's hot loops at 32 bytes, its fetch block (AMD Software
// Optimization Guide for Family 15h, 47414 rev. 3.08, sections 1.6.4, 7.1.1);
// i486 and Atom (Bonnell) by GCC's -falign-loops=16 for them (16.2,
// x86-tune-costs.h, i486_cost and atom_cost), the Pentium by its 16:8
// (pentium_cost: at most 7 bytes), not measured. The Cell PPE
// dispatches pairs from 8-byte aligned addresses (GCC's cell.md; its
// rs6000.cc aligns Cell's loops to 8 "for dual issue"); its andi. measured
// about 13 cycles, not pipelined (slowRecord). The R10000 fetches four
// instructions a cycle at any alignment but not across a 16-word cache
// block (R10000 Microprocessor User's Manual 1.1, 1.6, stage 1): fetch 16,
// fetchBlock 64; measured on the R12000 (loops across a block 0.77x).
// The Atom's unaligned 16-byte moves are slow even on aligned data (Agner
// Fog's instruction tables, Atom: movdqu/movups; Intel's optimization manual
// 248966, its Atom chapter), measured on the Z550: a daxpy vector loop 18.2
// cycles per element with movdqu, 10.6 with movapd, 13.6 scalar: vecAlign 16.
// A word from vector lanes ends in bsf, 16 cycles on the Atom (Agner Fog's
// tables): vecXfer 16. On the Z550 prefetcht0 silences the hardware
// prefetchers; 256 bytes ahead leaves fewer bus requests outstanding (utf8
// count -27%), 512 recovers them (+27%; kernels +1.9% overall): ahead 512,
// prefetch. The Cortex-A9's NEON results reach the integer core
// 11 cycles late (NEON MPE TRM, DDI 0409G, table 3-10): vecXfer 11.
// The e5500's and e6500's L1 lines are 64 bytes (E6500RM; GCC's rs6000.cc
// ppce5500_cost, ppce6500_cost): line 64.
// The UltraSPARC III prefetches without MMU miss traps (JPS1 Commonality
// 1.0.4, A.49, fcn 0-4): prefetch for ultrasparc3.
// From the 21164 on, loads to $31 and $f31 are prefetches (Alpha
// Architecture Handbook v4, table A-1): prefetch for ev5.
// The i486, Pentium and Pentium Pro take no bt, bts, btr or btc (GCC's
// X86_TUNE_USE_BT leaves them out): slowBitOps.
// i586 is the Pentium: no cmov, MMX only by +mmx; i686 is the Pentium Pro:
// cmov, no MMX (that came with the Pentium II);
// Atom (Bonnell) has MMX to SSSE3 (no LZCNT, BMI1 or BMI2: the Z550's CPUID,
// GCC's PTA_BONNELL); Bulldozer to AVX, no AVX2 and no 3DNow! (Agner Fog,
// microarchitecture, 21.9), LZCNT (ABM) without BMI1 and BMI2 (GCC's
// PTA_BDVER1; BMI1 came with Piledriver, BMI2 with Excavator: PTA_BDVER2,
// PTA_BDVER4), and software prefetching at -O3
// (GCC's x86-tune.def: X86_TUNE_SOFTWARE_PREFETCHING_BENEFICIAL for K6,
// K8, family 10h, Bulldozer and Bobcat, no Intel CPU or Zen); the 7400
// AltiVec; RVA23U64 makes C, B (Zba, Zbb, Zbs), Zicbop, Zicclsm, Zfa, V and
// Zvbb mandatory (RVA23 Profiles 1.0).
// x86-64-v2, v3 and v4 are the System V x86-64 psABI's microarchitecture
// levels as far as rivr has their extensions: v2 SSE4.1 and SSSE3, v3 AVX2
// (with FMA), F16C, BMI1, BMI2, LZCNT, v4 AVX-512 (F, BW, DQ) and those;
// none prefetches (X86_TUNE_SOFTWARE_PREFETCHING_BENEFICIAL above).
// POWER4 has fsqrt, no AltiVec or isel (GCC's rs6000-cpus.def: GPOPT,
// GFXOPT, MFCRF); the e5500 isel, no fsqrt, ldbrx or ISA 2.06 conversions
// (rs6000-cpus.def, qemu's e5500; the e500mc manual's table 3-1), the e6500
// those and AltiVec (rs6000-cpus.def: 7400 mask, ISEL, MFCRF); the Cell PPE
// fsqrt and AltiVec, as the 970 (7400 mask, GPOPT, MFCRF); POWER6 fsqrt and
// its VMX unit (GCC's -mcpu=power6 leaves AltiVec off: no win there); POWER8 ISA 2.07
// frin, friz, frip, frim (FPRND, ISA 2.02) only POWER6 and POWER8 of these
// (rs6000-cpus.def: not power4, 970, cell, e5500, e6500)
static const CpuModel models[] = {
    {"i486", "i386", "", false, 1, 1, false, i486, 16, 15, 0, false, false, 0, 0, 0, 0, 0, true},
    {"i586", "i386", "", false, 2, 1, false, p5, 16, 7, 0, false, false, 0, 0, 0, 0, 0, true},
    {"i686", "i386", "cmov", true, 3, 0, false, p6, 16, 7, 0, false, false, 0, 0, 0, 0, 0, true},
    {"atom", "i386", "cmov,sse2,prefetch", false, 2, 2, true, atom, 16, 15, 16, false, false, 16, 0, 0, 0, 512},
    {"atom", "x86-64", "ssse3,prefetch", false, 2, 2, true, atom, 16, 15, 16, false, false, 16, 0, 0, 0, 512},
    {"bulldozer", "i386", "cmov,sse2,lzcnt,prefetch", true, 4, 0, true, bd, 32, 31, 0, false, false, 0},
    {"bulldozer", "x86-64", "avx,f16c,lzcnt,prefetch", true, 4, 0, true, bd, 32, 31, 0, false, false, 0},
    {"x86-64-v2", "x86-64", "sse4.1", true, 4, 0, true, nhm, 0, 0, 0, false, false, 0},
    {"x86-64-v3", "x86-64", "avx2,f16c,bmi,bmi2,lzcnt", true, 4, 0, true, hsw, 0, 0, 0, false, false, 0},
    {"x86-64-v4", "x86-64", "avx512,bmi,bmi2,lzcnt", true, 4, 0, true, skx, 0, 0, 0, false, false, 0},
    {"603", "ppc", "", false, 2, 0, false, g2, 0, 0, 0, false, false, 0},
    {"7400", "ppc", "altivec", false, 2, 0, false, g4, 0, 0, 0, false, false, 0},
    {"power4", "ppc64 ppc64be", "fsqrt", true, 5, 0, false, p4, 0, 0, 0, false, false, 0},
    {"970", "ppc64 ppc64be", "fsqrt,altivec", true, 5, 0, false, g5, 0, 0, 0, false, false, 0},
    {"power6", "ppc64 ppc64be", "fsqrt,altivec,fprnd", false, 5, 0, false, p6s, 0, 0, 0, false, false, 0},
    {"e5500", "ppc64 ppc64be", "isel", true, 2, 0, false, e55, 0, 0, 0, false, false, 0, 0, 0, 64},
    {"e6500", "ppc64 ppc64be", "isel,altivec", true, 2, 0, false, e65, 0, 0, 0, false, false, 0, 0, 0, 64},
    {"cell", "ppc64 ppc64be", "fsqrt,altivec", false, 2, 3, false, cell, 8, 4, 0, true, true, 0},
    {"power8", "ppc64 ppc64be", "fsqrt,isel,fpcvt,ldbrx,vsx,fprnd", true, 8, 0, true, p8, 0, 0, 0, false, false, 0},
    {"r4000", "mips mipsel", "", false, 1, 0, false, r4k, 0, 0, 0, false, false, 0},
    {"r10000", "mips mipsel", "", true, 4, 0, false, r10k, 0, 0, 0, false, false, 0, 16, 64},
    {"r10000", "mips64 mips64el", "pref", true, 4, 0, false, r10k, 0, 0, 0, false, false, 0, 16, 64},
    {"armv7", "arm", "", false, 2, 0, false, a9, 0, 0, 0, false, false, 11},
    // 32-bit sparc runs these as V8+ (their VIS implies it); the UltraSPARC
    // I takes the III's costs (no table of its own)
    {"ultrasparc", "sparc sparc64", "vis", false, 4, 0, false, us3, 0, 0, 0, false, false, 0},
    {"ultrasparc3", "sparc sparc64", "vis2,prefetch", false, 4, 0, false, us3, 0, 0, 0, false, false, 0},
    {"niagara4", "sparc sparc64", "vis3,cbcond", true, 2, 0, false, n4, 0, 0, 0, false, false, 0},
    {"ev5", "alpha", "prefetch", false, 4, 0, false, ev5, 0, 0, 0, false, false, 0},
    {"generic", "rv64", "", false, 2, 1, false, rvio, 0, 0, 0, false, false, 0},
    {"rva23", "rv64", "c,zba,zbb,zbs,zicond,zicbop,zicclsm,zfa,zfhmin,v,zvbb,zvfhmin", true, 4, 0, false, rvooo, 0, 0, 0, false, false, 0},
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
// digits whose chain is shorter than the multiplier's latency and, as
// independent products overlap, takes fewer ALU cycles than its occupancy
// (or the cycles it holds the issue stage)
u8 CpuModel::mulDigits(u8 c, u8 step) const {
  if (!cost)
    return 0;
  // the word multiply: 64-bit targets multiply 32-bit values with it too
  const OpCost &a = of(step), &m = of(c);
  u32 units = (u32)__builtin_popcount(a.units), mu = (u32)__builtin_popcount(m.units);
  u32 mocc = m.occ > m.iss ? m.occ : m.iss;
  if (units > width)
    units = width;
  u8 best = 0;
  for (u32 d = 1; d <= 4; d++)
    if (d * a.lat < m.lat && (2 * d - 1) * a.occ * mu < units * mocc)
      best = (u8)d;
  return best;
}
