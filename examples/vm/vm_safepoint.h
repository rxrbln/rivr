// rivr - precise Op::Safepoint stackmap registry and frame walker for VMs
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "codegen/jit.h"
#include "codegen/obj.h"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

// Captured physical general-purpose registers for precise safepoint inspection & unwinding.
struct VmCpuRegs {
  static constexpr uint32_t MAX_REGS = 32;
  uintptr_t gpr[MAX_REGS] = {};
  uint32_t validMask = 0;

  void clear() { validMask = 0; }
  void set(uint32_t physReg, uintptr_t val) {
    if (physReg < MAX_REGS) {
      gpr[physReg] = val;
      validMask |= (1u << physReg);
    }
  }
  bool has(uint32_t physReg) const { return physReg < MAX_REGS && ((validMask >> physReg) & 1u) != 0; }
  uintptr_t get(uint32_t physReg) const { return physReg < MAX_REGS ? gpr[physReg] : 0; }
};

// Map DWARF register number (CfiEvent::reg) to rivr physical register number (SafepointLoc::reg).
inline int32_t vmPhysRegFromDwarf(uint16_t dwarfReg) {
#if defined(__x86_64__)
  // X86::dwarfReg: {0:RAX, 1:RDX, 2:RCX, 3:RBX, 4:RSI, 5:RDI, 6:RBP, 7:RSP, 8..15:R8..R15}
  // x86::Reg:      {0:RAX, 1:RCX, 2:RDX, 3:RBX, 4:RSP, 5:RBP, 6:RSI, 7:RDI, 8..15:R8..R15}
  static constexpr int8_t kMap[16] = {0, 2, 1, 3, 6, 7, 5, 4, 8, 9, 10, 11, 12, 13, 14, 15};
  return dwarfReg < 16 ? (int32_t)kMap[dwarfReg] : -1;
#elif defined(__i386__)
  return dwarfReg < 8 ? (int32_t)dwarfReg : -1;
#elif defined(__aarch64__)
  return dwarfReg <= 30 ? (int32_t)dwarfReg : -1;
#else
  (void)dwarfReg;
  return -1;
#endif
}

// Physical SP DWARF register number for CFI_CFAREG comparison.
inline uint16_t vmDwarfSpReg() {
#if defined(__x86_64__)
  return 7;  // RSP
#elif defined(__i386__)
  return 4;  // ESP
#elif defined(__aarch64__)
  return 31;  // SP
#else
  return 0xffffu;
#endif
}

// Capture current host callee-saved GPRs into VmCpuRegs.
[[gnu::always_inline]] inline void vmCaptureCalleeSavedRegs(VmCpuRegs& out) {
  out.clear();
#if defined(__x86_64__) && !defined(__rivr__)
  uintptr_t rbx = 0, rbp = 0, r12 = 0, r13 = 0, r14 = 0, r15 = 0;
  __asm__ volatile(
      "mov %%rbx, %0\n\tmov %%rbp, %1\n\tmov %%r12, %2\n\t"
      "mov %%r13, %3\n\tmov %%r14, %4\n\tmov %%r15, %5"
      : "=m"(rbx), "=m"(rbp), "=m"(r12), "=m"(r13), "=m"(r14), "=m"(r15)::"memory");
  out.set(3, rbx);   // RBX
  out.set(5, rbp);   // RBP
  out.set(12, r12);  // R12
  out.set(13, r13);  // R13
  out.set(14, r14);  // R14
  out.set(15, r15);  // R15
#elif defined(__aarch64__) && !defined(__rivr__)
  uintptr_t r[11] = {};
  __asm__ volatile(
      "stp x19, x20, [%0, #0]\n\tstp x21, x22, [%0, #16]\n\tstp x23, x24, [%0, #32]\n\t"
      "stp x25, x26, [%0, #48]\n\tstp x27, x28, [%0, #64]\n\tstr x29, [%0, #80]"
      :
      : "r"(r)
      : "memory");
  for (uint32_t i = 0; i < 11; i++)
    out.set(19 + i, r[i]);
#else
  (void)out;
#endif
}

