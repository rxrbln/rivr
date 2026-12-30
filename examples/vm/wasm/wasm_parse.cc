// rivr - WebAssembly 2.0 + SIMD + Threads binary parser & validator
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "wasm.h"
#include <unordered_set>

namespace rivr_wasm {

namespace {

constexpr uint32_t MAX_FUNC_LOCALS = 1u << 20;

struct Reader {
  const uint8_t* p;
  size_t n;
  size_t pos = 0;

  bool eof() const { return pos >= n; }

  bool readByte(uint8_t& out) {
    if (pos >= n)
      return false;
    out = p[pos++];
    return true;
  }

  bool skip(size_t len) {
    if (len > n - pos)
      return false;
    pos += len;
    return true;
  }

  bool readU32(uint32_t& out) {
    uint32_t r = 0;
    unsigned shift = 0;
    for (int i = 0; i < 5; i++) {
      uint8_t b = 0;
      if (!readByte(b))
        return false;
      if (i == 4 && (b & 0xF0) != 0)
        return false;
      r |= (uint32_t)(b & 0x7F) << shift;
      if ((b & 0x80) == 0) {
        out = r;
        return true;
      }
      shift += 7;
    }
    return false;
  }

  bool readI32(int32_t& out) {
    uint32_t r = 0;
    unsigned shift = 0;
    for (int i = 0; i < 5; i++) {
      uint8_t b = 0;
      if (!readByte(b))
        return false;
      if (i == 4) {
        if ((b & 0x80) != 0)
          return false;
        uint8_t sign = b & 0x08;
        if ((sign == 0 && (b & 0x70) != 0) || (sign != 0 && (b & 0x70) != 0x70))
          return false;
      }
      r |= (uint32_t)(b & 0x7F) << shift;
      shift += 7;
      if ((b & 0x80) == 0) {
        if (shift < 32 && (b & 0x40))
          r |= (~0u << shift);
        out = (int32_t)r;
        return true;
      }
    }
    return false;
  }

  bool readI64(int64_t& out) {
    uint64_t r = 0;
    unsigned shift = 0;
    for (int i = 0; i < 10; i++) {
      uint8_t b = 0;
      if (!readByte(b))
        return false;
      if (i == 9 && b != 0x00 && b != 0x7F)
        return false;
      r |= (uint64_t)(b & 0x7F) << shift;
      shift += 7;
      if ((b & 0x80) == 0) {
        if (shift < 64 && (b & 0x40))
          r |= (~0ull << shift);
        out = (int64_t)r;
        return true;
      }
    }
    return false;
  }

  bool readValType(ValType& out) {
    uint8_t b = 0;
    if (!readByte(b) || !isValTypeByte(b))
      return false;
    out = (ValType)b;
    return true;
  }

  bool readRefType(ValType& out) {
    uint8_t b = 0;
    if (!readByte(b))
      return false;
    ValType t = (ValType)b;
    if (!isRefType(t))
      return false;
    out = t;
    return true;
  }

  bool readStr(std::string& out) {
    uint32_t len = 0;
    if (!readU32(len) || len > n - pos)
      return false;
    out.assign((const char*)(p + pos), len);
    pos += len;
    return true;
  }

  bool readTableLimits(Limits& lim) {
    uint8_t flags = 0;
    if (!readByte(flags) || (flags != 0x00 && flags != 0x01))
      return false;
    if (!readU32(lim.min))
      return false;
    lim.shared = false;
    lim.hasMax = (flags == 0x01);
    if (lim.hasMax) {
      if (!readU32(lim.max) || lim.min > lim.max)
        return false;
    } else {
      lim.max = 0xFFFFFFFFu;
    }
    return true;
  }

  bool readMemLimits(Limits& lim) {
    uint8_t flags = 0;
    if (!readByte(flags) || (flags != 0x00 && flags != 0x01 && flags != 0x03))
      return false;
    if (!readU32(lim.min) || lim.min > Memory::MAX_PAGES)
      return false;
    lim.hasMax = (flags & 0x01) != 0;
    lim.shared = (flags & 0x02) != 0;
    if (lim.shared && !lim.hasMax)
      return false;
    if (lim.hasMax) {
      if (!readU32(lim.max) || lim.max > Memory::MAX_PAGES || lim.min > lim.max)
        return false;
    } else {
      lim.max = Memory::MAX_PAGES;
    }
    return true;
  }

