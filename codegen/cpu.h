// rivr - CPU models: the ISA extensions they imply and their machine
// description for the list scheduler
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/mir.h"

// an operation class's result latency, the cycles its unit stays busy, the
// cycles it holds the issue stage, the units it issues to (one of the mask),
// whether it issues alone in its cycle (not paired), the cycles before
// issue it reads its operands other than addresses
struct OpCost {
  u8 lat, occ, iss;
  u16 units;
  bool alone = false;
  u8 early = 0;
};

// CpuModel::tune. CT_VEC_INORDER, CT_FP_INORDER: out of order, but the vector
// or scalar FP unit issues in order without renaming: registers spread,
// matching regions list scheduled
enum CpuTune : u8 { CT_VEC_INORDER = 1,
                    CT_FP_INORDER = 2,
                    CT_SPREAD = 4,        // out of order: integer registers spread, the order stays
                    CT_WAW_FP = 8,        // a write waits for the register's last one: FP registers spread over all
                    CT_CALL_WORD = 32,    // compressed indirect calls at a word: the returns after them are predicted
                    CT_NO_UNROLL = 16 };  // taken branches are free: no loops of unknown trip counts unrolled

struct CpuModel {
  // --- identity and implied extensions ---
  const char* name;
  const char* targets;  // the targets it applies to, space separated
  const char* exts;     // implied extensions (Target::enableExt), comma separated
  // --- pipeline and issue ---
  bool ooo;            // out-of-order issue
  u8 width;            // instructions issued per cycle
  u8 agi;              // cycles added where a result is used as an address
  bool fuse;           // the condition code writer before a branch stays there
  const OpCost* cost;  // by OpClass; null: neutral, no scheduling
  // --- alignment, fetch and prefetch ---
  // loop heads start at a multiple of loopAlign where that takes at most
  // loopPad bytes of nops (0: the target's placement)
  u8 loopAlign, loopPad;
  // vector accesses peeled to this alignment where unaligned forms are slow
  u8 vecAlign;
  // --- microarchitecture tuning ---
  // sign-extending loads are microcoded: a load and an extension instead
  bool slowSextLoad;
  // record forms (andi.) are microcoded: masks by rotates, compares apart
  bool slowRecord;
  // instructions' worth of a word from vector lanes (VecUnit::xfer), 0: the unit's
  u8 vecXfer;
  // fetch bytes per cycle from any alignment, not across an aligned
  // fetchBlock; innermost loops take the fewest fetch cycles (0: none)
  u8 fetch = 0, fetchBlock = 0;
  // the prefetching's L1 data cache line and distance in bytes (0: the
  // target's)
  u16 line = 0, ahead = 0;
  // x86 bit test and modify instructions (bt, bts, btr, btc) no faster than
  // the shifts and logic they replace
  bool slowBitOps = false;
  // a fused multiply-add's latency through its addend where that is
  // forwarded late (0: the product class's)
  u8 fmaAcc = 0;
  u8 tune = 0;  // CpuTune
  // out-of-order issue from dispatch groups formed in order: up to group
  // slots, the last a branch's (0: none); bit s of groupSide: slot s feeds
  // the second of a class's two units
  u8 group = 0, groupSide = 0;
  // a load that may read an older store's bytes in its group or fewer than
  // lhsDist instructions after it costs lhsCost cycles (a flush)
  u8 lhsDist = 0, lhsCost = 0;
  // x86: inc and dec add 1 and -1 where the flags are dead (shorter, as
  // fast as add); lea runs in the address stage, which waits on ALU and
  // load results: only an lea fed by those becomes add
  bool incDec = false, leaAgu = false;
  // Bytes transferred per cycle for wide memory operations (0: fixed cost).
  u8 loadBytes = 0, storeBytes = 0;
  // x86: 256-bit AVX1 FP splits into two 128-bit uops (AMD Family 15h/16h);
  // keep FP vectors at 128-bit VEX
  bool narrowAvx = false;
  // the cost of class c; classes the model's CPU lacks take the ALU's
  // (immediate products the multiply's, extending loads the load's, x87 stores
  // the store's)
  constexpr const OpCost& of(u8 c) const { return cost[c].lat ? cost[c] : c == OC_FMA   ? of(OC_FMUL)
                                                                      : c == OC_MULI    ? of(OC_MUL)
                                                                      : c == OC_LOADEXT ? of(OC_LOAD)
                                                                      : c == OC_FSTORE  ? of(OC_STORE)
                                                                                        : cost[OC_ALU]; }
  // the most signed digits of a constant product worth shifts and adds (of
  // class step) against the multiply of class c
  u8 mulDigits(u8 c = OC_MUL, u8 step = OC_ALU) const;
};

void listCpus(std::string_view target);
// the model of that name for target T, null (with why) if there is none
const CpuModel* cpuModel(std::string_view name, std::string_view target, StrBuf& why);
Vec<const CpuModel*> cpuModels(std::string_view target);