// Per-call exact register & SP anchor pushed on the stack by the JIT->C++ safepoint bridge.
struct VmSafepointAnchor {
  VmSafepointAnchor* prev = nullptr;
  uintptr_t retPc = 0;
  uintptr_t callerSp = 0;
#if defined(__aarch64__)
  uintptr_t regs[11] = {};  // x19..x29
#else
  uintptr_t regs[6] = {};  // x86-64: rbx, rbp, r12, r13, r14, r15
#endif
};

inline constexpr bool vmSafepointBridgeSupported() {
#if defined(__x86_64__) && !defined(_WIN32) && !defined(__rivr__)
  return true;
#else
  return false;
#endif
}

#if defined(__x86_64__) && !defined(_WIN32) && !defined(__rivr__)
static_assert(offsetof(VmSafepointAnchor, prev) == 0, "VmSafepointAnchor::prev");
static_assert(offsetof(VmSafepointAnchor, retPc) == 8, "VmSafepointAnchor::retPc");
static_assert(offsetof(VmSafepointAnchor, callerSp) == 16, "VmSafepointAnchor::callerSp");
static_assert(offsetof(VmSafepointAnchor, regs) == 24, "VmSafepointAnchor::regs");

// Zero-fast-path-overhead JIT->C++ bridge (SysV x86-64):
// Saves JIT caller's exact return PC, SP, and all 6 callee-saved GPRs into a stack-allocated
// VmSafepointAnchor linked onto *topPtr before invoking fn(a0, a1, a2, a3).
// Arguments: rdi=a0, rsi=a1, rdx=a2, rcx=a3, r8=fn, r9=topPtr (&vm.safepointTop).
extern "C" [[gnu::naked, gnu::noinline]] inline uint64_t vmSafepointCall4(uint64_t a0, uint64_t a1, uint64_t a2,
                                                                          uint64_t a3, void* fn,
                                                                          VmSafepointAnchor** topPtr) {
  (void)a0;
  (void)a1;
  (void)a2;
  (void)a3;
  (void)fn;
  (void)topPtr;
  __asm__ volatile(
      "movq (%%rsp), %%rax\n\t"
      "leaq 8(%%rsp), %%r10\n\t"
      "movq (%%r9), %%r11\n\t"
      "subq $88, %%rsp\n\t"
      "movq %%r11, 0(%%rsp)\n\t"
      "movq %%rax, 8(%%rsp)\n\t"
      "movq %%r10, 16(%%rsp)\n\t"
      "movq %%rbx, 24(%%rsp)\n\t"
      "movq %%rbp, 32(%%rsp)\n\t"
      "movq %%r12, 40(%%rsp)\n\t"
      "movq %%r13, 48(%%rsp)\n\t"
      "movq %%r14, 56(%%rsp)\n\t"
      "movq %%r15, 64(%%rsp)\n\t"
      "movq %%r9,  72(%%rsp)\n\t"
      "movq %%rsp, (%%r9)\n\t"
      "callq *%%r8\n\t"
      "movq 72(%%rsp), %%r9\n\t"
      "movq 0(%%rsp), %%r11\n\t"
      "movq %%r11, (%%r9)\n\t"
      "addq $88, %%rsp\n\t"
      "retq\n\t"
      :
      :
      : "memory");
}
#else
inline uint64_t vmSafepointCall4(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, void* fn,
                                 VmSafepointAnchor** topPtr) {
  (void)topPtr;
  return reinterpret_cast<uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t)>(fn)(a0, a1, a2, a3);
}
#endif

struct VmSafepointStats {
  uint64_t preciseFrames = 0;
  uint64_t preciseRoots = 0;
  uint64_t preciseRegRoots = 0;
  uint64_t preciseSlotRoots = 0;
  uint64_t bytesSkippedConservative = 0;
};

// Portable registry of JitImage Op::Safepoint stackmaps and ObjFunc CFI frame unwind metadata.
// Owns compact copies of safepoint & CFI tables so VMs may release temporary Obj objects freely.
class VmSafepointRegistry {
public:
  struct FuncFrame {
    uint32_t off = 0;
    uint32_t size = 0;
    uint32_t cfiOff = 0;
    uint32_t cfiCnt = 0;
  };

  struct ImageEntry {
    uintptr_t textLo = 0;
    uintptr_t textHi = 0;
    std::vector<SafepointEntry> safepoints;
    std::vector<SafepointLoc> locs;
    std::vector<FuncFrame> funcs;
    std::vector<CfiEvent> cfi;
  };