  bool readConstExpr(ConstExpr& out) {
    size_t startPos = pos;
    while (true) {
      uint8_t op = 0;
      if (!readByte(op))
        return false;
      if (op == 0x0B) {
        size_t endPos = pos - 1;
        if (endPos == startPos)
          return false;
        out.code.assign(p + startPos, p + endPos);
        return true;
      }
      switch (op) {
      case 0x41: {  // i32.const
        int32_t v = 0;
        if (!readI32(v))
          return false;
        break;
      }
      case 0x42: {  // i64.const
        int64_t v = 0;
        if (!readI64(v))
          return false;
        break;
      }
      case 0x43:  // f32.const
        if (!skip(4))
          return false;
        break;
      case 0x44:  // f64.const
        if (!skip(8))
          return false;
        break;
      case 0x23: {  // global.get
        uint32_t idx = 0;
        if (!readU32(idx))
          return false;
        break;
      }
      case 0xD0: {  // ref.null
        ValType rt = ValType::FuncRef;
        if (!readRefType(rt))
          return false;
        break;
      }
      case 0xD2: {  // ref.func
        uint32_t idx = 0;
        if (!readU32(idx))
          return false;
        break;
      }
      case 0xFD: {  // SIMD prefix: v128.const (0x0C)
        uint32_t subop = 0;
        if (!readU32(subop) || subop != 0x0C || !skip(16))
          return false;
        break;
      }
      case 0x6A:  // i32.add
      case 0x6B:  // i32.sub
      case 0x6C:  // i32.mul
      case 0x7C:  // i64.add
      case 0x7D:  // i64.sub
      case 0x7E:  // i64.mul
        break;
      default:
        return false;
      }
    }
  }
};

// Wasm 2.0 section order rank: DataCount (12) sits between Element (9) and Code (10).
int sectionOrderRank(uint8_t secId) {
  switch (secId) {
  case 1: return 1;
  case 2: return 2;
  case 3: return 3;
  case 4: return 4;
  case 5: return 5;
  case 6: return 6;
  case 7: return 7;
  case 8: return 8;
  case 9: return 9;
  case 12: return 10;
  case 10: return 11;
  case 11: return 12;
  default: return -1;
  }
}

}  // namespace

bool parseModule(const uint8_t* data, size_t size, Module& out, std::string* err) {
  auto fail = [&](const char* msg) {
    if (err)
      *err = msg;
    return false;
  };
  if (!data || size < 8 || data[0] != 0x00 || data[1] != 'a' || data[2] != 's' || data[3] != 'm')
    return fail("invalid wasm magic");
  if (data[4] != 1 || data[5] != 0 || data[6] != 0 || data[7] != 0)
    return fail("unsupported wasm version");

  out = Module{};
  std::vector<uint32_t> funcTypeIndices;
  int lastRank = 0;
  Reader r{data, size, 8};

  while (!r.eof()) {
    uint8_t secId = 0;
    uint32_t secSize = 0;
    if (!r.readByte(secId) || !r.readU32(secSize) || secSize > r.n - r.pos)
      return fail("truncated section");
    Reader s{r.p + r.pos, secSize, 0};
    r.pos += secSize;

    if (secId != 0) {
      int rank = sectionOrderRank(secId);
      if (rank < 0)
        return fail("unknown section id");
      if (rank <= lastRank)
        return fail("section out of order or duplicate");
      lastRank = rank;
    }

    switch (secId) {
    case 0: {  // Custom
      CustomSection cs;
      if (!s.readStr(cs.name))
        return fail("bad custom section name");
      cs.bytes.assign(s.p + s.pos, s.p + s.n);
      out.customSections.push_back(std::move(cs));
      break;
    }
    case 1: {  // Type
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad type section");
      out.types.resize(cnt);
      for (uint32_t i = 0; i < cnt; i++) {
        uint8_t tag = 0;
        if (!s.readByte(tag) || tag != 0x60)
          return fail("bad func type tag");
        uint32_t np = 0, nr = 0;
        if (!s.readU32(np))
          return fail("bad param count");
        out.types[i].params.resize(np);
        for (uint32_t j = 0; j < np; j++)
          if (!s.readValType(out.types[i].params[j]))
            return fail("bad param type");
        if (!s.readU32(nr))
          return fail("bad result count");
        out.types[i].results.resize(nr);
        for (uint32_t j = 0; j < nr; j++)
          if (!s.readValType(out.types[i].results[j]))
            return fail("bad result type");
      }
      if (!s.eof())
        return fail("trailing bytes in type section");
      break;
    }
    case 2: {  // Import
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad import section");
      for (uint32_t i = 0; i < cnt; i++) {
        Import imp;
        if (!s.readStr(imp.module) || !s.readStr(imp.name) || !s.readByte(imp.kind))
          return fail("bad import entry");
        if (imp.kind == 0) {
          if (!s.readU32(imp.typeIdx) || imp.typeIdx >= out.types.size())
            return fail("bad func import");
          out.numImportedFuncs++;
        } else if (imp.kind == 1) {
          if (!s.readRefType(imp.tableElemType) || !s.readTableLimits(imp.tableLimits))
            return fail("bad table import");
          out.numImportedTables++;
        } else if (imp.kind == 2) {
          if (!s.readMemLimits(imp.memLimits))
            return fail("bad memory import");
          out.numImportedMems++;
        } else if (imp.kind == 3) {
          uint8_t mut = 0;
          if (!s.readValType(imp.globalType) || !s.readByte(mut) || mut > 1)
            return fail("bad global import");
          imp.globalMut = (mut != 0);
          out.numImportedGlobals++;
        } else {
          return fail("unknown import kind");
        }
        out.imports.push_back(std::move(imp));
      }
      if (!s.eof())
        return fail("trailing bytes in import section");
      break;
    }
    case 3: {  // Function
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad function section");
      funcTypeIndices.resize(cnt);
      for (uint32_t i = 0; i < cnt; i++)
        if (!s.readU32(funcTypeIndices[i]) || funcTypeIndices[i] >= out.types.size())
          return fail("bad func type index");
      if (!s.eof())
        return fail("trailing bytes in function section");
      break;
    }
    case 4: {  // Table
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad table section");
      for (uint32_t i = 0; i < cnt; i++) {
        TableDef t;
        if (!s.readRefType(t.elemType) || !s.readTableLimits(t.limits))
          return fail("bad table entry");
        out.tables.push_back(t);
      }
      if (!s.eof())
        return fail("trailing bytes in table section");
      break;
    }
    case 5: {  // Memory
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad memory section");
      for (uint32_t i = 0; i < cnt; i++) {
        MemDef m;
        if (!s.readMemLimits(m.limits))
          return fail("bad memory entry");
        out.memories.push_back(m);
      }
      if (!s.eof())
        return fail("trailing bytes in memory section");
      break;
    }
    case 6: {  // Global
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad global section");
      for (uint32_t i = 0; i < cnt; i++) {
        GlobalDef g;
        uint8_t mut = 0;
        if (!s.readValType(g.type) || !s.readByte(mut) || mut > 1 || !s.readConstExpr(g.init))
          return fail("bad global entry");
        g.mut_ = (mut != 0);
        out.globals.push_back(std::move(g));
      }
      if (!s.eof())
        return fail("trailing bytes in global section");
      break;
    }
    case 7: {  // Export
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad export section");
      for (uint32_t i = 0; i < cnt; i++) {
        Export ex;
        if (!s.readStr(ex.name) || !s.readByte(ex.kind) || ex.kind > 3 || !s.readU32(ex.index))
          return fail("bad export entry");
        out.exports.push_back(std::move(ex));
      }
      if (!s.eof())
        return fail("trailing bytes in export section");
      break;
    }
    case 8: {  // Start
      uint32_t idx = 0;
      if (!s.readU32(idx) || !s.eof())
        return fail("bad start section");
      out.startFunc = (int64_t)idx;
      break;
    }
    case 9: {  // Element (Wasm 2.0 flags 0..7)
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad element section");
      for (uint32_t i = 0; i < cnt; i++) {
        uint32_t flags = 0;
        if (!s.readU32(flags) || flags > 7)
          return fail("bad element segment flags");
        ElemSeg seg;
        bool isActive = (flags & 1u) == 0;
        bool hasExplicitTableOrDecl = (flags & 2u) != 0;
        seg.usesExprs = (flags & 4u) != 0;

        if (isActive) {
          seg.mode = 0;
          if (hasExplicitTableOrDecl) {
            if (!s.readU32(seg.tableIdx))
              return fail("bad element table index");
          } else {
            seg.tableIdx = 0;
          }
          if (!s.readConstExpr(seg.offset))
            return fail("bad element offset expr");
        } else {
          seg.mode = hasExplicitTableOrDecl ? 2 : 1;
        }

        if (isActive && !hasExplicitTableOrDecl) {
          seg.elemType = ValType::FuncRef;
        } else if (!seg.usesExprs) {
          uint8_t elemKind = 0;
          if (!s.readByte(elemKind) || elemKind != 0x00)
            return fail("bad element kind");
          seg.elemType = ValType::FuncRef;
        } else {
          if (!s.readRefType(seg.elemType))
            return fail("bad element reftype");
        }

        uint32_t nElems = 0;
        if (!s.readU32(nElems))
          return fail("bad element count");
        if (!seg.usesExprs) {
          seg.funcIndices.resize(nElems);
          for (uint32_t j = 0; j < nElems; j++)
            if (!s.readU32(seg.funcIndices[j]))
              return fail("bad element func index");
        } else {
          seg.elemExprs.resize(nElems);
          for (uint32_t j = 0; j < nElems; j++)
            if (!s.readConstExpr(seg.elemExprs[j]))
              return fail("bad element init expr");
        }
        out.elems.push_back(std::move(seg));
      }
      if (!s.eof())
        return fail("trailing bytes in element section");
      break;
    }
    case 12: {  // DataCount
      uint32_t cnt = 0;
      if (!s.readU32(cnt) || !s.eof())
        return fail("bad data count section");
      out.dataCount = (int64_t)cnt;
      break;
    }
    case 10: {  // Code
      uint32_t cnt = 0;
      if (!s.readU32(cnt) || cnt != funcTypeIndices.size())
        return fail("function and code section count mismatch");
      out.funcs.resize(cnt);
      for (uint32_t i = 0; i < cnt; i++) {
        uint32_t bodySize = 0;
        if (!s.readU32(bodySize) || bodySize > s.n - s.pos)
          return fail("truncated code body");
        Reader b{s.p + s.pos, bodySize, 0};
        s.pos += bodySize;
        FuncBody& fb = out.funcs[i];
        fb.typeIdx = funcTypeIndices[i];
        uint32_t declCnt = 0;
        if (!b.readU32(declCnt))
          return fail("bad local decl count");
        for (uint32_t j = 0; j < declCnt; j++) {
          uint32_t nloc = 0;
          ValType vt = ValType::I32;
          if (!b.readU32(nloc) || !b.readValType(vt))
            return fail("bad local decl");
          if (nloc > MAX_FUNC_LOCALS || fb.locals.size() > MAX_FUNC_LOCALS - nloc)
            return fail("too many locals");
          fb.locals.insert(fb.locals.end(), nloc, vt);
        }
        fb.code.assign(b.p + b.pos, b.p + b.n);
      }
      if (!s.eof())
        return fail("trailing bytes in code section");
      break;
    }
    case 11: {  // Data (Wasm 2.0 flags 0..2)
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad data section");
      for (uint32_t i = 0; i < cnt; i++) {
        uint32_t flags = 0;
        if (!s.readU32(flags))
          return fail("bad data segment flags");
        DataSeg seg;
        if (flags == 0) {
          seg.mode = 0;
          seg.memIdx = 0;
          if (!s.readConstExpr(seg.offset))
            return fail("bad data offset expr");
        } else if (flags == 1) {
          seg.mode = 1;
          seg.memIdx = 0;
        } else if (flags == 2) {
          seg.mode = 0;
          if (!s.readU32(seg.memIdx) || !s.readConstExpr(seg.offset))
            return fail("bad data segment header");
        } else {
          return fail("invalid data segment flags");
        }
        uint32_t dlen = 0;
        if (!s.readU32(dlen) || dlen > s.n - s.pos)
          return fail("bad data segment bytes");
        seg.bytes.assign(s.p + s.pos, s.p + s.pos + dlen);
        s.pos += dlen;
        out.datas.push_back(std::move(seg));
      }
      if (!s.eof())
        return fail("trailing bytes in data section");
      break;
    }
    default:
      return fail("unknown section id");
    }
  }

  if (out.funcs.size() != funcTypeIndices.size())
    return fail("function and code section count mismatch");
  if (out.dataCount >= 0 && (size_t)out.dataCount != out.datas.size())
    return fail("data count section mismatch");

  // Compute structural canonical type index for call_indirect type matching.
  out.canonType.resize(out.types.size());
  for (uint32_t i = 0; i < out.types.size(); i++) {
    out.canonType[i] = i;
    for (uint32_t j = 0; j < i; j++) {
      if (out.types[i] == out.types[j]) {
        out.canonType[i] = j;
        break;
      }
    }
  }
  return true;
}

bool validate(const uint8_t* data, size_t size, std::string* err) {
  auto fail = [&](const char* msg) {
    if (err)
      *err = msg;
    return false;
  };
  Module mod;
  if (!parseModule(data, size, mod, err))
    return false;

  uint32_t totalFuncs = mod.numImportedFuncs + (uint32_t)mod.funcs.size();
  uint32_t totalTables = mod.numImportedTables + (uint32_t)mod.tables.size();
  uint32_t totalMems = mod.numImportedMems + (uint32_t)mod.memories.size();
  uint32_t totalGlobals = mod.numImportedGlobals + (uint32_t)mod.globals.size();

  auto funcTypeIdx = [&](uint32_t funcIdx) -> uint32_t {
    if (funcIdx < mod.numImportedFuncs) {
      uint32_t seen = 0;
      for (const Import& imp : mod.imports) {
        if (imp.kind == 0) {
          if (seen == funcIdx)
            return imp.typeIdx;
          seen++;
        }
      }
    }
    return mod.funcs[funcIdx - mod.numImportedFuncs].typeIdx;
  };

  for (const Import& imp : mod.imports) {
    if (imp.kind == 0 && imp.typeIdx >= mod.types.size())
      return fail("import type index out of range");
    if (imp.kind == 2 && imp.memLimits.shared && !imp.memLimits.hasMax)
      return fail("shared memory requires maximum");
  }
  for (const MemDef& m : mod.memories)
    if (m.limits.shared && !m.limits.hasMax)
      return fail("shared memory requires maximum");
  for (const FuncBody& fb : mod.funcs) {
    if (fb.typeIdx >= mod.types.size())
      return fail("function type index out of range");
    if (fb.code.empty() || fb.code.back() != 0x0B)
      return fail("function body missing end opcode");
  }

  if (mod.startFunc >= 0) {
    if ((uint64_t)mod.startFunc >= totalFuncs)
      return fail("start function index out of range");
    uint32_t tidx = funcTypeIdx((uint32_t)mod.startFunc);
    if (tidx >= mod.types.size() || !mod.types[tidx].params.empty() || !mod.types[tidx].results.empty())
      return fail("start function must have [] -> [] signature");
  }

  std::unordered_set<std::string> exportNames;
  for (const Export& ex : mod.exports) {
    if (!exportNames.insert(ex.name).second)
      return fail("duplicate export name");
    if (ex.kind == 0 && ex.index >= totalFuncs)
      return fail("export func index out of range");
    if (ex.kind == 1 && ex.index >= totalTables)
      return fail("export table index out of range");
    if (ex.kind == 2 && ex.index >= totalMems)
      return fail("export memory index out of range");
    if (ex.kind == 3 && ex.index >= totalGlobals)
      return fail("export global index out of range");
  }

  for (const ElemSeg& seg : mod.elems) {
    if (seg.mode == 0 && seg.tableIdx >= totalTables)
      return fail("element segment table index out of range");
    for (uint32_t fidx : seg.funcIndices)
      if (fidx >= totalFuncs)
        return fail("element segment func index out of range");
  }

  for (const DataSeg& seg : mod.datas)
    if (seg.mode == 0 && seg.memIdx >= totalMems)
      return fail("data segment memory index out of range");

  return true;
}

}  // namespace rivr_wasm
