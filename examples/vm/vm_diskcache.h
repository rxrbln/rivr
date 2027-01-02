// rivr - FX!32-style persistent relocatable Obj code cache (.opt) and execution profile (.prf)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "codegen/jit.h"
#include "codegen/obj.h"
#include "codegen/target.h"
#include "comp/compile.h"
#include "vm_crypto.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

// Persistent execution profile record for one guest function (FX!32 .prf).
struct VmProfileEntry {
  uint64_t funcHash = 0;
  uint32_t callCount = 0;
  uint32_t loopHits = 0;
  uint8_t tier = 0;
  uint8_t flags = 0;  // bit 0: hot, bit 1: numeric, bit 2: allocates
  std::vector<uint64_t> observedShapes;
};

struct VmProfile {
  std::unordered_map<uint64_t, VmProfileEntry> entries;

  const VmProfileEntry* find(uint64_t funcHash) const {
    auto it = entries.find(funcHash);
    return it != entries.end() ? &it->second : nullptr;
  }
  VmProfileEntry& getOrAdd(uint64_t funcHash) {
    VmProfileEntry& e = entries[funcHash];
    e.funcHash = funcHash;
    return e;
  }
};

// Cross-VM persistent cache for relocatable rivr Obj (.opt) and execution profiles (.prf).
// Opt-in via $RIVR_JIT_CACHE_DIR or explicit setDir(); completely inert when unset.
class VmDiskCache {
public:
  static constexpr uint32_t OBJ_MAGIC = 0x434F5652u;   // "RVOC"
  static constexpr uint32_t PROF_MAGIC = 0x50465652u;  // "RVFP"
  static constexpr uint32_t FORMAT_VER = 1u;

  uint64_t objHits = 0;
  uint64_t objMisses = 0;
  uint64_t objStores = 0;
  uint64_t profLoads = 0;
  uint64_t profStores = 0;

  VmDiskCache() {
    if (const char* env = std::getenv("RIVR_JIT_CACHE_DIR"))
      if (env[0] != '\0')
        setDir(env);
  }

  void setDir(std::string_view dir) {
    dir_.assign(dir.data(), dir.size());
    while (!dir_.empty() && (dir_.back() == '/' || dir_.back() == '\\'))
      dir_.pop_back();
    if (!dir_.empty())
      ensureDir(dir_);
  }

  bool enabled() const { return !dir_.empty(); }
  const std::string& dir() const { return dir_; }