  struct SavedReg {
    uint16_t dwarfReg = 0;
    int32_t cfaOff = 0;
  };

  struct FrameState {
    int32_t cfaOff = (int32_t)sizeof(void*);
    uint16_t cfaReg = 0;  // 0 = SP-relative; otherwise DWARF register number (e.g. RBP)
    bool valid = false;
    SavedReg saves[16];
    uint32_t saveCnt = 0;
  };

  VmSafepointStats stats;

  bool hasAny() const { return totalSafepoints_ > 0; }
  size_t imageCount() const { return images_.size(); }
  uint64_t safepointCount() const { return totalSafepoints_; }

  void clear() {
    images_.clear();
    totalSafepoints_ = 0;
  }

  // Register a compiled JitImage + Obj pair. Safe to call even if o.safepoints is empty
  // (records CFI frame metadata for unwinding through JIT->JIT calls).
  void registerImage(const JitImage& img, const Obj& o) {
    if (!img.base || !o.text.n)
      return;
    ImageEntry ent;
    ent.textLo = (uintptr_t)img.L.textVA;
    ent.textHi = ent.textLo + (uintptr_t)o.text.n;

    if (o.safepoints.n) {
      ent.safepoints.resize(o.safepoints.n);
      for (uint32_t i = 0; i < o.safepoints.n; i++)
        ent.safepoints[i] = o.safepoints[i];
      bool sorted = true;
      for (uint32_t i = 1; i < ent.safepoints.size(); i++)
        if (ent.safepoints[i].off < ent.safepoints[i - 1].off) {
          sorted = false;
          break;
        }
      if (!sorted)
        std::sort(ent.safepoints.begin(), ent.safepoints.end(),
                  [](const SafepointEntry& a, const SafepointEntry& b) { return a.off < b.off; });
      ent.locs.resize(o.safepointLocs.n);
      for (uint32_t i = 0; i < o.safepointLocs.n; i++)
        ent.locs[i] = o.safepointLocs[i];
      totalSafepoints_ += o.safepoints.n;
    }

    uint32_t totalCfi = 0;
    for (uint32_t i = 0; i < o.funcs.n; i++)
      if (o.funcs[i].emitted)
        totalCfi += o.funcs[i].cfi.n;
    ent.cfi.reserve(totalCfi);
    for (uint32_t i = 0; i < o.funcs.n; i++) {
      const ObjFunc& f = o.funcs[i];
      if (!f.emitted || !f.size)
        continue;
      FuncFrame ff;
      ff.off = f.off;
      ff.size = f.size;
      ff.cfiOff = (uint32_t)ent.cfi.size();
      ff.cfiCnt = f.cfi.n;
      for (uint32_t k = 0; k < f.cfi.n; k++)
        ent.cfi.push_back(f.cfi[k]);
      ent.funcs.push_back(ff);
    }
    std::sort(ent.funcs.begin(), ent.funcs.end(),
              [](const FuncFrame& a, const FuncFrame& b) { return a.off < b.off; });

    auto it = std::lower_bound(images_.begin(), images_.end(), ent.textLo,
                               [](const ImageEntry& a, uintptr_t addr) { return a.textLo < addr; });
    images_.insert(it, std::move(ent));
  }

  const ImageEntry* findImage(uintptr_t pc) const {
    if (images_.empty())
      return nullptr;
    auto it = std::upper_bound(images_.begin(), images_.end(), pc,
                               [](uintptr_t addr, const ImageEntry& e) { return addr < e.textLo; });
    if (it == images_.begin())
      return nullptr;
    --it;
    return (pc >= it->textLo && pc < it->textHi) ? &(*it) : nullptr;
  }

  static const SafepointEntry* findSafepointIn(const ImageEntry& img, uintptr_t pc) {
    if (img.safepoints.empty() || pc < img.textLo || pc >= img.textHi)
      return nullptr;
    uint32_t off = (uint32_t)(pc - img.textLo);
    size_t lo = 0, hi = img.safepoints.size();
    while (lo < hi) {
      size_t mid = lo + (hi - lo) / 2;
      if (img.safepoints[mid].off < off)
        lo = mid + 1;
      else
        hi = mid;
    }
    return (lo < img.safepoints.size() && img.safepoints[lo].off == off) ? &img.safepoints[lo] : nullptr;
  }

