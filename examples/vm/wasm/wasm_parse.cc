// rivr - WebAssembly 2.0/3.0 + SIMD + Threads + EH + Memory64 binary parser & validator
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "../vm_text.h"
#include "wasm.h"
#include <unordered_set>

namespace rivr_wasm {

namespace {

constexpr uint32_t MAX_FUNC_LOCALS = 1u << 20;

struct Reader {
  const uint8_t* p;
  size_t n;
  size_t pos = 0;
  bool sawExn = false;  // a type of exceptions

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

  bool readStr(std::string& out) {
    uint32_t len = 0;
    if (!readU32(len) || len > n - pos)
      return false;
    if (!utf8::is_valid((const char*)p + pos, len))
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

  bool readConstExpr(const std::vector<const Rtt*>& rtts, ConstExpr& out) {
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
        if (!readHeapType(*this, rtts, true, rt))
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
      case 0xFB: {  // objects
        uint32_t subop = 0, idx = 0;
        if (!readU32(subop))
          return false;
        if (subop == 0 || subop == 1 || (subop >= 6 && subop <= 8)) {
          if (!readU32(idx) || (subop == 8 && !readU32(idx)))
            return false;
        } else if (subop < 26 || subop > 28) {
          return false;
        }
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

// One type of a group: what it is, with its supertype if it names one. Types in it are indices, whatever they are.
bool readTypeDef(Reader& r, TypeDef& out) {
  auto concrete = [](uint64_t idx, ValType& t) {
    if (idx >= kMaxTypes)
      return false;
    t = makeRef(ValType::AnyRef, RefKind::Type, true, (uint32_t)idx);
    return true;
  };
  auto readTypes = [&](std::vector<ValType>& types) {
    uint32_t n = 0;
    if (!r.readU32(n) || n > r.n - r.pos)
      return false;
    types.resize(n);
    return std::all_of(types.begin(), types.end(), [&](ValType& t) { return readValTypeBy(r, concrete, t); });
  };
  auto readField = [&](Rtt::Field& field) {
    uint8_t mut = 0;
    if (r.pos < r.n && (r.p[r.pos] == (uint8_t)ValType::I8 || r.p[r.pos] == (uint8_t)ValType::I16))
      field.type = (ValType)r.p[r.pos++];
    else if (!readValTypeBy(r, concrete, field.type))
      return false;
    if (!r.readByte(mut) || mut > 1)
      return false;
    field.mut_ = mut != 0;
    return true;
  };
  uint8_t tag = 0;
  uint32_t n = 0;
  if (!r.readByte(tag))
    return false;
  if (tag == 0x50 || tag == 0x4F) {  // sub, sub final
    out.isFinal = tag == 0x4F;
    if (!r.readU32(n) || n > 1)
      return false;
    if (uint32_t super = 0; n) {
      if (!r.readU32(super))
        return false;
      out.super = super;
    }
    if (!r.readByte(tag))
      return false;
  }
  switch (tag) {
  case 0x60: out.kind = Rtt::Func; return readTypes(out.func.params) && readTypes(out.func.results);
  case 0x5F:
    out.kind = Rtt::Struct;
    if (!r.readU32(n) || n > r.n - r.pos)
      return false;
    out.fields.resize(n);
    return std::all_of(out.fields.begin(), out.fields.end(), readField);
  case 0x5E:
    out.kind = Rtt::Array;
    out.fields.resize(1);
    return readField(out.fields[0]);
  default: return false;
  }
}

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
      if (!s.readU32(cnt) || cnt > s.n - s.pos)
        return fail("bad type section");
      for (uint32_t i = 0; i < cnt; i++) {
        uint32_t size = 1;
        if (s.pos < s.n && s.p[s.pos] == 0x4E) {  // rec
          s.pos++;
          if (!s.readU32(size) || size > s.n - s.pos)
            return fail("bad type group");
        }
        std::vector<TypeDef> group(size);
        for (TypeDef& def : group)
          if (!readTypeDef(s, def))
            return fail("bad type definition");
        if (const char* e = addTypeGroup(group, out.rtts))
          return fail(e);
      }
      for (const Rtt* rtt : out.rtts) {
        out.types.push_back(rtt->func);
        out.canonType.push_back(rtt->id);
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
          if (!s.readU32(imp.typeIdx) || !out.isFuncType(imp.typeIdx))
            return "bad func import";
        } else if (imp.kind == 1) {
          if (!readRefType(s, out.rtts, imp.tableElemType) || !s.readTableLimits(imp.tableLimits))
            return "bad table import";
        } else if (imp.kind == 2) {
          if (!s.readMemLimits(imp.memLimits))
            return "bad memory import";
        } else if (imp.kind == 3) {
          uint8_t mut = 0;
          if (!readValType(s, out.rtts, imp.globalType) || !s.readByte(mut) || mut > 1)
            return "bad global import";
          imp.globalMut = (mut != 0);
        } else if (imp.kind == 4) {
          uint8_t attr = 0;
          if (!s.readByte(attr) || attr != 0x00 || !s.readU32(imp.typeIdx) || !out.isFuncType(imp.typeIdx))
            return "bad tag import";
          if (!out.types[imp.typeIdx].results.empty())
            return "tag type must have empty results";
        } else {
          return "unknown import kind";
        }
        return nullptr;
      };
      auto pushImport = [&](Import&& imp) {
        if (imp.kind == 0)
          out.numImportedFuncs++;
        else if (imp.kind == 1)
          out.numImportedTables++;
        else if (imp.kind == 2) {
          out.numImportedMems++;
          out.mems64.push_back(imp.memLimits.is64);
          out.memsShared.push_back(imp.memLimits.shared);
        } else if (imp.kind == 3)
          out.numImportedGlobals++;
        else if (imp.kind == 4)
          out.numImportedTags++;
        out.imports.push_back(std::move(imp));
      };
      for (uint32_t i = 0; i < cnt; i++) {
        std::string modName, fldName;
        uint8_t kind = 0;
        if (!s.readStr(modName) || !s.readStr(fldName) || !s.readByte(kind))
          return fail("bad import entry");
        if (fldName.empty() && kind == 0x7F) {
          // Compact import group: shared module, per-item (name, desc)
          uint32_t subCnt = 0;
          if (!s.readU32(subCnt) || subCnt > s.n - s.pos)
            return fail("bad compact import count");
          for (uint32_t k = 0; k < subCnt; k++) {
            Import imp;
            imp.module = modName;
            if (!s.readStr(imp.name) || !s.readByte(imp.kind))
              return fail("bad compact import item");
            if (const char* e = readImportDesc(imp))
              return fail(e);
            pushImport(std::move(imp));
          }
        } else if (fldName.empty() && kind == 0x7E) {
          // Compact import group: shared module and shared desc
          uint32_t subCnt = 0;
          if (!s.readU32(subCnt) || subCnt > s.n - s.pos)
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
            pushImport(std::move(imp));
          }
        } else {
          Import imp;
          imp.module = std::move(modName);
          imp.name = std::move(fldName);
          imp.kind = kind;
          if (const char* e = readImportDesc(imp))
            return fail(e);
          pushImport(std::move(imp));
        }
      }
      if (!s.eof())
        return fail("trailing bytes in import section");
      break;
    }
    case 3: {  // Function
      uint32_t cnt = 0;
      if (!s.readU32(cnt) || cnt > s.n - s.pos)
        return fail("bad function section");
      funcTypeIndices.resize(cnt);
      for (uint32_t i = 0; i < cnt; i++)
        if (!s.readU32(funcTypeIndices[i]) || !out.isFuncType(funcTypeIndices[i]))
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
          if (!s.readByte(peek) || !s.readByte(z) || z != 0x00 || !readRefType(s, out.rtts, t.elemType) ||
              !s.readTableLimits(t.limits) || !s.readConstExpr(out.rtts, t.init))
            return fail("bad table-with-init entry");
          t.hasInit = true;
        } else if (!readRefType(s, out.rtts, t.elemType) || !s.readTableLimits(t.limits)) {
          return fail("bad table entry");
        }
        out.tables.push_back(std::move(t));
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
        out.mems64.push_back(m.limits.is64);
        out.memsShared.push_back(m.limits.shared);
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
        if (!s.readByte(attr) || attr != 0x00 || !s.readU32(tidx) || !out.isFuncType(tidx))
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
        if (!readValType(s, out.rtts, g.type) || !s.readByte(mut) || mut > 1 || !s.readConstExpr(out.rtts, g.init))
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
          if (!s.readConstExpr(out.rtts, seg.offset))
            return fail("bad element offset expr");
        } else {
          seg.mode = hasExplicitTableOrDecl ? 2 : 1;
        }

        if (isActive && !hasExplicitTableOrDecl) {
          seg.elemType = seg.usesExprs ? ValType::FuncRef : asNonNull(ValType::FuncRef);
        } else if (!seg.usesExprs) {
          uint8_t elemKind = 0;
          if (!s.readByte(elemKind) || elemKind != 0x00)
            return fail("bad element kind");
          seg.elemType = asNonNull(ValType::FuncRef);
        } else {
          if (!readRefType(s, out.rtts, seg.elemType))
            return fail("bad element reftype");
        }

