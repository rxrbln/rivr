// rivr - WebAssembly 2.0/3.0 + SIMD + Threads + EH + Memory64 binary parser & validator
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

  bool readU64(uint64_t& out) {
    uint64_t r = 0;
    unsigned shift = 0;
    for (int i = 0; i < 10; i++) {
      uint8_t b = 0;
      if (!readByte(b))
        return false;
      if (i == 9 && (b & 0xFE) != 0)
        return false;
      r |= (uint64_t)(b & 0x7F) << shift;
      if ((b & 0x80) == 0) {
        out = r;
        return true;
      }
      shift += 7;
    }
    return false;
  }

  bool readS33(int64_t& out) {
    uint64_t r = 0;
    unsigned shift = 0;
    for (int i = 0; i < 5; i++) {
      uint8_t b = 0;
      if (!readByte(b))
        return false;
      if (i == 4) {
        if ((b & 0x80) != 0)
          return false;
        uint8_t sign = b & 0x10;
        if ((sign == 0 && (b & 0x60) != 0) || (sign != 0 && (b & 0x60) != 0x60))
          return false;
      }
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
    if (!readByte(b))
      return false;
    if (b == 0x63 || b == 0x64) {  // typed reference (ref null ht / ref ht)
      int64_t ht = 0;
      if (!readS33(ht))
        return false;
      if (ht == -17)  // 0x6F externref
        out = ValType::ExternRef;
      else if (ht == -23)  // 0x69 exnref
        out = ValType::ExnRef;
      else
        out = ValType::FuncRef;
      return true;
    }
    if (!isValTypeByte(b))
      return false;
    out = (ValType)b;
    return true;
  }

  bool readRefType(ValType& out) {
    uint8_t b = 0;
    if (!readByte(b))
      return false;
    if (b == 0x63 || b == 0x64) {  // typed reference (ref null ht / ref ht)
      int64_t ht = 0;
      if (!readS33(ht))
        return false;
      if (ht == -17)
        out = ValType::ExternRef;
      else if (ht == -23)
        out = ValType::ExnRef;
      else
        out = ValType::FuncRef;
      return true;
    }
    ValType t = (ValType)b;
    if (!isRefType(t))
      return false;
    out = t;
    return true;
  }

  static bool isValidUtf8(const uint8_t* s, size_t len) {
    size_t i = 0;
    while (i < len) {
      uint8_t c = s[i];
      if (c < 0x80) {
        i++;
      } else if ((c & 0xE0) == 0xC0) {
        if (i + 1 >= len || (s[i + 1] & 0xC0) != 0x80 || c < 0xC2)
          return false;
        i += 2;
      } else if ((c & 0xF0) == 0xE0) {
        if (i + 2 >= len || (s[i + 1] & 0xC0) != 0x80 || (s[i + 2] & 0xC0) != 0x80)
          return false;
        if ((c == 0xE0 && s[i + 1] < 0xA0) || (c == 0xED && s[i + 1] >= 0xA0))
          return false;
        i += 3;
      } else if ((c & 0xF8) == 0xF0) {
        if (i + 3 >= len || (s[i + 1] & 0xC0) != 0x80 || (s[i + 2] & 0xC0) != 0x80 || (s[i + 3] & 0xC0) != 0x80)
          return false;
        if ((c == 0xF0 && s[i + 1] < 0x90) || (c == 0xF4 && s[i + 1] >= 0x90) || c > 0xF4)
          return false;
        i += 4;
      } else {
        return false;
      }
    }
    return true;
  }

  bool readStr(std::string& out) {
    uint32_t len = 0;
    if (!readU32(len) || len > n - pos)
      return false;
    if (!isValidUtf8(p + pos, len))
      return false;
    out.assign((const char*)(p + pos), len);
    pos += len;
    return true;
  }

  bool readTableLimits(Limits& lim) {
    uint8_t flags = 0;
    if (!readByte(flags) || (flags & ~0x05u) != 0)
      return false;
    lim.hasMax = (flags & 0x01) != 0;
    lim.shared = false;
    lim.is64 = (flags & 0x04) != 0;
    if (lim.is64) {
      if (!readU64(lim.min))
        return false;
      if (lim.hasMax) {
        if (!readU64(lim.max) || lim.min > lim.max)
          return false;
      } else {
        lim.max = 0xFFFFFFFFFFFFFFFFull;
      }
    } else {
      uint32_t min32 = 0;
      if (!readU32(min32))
        return false;
      lim.min = min32;
      if (lim.hasMax) {
        uint32_t max32 = 0;
        if (!readU32(max32) || min32 > max32)
          return false;
        lim.max = max32;
      } else {
        lim.max = 0xFFFFFFFFu;
      }
    }
    return true;
  }

  bool readMemLimits(Limits& lim) {
    uint8_t flags = 0;
    if (!readByte(flags) || (flags & ~0x07u) != 0)
      return false;
    lim.hasMax = (flags & 0x01) != 0;
    lim.shared = (flags & 0x02) != 0;
    lim.is64 = (flags & 0x04) != 0;
    if (lim.shared && !lim.hasMax)
      return false;
    uint64_t cap = lim.is64 ? Memory::MAX_PAGES_64 : Memory::MAX_PAGES;
    if (lim.is64) {
      if (!readU64(lim.min) || lim.min > cap)
        return false;
      if (lim.hasMax) {
        if (!readU64(lim.max) || lim.max > cap || lim.min > lim.max)
          return false;
      } else {
        lim.max = cap;
      }
    } else {
      uint32_t min32 = 0;
      if (!readU32(min32) || min32 > cap)
        return false;
      lim.min = min32;
      if (lim.hasMax) {
        uint32_t max32 = 0;
        if (!readU32(max32) || max32 > cap || min32 > max32)
          return false;
        lim.max = max32;
      } else {
        lim.max = cap;
      }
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

// Wasm 3.0 section order rank: Tag (13) sits between Memory (5) and Global (6);
// DataCount (12) sits between Element (9) and Code (10).
int sectionOrderRank(uint8_t secId) {
  switch (secId) {
  case 1: return 1;
  case 2: return 2;
  case 3: return 3;
  case 4: return 4;
  case 5: return 5;
  case 13: return 6;
  case 6: return 7;
  case 7: return 8;
  case 8: return 9;
  case 9: return 10;
  case 12: return 11;
  case 10: return 12;
  case 11: return 13;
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
    case 2: {  // Import (including Wasm 3.0 compact import encoding 0x7F/0x7E)
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad import section");
      auto readImportDesc = [&](Import& imp) -> const char* {
        if (imp.kind == 0) {
          if (!s.readU32(imp.typeIdx) || imp.typeIdx >= out.types.size())
            return "bad func import";
          out.numImportedFuncs++;
        } else if (imp.kind == 1) {
          if (!s.readRefType(imp.tableElemType) || !s.readTableLimits(imp.tableLimits))
            return "bad table import";
          out.numImportedTables++;
        } else if (imp.kind == 2) {
          if (!s.readMemLimits(imp.memLimits))
            return "bad memory import";
          out.numImportedMems++;
        } else if (imp.kind == 3) {
          uint8_t mut = 0;
          if (!s.readValType(imp.globalType) || !s.readByte(mut) || mut > 1)
            return "bad global import";
          imp.globalMut = (mut != 0);
          out.numImportedGlobals++;
        } else if (imp.kind == 4) {
          uint8_t attr = 0;
          if (!s.readByte(attr) || attr != 0x00 || !s.readU32(imp.typeIdx) || imp.typeIdx >= out.types.size())
            return "bad tag import";
          if (!out.types[imp.typeIdx].results.empty())
            return "tag type must have empty results";
          out.numImportedTags++;
        } else {
          return "unknown import kind";
        }
        return nullptr;
      };
      for (uint32_t i = 0; i < cnt; i++) {
        std::string modName, fldName;
        uint8_t kind = 0;
        if (!s.readStr(modName) || !s.readStr(fldName) || !s.readByte(kind))
          return fail("bad import entry");
        if (fldName.empty() && kind == 0x7F) {
          // Compact import group: shared module, per-item (name, desc)
          uint32_t subCnt = 0;
          if (!s.readU32(subCnt))
            return fail("bad compact import count");
          for (uint32_t k = 0; k < subCnt; k++) {
            Import imp;
            imp.module = modName;
            if (!s.readStr(imp.name) || !s.readByte(imp.kind))
              return fail("bad compact import item");
            if (const char* e = readImportDesc(imp))
              return fail(e);
            out.imports.push_back(std::move(imp));
          }
        } else if (fldName.empty() && kind == 0x7E) {
          // Compact import group: shared module and shared desc
          uint32_t subCnt = 0;
          if (!s.readU32(subCnt))
            return fail("bad compact import count");
          std::vector<std::string> names(subCnt);
          for (uint32_t k = 0; k < subCnt; k++)
            if (!s.readStr(names[k]))
              return fail("bad compact import name");
          Import tmpl;
          tmpl.module = modName;
          if (!s.readByte(tmpl.kind))
            return fail("bad compact import desc");
          if (const char* e = readImportDesc(tmpl))
            return fail(e);
          for (uint32_t k = 0; k < subCnt; k++) {
            Import imp = tmpl;
            imp.name = std::move(names[k]);
            if (k > 0) {
              if (imp.kind == 0)
                out.numImportedFuncs++;
              else if (imp.kind == 1)
                out.numImportedTables++;
              else if (imp.kind == 2)
                out.numImportedMems++;
              else if (imp.kind == 3)
                out.numImportedGlobals++;
              else if (imp.kind == 4)
                out.numImportedTags++;
            }
            out.imports.push_back(std::move(imp));
          }
        } else {
          Import imp;
          imp.module = std::move(modName);
          imp.name = std::move(fldName);
          imp.kind = kind;
          if (const char* e = readImportDesc(imp))
            return fail(e);
          out.imports.push_back(std::move(imp));
        }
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
    case 4: {  // Table (including Wasm 3.0 table-with-init-expr 0x40 0x00)
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad table section");
      for (uint32_t i = 0; i < cnt; i++) {
        TableDef t;
        uint8_t peek = 0;
        if (s.pos < s.n && s.p[s.pos] == 0x40) {
          uint8_t z = 0;
          ConstExpr initExpr;
          if (!s.readByte(peek) || !s.readByte(z) || z != 0x00 || !s.readRefType(t.elemType) ||
              !s.readTableLimits(t.limits) || !s.readConstExpr(initExpr))
            return fail("bad table-with-init entry");
        } else if (!s.readRefType(t.elemType) || !s.readTableLimits(t.limits)) {
          return fail("bad table entry");
        }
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
    case 13: {  // Tag (Wasm 3.0 EH)
      uint32_t cnt = 0;
      if (!s.readU32(cnt))
        return fail("bad tag section");
      for (uint32_t i = 0; i < cnt; i++) {
        uint8_t attr = 0;
        uint32_t tidx = 0;
        if (!s.readByte(attr) || attr != 0x00 || !s.readU32(tidx) || tidx >= out.types.size())
          return fail("bad tag entry");
        if (!out.types[tidx].results.empty())
          return fail("tag type must have empty results");
        out.tags.push_back(tidx);
      }
      if (!s.eof())
        return fail("trailing bytes in tag section");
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
        if (!s.readStr(ex.name) || !s.readByte(ex.kind) || ex.kind > 4 || !s.readU32(ex.index))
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
  uint32_t totalTables = mod.totalTables();
  uint32_t totalMems = mod.totalMems();
  uint32_t totalGlobals = mod.numImportedGlobals + (uint32_t)mod.globals.size();
  uint32_t totalTags = mod.totalTags();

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

  auto isGlobalMutable = [&](uint32_t gidx) -> bool {
    if (gidx < mod.numImportedGlobals) {
      uint32_t seen = 0;
      for (const Import& imp : mod.imports) {
        if (imp.kind == 3) {
          if (seen == gidx)
            return imp.globalMut;
          seen++;
        }
      }
      return false;
    }
    uint32_t def = gidx - mod.numImportedGlobals;
    return def < mod.globals.size() ? mod.globals[def].mut_ : false;
  };

  for (const Import& imp : mod.imports) {
    if (imp.kind == 0 && imp.typeIdx >= mod.types.size())
      return fail("import type index out of range");
    if (imp.kind == 2 && imp.memLimits.shared && !imp.memLimits.hasMax)
      return fail("shared memory requires maximum");
    if (imp.kind == 4) {
      if (imp.typeIdx >= mod.types.size())
        return fail("import tag type index out of range");
      if (!mod.types[imp.typeIdx].results.empty())
        return fail("tag type must have empty results");
    }
  }
  for (const MemDef& m : mod.memories)
    if (m.limits.shared && !m.limits.hasMax)
      return fail("shared memory requires maximum");
  for (uint32_t tidx : mod.tags) {
    if (tidx >= mod.types.size())
      return fail("tag type index out of range");
    if (!mod.types[tidx].results.empty())
      return fail("tag type must have empty results");
  }

  auto readBlockType = [&](Reader& r) -> bool {
    uint8_t b = 0;
    if (!r.readByte(b))
      return false;
    if (b == 0x40 || isValTypeByte(b))
      return true;
    r.pos--;
    int64_t tidx = 0;
    if (!r.readS33(tidx))
      return false;
    return tidx >= 0 && (uint64_t)tidx < mod.types.size();
  };

  auto readMemArg = [&](Reader& r, uint32_t maxAlignLog2) -> bool {
    uint32_t align = 0;
    if (!r.readU32(align) || (align & ~0x7Fu) != 0)
      return false;
    uint32_t memIdx = 0;
    if ((align & 0x40u) != 0) {
      if (!r.readU32(memIdx))
        return false;
    }
    if (memIdx >= totalMems)
      return false;
    if ((align & 0x3Fu) > maxAlignLog2)
      return false;
    if (mod.memIs64(memIdx)) {
      uint64_t off = 0;
      return r.readU64(off);
    }
    uint32_t off = 0;
    return r.readU32(off);
  };

  auto validateFuncBody = [&](const FuncBody& fb) -> bool {
    if (fb.typeIdx >= mod.types.size())
      return fail("function type index out of range");
    if (fb.code.empty())
      return fail("empty function body");

    uint32_t totalLocals = (uint32_t)mod.types[fb.typeIdx].params.size() + (uint32_t)fb.locals.size();
    Reader r{fb.code.data(), fb.code.size(), 0};
    // Block kind stack: 0 = func/block/loop/try_table, 1 = if, 2 = else
    std::vector<uint8_t> blocks;
    blocks.push_back(0);

    while (!r.eof()) {
      if (blocks.empty())
        return fail("trailing bytes after function end");
      uint8_t op = 0;
      if (!r.readByte(op))
        return fail("unexpected eof in function body");

      if (op >= 0x45 && op <= 0xC4)
        continue;

      switch (op) {
      case 0x00:  // unreachable
      case 0x01:  // nop
      case 0x0A:  // throw_ref
      case 0x0F:  // return
      case 0x1A:  // drop
      case 0x1B:  // select
      case 0xD1:  // ref.is_null
        break;
      case 0x02:  // block
      case 0x03:  // loop
        if (!readBlockType(r))
          return fail("invalid block type");
        blocks.push_back(0);
        break;
      case 0x04:  // if
        if (!readBlockType(r))
          return fail("invalid if block type");
        blocks.push_back(1);
        break;
      case 0x05:  // else
        if (blocks.back() != 1)
          return fail("unexpected else");
        blocks.back() = 2;
        break;
      case 0x08: {  // throw
        uint32_t tagIdx = 0;
        if (!r.readU32(tagIdx) || tagIdx >= totalTags)
          return fail("invalid throw tag index");
        break;
      }
      case 0x0B:  // end
        blocks.pop_back();
        break;
      case 0x0C:    // br
      case 0x0D: {  // br_if
        uint32_t depth = 0;
        if (!r.readU32(depth) || depth >= blocks.size())
          return fail("branch depth out of range");
        break;
      }
      case 0x0E: {  // br_table
        uint32_t cnt = 0;
        if (!r.readU32(cnt))
          return fail("invalid br_table count");
        for (uint32_t i = 0; i <= cnt; i++) {
          uint32_t depth = 0;
          if (!r.readU32(depth) || depth >= blocks.size())
            return fail("br_table depth out of range");
        }
        break;
      }
      case 0x10:    // call
      case 0x12: {  // return_call
        uint32_t funcIdx = 0;
        if (!r.readU32(funcIdx) || funcIdx >= totalFuncs)
          return fail("call function index out of range");
        break;
      }
      case 0x11:    // call_indirect
      case 0x13: {  // return_call_indirect
        uint32_t typeIdx = 0, tableIdx = 0;
        if (!r.readU32(typeIdx) || typeIdx >= mod.types.size())
          return fail("call_indirect type index out of range");
        if (!r.readU32(tableIdx) || tableIdx >= totalTables)
          return fail("call_indirect table index out of range");
        break;
      }
      case 0x1C: {  // select t*
        uint32_t cnt = 0;
        if (!r.readU32(cnt) || cnt != 1)
          return fail("invalid typed select arity");
        ValType vt = ValType::I32;
        if (!r.readValType(vt))
          return fail("invalid typed select type");
        break;
      }
      case 0x1F: {  // try_table
        if (!readBlockType(r))
          return fail("invalid try_table block type");
        uint32_t numCatches = 0;
        if (!r.readU32(numCatches))
          return fail("invalid try_table catch count");
        for (uint32_t i = 0; i < numCatches; i++) {
          uint8_t kind = 0;
          if (!r.readByte(kind))
            return fail("truncated try_table catch clause");
          if (kind == 0x00 || kind == 0x01) {  // catch / catch_ref
            uint32_t tagIdx = 0, labelIdx = 0;
            if (!r.readU32(tagIdx) || tagIdx >= totalTags)
              return fail("try_table catch tag index out of range");
            if (!r.readU32(labelIdx) || labelIdx >= blocks.size())
              return fail("try_table catch label out of range");
          } else if (kind == 0x02 || kind == 0x03) {  // catch_all / catch_all_ref
            uint32_t labelIdx = 0;
            if (!r.readU32(labelIdx) || labelIdx >= blocks.size())
              return fail("try_table catch_all label out of range");
          } else {
            return fail("invalid try_table catch kind");
          }
        }
        blocks.push_back(0);
        break;
      }
      case 0x20:    // local.get
      case 0x21:    // local.set
      case 0x22: {  // local.tee
        uint32_t localIdx = 0;
        if (!r.readU32(localIdx) || localIdx >= totalLocals)
          return fail("local index out of range");
        break;
      }
      case 0x23: {  // global.get
        uint32_t globalIdx = 0;
        if (!r.readU32(globalIdx) || globalIdx >= totalGlobals)
          return fail("global index out of range");
        break;
      }
      case 0x24: {  // global.set
        uint32_t globalIdx = 0;
        if (!r.readU32(globalIdx) || globalIdx >= totalGlobals)
          return fail("global index out of range");
        if (!isGlobalMutable(globalIdx))
          return fail("global is immutable");
        break;
      }
      case 0x25:    // table.get
      case 0x26: {  // table.set
        uint32_t tableIdx = 0;
        if (!r.readU32(tableIdx) || tableIdx >= totalTables)
          return fail("table index out of range");
        break;
      }
      case 0x2C:  // i32.load8_s
      case 0x2D:  // i32.load8_u
      case 0x30:  // i64.load8_s
      case 0x31:  // i64.load8_u
      case 0x3A:  // i32.store8
      case 0x3C:  // i64.store8
        if (!readMemArg(r, 0))
          return fail("invalid memarg");
        break;
      case 0x2E:  // i32.load16_s
      case 0x2F:  // i32.load16_u
      case 0x32:  // i64.load16_s
      case 0x33:  // i64.load16_u
      case 0x3B:  // i32.store16
      case 0x3D:  // i64.store16
        if (!readMemArg(r, 1))
          return fail("invalid memarg");
        break;
      case 0x28:  // i32.load
      case 0x2A:  // f32.load
      case 0x34:  // i64.load32_s
      case 0x35:  // i64.load32_u
      case 0x36:  // i32.store
      case 0x38:  // f32.store
      case 0x3E:  // i64.store32
        if (!readMemArg(r, 2))
          return fail("invalid memarg");
        break;
      case 0x29:  // i64.load
      case 0x2B:  // f64.load
      case 0x37:  // i64.store
      case 0x39:  // f64.store
        if (!readMemArg(r, 3))
          return fail("invalid memarg");
        break;
      case 0x3F:    // memory.size
      case 0x40: {  // memory.grow
        uint32_t memIdx = 0;
        if (!r.readU32(memIdx) || memIdx >= totalMems)
          return fail("memory index out of range");
        break;
      }
      case 0x41: {  // i32.const
        int32_t v = 0;
        if (!r.readI32(v))
          return fail("invalid i32.const");
        break;
      }
      case 0x42: {  // i64.const
        int64_t v = 0;
        if (!r.readI64(v))
          return fail("invalid i64.const");
        break;
      }
      case 0x43:  // f32.const
        if (!r.skip(4))
          return fail("truncated f32.const");
        break;
      case 0x44:  // f64.const
        if (!r.skip(8))
          return fail("truncated f64.const");
        break;
      case 0xD0: {  // ref.null
        ValType rt = ValType::FuncRef;
        if (!r.readRefType(rt))
          return fail("invalid ref.null type");
        break;
      }
      case 0xD2: {  // ref.func
        uint32_t funcIdx = 0;
        if (!r.readU32(funcIdx) || funcIdx >= totalFuncs)
          return fail("ref.func index out of range");
        break;
      }
      case 0xFC: {  // saturating trunc / bulk memory / table ops
        uint32_t subop = 0;
        if (!r.readU32(subop) || subop > 17)
          return fail("invalid 0xFC opcode");
        if (subop <= 7) {
          // saturating truncations: no immediates
        } else if (subop == 8) {  // memory.init
          uint32_t dataIdx = 0, memIdx = 0;
          if (!r.readU32(dataIdx) || dataIdx >= mod.datas.size())
            return fail("memory.init data index out of range");
          if (!r.readU32(memIdx) || memIdx >= totalMems)
            return fail("memory.init memory index out of range");
        } else if (subop == 9) {  // data.drop
          uint32_t dataIdx = 0;
          if (!r.readU32(dataIdx) || dataIdx >= mod.datas.size())
            return fail("data.drop index out of range");
        } else if (subop == 10) {  // memory.copy
          uint32_t dstMem = 0, srcMem = 0;
          if (!r.readU32(dstMem) || dstMem >= totalMems || !r.readU32(srcMem) || srcMem >= totalMems)
            return fail("memory.copy memory index out of range");
        } else if (subop == 11) {  // memory.fill
          uint32_t memIdx = 0;
          if (!r.readU32(memIdx) || memIdx >= totalMems)
            return fail("memory.fill memory index out of range");
        } else if (subop == 12) {  // table.init
          uint32_t elemIdx = 0, tableIdx = 0;
          if (!r.readU32(elemIdx) || elemIdx >= mod.elems.size())
            return fail("table.init elem index out of range");
          if (!r.readU32(tableIdx) || tableIdx >= totalTables)
            return fail("table.init table index out of range");
        } else if (subop == 13) {  // elem.drop
          uint32_t elemIdx = 0;
          if (!r.readU32(elemIdx) || elemIdx >= mod.elems.size())
            return fail("elem.drop index out of range");
        } else if (subop == 14) {  // table.copy
          uint32_t dstTbl = 0, srcTbl = 0;
          if (!r.readU32(dstTbl) || dstTbl >= totalTables || !r.readU32(srcTbl) || srcTbl >= totalTables)
            return fail("table.copy table index out of range");
        } else {  // 15..17: table.grow / table.size / table.fill
          uint32_t tableIdx = 0;
          if (!r.readU32(tableIdx) || tableIdx >= totalTables)
            return fail("table op index out of range");
        }
        break;
      }
      case 0xFD: {  // 128-bit SIMD + Relaxed SIMD (0..275)
        uint32_t subop = 0;
        if (!r.readU32(subop) || subop > 275)
          return fail("invalid 0xFD SIMD opcode");
        if (subop == 0 || subop == 11) {  // v128.load / v128.store
          if (!readMemArg(r, 4))
            return fail("invalid SIMD memarg");
        } else if ((subop >= 1 && subop <= 6) || subop == 10 || subop == 93) {
          if (!readMemArg(r, 3))
            return fail("invalid SIMD memarg");
        } else if (subop == 7) {  // v128.load8_splat
          if (!readMemArg(r, 0))
            return fail("invalid SIMD memarg");
        } else if (subop == 8) {  // v128.load16_splat
          if (!readMemArg(r, 1))
            return fail("invalid SIMD memarg");
        } else if (subop == 9 || subop == 92) {  // v128.load32_splat / load32_zero
          if (!readMemArg(r, 2))
            return fail("invalid SIMD memarg");
        } else if (subop == 12) {  // v128.const
          if (!r.skip(16))
            return fail("truncated v128.const");
        } else if (subop == 13) {  // i8x16.shuffle
          for (int i = 0; i < 16; i++) {
            uint8_t lane = 0;
            if (!r.readByte(lane) || lane >= 32)
              return fail("invalid shuffle lane index");
          }
        } else if (subop >= 21 && subop <= 34) {  // extract_lane / replace_lane
          uint8_t lane = 0;
          uint8_t maxLane = (subop <= 23) ? 16 : (subop <= 26)                             ? 8
                                             : (subop <= 28 || subop == 31 || subop == 32) ? 4
                                                                                           : 2;
          if (!r.readByte(lane) || lane >= maxLane)
            return fail("SIMD lane index out of range");
        } else if (subop >= 84 && subop <= 91) {  // load/store lane
          uint32_t kind = (subop - 84) & 3u;
          uint8_t maxLane = (uint8_t)(16u >> kind);
          if (!readMemArg(r, kind))
            return fail("invalid SIMD lane memarg");
          uint8_t lane = 0;
          if (!r.readByte(lane) || lane >= maxLane)
            return fail("SIMD lane index out of range");
        }
        break;
      }
      case 0xFE: {  // Threads / Atomics (0x00..0x4E)
        uint32_t subop = 0;
        if (!r.readU32(subop) || subop > 0x4E)
          return fail("invalid 0xFE atomic opcode");
        if (subop == 0x00 || subop == 0x01) {  // notify / wait32
          if (!readMemArg(r, 2))
            return fail("invalid atomic memarg");
        } else if (subop == 0x02) {  // wait64
          if (!readMemArg(r, 3))
            return fail("invalid atomic memarg");
        } else if (subop == 0x03) {  // atomic.fence
          uint8_t zero = 0;
          if (!r.readByte(zero) || zero != 0x00)
            return fail("invalid atomic.fence immediate");
        } else if (subop >= 0x10) {
          static constexpr uint32_t kAtomicAlign[7] = {2, 3, 0, 1, 0, 1, 2};
          if (!readMemArg(r, kAtomicAlign[(subop - 0x10) % 7]))
            return fail("invalid atomic memarg");
        } else {
          return fail("invalid 0xFE atomic opcode");
        }
        break;
      }
      default:
        return fail("invalid opcode");
      }
    }

    if (!blocks.empty())
      return fail("unclosed block in function body");
    return true;
  };

  for (const FuncBody& fb : mod.funcs)
    if (!validateFuncBody(fb))
      return false;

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
    if (ex.kind == 4 && ex.index >= totalTags)
      return fail("export tag index out of range");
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