  static const FuncFrame* findFuncIn(const ImageEntry& img, uintptr_t pc) {
    if (img.funcs.empty() || pc < img.textLo || pc >= img.textHi)
      return nullptr;
    uint32_t off = (uint32_t)(pc - img.textLo);
    auto it = std::upper_bound(img.funcs.begin(), img.funcs.end(), off,
                               [](uint32_t o, const FuncFrame& f) { return o < f.off; });
    if (it == img.funcs.begin())
      return nullptr;
    --it;
    return (off >= it->off && off < it->off + it->size) ? &(*it) : nullptr;
  }

  bool lookup(const void* pc, const SafepointEntry*& outEntry, const SafepointLoc*& outLocs,
              const ImageEntry*& outImg) const {
    const ImageEntry* img = findImage((uintptr_t)pc);
    if (!img)
      return false;
    const SafepointEntry* e = findSafepointIn(*img, (uintptr_t)pc);
    if (!e)
      return false;
    outEntry = e;
    outLocs = img->locs.empty() ? nullptr : (img->locs.data() + e->locOff);
    outImg = img;
    return true;
  }

  // Evaluate ObjFunc::cfi events up to `textOff` to recover CFA and saved callee-saved register offsets.
  static FrameState evalCfiAt(const ImageEntry& img, const FuncFrame& fn, uint32_t textOff) {
    FrameState st;
    st.cfaOff = (int32_t)sizeof(void*);
    st.cfaReg = 0;
    st.valid = true;
    FrameState remembered = st;
    bool hasRemembered = false;
    const uint16_t spDwarf = vmDwarfSpReg();

    auto setSave = [&](uint16_t reg, int32_t cfaOff) {
      for (uint32_t i = 0; i < st.saveCnt; i++)
        if (st.saves[i].dwarfReg == reg) {
          st.saves[i].cfaOff = cfaOff;
          return;
        }
      if (st.saveCnt < 16)
        st.saves[st.saveCnt++] = SavedReg{reg, cfaOff};
    };
    auto clearSave = [&](uint16_t reg) {
      for (uint32_t i = 0; i < st.saveCnt; i++)
        if (st.saves[i].dwarfReg == reg) {
          st.saves[i] = st.saves[--st.saveCnt];
          return;
        }
    };

    for (uint32_t i = 0; i < fn.cfiCnt; i++) {
      const CfiEvent& e = img.cfi[fn.cfiOff + i];
      if (e.off > textOff)
        break;
      switch (e.kind) {
      case CFI_DEF:
        st.cfaOff = e.val;
        break;
      case CFI_SAVE:
        setSave(e.reg, e.val);
        break;
      case CFI_RESTORE:
        clearSave(e.reg);
        break;
      case CFI_REMEMBER:
        remembered = st;
        hasRemembered = true;
        break;
      case CFI_RESTATE:
        if (hasRemembered)
          st = remembered;
        break;
      case CFI_CFAREG:
        st.cfaReg = (e.reg == spDwarf) ? 0u : e.reg;
        st.cfaOff = e.val;
        break;
      default:
        break;
      }
    }
    return st;
  }

  // Restore caller's callee-saved registers from `jitCfa` using `fs.saves`.
  static void unwindRegs(uintptr_t jitCfa, const FrameState& fs, VmCpuRegs& regs) {
    for (uint32_t i = 0; i < fs.saveCnt; i++) {
      int32_t phys = vmPhysRegFromDwarf(fs.saves[i].dwarfReg);
      if (phys < 0)
        continue;
      uintptr_t slotAddr = (uintptr_t)((intptr_t)jitCfa + (intptr_t)fs.saves[i].cfaOff);
      uintptr_t val = 0;
      std::memcpy(&val, (const void*)slotAddr, sizeof(val));
      regs.set((uint32_t)phys, val);
    }
  }