        uint32_t nElems = 0;
        if (!s.readU32(nElems) || nElems > s.n - s.pos)
          return fail("bad element count");
        if (!seg.usesExprs) {
          seg.funcIndices.resize(nElems);
          for (uint32_t j = 0; j < nElems; j++)
            if (!s.readU32(seg.funcIndices[j]))
              return fail("bad element func index");
        } else {
          seg.elemExprs.resize(nElems);
          for (uint32_t j = 0; j < nElems; j++)
            if (!s.readConstExpr(out.rtts, seg.elemExprs[j]))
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
          if (!b.readU32(nloc) || !readValType(b, out.rtts, vt))
            return fail("bad local decl");
          if (nloc > MAX_FUNC_LOCALS || fb.locals.size() > MAX_FUNC_LOCALS - nloc)
            return fail("too many locals");
          fb.locals.insert(fb.locals.end(), nloc, vt);
        }
        fb.code.assign(b.p + b.pos, b.p + b.n);
      }
      if (!s.eof())
        out.usesExn |= b.sawExn;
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
          if (!s.readConstExpr(out.rtts, seg.offset))
            return fail("bad data offset expr");
        } else if (flags == 1) {
          seg.mode = 1;
          seg.memIdx = 0;
        } else if (flags == 2) {
          seg.mode = 0;
          if (!s.readU32(seg.memIdx) || !s.readConstExpr(out.rtts, seg.offset))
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

    out.usesExn |= s.sawExn;
  if (out.funcs.size() != funcTypeIndices.size())
    return fail("function and code section count mismatch");
  if (out.dataCount >= 0 && (size_t)out.dataCount != out.datas.size())
    return fail("data count section mismatch");
  return true;
}