  // Deterministic 64-bit FNV-1a + SHA-256 helpers for content-addressed cache keys.
  static uint64_t fnvInit() { return 14695981039346656037ull; }
  static void fnvMixBytes(uint64_t& h, const void* data, size_t n) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; i++) {
      h ^= (uint64_t)p[i];
      h *= 1099511628211ull;
    }
  }
  static void fnvMixU64(uint64_t& h, uint64_t v) {
    uint8_t b[8];
    for (int i = 0; i < 8; i++)
      b[i] = (uint8_t)((v >> (i * 8)) & 0xffu);
    fnvMixBytes(h, b, sizeof(b));
  }
  static void fnvMixStr(uint64_t& h, std::string_view s) {
    fnvMixU64(h, (uint64_t)s.size());
    if (!s.empty())
      fnvMixBytes(h, s.data(), s.size());
  }

  static uint64_t sha256Hash64(const void* data, size_t n) {
    std::vector<uint8_t> d = vmHashSha256(static_cast<const uint8_t*>(data), n);
    uint64_t h = 0;
    for (int i = 0; i < 8 && (size_t)i < d.size(); i++)
      h |= ((uint64_t)d[(size_t)i]) << (i * 8);
    return h;
  }

  // Fingerprint of target ISA, extensions, endianness, word/ptr width, and compiler build stamp.
  static uint64_t targetFingerprint(const Target& T, const CompileOptions& opt) {
    uint64_t h = fnvInit();
    fnvMixU64(h, FORMAT_VER);
    fnvMixStr(h, T.name ? T.name : "");
    fnvMixU64(h, T.elfMachine);
    fnvMixU64(h, T.elfFlags);
    fnvMixU64(h, T.bigEndian ? 1u : 0u);
    fnvMixU64(h, T.wordBits());
    fnvMixU64(h, T.ptrBits());
    fnvMixU64(h, T.features);
    fnvMixU64(h, T.froundModes);
    fnvMixU64(h, (uint64_t)opt.optLevel | ((uint64_t)opt.optSize << 4) | ((uint64_t)opt.jitFast << 8) |
                     ((uint64_t)opt.tierFast << 9) | ((uint64_t)opt.baseline << 10) |
                     ((uint64_t)opt.contract << 11) | ((uint64_t)(opt.assoc & 3) << 12) |
                     ((uint64_t)(opt.strictAlias & 3) << 14));
#ifdef RIVR_VERSION
    fnvMixStr(h, RIVR_VERSION);
#else
    fnvMixStr(h, __DATE__ " " __TIME__);
#endif
    return h;
  }

  // Compute deterministic content key over an IRModule + target + options (before compilation).
  // Returns false if any instruction carries a raw non-relocatable host address outside allowed ranges.
  static uint64_t hashIRModule(const IRModule& M, const Target& T, const CompileOptions& opt,
                               const Vec<JitSym>* hostSyms = nullptr) {
    uint64_t h = targetFingerprint(T, opt);
    fnvMixU64(h, M.funcs.n);
    fnvMixU64(h, M.globals.n);
    for (uint32_t fi = 0; fi < M.funcs.n; fi++) {
      const IRFunc* f = M.funcs[fi];
      fnvMixStr(h, S(f->name));
      fnvMixU64(h, (uint64_t)f->retTy | ((uint64_t)f->exported << 8) | ((uint64_t)f->nparams << 16) |
                       ((uint64_t)f->blocks.n << 32));
      for (uint32_t pi = 0; pi < f->paramTy.n; pi++)
        fnvMixU64(h, f->paramTy[pi]);
      for (uint32_t si = 0; si < f->slots.n; si++)
        fnvMixU64(h, ((uint64_t)f->slots[si].size << 32) | f->slots[si].align);
      for (uint32_t bi = 0; bi < f->blocks.n; bi++) {
        const Block* b = f->blocks[bi];
        fnvMixU64(h, ((uint64_t)b->id << 32) | ((uint64_t)b->insts.n << 2) | (b->isDeopt ? 1u : 0u) |
                         (b->isEhPad ? 2u : 0u));
        fnvMixU64(h, b->succs.n);
        for (uint32_t si = 0; si < b->succs.n; si++)
          fnvMixU64(h, b->succs[si] ? b->succs[si]->id : ~0ull);
        for (uint32_t ii = 0; ii < b->insts.n; ii++) {
          const Inst* in = b->insts[ii];
          if (in->dead)
            continue;
          fnvMixU64(h, ((uint64_t)(uint16_t)in->op) | ((uint64_t)in->ty << 16) | ((uint64_t)in->size << 24) |
                           ((uint64_t)in->sign << 32) | ((uint64_t)in->vol << 33) | ((uint64_t)in->ptr << 34) |
                           ((uint64_t)in->noOvf << 35) | ((uint64_t)in->tc << 40) | ((uint64_t)in->aux << 48));
          // Inst::imm shares a union with Block* tgt[2]; never hash raw Block* pointers on branch/trap ops.
          if (hasTgt(in->op)) {
            fnvMixU64(h, in->tgt[0] ? in->tgt[0]->id : ~0ull);
            fnvMixU64(h, in->tgt[1] ? in->tgt[1]->id : ~0ull);
          } else {
            fnvMixU64(h, (uint64_t)in->imm);
          }
          fnvMixU64(h, in->args.n);
          for (uint32_t ai = 0; ai < in->args.n; ai++)
            fnvMixU64(h, in->args[ai]->id);
        }
      }
    }
    if (hostSyms) {
      fnvMixU64(h, hostSyms->n);
      for (uint32_t i = 0; i < hostSyms->n; i++)
        fnvMixStr(h, (*hostSyms)[i].name ? (*hostSyms)[i].name : "");
    }
    return h;
  }

  // Sound check: verifies an IRModule contains no process-specific embedded host addresses
  // (no absolute-address loads/stores, no constant CallInd, no non-null pointer-const comparisons,
  // no trap-page loads, and only whitelisted pointer-free external host calls).
  static bool isModuleRelocatable(const IRModule& M, const std::unordered_set<Sym>& safeExternSyms) {
    if (M.globals.n > 0)
      return false;
    auto isLikelyHostAddr = [](int64_t imm) -> bool {
      uint64_t u = (uint64_t)imm;
      if constexpr (sizeof(void*) == 8) {
        // Reject canonical user-space pointer range [0x0000000000400000, 0x0000800000000000)
        // as well as NaN-boxed heap pointers (tag >= 0xfff9 with payload in user-space pointer range).
        if (u >= 0x0000000000400000ull && u < 0x0000800000000000ull)
          return true;
        uint64_t tag = u >> 48;
        uint64_t pay = u & 0x0000ffffffffffffull;
        if (tag >= 0xfff9u && pay >= 0x0000000000400000ull && pay < 0x0000800000000000ull)
          return true;
        return false;
      } else {
        return u >= 0x00010000u && u < 0xfff00000u;
      }
    };
    for (uint32_t fi = 0; fi < M.funcs.n; fi++) {
      const IRFunc* f = M.funcs[fi];
      if (!f->blocks.n)
        continue;
      if (f->hasTraps)
        return false;
      for (uint32_t bi = 0; bi < f->blocks.n; bi++) {
        const Block* b = f->blocks[bi];
        for (uint32_t ii = 0; ii < b->insts.n; ii++) {
          const Inst* in = b->insts[ii];
          if (in->dead)
            continue;
          if (in->op == Op::Const && in->ty == IT_W && isLikelyHostAddr(in->imm))
            return false;
          if ((in->op == Op::Load || in->op == Op::Store || in->op == Op::VLoad || in->op == Op::VStore ||
               in->op == Op::AtomicRmw || in->op == Op::AtomicCmpXchg) &&
              in->args.n > 0 && in->args[0]->op == Op::Const)
            return false;
          if (in->op == Op::CallInd && in->args.n > 0 && in->args[0]->op == Op::Const)
            return false;
          if ((in->op == Op::Eq || in->op == Op::Ne) && in->ptr) {
            for (uint32_t ai = 0; ai < in->args.n; ai++)
              if (in->args[ai]->op == Op::Const && in->args[ai]->imm != 0)
                return false;
          }
          if (in->op == Op::Call) {
            uint32_t idx = (uint32_t)in->imm;
            if (idx >= M.funcs.n)
              return false;
            const IRFunc* callee = M.funcs[idx];
            if (!callee->blocks.n && safeExternSyms.find(callee->name) == safeExternSyms.end())
              return false;
          }
        }
      }
    }
    return true;
  }

  // Serialize a relocatable Obj (BEFORE JitImage::load mutates it) to endian-safe binary bytes.
  static bool serializeObj(const Obj& o, uint64_t targetFp, uint64_t keyHash, std::vector<uint8_t>& out) {
    out.clear();
    out.reserve(o.text.n + o.rodata.n + o.data.n + 512);

    // Collect deduplicated string table for all Sym fields.
    std::vector<std::string_view> strs;
    std::unordered_map<Sym, uint32_t> symMap;
    auto internStr = [&](Sym s) -> uint32_t {
      if (!s)
        return 0;
      auto [it, ins] = symMap.emplace(s, (uint32_t)strs.size() + 1u);
      if (ins)
        strs.push_back(S(s));
      return it->second;
    };
    for (uint32_t i = 0; i < o.funcs.n; i++) {
      internStr(o.funcs[i].name);
      internStr(o.funcs[i].section);
      internStr(o.funcs[i].alias);
    }
    for (uint32_t i = 0; i < o.imports.n; i++)
      internStr(o.imports[i]);
    for (uint32_t i = 0; i < o.dataName.n; i++)
      internStr(o.dataName[i]);
    for (uint32_t i = 0; i < o.dataSection.n; i++)
      internStr(o.dataSection[i]);

    Writer w{out};
    w.u32(OBJ_MAGIC);
    w.u32(FORMAT_VER);
    w.u64(targetFp);
    w.u64(keyHash);
    size_t csumOff = out.size();
    w.u64(0);  // placeholder for integrity checksum

    // String table
    w.u32((uint32_t)strs.size());
    for (std::string_view sv : strs) {
      w.u32((uint32_t)sv.size());
      w.bytes(sv.data(), sv.size());
    }

    // Scalar metadata
    w.u32(o.startOff);
    w.u32(o.startSize);
    w.u32(o.textAlign);
    w.u32(o.usedAlign);
    w.u8(o.padByte);
    w.u8(o.shrinks ? 1 : 0);
    w.u8(o.nearGp ? 1 : 0);
    w.u8(o.importWords ? 1 : 0);
    w.u8(o.emitEhFrame ? 1 : 0);
    w.u64(o.bss);
    w.u64(o.tbss);
    w.u32(o.tlsAlign);
    w.u64(o.nearOff);
    w.i32(o.initArray);
    w.i32(o.finiArray);
    w.i32(o.dllMain);
    w.i32(o.initFn);
    w.i32(o.got);
    w.i64(o.ehSyms);

    // Byte sections
    w.byteVec(o.text);
    w.byteVec(o.rodata);
    w.byteVec(o.data);
    w.byteVec(o.relro);
    w.byteVec(o.tdata);

    // literalWords, imports, iatSlot, importArgs, fdesc, tlvs
    w.u32(o.literalWords.n);
    for (uint32_t i = 0; i < o.literalWords.n; i++)
      w.u32(o.literalWords[i]);
    w.u32(o.imports.n);
    for (uint32_t i = 0; i < o.imports.n; i++)
      w.u32(internStr(o.imports[i]));
    w.u32(o.iatSlot.n);
    for (uint32_t i = 0; i < o.iatSlot.n; i++)
      w.u32(o.iatSlot[i]);
    w.u32(o.importArgs.n);
    for (uint32_t i = 0; i < o.importArgs.n; i++)
      w.i32(o.importArgs[i]);
    w.u32(o.fdesc.n);
    for (uint32_t i = 0; i < o.fdesc.n; i++)
      w.i64(o.fdesc[i]);

    // Data descriptors
    w.u32(o.dataSec.n);
    for (uint32_t i = 0; i < o.dataSec.n; i++)
      w.u8(o.dataSec[i]);
    w.u32(o.dataOff.n);
    for (uint32_t i = 0; i < o.dataOff.n; i++)
      w.u64(o.dataOff[i]);
    w.u32(o.dataSize.n);
    for (uint32_t i = 0; i < o.dataSize.n; i++)
      w.u64(o.dataSize[i]);
    w.u32(o.dataExport.n);
    for (uint32_t i = 0; i < o.dataExport.n; i++)
      w.u8(o.dataExport[i]);
    w.u32(o.dataHidden.n);
    for (uint32_t i = 0; i < o.dataHidden.n; i++)
      w.u8(o.dataHidden[i]);
    w.u32(o.dataTls.n);
    for (uint32_t i = 0; i < o.dataTls.n; i++)
      w.u8(o.dataTls[i]);
    w.u32(o.dataName.n);
    for (uint32_t i = 0; i < o.dataName.n; i++)
      w.u32(internStr(o.dataName[i]));
    w.u32(o.dataSection.n);
    for (uint32_t i = 0; i < o.dataSection.n; i++)
      w.u32(internStr(o.dataSection[i]));

    // Functions & CFI metadata
    w.u32(o.funcs.n);
    for (uint32_t i = 0; i < o.funcs.n; i++) {
      const ObjFunc& f = o.funcs[i];
      w.u32(internStr(f.name));
      w.u32(internStr(f.section));
      w.u32(internStr(f.alias));
      w.u32(f.off);
      w.u32(f.size);
      w.u32(f.align);
      uint8_t fl = (f.emitted ? 1u : 0u) | (f.local ? 2u : 0u) | (f.weak ? 4u : 0u);
      w.u8(fl);
      w.u8(f.other);
      w.u32(f.line);
      w.u32(f.file);
      w.u32(f.cfi.n);
      for (uint32_t k = 0; k < f.cfi.n; k++) {
        w.u32(f.cfi[k].off);
        w.u8(f.cfi[k].kind);
        w.u16(f.cfi[k].reg);
        w.i32(f.cfi[k].val);
      }
      w.u32(f.slotFb.n);
      for (uint32_t k = 0; k < f.slotFb.n; k++)
        w.i64(f.slotFb[k]);
      w.u32(f.ehSites.n);
      for (uint32_t k = 0; k < f.ehSites.n; k++) {
        w.u32(f.ehSites[k].start);
        w.u32(f.ehSites[k].len);
        w.u32(f.ehSites[k].lp);
        w.u32(f.ehSites[k].action);
      }
      w.u32(f.ehTypes.n);
      for (uint32_t k = 0; k < f.ehTypes.n; k++)
        w.i32(f.ehTypes[k]);
      w.u32(f.ehActions.n);
      for (uint32_t k = 0; k < f.ehActions.n; k++) {
        w.i32(f.ehActions[k].first);
        w.i32(f.ehActions[k].second);
      }
    }

    // Relocations
    w.u32(o.relocs.n);
    for (uint32_t i = 0; i < o.relocs.n; i++) {
      w.u32(o.relocs[i].off);
      w.u16(o.relocs[i].kind);
      w.u8(o.relocs[i].skind);
      w.u32(o.relocs[i].sym);
      w.i64(o.relocs[i].addend);
    }
    w.u32(o.dataRelocs.n);
    for (uint32_t i = 0; i < o.dataRelocs.n; i++) {
      w.u8(o.dataRelocs[i].sect);
      w.u64(o.dataRelocs[i].off);
      w.u8(o.dataRelocs[i].skind);
      w.u32(o.dataRelocs[i].sym);
      w.i64(o.dataRelocs[i].addend);
    }

    // Safepoints, PatchSites, TrapTable
    w.u32(o.safepoints.n);
    for (uint32_t i = 0; i < o.safepoints.n; i++) {
      w.u32(o.safepoints[i].off);
      w.u32(o.safepoints[i].id);
      w.u32(o.safepoints[i].locOff);
      w.u32(o.safepoints[i].locCnt);
    }
    w.u32(o.safepointLocs.n);
    for (uint32_t i = 0; i < o.safepointLocs.n; i++) {
      w.u8(o.safepointLocs[i].kind);
      w.u8(o.safepointLocs[i].reg);
      w.i32(o.safepointLocs[i].slotOff);
    }
    w.u32(o.patchSites.n);
    for (uint32_t i = 0; i < o.patchSites.n; i++) {
      w.u32(o.patchSites[i].codeOff);
      w.u32(o.patchSites[i].tag);
    }
    w.u32(o.trapTable.n);
    for (uint32_t i = 0; i < o.trapTable.n; i++) {
      w.u32(o.trapTable[i].faultOff);
      w.u32(o.trapTable[i].handlerOff);
    }

    // Compute payload checksum and patch header.
    uint64_t csum = fnvInit();
    fnvMixBytes(csum, out.data() + csumOff + 8, out.size() - (csumOff + 8));
    for (int i = 0; i < 8; i++)
      out[csumOff + (size_t)i] = (uint8_t)((csum >> (i * 8)) & 0xffu);
    return true;
  }

  // Deserialize a relocatable Obj from bytes, validating magic/version/target/key/checksum.
  static bool deserializeObj(const uint8_t* data, size_t len, uint64_t expectTargetFp, uint64_t expectKeyHash,
                             Obj& out) {
    Reader r{data, len, 0};
    uint32_t magic = 0, ver = 0;
    uint64_t tfp = 0, kh = 0, csum = 0;
    if (!r.u32(magic) || !r.u32(ver) || !r.u64(tfp) || !r.u64(kh) || !r.u64(csum))
      return false;
    if (magic != OBJ_MAGIC || ver != FORMAT_VER || tfp != expectTargetFp || kh != expectKeyHash)
      return false;
    uint64_t gotCsum = fnvInit();
    fnvMixBytes(gotCsum, data + r.pos, len - r.pos);
    if (gotCsum != csum)
      return false;

    // String table -> intern into current process strtab.
    uint32_t nStr = 0;
    if (!r.u32(nStr) || nStr > (1u << 22))
      return false;
    std::vector<Sym> syms(nStr + 1, 0);
    for (uint32_t i = 1; i <= nStr; i++) {
      uint32_t slen = 0;
      if (!r.u32(slen) || slen > len - r.pos)
        return false;
      std::string_view sv(reinterpret_cast<const char*>(data + r.pos), slen);
      r.pos += slen;
      syms[i] = strtab.intern(sv);
    }
    auto getSym = [&](uint32_t id, Sym& dst) -> bool {
      if (id >= syms.size())
        return false;
      dst = syms[id];
      return true;
    };

    Obj o;
    uint8_t bShrinks = 0, bNearGp = 0, bImpW = 0, bEmitEh = 0;
    if (!r.u32(o.startOff) || !r.u32(o.startSize) || !r.u32(o.textAlign) || !r.u32(o.usedAlign) || !r.u8(o.padByte) ||
        !r.u8(bShrinks) || !r.u8(bNearGp) || !r.u8(bImpW) || !r.u8(bEmitEh) || !r.u64(o.bss) || !r.u64(o.tbss) ||
        !r.u32(o.tlsAlign) || !r.u64(o.nearOff) || !r.i32(o.initArray) || !r.i32(o.finiArray) || !r.i32(o.dllMain) ||
        !r.i32(o.initFn) || !r.i32(o.got) || !r.i64(o.ehSyms))
      return false;
    o.shrinks = bShrinks != 0;
    o.nearGp = bNearGp != 0;
    o.importWords = bImpW != 0;
    o.emitEhFrame = bEmitEh != 0;

    if (!r.byteVec(o.text) || !r.byteVec(o.rodata) || !r.byteVec(o.data) || !r.byteVec(o.relro) || !r.byteVec(o.tdata))
      return false;

    uint32_t n = 0;
    if (!r.u32(n) || n > (1u << 22))
      return false;
    o.literalWords.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.u32(o.literalWords[i]))
        return false;

    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.imports.resize(n);
    for (uint32_t i = 0; i < n; i++) {
      uint32_t sid = 0;
      if (!r.u32(sid) || !getSym(sid, o.imports[i]))
        return false;
    }

    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.iatSlot.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.u32(o.iatSlot[i]))
        return false;

    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.importArgs.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.i32(o.importArgs[i]))
        return false;

    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.fdesc.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.i64(o.fdesc[i]))
        return false;

    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.dataSec.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.u8(o.dataSec[i]))
        return false;

    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.dataOff.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.u64(o.dataOff[i]))
        return false;

    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.dataSize.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.u64(o.dataSize[i]))
        return false;

    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.dataExport.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.u8(o.dataExport[i]))
        return false;

    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.dataHidden.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.u8(o.dataHidden[i]))
        return false;

    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.dataTls.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.u8(o.dataTls[i]))
        return false;

    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.dataName.resize(n);
    for (uint32_t i = 0; i < n; i++) {
      uint32_t sid = 0;
      if (!r.u32(sid) || !getSym(sid, o.dataName[i]))
        return false;
    }

    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.dataSection.resize(n);
    for (uint32_t i = 0; i < n; i++) {
      uint32_t sid = 0;
      if (!r.u32(sid) || !getSym(sid, o.dataSection[i]))
        return false;
    }

    // Functions
    uint32_t nFuncs = 0;
    if (!r.u32(nFuncs) || nFuncs > (1u << 20))
      return false;
    o.funcs.resize(nFuncs);
    for (uint32_t i = 0; i < nFuncs; i++) {
      ObjFunc& f = o.funcs[i];
      uint32_t sn = 0, ss = 0, sa = 0;
      uint8_t fl = 0;
      if (!r.u32(sn) || !r.u32(ss) || !r.u32(sa) || !getSym(sn, f.name) || !getSym(ss, f.section) ||
          !getSym(sa, f.alias) || !r.u32(f.off) || !r.u32(f.size) || !r.u32(f.align) || !r.u8(fl) ||
          !r.u8(f.other) || !r.u32(f.line) || !r.u32(f.file))
        return false;
      f.emitted = (fl & 1u) != 0;
      f.local = (fl & 2u) != 0;
      f.weak = (fl & 4u) != 0;
      uint32_t nc = 0;
      if (!r.u32(nc) || nc > (1u << 20))
        return false;
      f.cfi.resize(nc);
      for (uint32_t k = 0; k < nc; k++)
        if (!r.u32(f.cfi[k].off) || !r.u8(f.cfi[k].kind) || !r.u16(f.cfi[k].reg) || !r.i32(f.cfi[k].val))
          return false;
      uint32_t ns = 0;
      if (!r.u32(ns) || ns > (1u << 20))
        return false;
      f.slotFb.resize(ns);
      for (uint32_t k = 0; k < ns; k++)
        if (!r.i64(f.slotFb[k]))
          return false;
      uint32_t ne = 0;
      if (!r.u32(ne) || ne > (1u << 20))
        return false;
      f.ehSites.resize(ne);
      for (uint32_t k = 0; k < ne; k++)
        if (!r.u32(f.ehSites[k].start) || !r.u32(f.ehSites[k].len) || !r.u32(f.ehSites[k].lp) ||
            !r.u32(f.ehSites[k].action))
          return false;
      uint32_t nt = 0;
      if (!r.u32(nt) || nt > (1u << 20))
        return false;
      f.ehTypes.resize(nt);
      for (uint32_t k = 0; k < nt; k++)
        if (!r.i32(f.ehTypes[k]))
          return false;
      uint32_t na = 0;
      if (!r.u32(na) || na > (1u << 20))
        return false;
      f.ehActions.resize(na);
      for (uint32_t k = 0; k < na; k++)
        if (!r.i32(f.ehActions[k].first) || !r.i32(f.ehActions[k].second))
          return false;
    }

    // Relocations
    if (!r.u32(n) || n > (1u << 22))
      return false;
    o.relocs.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.u32(o.relocs[i].off) || !r.u16(o.relocs[i].kind) || !r.u8(o.relocs[i].skind) ||
          !r.u32(o.relocs[i].sym) || !r.i64(o.relocs[i].addend))
        return false;

    if (!r.u32(n) || n > (1u << 22))
      return false;
    o.dataRelocs.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.u8(o.dataRelocs[i].sect) || !r.u64(o.dataRelocs[i].off) || !r.u8(o.dataRelocs[i].skind) ||
          !r.u32(o.dataRelocs[i].sym) || !r.i64(o.dataRelocs[i].addend))
        return false;

    // Safepoints, PatchSites, TrapTable
    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.safepoints.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.u32(o.safepoints[i].off) || !r.u32(o.safepoints[i].id) || !r.u32(o.safepoints[i].locOff) ||
          !r.u32(o.safepoints[i].locCnt))
        return false;

    if (!r.u32(n) || n > (1u << 22))
      return false;
    o.safepointLocs.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.u8(o.safepointLocs[i].kind) || !r.u8(o.safepointLocs[i].reg) || !r.i32(o.safepointLocs[i].slotOff))
        return false;

    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.patchSites.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.u32(o.patchSites[i].codeOff) || !r.u32(o.patchSites[i].tag))
        return false;

    if (!r.u32(n) || n > (1u << 20))
      return false;
    o.trapTable.resize(n);
    for (uint32_t i = 0; i < n; i++)
      if (!r.u32(o.trapTable[i].faultOff) || !r.u32(o.trapTable[i].handlerOff))
        return false;

    if (r.pos != len)
      return false;
    out = std::move(o);
    return true;
  }

  // Load cached relocatable Obj from `$RIVR_JIT_CACHE_DIR/<vmTag>_<keyHash>.opt`.
  bool loadObj(std::string_view vmTag, uint64_t targetFp, uint64_t keyHash, Obj& out) {
    if (!enabled())
      return false;
    std::string path = entryPath(vmTag, keyHash, "opt");
    std::vector<uint8_t> raw;
    if (!readAll(path, raw))
      return false;
    if (!deserializeObj(raw.data(), raw.size(), targetFp, keyHash, out))
      return false;
    objHits++;
    return true;
  }

  // Atomically save relocatable Obj to `$RIVR_JIT_CACHE_DIR/<vmTag>_<keyHash>.opt`.
  bool saveObj(std::string_view vmTag, uint64_t targetFp, uint64_t keyHash, const Obj& o) {
    if (!enabled())
      return false;
    std::vector<uint8_t> raw;
    if (!serializeObj(o, targetFp, keyHash, raw))
      return false;
    if (!writeAtomic(entryPath(vmTag, keyHash, "opt"), raw.data(), raw.size()))
      return false;
    objStores++;
    return true;
  }

  // Compile-or-load drop-in replacement for jitCompileIR() when a module is relocatable.
  // On warm-start hit: deserializes cached Obj and loads directly into JitImage (zero compileIR!).
  // On miss: compiles to Obj, persists to disk, then loads into JitImage.
  bool compileOrLoad(std::string_view vmTag, uint64_t keyHash, IRModule& M, Target& T, const CompileOptions& opt,
                     JitImage& img, Obj& o, StrBuf* err = nullptr, const Vec<JitSym>* hostSyms = nullptr,
                     const Vec<const char*>* needed = nullptr, JitCodeCache* cache = nullptr,
                     bool allowStore = true) {
    if (!enabled() || opt.debug || opt.dumpIr || opt.dumpMir || opt.dumpAsm)
      return jitCompileIR(M, T, opt, img, o, err, hostSyms, needed, cache);
    uint64_t tfp = targetFingerprint(T, opt);
    if (loadObj(vmTag, tfp, keyHash, o)) {
      if (jitLoadObj(o, T, opt.debug, img, err, hostSyms, needed, cache))
        return true;
      // Corrupted or incompatible cached object: fall through to fresh compile.
      o = Obj{};
    }
    objMisses++;
    if (!jitCompileIRToObj(M, T, opt, o, err))
      return false;
    if (allowStore)
      saveObj(vmTag, tfp, keyHash, o);
    return jitLoadObj(o, T, opt.debug, img, err, hostSyms, needed, cache);
  }

  // Load FX!32 execution profile (.prf) for a guest program/module hash.
  bool loadProfile(std::string_view vmTag, uint64_t progHash, VmProfile& out) {
    if (!enabled())
      return false;
    std::vector<uint8_t> raw;
    if (!readAll(entryPath(vmTag, progHash, "prf"), raw))
      return false;
    Reader r{raw.data(), raw.size(), 0};
    uint32_t magic = 0, ver = 0, count = 0;
    uint64_t ph = 0, csum = 0;
    if (!r.u32(magic) || !r.u32(ver) || !r.u64(ph) || !r.u64(csum) || !r.u32(count))
      return false;
    if (magic != PROF_MAGIC || ver != FORMAT_VER || ph != progHash || count > (1u << 20))
      return false;
    uint64_t gotCsum = fnvInit();
    fnvMixBytes(gotCsum, raw.data() + 24, raw.size() - 24);
    if (gotCsum != csum)
      return false;
    for (uint32_t i = 0; i < count; i++) {
      VmProfileEntry e;
      uint32_t nShapes = 0;
      if (!r.u64(e.funcHash) || !r.u32(e.callCount) || !r.u32(e.loopHits) || !r.u8(e.tier) || !r.u8(e.flags) ||
          !r.u32(nShapes) || nShapes > 1024)
        return false;
      e.observedShapes.resize(nShapes);
      for (uint32_t k = 0; k < nShapes; k++)
        if (!r.u64(e.observedShapes[k]))
          return false;
      out.entries[e.funcHash] = std::move(e);
    }
    if (r.pos != raw.size())
      return false;
    profLoads++;
    return true;
  }

  // Save FX!32 execution profile (.prf) atomically.
  bool saveProfile(std::string_view vmTag, uint64_t progHash, const VmProfile& prof) {
    if (!enabled() || prof.entries.empty())
      return false;
    std::vector<uint8_t> out;
    out.reserve(64 + prof.entries.size() * 32);
    Writer w{out};
    w.u32(PROF_MAGIC);
    w.u32(FORMAT_VER);
    w.u64(progHash);
    size_t csumOff = out.size();
    w.u64(0);
    w.u32((uint32_t)prof.entries.size());
    for (const auto& kv : prof.entries) {
      const VmProfileEntry& e = kv.second;
      w.u64(e.funcHash);
      w.u32(e.callCount);
      w.u32(e.loopHits);
      w.u8(e.tier);
      w.u8(e.flags);
      uint32_t ns = (uint32_t)std::min<size_t>(e.observedShapes.size(), 1024);
      w.u32(ns);
      for (uint32_t k = 0; k < ns; k++)
        w.u64(e.observedShapes[k]);
    }
    uint64_t csum = fnvInit();
    fnvMixBytes(csum, out.data() + csumOff + 8, out.size() - (csumOff + 8));
    for (int i = 0; i < 8; i++)
      out[csumOff + (size_t)i] = (uint8_t)((csum >> (i * 8)) & 0xffu);
    if (!writeAtomic(entryPath(vmTag, progHash, "prf"), out.data(), out.size()))
      return false;
    profStores++;
    return true;
  }