  // Visit all roots recorded in `entry` at `(jitSp, regs)`.
  template <class VisitRoot>
  void visitEntryRoots(const ImageEntry& img, const SafepointEntry& entry, uintptr_t jitSp, const VmCpuRegs& regs,
                       VisitRoot&& visitRoot) {
    stats.preciseFrames++;
    for (uint32_t k = 0; k < entry.locCnt; k++) {
      const SafepointLoc& loc = img.locs[entry.locOff + k];
      if (loc.kind == 1) {
        uintptr_t addr = (uintptr_t)((intptr_t)jitSp + (intptr_t)loc.slotOff);
        uint64_t val = 0;
        if constexpr (sizeof(void*) == 8) {
          std::memcpy(&val, (const void*)addr, sizeof(val));
        } else {
          uintptr_t w = 0;
          std::memcpy(&w, (const void*)addr, sizeof(w));
          val = (uint64_t)w;
        }
        stats.preciseRoots++;
        stats.preciseSlotRoots++;
        visitRoot(val);
      } else if (loc.kind == 0) {
        if (regs.has(loc.reg)) {
          stats.preciseRoots++;
          stats.preciseRegRoots++;
          visitRoot((uint64_t)regs.get(loc.reg));
        }
      }
    }
  }

  // Precise anchor-chain walker (for exact-GC VMs like Lua/JS using vmSafepointCall4).
  // Walks every active VmSafepointAnchor and unwinds chained JIT->JIT frames via ObjFunc::cfi.
  template <class VisitRoot>
  void walkAnchorChain(VmSafepointAnchor* top, VisitRoot&& visitRoot) {
    if (!top || !hasAny())
      return;
    for (VmSafepointAnchor* a = top; a; a = a->prev) {
      VmCpuRegs regs;
      regs.clear();
#if defined(__x86_64__)
      regs.set(3, a->regs[0]);   // RBX
      regs.set(5, a->regs[1]);   // RBP
      regs.set(12, a->regs[2]);  // R12
      regs.set(13, a->regs[3]);  // R13
      regs.set(14, a->regs[4]);  // R14
      regs.set(15, a->regs[5]);  // R15
#elif defined(__aarch64__)
      for (uint32_t i = 0; i < 11; i++)
        regs.set(19 + i, a->regs[i]);
#endif
      uintptr_t pc = a->retPc;
      uintptr_t sp = a->callerSp;
      for (uint32_t depth = 0; depth < 4096; depth++) {
        const ImageEntry* img = findImage(pc);
        if (!img)
          break;
        if (const SafepointEntry* entry = findSafepointIn(*img, pc))
          visitEntryRoots(*img, *entry, sp, regs, visitRoot);
        const FuncFrame* fn = findFuncIn(*img, pc);
        if (!fn)
          break;
        FrameState fs = evalCfiAt(*img, *fn, (uint32_t)(pc - img->textLo));
        if (!fs.valid)
          break;
        uintptr_t cfa = 0;
        if (fs.cfaReg == 0) {
          cfa = (uintptr_t)((intptr_t)sp + (intptr_t)fs.cfaOff);
        } else {
          int32_t phys = vmPhysRegFromDwarf(fs.cfaReg);
          if (phys < 0 || !regs.has((uint32_t)phys))
            break;
          cfa = (uintptr_t)((intptr_t)regs.get((uint32_t)phys) + (intptr_t)fs.cfaOff);
        }
        if (cfa <= sp)
          break;
        unwindRegs(cfa, fs, regs);
#if defined(__x86_64__) || defined(__i386__)
        uintptr_t nextPc = 0;
        std::memcpy(&nextPc, (const void*)(cfa - sizeof(void*)), sizeof(nextPc));
        pc = nextPc;
        sp = cfa;
#elif defined(__aarch64__)
        if (!regs.has(30))
          break;
        pc = regs.get(30);
        sp = cfa;
#else
        break;
#endif
      }
    }
  }