bool validateModule(const Module& mod, std::string* err) {
  auto fail = [&](const char* msg) {
    if (err)
      *err = msg;
    return false;
  };

  uint32_t totalFuncs = mod.numImportedFuncs + (uint32_t)mod.funcs.size();
  uint32_t totalTables = mod.totalTables();
  uint32_t totalMems = mod.totalMems();
  uint32_t totalGlobals = mod.numImportedGlobals + (uint32_t)mod.globals.size();
  uint32_t totalTags = mod.totalTags();

  std::vector<uint32_t> importTypes;
  for (const Import& imp : mod.imports)
    if (imp.kind == 0)
      importTypes.push_back(imp.typeIdx);
  auto funcTypeIdx = [&](uint32_t funcIdx) -> uint32_t {
    return funcIdx < importTypes.size() ? importTypes[funcIdx] : mod.funcs[funcIdx - importTypes.size()].typeIdx;
  };

  // ref.func in a body needs the function to be named outside of the bodies as well
  std::vector<bool> isDeclared(totalFuncs, false);
  std::vector<uint32_t> named;

  std::vector<ValType> globalTypes;
  bool usesTry = false, usesExn = mod.usesExn;  // the exceptions of old, and those of the standard
  std::vector<bool> globalMut;
  std::vector<ValType> tableElemTypes;
  std::vector<bool> tableIs64;
  for (const Import& imp : mod.imports) {
    if (imp.kind == 1) {
      tableElemTypes.push_back(imp.tableElemType);
      tableIs64.push_back(imp.tableLimits.is64);
    } else if (imp.kind == 3) {
      globalTypes.push_back(imp.globalType);
      globalMut.push_back(imp.globalMut);
    }
  }
  for (const TableDef& t : mod.tables) {
    tableElemTypes.push_back(t.elemType);
    tableIs64.push_back(t.limits.is64);
  }
  for (const GlobalDef& g : mod.globals) {
    globalTypes.push_back(g.type);
    globalMut.push_back(g.mut_);
  }

  auto isSimdUnarySubop = [](uint32_t sub) -> bool {
    switch (sub) {
    case 94:
    case 95:
    case 96:
    case 97:
    case 98:
    case 103:
    case 104:
    case 105:
    case 106:
    case 116:
    case 117:
    case 122:
    case 124:
    case 125:
    case 126:
    case 127:
    case 128:
    case 129:
    case 135:
    case 136:
    case 137:
    case 138:
    case 148:
    case 160:
    case 161:
    case 167:
    case 168:
    case 169:
    case 170:
    case 192:
    case 193:
    case 199:
    case 200:
    case 201:
    case 202:
    case 224:
    case 225:
    case 227:
    case 236:
    case 237:
    case 239:
    case 248:
    case 249:
    case 250:
    case 251:
    case 252:
    case 253:
    case 254:
    case 255:
    case 257:
    case 258:
    case 259:
    case 260: return true;
    default: return false;
    }
  };
  auto isSimdTernarySubop = [](uint32_t sub) -> bool { return (sub >= 261 && sub <= 268) || sub == 275; };
  auto isSimdShiftSubop = [](uint32_t sub) -> bool {
    return (sub >= 107 && sub <= 109) || (sub >= 139 && sub <= 141) || (sub >= 171 && sub <= 173) ||
           (sub >= 203 && sub <= 205);
  };
  auto isSimdUnassigned = [](uint32_t sub) -> bool {
    switch (sub) {
    case 0x9a:
    case 0xa2:
    case 0xa5:
    case 0xa6:
    case 0xaf:
    case 0xb0:
    case 0xb2:
    case 0xb3:
    case 0xb4:
    case 0xbb:
    case 0xc2:
    case 0xc5:
    case 0xc6:
    case 0xcf:
    case 0xd0:
    case 0xd2:
    case 0xd3:
    case 0xd4:
    case 0xe2:
    case 0xee: return true;
    default: return false;
    }
  };
  auto isSimdToScalarSubop = [](uint32_t sub) -> bool {
    return sub == 83 || sub == 99 || sub == 100 || sub == 131 || sub == 132 || sub == 163 || sub == 164 || sub == 195 ||
           sub == 196;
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

  auto funcRefType = [&](uint32_t funcIdx) { return refTo(mod.rtts[funcTypeIdx(funcIdx)], false); };

  // The module's structure or array of an index that the code has next, or null
  auto readObjectType = [&](Reader& r, Rtt::Kind kind, uint32_t& idx) -> const Rtt* {
    return r.readU32(idx) && idx < mod.rtts.size() && mod.rtts[idx]->kind == kind ? mod.rtts[idx] : nullptr;
  };
  auto hasDefault = [](const Rtt::Field& field) { return !isRefType(field.type) || isNullable(field.type); };
  static constexpr uint32_t kMaxNewFixed = 10000;  // what other engines allow

  // Takes what makes an object from st and puts the reference there
  auto validateGcConst = [&](Reader& r, std::vector<ValType>& st) -> bool {
    uint32_t op = 0, idx = 0, n = 0;
    auto take = [&](ValType t) {
      if (st.empty() || !isSubtype(st.back(), t))
        return false;
      st.pop_back();
      return true;
    };
    if (!r.readU32(op))
      return false;
    if (op == 26 || op == 27) {  // any.convert_extern, extern.convert_any
      const ValType from = op == 26 ? ValType::ExternRef : ValType::AnyRef;
      if (st.empty() || !isSubtype(st.back(), from))
        return false;
      st.back() = makeRef(op == 26 ? ValType::AnyRef : ValType::ExternRef, RefKind::Top, isNullable(st.back()));
      return true;
    }
    if (op == 28) {  // ref.i31
      if (!take(ValType::I32))
        return false;
      st.push_back(makeRef(ValType::AnyRef, RefKind::I31, false));
      return true;
    }
    const Rtt* rtt = readObjectType(r, op <= 1 ? Rtt::Struct : Rtt::Array, idx);
    if (!rtt)
      return false;
    if (op == 0) {
      for (size_t i = rtt->fields.size(); i-- > 0;)
        if (!take(unpacked(rtt->fields[i].type)))
          return false;
    } else if (op == 1) {
      if (!std::all_of(rtt->fields.begin(), rtt->fields.end(), hasDefault))
        return false;
    } else if (op == 6) {
      if (!take(ValType::I32) || !take(unpacked(rtt->fields[0].type)))
        return false;
    } else if (op == 7) {
      if (!hasDefault(rtt->fields[0]) || !take(ValType::I32))
        return false;
    } else {
      if (!r.readU32(n) || n > st.size())
        return false;
      for (; n; n--)
        if (!take(unpacked(rtt->fields[0].type)))
          return false;
    }
    st.push_back(refTo(rtt, false));
    return true;
  };

  auto validateConstExpr = [&](const ConstExpr& expr, ValType expected, uint32_t maxGlobalIdx) -> bool {
    Reader r{expr.code.data(), expr.code.size(), 0};
    std::vector<ValType> st;
    while (!r.eof()) {
      uint8_t op = 0;
      if (!r.readByte(op))
        return fail("truncated const expr");
      switch (op) {
      case 0x41: {  // i32.const
        int32_t v = 0;
        if (!r.readI32(v))
          return fail("invalid i32.const in const expr");
        st.push_back(ValType::I32);
        break;
      }
      case 0x42: {  // i64.const
        int64_t v = 0;
        if (!r.readI64(v))
          return fail("invalid i64.const in const expr");
        st.push_back(ValType::I64);
        break;
      }
      case 0x43:  // f32.const
        if (!r.skip(4))
          return fail("truncated f32.const in const expr");
        st.push_back(ValType::F32);
        break;
      case 0x44:  // f64.const
        if (!r.skip(8))
          return fail("truncated f64.const in const expr");
        st.push_back(ValType::F64);
        break;
      case 0x23: {  // global.get
        uint32_t gidx = 0;
        if (!r.readU32(gidx) || gidx >= maxGlobalIdx)
          return fail("unknown global in const expr");
        if (globalMut[gidx])
          return fail("constant expression required: mutable global");
        st.push_back(globalTypes[gidx]);
        break;
      }
      case 0xD0: {  // ref.null
        ValType rt = ValType::FuncRef;
        if (!readHeapType(r, mod.rtts, true, rt))
          return fail("invalid ref.null in const expr");
        st.push_back(rt);
        break;
      }
      case 0xD2: {  // ref.func
        uint32_t fidx = 0;
        if (!r.readU32(fidx) || fidx >= totalFuncs)
          return fail("ref.func index out of range in const expr");
        isDeclared[fidx] = true;
        st.push_back(funcRefType(fidx));
        break;
      }
      case 0xFD: {  // v128.const
        uint32_t subop = 0;
        if (!r.readU32(subop) || subop != 0x0C || !r.skip(16))
          return fail("invalid SIMD op in const expr");
        st.push_back(ValType::V128);
        break;
      }
      case 0xFB:
        if (!validateGcConst(r, st))
          return fail("bad object in const expr");
        break;
      case 0x6A:
      case 0x6B:
      case 0x6C:
        if (st.size() < 2 || st[st.size() - 1] != ValType::I32 || st[st.size() - 2] != ValType::I32)
          return fail("type mismatch in const expr");
        st.pop_back();
        break;
      case 0x7C:
      case 0x7D:
      case 0x7E:
        if (st.size() < 2 || st[st.size() - 1] != ValType::I64 || st[st.size() - 2] != ValType::I64)
          return fail("type mismatch in const expr");
        st.pop_back();
        break;
      default:
        return fail("constant expression required");
      }
    }
    if (st.size() != 1 || !isSubtype(st[0], expected))
      return fail("type mismatch in const expr");
    return true;
  };

  for (const TableDef& t : mod.tables) {
    if (t.hasInit && !validateConstExpr(t.init, t.elemType, mod.numImportedGlobals))
      return false;
    if (!t.hasInit && !isNullable(t.elemType))
      return fail("table of references that cannot be null needs an initial value");
    if (t.limits.min > Table::MAX_SIZE)
      return fail("initial size of a table is over the limit");
  }

  for (size_t i = 0; i < mod.globals.size(); i++)
    if (!validateConstExpr(mod.globals[i].init, mod.globals[i].type, mod.numImportedGlobals + (uint32_t)i))
      return false;

  auto readMemArg = [&](Reader& r, uint32_t maxAlignLog2, uint32_t& outMemIdx) -> bool {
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
    outMemIdx = memIdx;
    if (mod.memIs64(memIdx)) {
      uint64_t off = 0;
      return r.readU64(off);
    }
    uint32_t off = 0;
    return r.readU32(off);
  };

  auto memAddrType = [&](uint32_t memIdx) -> ValType { return mod.memIs64(memIdx) ? ValType::I64 : ValType::I32; };
  auto tableAddrType = [&](uint32_t tblIdx) -> ValType { return tableIs64[tblIdx] ? ValType::I64 : ValType::I32; };

  auto areSubtypes = [](const std::vector<ValType>& sub, const std::vector<ValType>& super) {
    return std::equal(sub.begin(), sub.end(), super.begin(), super.end(), isSubtype);
  };

  // WebAssembly Appendix A polymorphic operand-stack validation
  struct OptType {
    enum class Kind : uint8_t { Concrete,
                                Unknown,
                                UnknownRef };
    Kind kind = Kind::Unknown;
    ValType type = ValType::I32;
    static OptType Unknown() { return OptType{Kind::Unknown, ValType::I32}; }
    static OptType UnknownRef() { return OptType{Kind::UnknownRef, ValType::FuncRef}; }
    static OptType Known(ValType t) { return OptType{Kind::Concrete, t}; }
    bool isUnknown() const { return kind == Kind::Unknown; }
    bool isRef() const { return kind == Kind::UnknownRef || (kind == Kind::Concrete && isRefType(type)); }
  };
  enum class CtrlOp : uint8_t { Func,
                                Block,
                                Loop,
                                If,
                                Else,
                                TryTable,
                                Try,
                                Catch,
                                CatchAll };
  struct CtrlFrame {
    CtrlOp op = CtrlOp::Block;
    std::vector<ValType> startTypes;
    std::vector<ValType> endTypes;
    size_t height = 0;
    size_t numSet = 0;  // of the locals in `set` when it begins
    bool unreachable = false;
  };

  auto validateFuncBody = [&](const FuncBody& fb) -> bool {
    if (fb.typeIdx >= mod.types.size())
      return fail("function type index out of range");
    if (fb.code.empty())
      return fail("empty function body");

    const FuncType& fnType = mod.types[fb.typeIdx];
    std::vector<ValType> localTypes = fnType.params;
    localTypes.insert(localTypes.end(), fb.locals.begin(), fb.locals.end());

    // Locals that cannot be null have no value until something is stored in them, which counts to the end of the block
    std::vector<bool> isSet(localTypes.size(), true);
    std::vector<uint32_t> set;
    for (size_t i = fnType.params.size(); i < localTypes.size(); i++)
      isSet[i] = !isRefType(localTypes[i]) || isNullable(localTypes[i]);
    auto setLocal = [&](uint32_t idx) {
      if (!isSet[idx]) {
        isSet[idx] = true;
        set.push_back(idx);
      }
    };

    std::vector<OptType> vals;
    std::vector<CtrlFrame> ctrls;

    auto labelTypes = [](const CtrlFrame& f) -> const std::vector<ValType>& {
      return f.op == CtrlOp::Loop ? f.startTypes : f.endTypes;
    };
    auto pushVal = [&](OptType t) { vals.push_back(t); };
    auto pushKnown = [&](ValType t) { vals.push_back(OptType::Known(t)); };
    auto pushVals = [&](const std::vector<ValType>& ts) {
      for (ValType t : ts)
        vals.push_back(OptType::Known(t));
    };
    auto popVal = [&](OptType& out) -> bool {
      if (vals.size() == ctrls.back().height) {
        if (ctrls.back().unreachable) {
          out = OptType::Unknown();
          return true;
        }
        return false;
      }
      out = vals.back();
      vals.pop_back();
      return true;
    };
    auto popValExpect = [&](ValType expect) -> bool {
      OptType actual;
      if (!popVal(actual))
        return false;
      if (actual.kind == OptType::Kind::Unknown)
        return true;
      if (actual.kind == OptType::Kind::UnknownRef)
        return isRefType(expect);
      return isSubtype(actual.type, expect);
    };
    auto popVals = [&](const std::vector<ValType>& ts) -> bool {
      for (size_t i = ts.size(); i-- > 0;)
        if (!popValExpect(ts[i]))
          return false;
      return true;
    };
    // Whether popVals() would succeed, with everything left in place
    auto hasVals = [&](const std::vector<ValType>& ts) -> bool {
      const size_t there = vals.size() - ctrls.back().height;
      if (there < ts.size() && !ctrls.back().unreachable)
        return false;
      for (size_t i = 0; i < std::min(there, ts.size()); i++) {
        const OptType& actual = vals[vals.size() - 1 - i];
        const ValType expect = ts[ts.size() - 1 - i];
        if (actual.kind == OptType::Kind::Concrete ? !isSubtype(actual.type, expect) : actual.isRef() && !isRefType(expect))
          return false;
      }
      return true;
    };
    auto popRef = [&](OptType& out) -> bool {
      if (!popVal(out) || (!out.isUnknown() && !out.isRef()))
        return false;
      if (out.isUnknown())
        out = OptType::UnknownRef();
      return true;
    };
    auto isConcrete = [](const OptType& t) { return t.kind == OptType::Kind::Concrete; };
    auto pushCtrl = [&](CtrlOp op, std::vector<ValType> inTypes, std::vector<ValType> outTypes) {
      CtrlFrame f;
      f.op = op;
      f.startTypes = std::move(inTypes);
      f.endTypes = std::move(outTypes);
      f.height = vals.size();
      f.numSet = set.size();
      ctrls.push_back(std::move(f));
      pushVals(ctrls.back().startTypes);
    };
    auto popCtrl = [&](CtrlFrame& outFrame) -> bool {
      if (ctrls.empty())
        return false;
      if (!popVals(ctrls.back().endTypes))
        return false;
      if (vals.size() != ctrls.back().height)
        return false;
      for (; set.size() > ctrls.back().numSet; set.pop_back())
        isSet[set.back()] = false;
      outFrame = std::move(ctrls.back());
      ctrls.pop_back();
      return true;
    };
    auto markUnreachable = [&]() {
      vals.resize(ctrls.back().height);
      ctrls.back().unreachable = true;
    };
    auto unop = [&](ValType in, ValType out) -> bool {
      if (!popValExpect(in))
        return false;
      pushKnown(out);
      return true;
    };
    auto binop = [&](ValType in, ValType out) -> bool {
      if (!popValExpect(in) || !popValExpect(in))
        return false;
      pushKnown(out);
      return true;
    };

    auto validateGcOp = [&](Reader& r) -> bool {
      const ValType i32 = ValType::I32, i31 = makeRef(ValType::AnyRef, RefKind::I31);
      uint32_t op = 0, idx = 0, other = 0, n = 0;
      const Rtt* rtt = nullptr;
      if (!r.readU32(op))
        return false;
      // A segment that fits to the elements of an array
      auto readSegment = [&](bool isElem) {
        if (!r.readU32(n))
          return false;
        const ValType t = rtt->fields[0].type;
        return isElem ? n < mod.elems.size() && isSubtype(mod.elems[n].elemType, t)
                      : n < mod.datas.size() && mod.dataCount >= 0 && !isRefType(t);
      };
      if (op <= 5) {
        if (!(rtt = readObjectType(r, Rtt::Struct, idx)))
          return false;
        if (op <= 1) {  // struct.new, struct.new_default
          if (op == 1 && !std::all_of(rtt->fields.begin(), rtt->fields.end(), hasDefault))
            return false;
          for (size_t i = op == 0 ? rtt->fields.size() : 0; i-- > 0;)
            if (!popValExpect(unpacked(rtt->fields[i].type)))
              return false;
          pushKnown(refTo(rtt, false));
          return true;
        }
        if (!r.readU32(n) || n >= rtt->fields.size())
          return false;
        const Rtt::Field& field = rtt->fields[n];
        if (op == 5)  // struct.set
          return field.mut_ && popValExpect(unpacked(field.type)) && popValExpect(refTo(rtt, true));
        return isPacked(field.type) == (op != 2) && unop(refTo(rtt, true), unpacked(field.type));
      }
      if (op <= 19 && op != 15) {
        if (!(rtt = readObjectType(r, Rtt::Array, idx)))
          return false;
        const Rtt::Field& elem = rtt->fields[0];
        const ValType array = refTo(rtt, true), value = unpacked(elem.type);
        switch (op) {
        case 6:  // array.new
          if (!popValExpect(i32) || !popValExpect(value))
            return false;
          break;
        case 7:  // array.new_default
          if (!hasDefault(elem) || !popValExpect(i32))
            return false;
          break;
        case 8:  // array.new_fixed
          if (!r.readU32(n) || n > kMaxNewFixed)
            return false;
          for (; n; n--)
            if (!popValExpect(value))
              return false;
          break;
        case 9:   // array.new_data
        case 10:  // array.new_elem
          if (!readSegment(op == 10) || !popValExpect(i32) || !popValExpect(i32))
            return false;
          break;
        case 11:  // array.get
        case 12:
        case 13: return isPacked(elem.type) == (op != 11) && popValExpect(i32) && unop(array, value);
        case 14: return elem.mut_ && popValExpect(value) && popValExpect(i32) && popValExpect(array);  // array.set
        case 16:  // array.fill
          return elem.mut_ && popValExpect(i32) && popValExpect(value) && popValExpect(i32) && popValExpect(array);
        case 17: {  // array.copy
          const Rtt* from = readObjectType(r, Rtt::Array, other);
          return from && elem.mut_ && isSubtype(from->fields[0].type, elem.type) && popValExpect(i32) &&
                 popValExpect(i32) && popValExpect(refTo(from, true)) && popValExpect(i32) && popValExpect(array);
        }
        default:  // array.init_data, array.init_elem
          return elem.mut_ && readSegment(op == 19) && popValExpect(i32) && popValExpect(i32) && popValExpect(i32) &&
                 popValExpect(array);
        }
        pushKnown(refTo(rtt, false));
        return true;
      }
      switch (op) {
      case 15: return unop(makeRef(ValType::AnyRef, RefKind::Array), i32);  // array.len
      case 20:                                                              // ref.test
      case 21:
      case 22:  // ref.cast
      case 23: {
        ValType to = ValType::AnyRef;
        return readHeapType(r, mod.rtts, op & 1, to) && unop(topOf(to), op <= 21 ? i32 : to);
      }
      case 24:    // br_on_cast
      case 25: {  // br_on_cast_fail
        uint8_t flags = 0;
        ValType from = ValType::AnyRef, to = ValType::AnyRef;
        if (!r.readByte(flags) || flags > 3 || !r.readU32(n) || n >= ctrls.size() ||
            !readHeapType(r, mod.rtts, flags & 1, from) || !readHeapType(r, mod.rtts, flags & 2, to) ||
            !isSubtype(to, from) || !popValExpect(from))
          return false;
        const ValType others = isNullable(to) ? asNonNull(from) : from;  // what is not of the type
        const auto& lt = labelTypes(ctrls[ctrls.size() - 1 - n]);
        if (lt.empty() || !isSubtype(op == 24 ? to : others, lt.back()))
          return false;
        const std::vector<ValType> prefix(lt.begin(), lt.end() - 1);
        if (!popVals(prefix))
          return false;
        pushVals(prefix);
        pushKnown(op == 24 ? others : to);
        return true;
      }
      case 26:    // any.convert_extern
      case 27: {  // extern.convert_any
        OptType t;
        if (!popRef(t) || (isConcrete(t) && topOf(t.type) != (op == 26 ? ValType::ExternRef : ValType::AnyRef)))
          return false;
        pushKnown(makeRef(op == 26 ? ValType::AnyRef : ValType::ExternRef, RefKind::Top, isConcrete(t) && isNullable(t.type)));
        return true;
      }
      case 28: return unop(i32, asNonNull(i31));  // ref.i31
      case 29:                                    // i31.get_s
      case 30: return unop(i31, i32);
      default: return false;
      }
    };

    pushCtrl(CtrlOp::Func, {}, fnType.results);

    Reader r{fb.code.data(), fb.code.size(), 0};
    while (!r.eof()) {
      if (ctrls.empty())
        return fail("trailing bytes after function end");
      uint8_t op = 0;
      if (!r.readByte(op))
        return fail("unexpected eof in function body");

      // Numeric ops 0x45..0xC4
      if (op >= 0x45 && op <= 0xC4) {
        bool ok = false;
        if (op == 0x45 || (op >= 0x67 && op <= 0x69) || op == 0xC0 || op == 0xC1)
          ok = unop(ValType::I32, ValType::I32);
        else if ((op >= 0x46 && op <= 0x4F) || (op >= 0x6A && op <= 0x78))
          ok = binop(ValType::I32, ValType::I32);
        else if (op == 0x50 || op == 0xA7)
          ok = unop(ValType::I64, ValType::I32);
        else if (op >= 0x51 && op <= 0x5A)
          ok = binop(ValType::I64, ValType::I32);
        else if (op >= 0x5B && op <= 0x60)
          ok = binop(ValType::F32, ValType::I32);
        else if (op >= 0x61 && op <= 0x66)
          ok = binop(ValType::F64, ValType::I32);
        else if ((op >= 0x79 && op <= 0x7B) || (op >= 0xC2 && op <= 0xC4))
          ok = unop(ValType::I64, ValType::I64);
        else if (op >= 0x7C && op <= 0x8A)
          ok = binop(ValType::I64, ValType::I64);
        else if (op >= 0x8B && op <= 0x91)
          ok = unop(ValType::F32, ValType::F32);
        else if (op >= 0x92 && op <= 0x98)
          ok = binop(ValType::F32, ValType::F32);
        else if (op >= 0x99 && op <= 0x9F)
          ok = unop(ValType::F64, ValType::F64);
        else if (op >= 0xA0 && op <= 0xA6)
          ok = binop(ValType::F64, ValType::F64);
        else if (op == 0xA8 || op == 0xA9 || op == 0xBC)
          ok = unop(ValType::F32, ValType::I32);
        else if (op == 0xAA || op == 0xAB)
          ok = unop(ValType::F64, ValType::I32);
        else if (op == 0xAC || op == 0xAD)
          ok = unop(ValType::I32, ValType::I64);
        else if (op == 0xAE || op == 0xAF)
          ok = unop(ValType::F32, ValType::I64);
        else if (op == 0xB0 || op == 0xB1 || op == 0xBD)
          ok = unop(ValType::F64, ValType::I64);
        else if (op == 0xB2 || op == 0xB3 || op == 0xBE)
          ok = unop(ValType::I32, ValType::F32);
        else if (op == 0xB4 || op == 0xB5)
          ok = unop(ValType::I64, ValType::F32);
        else if (op == 0xB6)
          ok = unop(ValType::F64, ValType::F32);
        else if (op == 0xB7 || op == 0xB8)
          ok = unop(ValType::I32, ValType::F64);
        else if (op == 0xB9 || op == 0xBA || op == 0xBF)
          ok = unop(ValType::I64, ValType::F64);
        else if (op == 0xBB)
          ok = unop(ValType::F32, ValType::F64);
        if (!ok)
          return fail("type mismatch in numeric op");
        continue;
      }

      switch (op) {
      case 0x00:  // unreachable
        markUnreachable();
        break;
      case 0x01:  // nop
        break;
      case 0x02:    // block
      case 0x03: {  // loop
        std::vector<ValType> inT, outT;
        if (!readBlockType(r, mod, inT, outT))
          return fail("invalid block type");
        if (!popVals(inT))
          return fail("block parameter type mismatch");
        pushCtrl(op == 0x02 ? CtrlOp::Block : CtrlOp::Loop, std::move(inT), std::move(outT));
        break;
      }
      case 0x04: {  // if
        std::vector<ValType> inT, outT;
        if (!readBlockType(r, mod, inT, outT))
          return fail("invalid if block type");
        if (!popValExpect(ValType::I32))
          return fail("if condition must be i32");
        if (!popVals(inT))
          return fail("if parameter type mismatch");
        pushCtrl(CtrlOp::If, std::move(inT), std::move(outT));
        break;
      }
      case 0x05: {  // else
        CtrlFrame f;
        if (!popCtrl(f))
          return fail("if branch type mismatch");
        if (f.op != CtrlOp::If)
          return fail("unexpected else");
        pushCtrl(CtrlOp::Else, std::move(f.startTypes), std::move(f.endTypes));
        break;
      }
      case 0x08: {  // throw
        uint32_t tagIdx = 0;
        if (!r.readU32(tagIdx) || tagIdx >= totalTags)
          return fail("invalid throw tag index");
        uint32_t tidx = mod.tagTypeIdx(tagIdx);
        if (tidx >= mod.types.size() || !popVals(mod.types[tidx].params))
          return fail("throw operand type mismatch");
        usesTry = true;
        markUnreachable();
        break;
      }
      case 0x06: {  // try
        std::vector<ValType> inT, outT;
        if (!readBlockType(r, mod, inT, outT))
          return fail("invalid try block type");
        if (!popVals(inT))
          return fail("try parameter type mismatch");
        pushCtrl(CtrlOp::Try, std::move(inT), std::move(outT));
        break;
      }
      case 0x07:    // catch
      case 0x19: {  // catch_all
        CtrlFrame f;
        uint32_t tagIdx = 0;
        if (!popCtrl(f))
          return fail("try result type mismatch");
        if (f.op != CtrlOp::Try && f.op != CtrlOp::Catch)
          return fail("catch without try");
        if (op == 0x07 && (!r.readU32(tagIdx) || tagIdx >= totalTags || mod.tagTypeIdx(tagIdx) >= mod.types.size()))
          return fail("catch tag index out of range");
        pushCtrl(op == 0x07 ? CtrlOp::Catch : CtrlOp::CatchAll,
                 op == 0x07 ? mod.types[mod.tagTypeIdx(tagIdx)].params : std::vector<ValType>{}, std::move(f.endTypes));
        break;
      }
      case 0x09: {  // rethrow
        uint32_t depth = 0;
        if (!r.readU32(depth) || depth >= ctrls.size())
          return fail("rethrow label out of range");
        const CtrlOp at = ctrls[ctrls.size() - 1 - depth].op;
        if (at != CtrlOp::Catch && at != CtrlOp::CatchAll)
          return fail("rethrow label is no catch");
        markUnreachable();
        break;
      }
      case 0x18: {  // delegate
        CtrlFrame f;
        uint32_t depth = 0;
        if (!popCtrl(f))
          return fail("try result type mismatch");
        if (f.op != CtrlOp::Try)
          return fail("delegate without try");
        if (!r.readU32(depth) || depth >= ctrls.size())
          return fail("delegate label out of range");
        usesExn = true;
        pushVals(f.endTypes);
        break;
      }
      case 0x0A:  // throw_ref
        if (!popValExpect(ValType::ExnRef))
          return fail("throw_ref requires exnref");
        markUnreachable();
        break;
      case 0x0B: {  // end
        CtrlFrame f;
        if (!popCtrl(f))
          return fail("block result type mismatch");
        if (f.op == CtrlOp::If && !areSubtypes(f.startTypes, f.endTypes))
          return fail("if without else must have matching param and result types");
        pushVals(f.endTypes);
        break;
      }
      case 0x0C: {  // br
        uint32_t depth = 0;
        if (!r.readU32(depth) || depth >= ctrls.size())
          return fail("branch depth out of range");
        if (!popVals(labelTypes(ctrls[ctrls.size() - 1 - depth])))
          return fail("br type mismatch");
        markUnreachable();
        break;
      }
      case 0x0D: {  // br_if
        uint32_t depth = 0;
        if (!r.readU32(depth) || depth >= ctrls.size())
          return fail("branch depth out of range");
        if (!popValExpect(ValType::I32))
          return fail("br_if condition must be i32");
        const auto& lt = labelTypes(ctrls[ctrls.size() - 1 - depth]);
        if (!popVals(lt))
          return fail("br_if type mismatch");
        pushVals(lt);
        break;
      }
      case 0x0E: {  // br_table
        uint32_t cnt = 0;
        if (!r.readU32(cnt) || cnt > r.n - r.pos)
          return fail("invalid br_table count");
        std::vector<uint32_t> targets(cnt);
        for (uint32_t i = 0; i < cnt; i++)
          if (!r.readU32(targets[i]) || targets[i] >= ctrls.size())
            return fail("br_table depth out of range");
        uint32_t defDepth = 0;
        if (!r.readU32(defDepth) || defDepth >= ctrls.size())
          return fail("br_table default depth out of range");
        if (!popValExpect(ValType::I32))
          return fail("br_table index must be i32");
        const auto& defLt = labelTypes(ctrls[ctrls.size() - 1 - defDepth]);
        for (uint32_t d : targets) {
          const auto& lt = labelTypes(ctrls[ctrls.size() - 1 - d]);
          if (lt.size() != defLt.size())
            return fail("br_table target arity mismatch");
          if (!hasVals(lt))
            return fail("br_table type mismatch");
        }
        if (!popVals(defLt))
          return fail("br_table default type mismatch");
        markUnreachable();
        break;
      }
      case 0x0F:  // return
        if (!popVals(ctrls[0].endTypes))
          return fail("return type mismatch");
        markUnreachable();
        break;
      case 0x10: {  // call
        uint32_t funcIdx = 0;
        if (!r.readU32(funcIdx) || funcIdx >= totalFuncs)
          return fail("call function index out of range");
        const FuncType& ft = mod.types[funcTypeIdx(funcIdx)];
        if (!popVals(ft.params))
          return fail("call argument type mismatch");
        pushVals(ft.results);
        break;
      }
      case 0x11: {  // call_indirect
        uint32_t typeIdx = 0, tableIdx = 0;
        if (!r.readU32(typeIdx) || !mod.isFuncType(typeIdx))
          return fail("call_indirect type index out of range");
        if (!r.readU32(tableIdx) || tableIdx >= totalTables)
          return fail("call_indirect table index out of range");
        if (!isFuncRef(tableElemTypes[tableIdx]))
          return fail("call_indirect requires funcref table");
        if (!popValExpect(tableAddrType(tableIdx)))
          return fail("call_indirect index type mismatch");
        const FuncType& ft = mod.types[typeIdx];
        if (!popVals(ft.params))
          return fail("call_indirect argument type mismatch");
        pushVals(ft.results);
        break;
      }
      case 0x12: {  // return_call
        uint32_t funcIdx = 0;
        if (!r.readU32(funcIdx) || funcIdx >= totalFuncs)
          return fail("return_call function index out of range");
        const FuncType& ft = mod.types[funcTypeIdx(funcIdx)];
        if (!areSubtypes(ft.results, ctrls[0].endTypes))
          return fail("return_call result type mismatch");
        if (!popVals(ft.params))
          return fail("return_call argument type mismatch");
        markUnreachable();
        break;
      }
      case 0x13: {  // return_call_indirect
        uint32_t typeIdx = 0, tableIdx = 0;
        if (!r.readU32(typeIdx) || !mod.isFuncType(typeIdx))
          return fail("return_call_indirect type index out of range");
        if (!r.readU32(tableIdx) || tableIdx >= totalTables)
          return fail("return_call_indirect table index out of range");
        if (!isFuncRef(tableElemTypes[tableIdx]))
          return fail("return_call_indirect requires funcref table");
        const FuncType& ft = mod.types[typeIdx];
        if (!areSubtypes(ft.results, ctrls[0].endTypes))
          return fail("return_call_indirect result type mismatch");
        if (!popValExpect(tableAddrType(tableIdx)))
          return fail("return_call_indirect index type mismatch");
        if (!popVals(ft.params))
          return fail("return_call_indirect argument type mismatch");
        markUnreachable();
        break;
      }
      case 0x14: {  // call_ref
        uint32_t typeIdx = 0;
        if (!r.readU32(typeIdx) || !mod.isFuncType(typeIdx))
          return fail("call_ref type index out of range");
        if (!popValExpect(refTo(mod.rtts[typeIdx], true)))
          return fail("call_ref needs a reference of its type");
        const FuncType& ft = mod.types[typeIdx];
        if (!popVals(ft.params))
          return fail("call_ref argument type mismatch");
        pushVals(ft.results);
        break;
      }
      case 0x15: {  // return_call_ref
        uint32_t typeIdx = 0;
        if (!r.readU32(typeIdx) || !mod.isFuncType(typeIdx))
          return fail("return_call_ref type index out of range");
        const FuncType& ft = mod.types[typeIdx];
        if (!areSubtypes(ft.results, ctrls[0].endTypes))
          return fail("return_call_ref result type mismatch");
        if (!popValExpect(refTo(mod.rtts[typeIdx], true)))
          return fail("return_call_ref needs a reference of its type");
        if (!popVals(ft.params))
          return fail("return_call_ref argument type mismatch");
        markUnreachable();
        break;
      }
      case 0x1A: {  // drop
        OptType t;
        if (!popVal(t))
          return fail("drop stack underflow");
        break;
      }
      case 0x1B: {  // select (untyped: numeric/v128 only)
        if (!popValExpect(ValType::I32))
          return fail("select condition must be i32");
        OptType t1, t2;
        if (!popVal(t1) || !popVal(t2))
          return fail("select stack underflow");
        if (t1.isRef() || t2.isRef())
          return fail("untyped select cannot operate on reference types");
        if (!t1.isUnknown() && !t2.isUnknown() && t1.type != t2.type)
          return fail("select operand type mismatch");
        pushVal(t1.isUnknown() ? t2 : t1);
        break;
      }
      case 0x1C: {  // select t*
        uint32_t cnt = 0;
        if (!r.readU32(cnt) || cnt != 1)
          return fail("invalid typed select arity");
        ValType vt = ValType::I32;
        if (!readValType(r, mod.rtts, vt))
          return fail("invalid typed select type");
        if (!popValExpect(ValType::I32) || !popValExpect(vt) || !popValExpect(vt))
          return fail("typed select operand type mismatch");
        usesExn = true;
        pushKnown(vt);
        break;
      }
      case 0x1F: {  // try_table
        std::vector<ValType> inT, outT;
        if (!readBlockType(r, mod, inT, outT))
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
            if (!r.readU32(labelIdx) || labelIdx >= ctrls.size())
              return fail("try_table catch label out of range");
            uint32_t tidx = mod.tagTypeIdx(tagIdx);
            if (tidx >= mod.types.size())
              return fail("try_table catch tag type out of range");
            std::vector<ValType> expected = mod.types[tidx].params;
            if (kind == 0x01)
              expected.push_back(asNonNull(ValType::ExnRef));
            if (!areSubtypes(expected, labelTypes(ctrls[ctrls.size() - 1 - labelIdx])))
              return fail("try_table catch label type mismatch");
          } else if (kind == 0x02 || kind == 0x03) {  // catch_all / catch_all_ref
            uint32_t labelIdx = 0;
            if (!r.readU32(labelIdx) || labelIdx >= ctrls.size())
              return fail("try_table catch_all label out of range");
            const auto& lt = labelTypes(ctrls[ctrls.size() - 1 - labelIdx]);
            if (kind == 0x02) {
              if (!lt.empty())
                return fail("try_table catch_all label must be empty");
            } else {
              if (lt.size() != 1 || topOf(lt[0]) != ValType::ExnRef)
                return fail("try_table catch_all_ref label must be [exnref]");
            }
          } else {
            return fail("invalid try_table catch kind");
          }
        }
        if (!popVals(inT))
          return fail("try_table parameter type mismatch");
        pushCtrl(CtrlOp::TryTable, std::move(inT), std::move(outT));
        break;
      }
      case 0x20: {  // local.get
        uint32_t localIdx = 0;
        if (!r.readU32(localIdx) || localIdx >= localTypes.size())
          return fail("local index out of range");
        if (!isSet[localIdx])
          return fail("local without a value");
        pushKnown(localTypes[localIdx]);
        break;
      }
      case 0x21: {  // local.set
        uint32_t localIdx = 0;
        if (!r.readU32(localIdx) || localIdx >= localTypes.size())
          return fail("local index out of range");
        if (!popValExpect(localTypes[localIdx]))
          return fail("local.set type mismatch");
        setLocal(localIdx);
        break;
      }
      case 0x22: {  // local.tee
        uint32_t localIdx = 0;
        if (!r.readU32(localIdx) || localIdx >= localTypes.size())
          return fail("local index out of range");
        if (!popValExpect(localTypes[localIdx]))
          return fail("local.tee type mismatch");
        setLocal(localIdx);
        pushKnown(localTypes[localIdx]);
        break;
      }
      case 0x23: {  // global.get
        uint32_t globalIdx = 0;
        if (!r.readU32(globalIdx) || globalIdx >= totalGlobals)
          return fail("global index out of range");
        pushKnown(globalTypes[globalIdx]);
        break;
      }
      case 0x24: {  // global.set
        uint32_t globalIdx = 0;
        if (!r.readU32(globalIdx) || globalIdx >= totalGlobals)
          return fail("global index out of range");
        if (!globalMut[globalIdx])
          return fail("global is immutable");
        if (!popValExpect(globalTypes[globalIdx]))
          return fail("global.set type mismatch");
        break;
      }
      case 0x25: {  // table.get
        uint32_t tableIdx = 0;
        if (!r.readU32(tableIdx) || tableIdx >= totalTables)
          return fail("table index out of range");
        if (!popValExpect(tableAddrType(tableIdx)))
          return fail("table.get index type mismatch");
        pushKnown(tableElemTypes[tableIdx]);
        break;
      }
      case 0x26: {  // table.set
        uint32_t tableIdx = 0;
        if (!r.readU32(tableIdx) || tableIdx >= totalTables)
          return fail("table index out of range");
        if (!popValExpect(tableElemTypes[tableIdx]) || !popValExpect(tableAddrType(tableIdx)))
          return fail("table.set operand type mismatch");
        break;
      }
      case 0x28:    // i32.load
      case 0x29:    // i64.load
      case 0x2A:    // f32.load
      case 0x2B:    // f64.load
      case 0x2C:    // i32.load8_s
      case 0x2D:    // i32.load8_u
      case 0x2E:    // i32.load16_s
      case 0x2F:    // i32.load16_u
      case 0x30:    // i64.load8_s
      case 0x31:    // i64.load8_u
      case 0x32:    // i64.load16_s
      case 0x33:    // i64.load16_u
      case 0x34:    // i64.load32_s
      case 0x35: {  // i64.load32_u
        static constexpr uint32_t kLoadAlign[14] = {2, 3, 2, 3, 0, 0, 1, 1, 0, 0, 1, 1, 2, 2};
        static constexpr ValType kLoadType[14] = {
            ValType::I32, ValType::I64, ValType::F32, ValType::F64, ValType::I32, ValType::I32, ValType::I32,
            ValType::I32, ValType::I64, ValType::I64, ValType::I64, ValType::I64, ValType::I64, ValType::I64};
        uint32_t idx = op - 0x28;
        uint32_t memIdx = 0;
        if (!readMemArg(r, kLoadAlign[idx], memIdx))
          return fail("invalid load memarg");
        if (!popValExpect(memAddrType(memIdx)))
          return fail("load address type mismatch");
        pushKnown(kLoadType[idx]);
        break;
      }
      case 0x36:    // i32.store
      case 0x37:    // i64.store
      case 0x38:    // f32.store
      case 0x39:    // f64.store
      case 0x3A:    // i32.store8
      case 0x3B:    // i32.store16
      case 0x3C:    // i64.store8
      case 0x3D:    // i64.store16
      case 0x3E: {  // i64.store32
        static constexpr uint32_t kStoreAlign[9] = {2, 3, 2, 3, 0, 1, 0, 1, 2};
        static constexpr ValType kStoreType[9] = {ValType::I32, ValType::I64, ValType::F32, ValType::F64, ValType::I32,
                                                  ValType::I32, ValType::I64, ValType::I64, ValType::I64};
        uint32_t idx = op - 0x36;
        uint32_t memIdx = 0;
        if (!readMemArg(r, kStoreAlign[idx], memIdx))
          return fail("invalid store memarg");
        if (!popValExpect(kStoreType[idx]) || !popValExpect(memAddrType(memIdx)))
          return fail("store operand type mismatch");
        break;
      }
      case 0x3F: {  // memory.size
        uint32_t memIdx = 0;
        if (!r.readU32(memIdx) || memIdx >= totalMems)
          return fail("memory index out of range");
        pushKnown(memAddrType(memIdx));
        break;
      }
      case 0x40: {  // memory.grow
        uint32_t memIdx = 0;
        if (!r.readU32(memIdx) || memIdx >= totalMems)
          return fail("memory index out of range");
        ValType at = memAddrType(memIdx);
        if (!popValExpect(at))
          return fail("memory.grow operand type mismatch");
        pushKnown(at);
        break;
      }
      case 0x41: {  // i32.const
        int32_t v = 0;
        if (!r.readI32(v))
          return fail("invalid i32.const");
        pushKnown(ValType::I32);
        break;
      }
      case 0x42: {  // i64.const
        int64_t v = 0;
        if (!r.readI64(v))
          return fail("invalid i64.const");
        pushKnown(ValType::I64);
        break;
      }
      case 0x43:  // f32.const
        if (!r.skip(4))
          return fail("truncated f32.const");
        pushKnown(ValType::F32);
        break;
      case 0x44:  // f64.const
        if (!r.skip(8))
          return fail("truncated f64.const");
        pushKnown(ValType::F64);
        break;
      case 0xD0: {  // ref.null
        ValType rt = ValType::FuncRef;
        if (!readHeapType(r, mod.rtts, true, rt))
          return fail("invalid ref.null type");
        pushKnown(rt);
        break;
      }
      case 0xD1: {  // ref.is_null
        OptType t;
        if (!popVal(t))
          return fail("ref.is_null stack underflow");
        if (!t.isUnknown() && !t.isRef())
          return fail("ref.is_null requires reference type");
        pushKnown(ValType::I32);
        break;
      }
      case 0xD2: {  // ref.func
        uint32_t funcIdx = 0;
        if (!r.readU32(funcIdx) || funcIdx >= totalFuncs)
          return fail("ref.func index out of range");
        named.push_back(funcIdx);
        pushKnown(funcRefType(funcIdx));
        break;
      }
      case 0xD3:  // ref.eq
        if (!binop(makeRef(ValType::AnyRef, RefKind::Eq), ValType::I32))
          return fail("ref.eq requires references that can be compared");
        break;
      case 0xFB:
        if (!validateGcOp(r))
          return fail("invalid instruction for objects");
        break;
      case 0xD4: {  // ref.as_non_null
        OptType ref;
        if (!popRef(ref))
          return fail("ref.as_non_null requires reference type");
        if (isConcrete(ref))
          ref.type = asNonNull(ref.type);
        pushVal(ref);
        break;
      }
      case 0xD5: {  // br_on_null
        uint32_t depth = 0;
        if (!r.readU32(depth) || depth >= ctrls.size())
          return fail("br_on_null depth out of range");
        OptType ref;
        if (!popRef(ref))
          return fail("br_on_null requires reference type");
        const auto& lt = labelTypes(ctrls[ctrls.size() - 1 - depth]);
        if (!popVals(lt))
          return fail("br_on_null label type mismatch");
        pushVals(lt);
        if (isConcrete(ref))
          ref.type = asNonNull(ref.type);
        pushVal(ref);
        break;
      }
      case 0xD6: {  // br_on_non_null
        uint32_t depth = 0;
        if (!r.readU32(depth) || depth >= ctrls.size())
          return fail("br_on_non_null depth out of range");
        const auto& lt = labelTypes(ctrls[ctrls.size() - 1 - depth]);
        if (lt.empty() || !isRefType(lt.back()))
          return fail("br_on_non_null target label must end with reference type");
        OptType ref;
        if (!popRef(ref) || (isConcrete(ref) && !isSubtype(asNonNull(ref.type), lt.back())))
          return fail("br_on_non_null reference type mismatch");
        std::vector<ValType> prefix(lt.begin(), lt.end() - 1);
        if (!popVals(prefix))
          return fail("br_on_non_null prefix type mismatch");
        pushVals(prefix);
        break;
      }
      case 0xFC: {  // saturating trunc / bulk memory / table ops
        uint32_t subop = 0;
        if (!r.readU32(subop) || subop > 17)
          return fail("invalid 0xFC opcode");
        if (subop <= 1) {
          if (!unop(ValType::F32, ValType::I32))
            return fail("trunc_sat operand type mismatch");
        } else if (subop <= 3) {
          if (!unop(ValType::F64, ValType::I32))
            return fail("trunc_sat operand type mismatch");
        } else if (subop <= 5) {
          if (!unop(ValType::F32, ValType::I64))
            return fail("trunc_sat operand type mismatch");
        } else if (subop <= 7) {
          if (!unop(ValType::F64, ValType::I64))
            return fail("trunc_sat operand type mismatch");
        } else if (subop == 8) {  // memory.init
          if (mod.dataCount < 0)
            return fail("data count section required");
          uint32_t dataIdx = 0, memIdx = 0;
          if (!r.readU32(dataIdx) || dataIdx >= mod.datas.size())
            return fail("memory.init data index out of range");
          if (!r.readU32(memIdx) || memIdx >= totalMems)
            return fail("memory.init memory index out of range");
          if (!popValExpect(ValType::I32) || !popValExpect(ValType::I32) || !popValExpect(memAddrType(memIdx)))
            return fail("memory.init operand type mismatch");
        } else if (subop == 9) {  // data.drop
          if (mod.dataCount < 0)
            return fail("data count section required");
          uint32_t dataIdx = 0;
          if (!r.readU32(dataIdx) || dataIdx >= mod.datas.size())
            return fail("data.drop index out of range");
        } else if (subop == 10) {  // memory.copy
          uint32_t dstMem = 0, srcMem = 0;
          if (!r.readU32(dstMem) || dstMem >= totalMems || !r.readU32(srcMem) || srcMem >= totalMems)
            return fail("memory.copy memory index out of range");
          ValType lenTy = (mod.memIs64(dstMem) && mod.memIs64(srcMem)) ? ValType::I64 : ValType::I32;
          if (!popValExpect(lenTy) || !popValExpect(memAddrType(srcMem)) || !popValExpect(memAddrType(dstMem)))
            return fail("memory.copy operand type mismatch");
        } else if (subop == 11) {  // memory.fill
          uint32_t memIdx = 0;
          if (!r.readU32(memIdx) || memIdx >= totalMems)
            return fail("memory.fill memory index out of range");
          ValType at = memAddrType(memIdx);
          if (!popValExpect(at) || !popValExpect(ValType::I32) || !popValExpect(at))
            return fail("memory.fill operand type mismatch");
        } else if (subop == 12) {  // table.init
          uint32_t elemIdx = 0, tableIdx = 0;
          if (!r.readU32(elemIdx) || elemIdx >= mod.elems.size())
            return fail("table.init elem index out of range");
          if (!r.readU32(tableIdx) || tableIdx >= totalTables)
            return fail("table.init table index out of range");
          if (!isSubtype(mod.elems[elemIdx].elemType, tableElemTypes[tableIdx]))
            return fail("table.init element type mismatch");
          if (!popValExpect(ValType::I32) || !popValExpect(ValType::I32) || !popValExpect(tableAddrType(tableIdx)))
            return fail("table.init operand type mismatch");
        } else if (subop == 13) {  // elem.drop
          uint32_t elemIdx = 0;
          if (!r.readU32(elemIdx) || elemIdx >= mod.elems.size())
            return fail("elem.drop index out of range");
        } else if (subop == 14) {  // table.copy
          uint32_t dstTbl = 0, srcTbl = 0;
          if (!r.readU32(dstTbl) || dstTbl >= totalTables || !r.readU32(srcTbl) || srcTbl >= totalTables)
            return fail("table.copy table index out of range");
          if (!isSubtype(tableElemTypes[srcTbl], tableElemTypes[dstTbl]))
            return fail("table.copy element type mismatch");
          ValType lenTy = (tableIs64[dstTbl] && tableIs64[srcTbl]) ? ValType::I64 : ValType::I32;
          if (!popValExpect(lenTy) || !popValExpect(tableAddrType(srcTbl)) || !popValExpect(tableAddrType(dstTbl)))
            return fail("table.copy operand type mismatch");
        } else if (subop == 15) {  // table.grow
          uint32_t tableIdx = 0;
          if (!r.readU32(tableIdx) || tableIdx >= totalTables)
            return fail("table.grow index out of range");
          ValType at = tableAddrType(tableIdx);
          if (!popValExpect(at) || !popValExpect(tableElemTypes[tableIdx]))
            return fail("table.grow operand type mismatch");
          pushKnown(at);
        } else if (subop == 16) {  // table.size
          uint32_t tableIdx = 0;
          if (!r.readU32(tableIdx) || tableIdx >= totalTables)
            return fail("table.size index out of range");
          pushKnown(tableAddrType(tableIdx));
        } else {  // 17: table.fill
          uint32_t tableIdx = 0;
          if (!r.readU32(tableIdx) || tableIdx >= totalTables)
            return fail("table.fill index out of range");
          ValType at = tableAddrType(tableIdx);
          if (!popValExpect(at) || !popValExpect(tableElemTypes[tableIdx]) || !popValExpect(at))
            return fail("table.fill operand type mismatch");
        }
        break;
      }
      case 0xFD: {  // 128-bit SIMD + Relaxed SIMD (0..275)
        uint32_t subop = 0;
        if (!r.readU32(subop) || subop > 275)
          return fail("invalid 0xFD SIMD opcode");
        if (subop == 0) {  // v128.load
          uint32_t memIdx = 0;
          if (!readMemArg(r, 4, memIdx))
            return fail("invalid SIMD memarg");
          if (!popValExpect(memAddrType(memIdx)))
            return fail("v128.load address type mismatch");
          pushKnown(ValType::V128);
        } else if (subop == 11) {  // v128.store
          uint32_t memIdx = 0;
          if (!readMemArg(r, 4, memIdx))
            return fail("invalid SIMD memarg");
          if (!popValExpect(ValType::V128) || !popValExpect(memAddrType(memIdx)))
            return fail("v128.store operand type mismatch");
        } else if ((subop >= 1 && subop <= 6) || subop == 10 || subop == 93) {
          uint32_t memIdx = 0;
          if (!readMemArg(r, 3, memIdx))
            return fail("invalid SIMD memarg");
          if (!popValExpect(memAddrType(memIdx)))
            return fail("SIMD load address type mismatch");
          pushKnown(ValType::V128);
        } else if (subop == 7) {  // v128.load8_splat
          uint32_t memIdx = 0;
          if (!readMemArg(r, 0, memIdx))
            return fail("invalid SIMD memarg");
          if (!popValExpect(memAddrType(memIdx)))
            return fail("SIMD load address type mismatch");
          pushKnown(ValType::V128);
        } else if (subop == 8) {  // v128.load16_splat
          uint32_t memIdx = 0;
          if (!readMemArg(r, 1, memIdx))
            return fail("invalid SIMD memarg");
          if (!popValExpect(memAddrType(memIdx)))
            return fail("SIMD load address type mismatch");
          pushKnown(ValType::V128);
        } else if (subop == 9 || subop == 92) {  // v128.load32_splat / load32_zero
          uint32_t memIdx = 0;
          if (!readMemArg(r, 2, memIdx))
            return fail("invalid SIMD memarg");
          if (!popValExpect(memAddrType(memIdx)))
            return fail("SIMD load address type mismatch");
          pushKnown(ValType::V128);
        } else if (subop == 12) {  // v128.const
          if (!r.skip(16))
            return fail("truncated v128.const");
          pushKnown(ValType::V128);
        } else if (subop == 13) {  // i8x16.shuffle
          for (int i = 0; i < 16; i++) {
            uint8_t lane = 0;
            if (!r.readByte(lane) || lane >= 32)
              return fail("invalid shuffle lane index");
          }
          if (!binop(ValType::V128, ValType::V128))
            return fail("i8x16.shuffle operand type mismatch");
        } else if (subop >= 15 && subop <= 20) {  // splat
          ValType scalarTy = (subop <= 17) ? ValType::I32 : (subop == 18) ? ValType::I64
                                                        : (subop == 19)   ? ValType::F32
                                                                          : ValType::F64;
          if (!unop(scalarTy, ValType::V128))
            return fail("SIMD splat operand type mismatch");
        } else if (subop >= 21 && subop <= 34) {  // extract_lane / replace_lane
          uint8_t lane = 0;
          uint8_t maxLane = (subop <= 23) ? 16 : (subop <= 26)                             ? 8
                                             : (subop <= 28 || subop == 31 || subop == 32) ? 4
                                                                                           : 2;
          if (!r.readByte(lane) || lane >= maxLane)
            return fail("SIMD lane index out of range");
          bool isReplace = (subop == 23 || subop == 26 || subop == 28 || subop == 30 || subop == 32 || subop == 34);
          ValType laneTy = (subop <= 28) ? ValType::I32 : (subop <= 30) ? ValType::I64
                                                      : (subop <= 32)   ? ValType::F32
                                                                        : ValType::F64;
          if (isReplace) {
            if (!popValExpect(laneTy) || !popValExpect(ValType::V128))
              return fail("SIMD replace_lane operand type mismatch");
            pushKnown(ValType::V128);
          } else {
            if (!unop(ValType::V128, laneTy))
              return fail("SIMD extract_lane operand type mismatch");
          }
        } else if (subop == 77) {  // v128.not
          if (!unop(ValType::V128, ValType::V128))
            return fail("v128.not operand type mismatch");
        } else if (subop == 82) {  // v128.bitselect
          if (!popValExpect(ValType::V128) || !popValExpect(ValType::V128) || !popValExpect(ValType::V128))
            return fail("v128.bitselect operand type mismatch");
          pushKnown(ValType::V128);
        } else if (subop >= 84 && subop <= 91) {  // load/store lane
          uint32_t kind = (subop - 84) & 3u;
          uint8_t maxLane = (uint8_t)(16u >> kind);
          uint32_t memIdx = 0;
          if (!readMemArg(r, kind, memIdx))
            return fail("invalid SIMD lane memarg");
          uint8_t lane = 0;
          if (!r.readByte(lane) || lane >= maxLane)
            return fail("SIMD lane index out of range");
          if (!popValExpect(ValType::V128) || !popValExpect(memAddrType(memIdx)))
            return fail("SIMD lane load/store operand type mismatch");
          if (subop <= 87)
            pushKnown(ValType::V128);
        } else if (isSimdToScalarSubop(subop)) {
          if (!unop(ValType::V128, ValType::I32))
            return fail("SIMD scalar op operand type mismatch");
        } else if (isSimdShiftSubop(subop)) {
          if (!popValExpect(ValType::I32) || !popValExpect(ValType::V128))
            return fail("SIMD shift operand type mismatch");
          pushKnown(ValType::V128);
        } else if (isSimdTernarySubop(subop)) {
          if (!popValExpect(ValType::V128) || !popValExpect(ValType::V128) || !popValExpect(ValType::V128))
            return fail("SIMD ternary op operand type mismatch");
          pushKnown(ValType::V128);
        } else if (isSimdUnarySubop(subop)) {
          if (!unop(ValType::V128, ValType::V128))
            return fail("SIMD unary op operand type mismatch");
        } else if (isSimdUnassigned(subop)) {
          return fail("invalid SIMD opcode");
        } else {
          if (!binop(ValType::V128, ValType::V128))
            return fail("SIMD binary op operand type mismatch");
        }
        break;
      }
      case 0xFE: {  // Threads / Atomics (0x00..0x4E)
        uint32_t subop = 0;
        if (!r.readU32(subop) || subop > 0x4E)
          return fail("invalid 0xFE atomic opcode");
        if (subop == 0x00) {  // memory.atomic.notify
          uint32_t memIdx = 0;
          if (!readMemArg(r, 2, memIdx))
            return fail("invalid atomic memarg");
          if (!popValExpect(ValType::I32) || !popValExpect(memAddrType(memIdx)))
            return fail("atomic.notify operand type mismatch");
          pushKnown(ValType::I32);
        } else if (subop == 0x01) {  // memory.atomic.wait32
          uint32_t memIdx = 0;
          if (!readMemArg(r, 2, memIdx))
            return fail("invalid atomic memarg");
          if (!popValExpect(ValType::I64) || !popValExpect(ValType::I32) || !popValExpect(memAddrType(memIdx)))
            return fail("atomic.wait32 operand type mismatch");
          pushKnown(ValType::I32);
        } else if (subop == 0x02) {  // memory.atomic.wait64
          uint32_t memIdx = 0;
          if (!readMemArg(r, 3, memIdx))
            return fail("invalid atomic memarg");
          if (!popValExpect(ValType::I64) || !popValExpect(ValType::I64) || !popValExpect(memAddrType(memIdx)))
            return fail("atomic.wait64 operand type mismatch");
          pushKnown(ValType::I32);
        } else if (subop == 0x03) {  // atomic.fence
          uint8_t zero = 0;
          if (!r.readByte(zero) || zero != 0x00)
            return fail("invalid atomic.fence immediate");
        } else if (subop >= 0x10) {
          static constexpr uint32_t kAtomicAlign[7] = {2, 3, 0, 1, 0, 1, 2};
          static constexpr bool kAtomicIs32[7] = {true, false, true, true, false, false, false};
          uint32_t k = (subop - 0x10) % 7;
          uint32_t memIdx = 0;
          if (!readMemArg(r, kAtomicAlign[k], memIdx))
            return fail("invalid atomic memarg");
          ValType vt = kAtomicIs32[k] ? ValType::I32 : ValType::I64;
          ValType at = memAddrType(memIdx);
          if (subop <= 0x16) {  // atomic loads
            if (!popValExpect(at))
              return fail("atomic load address type mismatch");
            pushKnown(vt);
          } else if (subop <= 0x1D) {  // atomic stores
            if (!popValExpect(vt) || !popValExpect(at))
              return fail("atomic store operand type mismatch");
          } else if (subop <= 0x47) {  // atomic RMW
            if (!popValExpect(vt) || !popValExpect(at))
              return fail("atomic RMW operand type mismatch");
            pushKnown(vt);
          } else {  // 0x48..0x4E: atomic cmpxchg
            if (!popValExpect(vt) || !popValExpect(vt) || !popValExpect(at))
              return fail("atomic cmpxchg operand type mismatch");
            pushKnown(vt);
          }
        } else {
          return fail("invalid 0xFE atomic opcode");
        }
        break;
      }
      default:
        return fail("invalid opcode");
      }
    usesExn |= r.sawExn;
    }

    if (!ctrls.empty())
      return fail("unclosed block in function body");
    return true;
  };

  for (size_t i = 0; i < mod.funcs.size(); i++)
    if (!validateFuncBody(mod.funcs[i])) {
      if (err)
        *err = (err->empty() ? "invalid instruction" : *err) + " in function " + std::to_string(importTypes.size() + i);
      return false;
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
    if (ex.kind == 4 && ex.index >= totalTags)
      return fail("export tag index out of range");
  }

  for (const ElemSeg& seg : mod.elems) {
    if (seg.mode == 0) {
      if (seg.tableIdx >= totalTables)
        return fail("element segment table index out of range");
      if (!isSubtype(seg.elemType, tableElemTypes[seg.tableIdx]))
        return fail("element segment type mismatch");
      if (!validateConstExpr(seg.offset, tableAddrType(seg.tableIdx), totalGlobals))
        return false;
    }
    for (uint32_t fidx : seg.funcIndices)
      if (fidx >= totalFuncs)
        return fail("element segment func index out of range");
      else
        isDeclared[fidx] = true;
    for (const ConstExpr& e : seg.elemExprs)
      if (!validateConstExpr(e, seg.elemType, totalGlobals))
        return false;
  }

  for (const DataSeg& seg : mod.datas) {
    if (seg.mode == 0) {
      if (seg.memIdx >= totalMems)
        return fail("data segment memory index out of range");
      if (!validateConstExpr(seg.offset, memAddrType(seg.memIdx), totalGlobals))
        return false;
    }
  }

  for (const Export& ex : mod.exports)
    if (ex.kind == 0)
  if (usesTry && usesExn)
    return fail("legacy exception handling together with the standard one");
      isDeclared[ex.index] = true;
  for (const uint32_t func : named)
    if (!isDeclared[func])
      return fail("undeclared reference to a function");
  return true;
}

bool validate(const uint8_t* data, size_t size, std::string* err) {
  Module mod;
  return parseModule(data, size, mod, err) && validateModule(mod, err);
}

}  // namespace rivr_wasm