private:
  std::string dir_;

  struct Writer {
    std::vector<uint8_t>& buf;
    void u8(uint8_t v) { buf.push_back(v); }
    void u16(uint16_t v) {
      buf.push_back((uint8_t)(v & 0xffu));
      buf.push_back((uint8_t)((v >> 8) & 0xffu));
    }
    void u32(uint32_t v) {
      for (int i = 0; i < 4; i++)
        buf.push_back((uint8_t)((v >> (i * 8)) & 0xffu));
    }
    void i32(int32_t v) { u32((uint32_t)v); }
    void u64(uint64_t v) {
      for (int i = 0; i < 8; i++)
        buf.push_back((uint8_t)((v >> (i * 8)) & 0xffu));
    }
    void i64(int64_t v) { u64((uint64_t)v); }
    void bytes(const void* p, size_t n) {
      if (!n)
        return;
      const uint8_t* b = static_cast<const uint8_t*>(p);
      buf.insert(buf.end(), b, b + n);
    }
    void byteVec(const Vec<uint8_t>& v) {
      u32(v.n);
      if (v.n)
        bytes(v.p, v.n);
    }
  };

  struct Reader {
    const uint8_t* p;
    size_t len;
    size_t pos;
    bool u8(uint8_t& v) {
      if (pos + 1 > len)
        return false;
      v = p[pos++];
      return true;
    }
    bool u16(uint16_t& v) {
      if (pos + 2 > len)
        return false;
      v = (uint16_t)p[pos] | ((uint16_t)p[pos + 1] << 8);
      pos += 2;
      return true;
    }
    bool u32(uint32_t& v) {
      if (pos + 4 > len)
        return false;
      v = (uint32_t)p[pos] | ((uint32_t)p[pos + 1] << 8) | ((uint32_t)p[pos + 2] << 16) | ((uint32_t)p[pos + 3] << 24);
      pos += 4;
      return true;
    }
    bool i32(int32_t& v) {
      uint32_t u = 0;
      if (!u32(u))
        return false;
      v = (int32_t)u;
      return true;
    }
    bool u64(uint64_t& v) {
      if (pos + 8 > len)
        return false;
      v = 0;
      for (int i = 0; i < 8; i++)
        v |= ((uint64_t)p[pos + (size_t)i]) << (i * 8);
      pos += 8;
      return true;
    }
    bool i64(int64_t& v) {
      uint64_t u = 0;
      if (!u64(u))
        return false;
      v = (int64_t)u;
      return true;
    }
    bool byteVec(Vec<uint8_t>& v) {
      uint32_t n = 0;
      if (!u32(n) || n > len - pos)
        return false;
      v.resize(n);
      if (n) {
        std::memcpy(v.p, p + pos, n);
        pos += n;
      }
      return true;
    }
  };

  std::string entryPath(std::string_view vmTag, uint64_t keyHash, const char* ext) const {
    char hex[32];
    std::snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)keyHash);
    std::string p = dir_;
    p.push_back('/');
    p.append(vmTag.data(), vmTag.size());
    p.push_back('_');
    p.append(hex);
    p.push_back('.');
    p.append(ext);
    return p;
  }

  static void ensureDir(const std::string& d) {
    if (d.empty())
      return;
    for (size_t i = 1; i <= d.size(); i++) {
      if (i == d.size() || d[i] == '/' || d[i] == '\\') {
        std::string sub = d.substr(0, i);
        if (!sub.empty()) {
#ifdef _WIN32
          _mkdir(sub.c_str());
#else
          ::mkdir(sub.c_str(), 0755);
#endif
        }
      }
    }
  }

  static bool readAll(const std::string& path, std::vector<uint8_t>& out) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp)
      return false;
    if (std::fseek(fp, 0, SEEK_END) != 0) {
      std::fclose(fp);
      return false;
    }
    long sz = std::ftell(fp);
    if (sz <= 0 || sz > (64l << 20) || std::fseek(fp, 0, SEEK_SET) != 0) {
      std::fclose(fp);
      return false;
    }
    out.resize((size_t)sz);
    size_t got = std::fread(out.data(), 1, (size_t)sz, fp);
    std::fclose(fp);
    return got == (size_t)sz;
  }

  static bool writeAtomic(const std::string& path, const uint8_t* data, size_t len) {
    char tmpBuf[64];
#ifdef _WIN32
    std::snprintf(tmpBuf, sizeof(tmpBuf), ".tmp.%d", (int)_getpid());
#else
    std::snprintf(tmpBuf, sizeof(tmpBuf), ".tmp.%lld", (long long)::getpid());
#endif
    std::string tmpPath = path + tmpBuf;
    FILE* fp = std::fopen(tmpPath.c_str(), "wb");
    if (!fp)
      return false;
    bool ok = (len == 0) || (std::fwrite(data, 1, len, fp) == len);
    if (std::fclose(fp) != 0)
      ok = false;
    if (!ok) {
      std::remove(tmpPath.c_str());
      return false;
    }
    if (std::rename(tmpPath.c_str(), path.c_str()) != 0) {
      std::remove(tmpPath.c_str());
      return false;
    }
    return true;
  }
};