  // Hybrid precise-JIT + conservative-C++ stack scanner (for JVM).
  // Replaces conservative scanning of JIT frames that carry Op::Safepoint stackmaps with exact
  // spill-slot & unwound-register visitation, while safely scanning C++ frames conservatively.
  template <class VisitPrecise, class VisitConservative>
  void scanStackHybrid(uintptr_t lo, uintptr_t hi, const VmCpuRegs& initRegs, VisitPrecise&& visitPrecise,
                       VisitConservative&& visitConservative) {
    lo &= ~(uintptr_t)(sizeof(uintptr_t) - 1);
#if (defined(__x86_64__) || defined(__i386__)) && !defined(__hppa__)
    if (hasAny() && lo < hi) {
      VmCpuRegs curRegs = initRegs;
      for (uintptr_t p = lo; p + sizeof(uintptr_t) <= hi; p += sizeof(uintptr_t)) {
        uintptr_t word = 0;
        std::memcpy(&word, (const void*)p, sizeof(word));
        const ImageEntry* img = findImage(word);
        const SafepointEntry* entry = img ? findSafepointIn(*img, word) : nullptr;
        const FuncFrame* fn = entry ? findFuncIn(*img, word) : nullptr;
        if (!entry || !fn) {
          visitConservative(word);
          continue;
        }
        // Validate SP-based CFA lies cleanly within [jitSp, hi].
        uintptr_t curPc = word;
        uintptr_t jitSp = p + sizeof(void*);
        bool handledChain = false;
        for (uint32_t depth = 0; depth < 4096; depth++) {
          FrameState fs = evalCfiAt(*img, *fn, (uint32_t)(curPc - img->textLo));
          if (!fs.valid || fs.cfaReg != 0 || fs.cfaOff < (int32_t)sizeof(void*))
            break;
          uintptr_t jitCfa = (uintptr_t)((intptr_t)jitSp + (intptr_t)fs.cfaOff);
          if (jitCfa <= jitSp || jitCfa > hi || (jitCfa - jitSp) > (4u << 20))
            break;
          handledChain = true;
          // Visit exact live GC roots (spill slots + known callee-saved registers).
          visitEntryRoots(*img, *entry, jitSp, curRegs, visitPrecise);

          // Determine boundary between this JIT frame's own spill/local slots and saved caller regs.
          uintptr_t frameEnd = jitCfa - sizeof(void*);
          uintptr_t savedLo = frameEnd;
          for (uint32_t si = 0; si < fs.saveCnt; si++) {
            uintptr_t sa = (uintptr_t)((intptr_t)jitCfa + (intptr_t)fs.saves[si].cfaOff);
            if (sa >= jitSp && sa < savedLo)
              savedLo = sa;
          }
          if (savedLo > jitSp)
            stats.bytesSkippedConservative += (uint64_t)(savedLo - jitSp);

          // Peek at caller's return address at [jitCfa - sizeof(void*)].
          uintptr_t nextPc = 0;
          if (frameEnd + sizeof(uintptr_t) <= hi)
            std::memcpy(&nextPc, (const void*)frameEnd, sizeof(nextPc));
          const ImageEntry* nextImg = findImage(nextPc);
          const SafepointEntry* nextEntry = nextImg ? findSafepointIn(*nextImg, nextPc) : nullptr;
          const FuncFrame* nextFn = nextEntry ? findFuncIn(*nextImg, nextPc) : nullptr;

          // Unwind caller's callee-saved registers from this frame's CFI save area.
          unwindRegs(jitCfa, fs, curRegs);
          if (nextEntry && nextFn) {
            // Caller is also a precise JIT frame: skip saved-reg conservative scan too!
            if (frameEnd > savedLo)
              stats.bytesSkippedConservative += (uint64_t)(frameEnd - savedLo);
            img = nextImg;
            entry = nextEntry;
            fn = nextFn;
            curPc = nextPc;
            jitSp = jitCfa;
            p = frameEnd;  // loop's p += sizeof(uintptr_t) will advance past frameEnd if inner breaks
            continue;
          }
          // Caller is a C++ frame (or uninstrumented JIT frame): conservatively scan saved caller regs only.
          for (uintptr_t sp = savedLo; sp + sizeof(uintptr_t) <= frameEnd; sp += sizeof(uintptr_t)) {
            uintptr_t sw = 0;
            std::memcpy(&sw, (const void*)sp, sizeof(sw));
            visitConservative(sw);
          }
          p = frameEnd;  // next outer iteration starts at jitCfa (caller's frame!)
          break;
        }
        if (!handledChain)
          visitConservative(word);
      }
      return;
    }
#else
    (void)initRegs;
    (void)visitPrecise;
#endif
    for (uintptr_t p = lo; p + sizeof(uintptr_t) <= hi; p += sizeof(uintptr_t)) {
      uintptr_t word = 0;
      std::memcpy(&word, (const void*)p, sizeof(word));
      visitConservative(word);
    }
  }

private:
  std::vector<ImageEntry> images_;
  uint64_t totalSafepoints_ = 0;
};
