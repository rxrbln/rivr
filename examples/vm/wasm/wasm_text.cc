// The text format of WebAssembly: symbolic expressions, and modules made from them (WebAssembly 3.0, 6; with threads,
// the exceptions of old, and the proposals that the official tests come with)
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "wasm_text.h"
#include "../vm_text.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

namespace rivr_wasm {

namespace {

bool isIdChar(unsigned char c) {
  return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c && std::strchr("!#$%&'*+-./:<=>?@\\^_`|~", c));
}

int hexDigit(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  return c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// ============================================================================
// Symbolic expressions
// ============================================================================

struct TextReader {
  std::string_view s;
  std::string& err;
  size_t p = 0;

  bool fail(const char* msg, size_t at) {
    size_t line = 1;
    for (size_t i = 0; i < at && i < s.size(); i++)
      line += s[i] == '\n';
    err = "line " + std::to_string(line) + ": " + msg;
    return false;
  }

  bool skipSpace() {
    while (p < s.size()) {
      const char c = s[p];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        p++;
      } else if (s.substr(p, 2) == ";;") {
        while (p < s.size() && s[p] != '\n' && s[p] != '\r')
          p++;
      } else if (s.substr(p, 2) == "(;") {
        const size_t from = p;
        size_t depth = 0;
        do {
          if (p + 1 >= s.size())
            return fail("unclosed comment", from);
          const std::string_view two = s.substr(p, 2);
          const bool opens = two == "(;", closes = two == ";)";
          depth += opens;
          depth -= closes;
          p += opens || closes ? 2 : 1;
        } while (depth);
      } else {
        break;
      }
    }
    return true;
  }

  bool readString(std::string& out) {
    const size_t from = p++;
    while (p < s.size() && s[p] != '"') {
      const unsigned char c = (unsigned char)s[p++];
      if (c < 0x20 || c == 0x7F)
        return fail("illegal character in a string", p - 1);
      if (c != '\\') {
        out += (char)c;
        continue;
      }
      if (p >= s.size())
        break;
      const char e = s[p++];
      switch (e) {
      case 't': out += '\t'; continue;
      case 'n': out += '\n'; continue;
      case 'r': out += '\r'; continue;
      case '"':
      case '\'':
      case '\\': out += e; continue;
      case 'u': {
        if (p >= s.size() || s[p] != '{')
          return fail("malformed escape", p);
        const size_t close = s.find('}', p);
        uint64_t cp = 0;
        if (close == std::string_view::npos || !readInt("0x" + std::string(s.substr(p + 1, close - p - 1)), 32, false, cp) || cp >= 0x110000 || (cp >= 0xD800 && cp < 0xE000))
          return fail("malformed escape", p);
        utf8::append(out, (uint32_t)cp);
        p = close + 1;
        continue;
      }
      default: break;
      }
      const int hi = hexDigit(e), lo = p < s.size() ? hexDigit(s[p]) : -1;
      if (hi < 0 || lo < 0)
        return fail("malformed escape", p);
      out += (char)(hi << 4 | lo);
      p++;
    }
    if (p >= s.size())
      return fail("unclosed string", from);
    p++;
    return true;
  }

  // Everything up to the next space or parenthesis is one token. In annotations it may have any form
  bool readToken(SExpr& out, bool isNote) {
    out.pos = p;
    size_t strings = 0, chars = 0, others = 0;
    bool isNamed = false;
    std::string text;
    while (p < s.size()) {
      const char c = s[p];
      if (c == '"') {
        isNamed = s.substr(out.pos, p - out.pos) == "$";
        strings++;
        if (!readString(text))
          return false;
      } else if (isIdChar((unsigned char)c)) {
        chars++;
        text += c;
        p++;
      } else if (std::strchr(",;[]{}", c) && c && s.substr(p, 2) != ";;") {
        others++;
        p++;
      } else {
        break;
      }
    }
    if (p == out.pos)
      return fail("illegal character", p);
    if (strings == 1 && !chars && !others) {
      out.kind = SExpr::String;
      out.text = std::move(text);
      return true;
    }
    out.kind = SExpr::Word;
    out.text = std::move(text);
    if (isNote)
      return true;
    if (others || (strings && !(isNamed && strings == 1 && chars == 1)))
      return fail("unknown operator", out.pos);
    if (out.text[0] == '$' && (out.text.size() == 1 || !utf8::is_valid(out.text.data(), out.text.size())))
      return fail("malformed or empty identifier", out.pos);
    return true;
  }

  bool readNote() {  // behind "(@"
    const size_t from = p;
    std::string name;
    if (p < s.size() && s[p] == '"') {
      if (!readString(name))
        return false;
      if (!utf8::is_valid(name.data(), name.size()))
        return fail("malformed UTF-8 encoding", from);
    } else {
      while (p < s.size() && isIdChar((unsigned char)s[p]))
        name += s[p++];
    }
    if (name.empty())
      return fail("empty annotation id", from);
    std::vector<SExpr> content;
    return readItems(content, from, true);
  }

  // Up to the parenthesis that closes the list, or to the end of the text
  bool readItems(std::vector<SExpr>& out, size_t from, bool isNote) {
    const bool isInner = from != std::string_view::npos;
    for (;;) {
      if (!skipSpace())
        return false;
      if (p >= s.size())
        return !isInner || fail("unclosed parenthesis", from);
      if (s[p] == ')') {
        if (!isInner)
          return fail("unexpected token", p);
        p++;
        return true;
      }
      const size_t at = p;
      if (s[p] != '(') {
        out.emplace_back();
        if (!readToken(out.back(), isNote))
          return false;
      } else if (!isNote && s.substr(p, 2) == "(@") {
        p += 2;
        if (!readNote())
          return false;
      } else {
        p++;
        out.emplace_back();
        out.back().pos = at;
        if (!readItems(out.back().items, at, isNote))
          return false;
      }
    }
  }
};

// ============================================================================
// Instructions
// ============================================================================

enum class Imm : uint8_t { None,
                           Label,
                           Labels,
                           Func,
                           CallIndirect,
                           Type,
                           Local,
                           Global,
                           Table,
                           TableInit,
                           TableCopy,
                           Mem,
                           MemInit,
                           MemCopy,
                           MemArg,
                           MemLane,
                           I32,
                           I64,
                           F32,
                           F64,
                           V128,
                           Shuffle,
                           Lane,
                           Heap,
                           Test,
                           Cast,
                           Branch,
                           Field,
                           NewFixed,
                           TypeData,
                           TypeElem,
                           TypeType,
                           Elem,
                           Data,
                           Select,
                           Tag,
                           Zero,
                           Block,
                           If,
                           Try,
                           TryTable };

struct OpInfo {
  uint8_t prefix = 0;
  uint16_t code = 0;
  Imm imm = Imm::None;
  uint8_t align = 0;  // the natural one, as a power of two
};

const std::unordered_map<std::string_view, OpInfo>& opInfos() {
  static const auto* const table = [] {
    auto* const ops = new std::unordered_map<std::string_view, OpInfo>;
    // Names of codes that follow each other, "_" for one without; the digits are the natural alignments
    const auto add = [&](uint8_t prefix, uint16_t code, Imm imm, std::string_view names, const char* aligns = nullptr) {
      for (size_t at = 0; at < names.size(); code++) {
        const size_t end = std::min(names.find(' ', at), names.size());
        const std::string_view name = names.substr(at, end - at);
        const uint8_t align = aligns ? (uint8_t)(*aligns++ - '0') : 0;
        if (name != "_")
          ops->emplace(name, OpInfo{prefix, code, imm, align});
        at = end + 1;
      }
    };
    add(0, 0x00, Imm::None, "unreachable nop");
    add(0, 0x02, Imm::Block, "block loop");
    add(0, 0x04, Imm::If, "if");
    add(0, 0x06, Imm::Try, "try");
    add(0, 0x08, Imm::Tag, "throw");
    add(0, 0x09, Imm::Label, "rethrow");
    add(0, 0x0A, Imm::None, "throw_ref");
    add(0, 0x0C, Imm::Label, "br br_if");
    add(0, 0x0E, Imm::Labels, "br_table");
    add(0, 0x0F, Imm::None, "return");
    add(0, 0x10, Imm::Func, "call");
    add(0, 0x11, Imm::CallIndirect, "call_indirect");
    add(0, 0x12, Imm::Func, "return_call");
    add(0, 0x13, Imm::CallIndirect, "return_call_indirect");
    add(0, 0x14, Imm::Type, "call_ref return_call_ref");
    add(0, 0x1A, Imm::None, "drop");
    add(0, 0x1B, Imm::Select, "select");
    add(0, 0x1F, Imm::TryTable, "try_table");
    add(0, 0x20, Imm::Local, "local.get local.set local.tee");
    add(0, 0x23, Imm::Global, "global.get global.set");
    add(0, 0x25, Imm::Table, "table.get table.set");
    add(0, 0x28, Imm::MemArg, "i32.load i64.load f32.load f64.load i32.load8_s i32.load8_u i32.load16_s i32.load16_u i64.load8_s i64.load8_u i64.load16_s i64.load16_u i64.load32_s i64.load32_u "
                              "i32.store i64.store f32.store f64.store i32.store8 i32.store16 i64.store8 i64.store16 i64.store32",
        "23230011001122232301012");
    add(0, 0x3F, Imm::Mem, "memory.size memory.grow");
    add(0, 0x41, Imm::I32, "i32.const");
    add(0, 0x42, Imm::I64, "i64.const");
    add(0, 0x43, Imm::F32, "f32.const");
    add(0, 0x44, Imm::F64, "f64.const");
    add(0, 0x45, Imm::None,
        "i32.eqz i32.eq i32.ne i32.lt_s i32.lt_u i32.gt_s i32.gt_u i32.le_s i32.le_u i32.ge_s i32.ge_u "
        "i64.eqz i64.eq i64.ne i64.lt_s i64.lt_u i64.gt_s i64.gt_u i64.le_s i64.le_u i64.ge_s i64.ge_u "
        "f32.eq f32.ne f32.lt f32.gt f32.le f32.ge f64.eq f64.ne f64.lt f64.gt f64.le f64.ge "
        "i32.clz i32.ctz i32.popcnt i32.add i32.sub i32.mul i32.div_s i32.div_u i32.rem_s i32.rem_u i32.and i32.or i32.xor i32.shl i32.shr_s i32.shr_u i32.rotl i32.rotr "
        "i64.clz i64.ctz i64.popcnt i64.add i64.sub i64.mul i64.div_s i64.div_u i64.rem_s i64.rem_u i64.and i64.or i64.xor i64.shl i64.shr_s i64.shr_u i64.rotl i64.rotr "
        "f32.abs f32.neg f32.ceil f32.floor f32.trunc f32.nearest f32.sqrt f32.add f32.sub f32.mul f32.div f32.min f32.max f32.copysign "
        "f64.abs f64.neg f64.ceil f64.floor f64.trunc f64.nearest f64.sqrt f64.add f64.sub f64.mul f64.div f64.min f64.max f64.copysign "
        "i32.wrap_i64 i32.trunc_f32_s i32.trunc_f32_u i32.trunc_f64_s i32.trunc_f64_u i64.extend_i32_s i64.extend_i32_u i64.trunc_f32_s i64.trunc_f32_u i64.trunc_f64_s i64.trunc_f64_u "
        "f32.convert_i32_s f32.convert_i32_u f32.convert_i64_s f32.convert_i64_u f32.demote_f64 f64.convert_i32_s f64.convert_i32_u f64.convert_i64_s f64.convert_i64_u f64.promote_f32 "
        "i32.reinterpret_f32 i64.reinterpret_f64 f32.reinterpret_i32 f64.reinterpret_i64 i32.extend8_s i32.extend16_s i64.extend8_s i64.extend16_s i64.extend32_s");
    add(0, 0xD0, Imm::Heap, "ref.null");
    add(0, 0xD1, Imm::None, "ref.is_null");
    add(0, 0xD2, Imm::Func, "ref.func");
    add(0, 0xD3, Imm::None, "ref.eq ref.as_non_null");
    add(0, 0xD5, Imm::Label, "br_on_null br_on_non_null");

    add(0xFB, 0, Imm::Type, "struct.new struct.new_default");
    add(0xFB, 2, Imm::Field, "struct.get struct.get_s struct.get_u struct.set");
    add(0xFB, 6, Imm::Type, "array.new array.new_default");
    add(0xFB, 8, Imm::NewFixed, "array.new_fixed");
    add(0xFB, 9, Imm::TypeData, "array.new_data");
    add(0xFB, 10, Imm::TypeElem, "array.new_elem");
    add(0xFB, 11, Imm::Type, "array.get array.get_s array.get_u array.set");
    add(0xFB, 15, Imm::None, "array.len");
    add(0xFB, 16, Imm::Type, "array.fill");
    add(0xFB, 17, Imm::TypeType, "array.copy");
    add(0xFB, 18, Imm::TypeData, "array.init_data");
    add(0xFB, 19, Imm::TypeElem, "array.init_elem");
    add(0xFB, 20, Imm::Test, "ref.test");
    add(0xFB, 22, Imm::Cast, "ref.cast");
    add(0xFB, 24, Imm::Branch, "br_on_cast br_on_cast_fail");
    add(0xFB, 26, Imm::None, "any.convert_extern extern.convert_any ref.i31 i31.get_s i31.get_u");
    add(0xFB, 32, Imm::Type, "struct.new_desc struct.new_default_desc ref.get_desc");
    add(0xFB, 35, Imm::Cast, "ref.cast_desc_eq");
    add(0xFB, 37, Imm::Branch, "br_on_cast_desc_eq br_on_cast_desc_eq_fail");

    add(0xFC, 0, Imm::None, "i32.trunc_sat_f32_s i32.trunc_sat_f32_u i32.trunc_sat_f64_s i32.trunc_sat_f64_u i64.trunc_sat_f32_s i64.trunc_sat_f32_u i64.trunc_sat_f64_s i64.trunc_sat_f64_u");
    add(0xFC, 8, Imm::MemInit, "memory.init");
    add(0xFC, 9, Imm::Data, "data.drop");
    add(0xFC, 10, Imm::MemCopy, "memory.copy");
    add(0xFC, 11, Imm::Mem, "memory.fill");
    add(0xFC, 12, Imm::TableInit, "table.init");
    add(0xFC, 13, Imm::Elem, "elem.drop");
    add(0xFC, 14, Imm::TableCopy, "table.copy");
    add(0xFC, 15, Imm::Table, "table.grow table.size table.fill");
    add(0xFC, 19, Imm::None, "i64.add128 i64.sub128 i64.mul_wide_s i64.mul_wide_u");

    add(0xFD, 0, Imm::MemArg, "v128.load v128.load8x8_s v128.load8x8_u v128.load16x4_s v128.load16x4_u v128.load32x2_s v128.load32x2_u v128.load8_splat v128.load16_splat v128.load32_splat v128.load64_splat v128.store", "433333301234");
    add(0xFD, 12, Imm::V128, "v128.const");
    add(0xFD, 13, Imm::Shuffle, "i8x16.shuffle");
    add(0xFD, 14, Imm::None, "i8x16.swizzle i8x16.splat i16x8.splat i32x4.splat i64x2.splat f32x4.splat f64x2.splat");
    add(0xFD, 21, Imm::Lane,
        "i8x16.extract_lane_s i8x16.extract_lane_u i8x16.replace_lane i16x8.extract_lane_s i16x8.extract_lane_u i16x8.replace_lane i32x4.extract_lane i32x4.replace_lane "
        "i64x2.extract_lane i64x2.replace_lane f32x4.extract_lane f32x4.replace_lane f64x2.extract_lane f64x2.replace_lane");
    add(0xFD, 35, Imm::None,
        "i8x16.eq i8x16.ne i8x16.lt_s i8x16.lt_u i8x16.gt_s i8x16.gt_u i8x16.le_s i8x16.le_u i8x16.ge_s i8x16.ge_u i16x8.eq i16x8.ne i16x8.lt_s i16x8.lt_u i16x8.gt_s i16x8.gt_u i16x8.le_s i16x8.le_u i16x8.ge_s i16x8.ge_u "
        "i32x4.eq i32x4.ne i32x4.lt_s i32x4.lt_u i32x4.gt_s i32x4.gt_u i32x4.le_s i32x4.le_u i32x4.ge_s i32x4.ge_u f32x4.eq f32x4.ne f32x4.lt f32x4.gt f32x4.le f32x4.ge f64x2.eq f64x2.ne f64x2.lt f64x2.gt f64x2.le f64x2.ge "
        "v128.not v128.and v128.andnot v128.or v128.xor v128.bitselect v128.any_true");
    add(0xFD, 84, Imm::MemLane, "v128.load8_lane v128.load16_lane v128.load32_lane v128.load64_lane v128.store8_lane v128.store16_lane v128.store32_lane v128.store64_lane", "01230123");
    add(0xFD, 92, Imm::MemArg, "v128.load32_zero v128.load64_zero", "23");
    add(0xFD, 94, Imm::None,
        "f32x4.demote_f64x2_zero f64x2.promote_low_f32x4 i8x16.abs i8x16.neg i8x16.popcnt i8x16.all_true i8x16.bitmask i8x16.narrow_i16x8_s i8x16.narrow_i16x8_u f32x4.ceil f32x4.floor f32x4.trunc f32x4.nearest "
        "i8x16.shl i8x16.shr_s i8x16.shr_u i8x16.add i8x16.add_sat_s i8x16.add_sat_u i8x16.sub i8x16.sub_sat_s i8x16.sub_sat_u f64x2.ceil f64x2.floor i8x16.min_s i8x16.min_u i8x16.max_s i8x16.max_u f64x2.trunc i8x16.avgr_u "
        "i16x8.extadd_pairwise_i8x16_s i16x8.extadd_pairwise_i8x16_u i32x4.extadd_pairwise_i16x8_s i32x4.extadd_pairwise_i16x8_u i16x8.abs i16x8.neg i16x8.q15mulr_sat_s i16x8.all_true i16x8.bitmask i16x8.narrow_i32x4_s i16x8.narrow_i32x4_u "
        "i16x8.extend_low_i8x16_s i16x8.extend_high_i8x16_s i16x8.extend_low_i8x16_u i16x8.extend_high_i8x16_u i16x8.shl i16x8.shr_s i16x8.shr_u i16x8.add i16x8.add_sat_s i16x8.add_sat_u i16x8.sub i16x8.sub_sat_s i16x8.sub_sat_u f64x2.nearest i16x8.mul "
        "i16x8.min_s i16x8.min_u i16x8.max_s i16x8.max_u _ i16x8.avgr_u i16x8.extmul_low_i8x16_s i16x8.extmul_high_i8x16_s i16x8.extmul_low_i8x16_u i16x8.extmul_high_i8x16_u "
        "i32x4.abs i32x4.neg _ i32x4.all_true i32x4.bitmask _ _ i32x4.extend_low_i16x8_s i32x4.extend_high_i16x8_s i32x4.extend_low_i16x8_u i32x4.extend_high_i16x8_u i32x4.shl i32x4.shr_s i32x4.shr_u i32x4.add _ _ i32x4.sub _ _ _ i32x4.mul "
        "i32x4.min_s i32x4.min_u i32x4.max_s i32x4.max_u i32x4.dot_i16x8_s _ i32x4.extmul_low_i16x8_s i32x4.extmul_high_i16x8_s i32x4.extmul_low_i16x8_u i32x4.extmul_high_i16x8_u "
        "i64x2.abs i64x2.neg _ i64x2.all_true i64x2.bitmask _ _ i64x2.extend_low_i32x4_s i64x2.extend_high_i32x4_s i64x2.extend_low_i32x4_u i64x2.extend_high_i32x4_u i64x2.shl i64x2.shr_s i64x2.shr_u i64x2.add _ _ i64x2.sub _ _ _ i64x2.mul "
        "i64x2.eq i64x2.ne i64x2.lt_s i64x2.gt_s i64x2.le_s i64x2.ge_s i64x2.extmul_low_i32x4_s i64x2.extmul_high_i32x4_s i64x2.extmul_low_i32x4_u i64x2.extmul_high_i32x4_u "
        "f32x4.abs f32x4.neg _ f32x4.sqrt f32x4.add f32x4.sub f32x4.mul f32x4.div f32x4.min f32x4.max f32x4.pmin f32x4.pmax f64x2.abs f64x2.neg _ f64x2.sqrt f64x2.add f64x2.sub f64x2.mul f64x2.div f64x2.min f64x2.max f64x2.pmin f64x2.pmax "
        "i32x4.trunc_sat_f32x4_s i32x4.trunc_sat_f32x4_u f32x4.convert_i32x4_s f32x4.convert_i32x4_u i32x4.trunc_sat_f64x2_s_zero i32x4.trunc_sat_f64x2_u_zero f64x2.convert_low_i32x4_s f64x2.convert_low_i32x4_u "
        "i8x16.relaxed_swizzle i32x4.relaxed_trunc_f32x4_s i32x4.relaxed_trunc_f32x4_u i32x4.relaxed_trunc_f64x2_s_zero i32x4.relaxed_trunc_f64x2_u_zero f32x4.relaxed_madd f32x4.relaxed_nmadd f64x2.relaxed_madd f64x2.relaxed_nmadd "
        "i8x16.relaxed_laneselect i16x8.relaxed_laneselect i32x4.relaxed_laneselect i64x2.relaxed_laneselect f32x4.relaxed_min f32x4.relaxed_max f64x2.relaxed_min f64x2.relaxed_max i16x8.relaxed_q15mulr_s i16x8.relaxed_dot_i8x16_i7x16_s "
        "i32x4.relaxed_dot_i8x16_i7x16_add_s");

    add(0xFE, 0, Imm::MemArg, "memory.atomic.notify memory.atomic.wait32 memory.atomic.wait64", "223");
    add(0xFE, 3, Imm::Zero, "atomic.fence");
    add(0xFE, 0x10, Imm::MemArg,
        "i32.atomic.load i64.atomic.load i32.atomic.load8_u i32.atomic.load16_u i64.atomic.load8_u i64.atomic.load16_u i64.atomic.load32_u "
        "i32.atomic.store i64.atomic.store i32.atomic.store8 i32.atomic.store16 i64.atomic.store8 i64.atomic.store16 i64.atomic.store32 "
        "i32.atomic.rmw.add i64.atomic.rmw.add i32.atomic.rmw8.add_u i32.atomic.rmw16.add_u i64.atomic.rmw8.add_u i64.atomic.rmw16.add_u i64.atomic.rmw32.add_u "
        "i32.atomic.rmw.sub i64.atomic.rmw.sub i32.atomic.rmw8.sub_u i32.atomic.rmw16.sub_u i64.atomic.rmw8.sub_u i64.atomic.rmw16.sub_u i64.atomic.rmw32.sub_u "
        "i32.atomic.rmw.and i64.atomic.rmw.and i32.atomic.rmw8.and_u i32.atomic.rmw16.and_u i64.atomic.rmw8.and_u i64.atomic.rmw16.and_u i64.atomic.rmw32.and_u "
        "i32.atomic.rmw.or i64.atomic.rmw.or i32.atomic.rmw8.or_u i32.atomic.rmw16.or_u i64.atomic.rmw8.or_u i64.atomic.rmw16.or_u i64.atomic.rmw32.or_u "
        "i32.atomic.rmw.xor i64.atomic.rmw.xor i32.atomic.rmw8.xor_u i32.atomic.rmw16.xor_u i64.atomic.rmw8.xor_u i64.atomic.rmw16.xor_u i64.atomic.rmw32.xor_u "
        "i32.atomic.rmw.xchg i64.atomic.rmw.xchg i32.atomic.rmw8.xchg_u i32.atomic.rmw16.xchg_u i64.atomic.rmw8.xchg_u i64.atomic.rmw16.xchg_u i64.atomic.rmw32.xchg_u "
        "i32.atomic.rmw.cmpxchg i64.atomic.rmw.cmpxchg i32.atomic.rmw8.cmpxchg_u i32.atomic.rmw16.cmpxchg_u i64.atomic.rmw8.cmpxchg_u i64.atomic.rmw16.cmpxchg_u i64.atomic.rmw32.cmpxchg_u",
        "230101223010122301012230101223010122301012230101223010122301012");
    return ops;
  }();
  return *table;
}

// ============================================================================
// Modules
// ============================================================================

struct Bytes : std::vector<uint8_t> {
  void u8(uint8_t v) { push_back(v); }
  void num(uint64_t v) {
    for (; v >= 0x80; v >>= 7)
      push_back((uint8_t)(v | 0x80));
    push_back((uint8_t)v);
  }
  void snum(int64_t v) {
    for (;; v >>= 7) {
      const uint8_t low = v & 0x7F;
      if (v >> 6 == 0 || v >> 6 == -1)
        return push_back(low);
      push_back(low | 0x80);
    }
  }
  void add(const Bytes& o) { insert(end(), o.begin(), o.end()); }
  void str(std::string_view s) {
    num(s.size());
    insert(end(), s.begin(), s.end());
  }
};

struct Cursor {
  const SExpr* p;
  const SExpr* end;
  explicit Cursor(const std::vector<SExpr>& v, size_t at = 0) : p(v.data() + std::min(at, v.size())), end(v.data() + v.size()) {}
  Cursor(const SExpr* p, const SExpr* end) : p(p), end(end) {}
  bool done() const { return p == end; }
  bool word(std::string_view w) const { return p != end && p->is(w); }
  bool list(std::string_view w) const { return p != end && p->isList(w); }
  bool take(std::string_view w) { return word(w) && (p++, true); }
  const SExpr* takeList(std::string_view w) { return list(w) ? p++ : nullptr; }
  std::string id() { return p != end && p->isId() ? (p++)->text : std::string(); }
  bool isIndex() const { return p != end && p->kind == SExpr::Word && (p->text[0] == '$' || (p->text[0] >= '0' && p->text[0] <= '9')); }
};

using Names = std::unordered_map<std::string, uint32_t>;

struct Sig {
  std::vector<Bytes> params, results;
  bool operator==(const Sig& o) const { return params == o.params && results == o.results; }
};

struct Encoder {
  std::string& err;
  bool bad = false;

  struct Space {
    const char* what;
    Names names;
    uint32_t n = 0;
  };
  Space types{"type", {}, 0}, funcs{"function", {}, 0}, tables{"table", {}, 0}, mems{"memory", {}, 0}, globals{"global", {}, 0}, tags{"tag", {}, 0},
      elems{"elem segment", {}, 0}, datas{"data segment", {}, 0};
  struct TypeInfo {
    Sig sig;
    bool isFunc = false;
    bool isPlain = false;  // a function type on its own, which others may stand for
    Names fields;
  };
  std::vector<TypeInfo> infos;
  size_t explicitTypes = 0;
  std::vector<Sig> ahead;  // what infos has in the end, from a first round
  bool looksAhead = false;
  Names locals;
  uint32_t numLocals = 0;
  std::vector<std::string> labels;

  Bytes secType, secImport, secFunc, secTable, secMem, secTag, secGlobal, secExport, secStart, secElem, secCode, secData;
  uint32_t nType = 0, nImport = 0, nFunc = 0, nTable = 0, nMem = 0, nTag = 0, nGlobal = 0, nExport = 0, nStart = 0;

  explicit Encoder(std::string& err) : err(err) {}

  bool fail(const std::string& msg) {
    if (!bad)
      err = msg;
    bad = true;
    return false;
  }
  bool unexpected(const Cursor& c) { return fail(c.done() ? "unexpected end" : "unexpected token " + (c.p->kind == SExpr::List ? "(" + std::string(c.p->head()) : c.p->text)); }

  bool name(Space& s, const std::string& id) {
    if (!id.empty() && !s.names.emplace(id, s.n).second)
      return fail(std::string("duplicate ") + s.what + " " + id);
    s.n++;
    return true;
  }
  bool index(Cursor& c, const Names& names, const char* what, uint32_t& out) {
    if (!c.isIndex())
      return unexpected(c);
    const std::string& t = (c.p++)->text;
    if (t[0] == '$') {
      const auto it = names.find(t);
      if (it == names.end())
        return fail(std::string("unknown ") + what + " " + t);
      out = it->second;
      return true;
    }
    uint64_t v = 0;
    if (!readInt(t, 32, false, v))
      return fail("malformed index " + t);
    out = (uint32_t)v;
    return true;
  }
  bool index(Cursor& c, const Space& s, uint32_t& out) { return index(c, s.names, s.what, out); }
  bool index(Cursor& c, const Space& s, Bytes& out) {
    uint32_t i = 0;
    if (!index(c, s, i))
      return false;
    out.num(i);
    return true;
  }
  bool isName(const Cursor& c) { return !c.done() && c.p->kind == SExpr::String; }
  bool string(Cursor& c, std::string& out) {
    if (!isName(c))
      return unexpected(c);
    out = (c.p++)->text;
    return utf8::is_valid(out.data(), out.size()) || fail("malformed UTF-8 encoding");
  }

  // ---- types
  static int heapByte(std::string_view w) {
    static const std::unordered_map<std::string_view, int> heaps = {
        {"func", 0x70}, {"nofunc", 0x73}, {"extern", 0x6F}, {"noextern", 0x72}, {"exn", 0x69}, {"noexn", 0x74}, {"any", 0x6E}, {"eq", 0x6D}, {"i31", 0x6C}, {"struct", 0x6B}, {"array", 0x6A}, {"none", 0x71}};
    const auto it = heaps.find(w);
    return it == heaps.end() ? -1 : it->second;
  }
  bool heapType(Cursor& c, Bytes& out) {
    if (c.done())
      return unexpected(c);
    if (c.p->kind == SExpr::Word) {
      if (const int b = heapByte(c.p->text); b >= 0) {
        c.p++;
        out.u8((uint8_t)b);
        return true;
      }
    } else if (const SExpr* exact = c.takeList("exact")) {
      Cursor in(exact->items, 1);
      out.u8(0x62);
      return index(in, types, out) && (in.done() || unexpected(in));
    }
    uint32_t i = 0;
    if (!index(c, types, i))
      return false;
    out.snum(i);
    return true;
  }
  static int shortType(std::string_view w) {
    static const std::unordered_map<std::string_view, int> shorts = {
        {"i32", 0x7F}, {"i64", 0x7E}, {"f32", 0x7D}, {"f64", 0x7C}, {"v128", 0x7B}, {"funcref", 0x70}, {"nullfuncref", 0x73}, {"externref", 0x6F}, {"nullexternref", 0x72}, {"exnref", 0x69}, {"nullexnref", 0x74}, {"anyref", 0x6E}, {"eqref", 0x6D}, {"i31ref", 0x6C}, {"structref", 0x6B}, {"arrayref", 0x6A}, {"nullref", 0x71}};
    const auto it = shorts.find(w);
    return it == shorts.end() ? -1 : it->second;
  }
  bool refParts(Cursor& c, bool& nullable, Bytes& heap) {
    if (const SExpr* ref = c.takeList("ref")) {
      Cursor in(ref->items, 1);
      nullable = in.take("null");
      return heapType(in, heap) && (in.done() || unexpected(in));
    }
    const int b = c.done() || c.p->kind != SExpr::Word ? -1 : shortType(c.p->text);
    if (b < 0 || b >= 0x7B)
      return unexpected(c);
    c.p++;
    nullable = true;
    heap.u8((uint8_t)b);
    return true;
  }
  bool valType(Cursor& c, Bytes& out) {
    if (c.list("ref")) {
      bool nullable = false;
      Bytes heap;
      if (!refParts(c, nullable, heap))
        return false;
      if (!nullable || heap[0] < 0x69 || heap[0] > 0x74 || heap.size() > 1)
        out.u8(nullable ? 0x63 : 0x64);
      out.add(heap);
      return true;
    }
    const int b = c.done() || c.p->kind != SExpr::Word ? -1 : shortType(c.p->text);
    if (b < 0)
      return unexpected(c);
    c.p++;
    out.u8((uint8_t)b);
    return true;
  }
  bool refType(Cursor& c, Bytes& out) {
    if (!valType(c, out))
      return false;
    return (out[0] < 0x7B) || fail("unexpected token: a reference type is needed");
  }
  bool signature(Cursor& c, Sig& sig, Names* names) {
    while (const SExpr* param = c.takeList("param")) {
      Cursor in(param->items, 1);
      if (const std::string id = in.id(); !id.empty()) {
        if (!names)
          return fail("unexpected token " + id);
        if (!names->emplace(id, (uint32_t)sig.params.size()).second)
          return fail("duplicate local " + id);
        if (in.end - in.p != 1)
          return unexpected(in);
      }
      while (!in.done())
        if (!valType(in, sig.params.emplace_back()))
          return false;
    }
    while (const SExpr* result = c.takeList("result")) {
      Cursor in(result->items, 1);
      while (!in.done())
        if (!valType(in, sig.results.emplace_back()))
          return false;
    }
    return true;
  }
  // (type $t)? (param ..)* (result ..)*: its index, and the types it has
  bool typeUse(Cursor& c, uint32_t& idx, Sig& sig, Names* names = nullptr) {
    const SExpr* use = c.takeList("type");
    if (use) {
      Cursor in(use->items, 1);
      if (!index(in, types, idx) || (!in.done() && !unexpected(in)))
        return false;
    }
    const SExpr* const from = c.p;
    if (!signature(c, sig, names))
      return false;
    if (!use) {
      idx = typeOf(sig);
      return true;
    }
    const Sig* const known = idx < infos.size() ? &infos[idx].sig : idx < ahead.size() ? &ahead[idx] : nullptr;
    if (!known) {
      looksAhead = true;
      return true;
    }
    if (c.p != from && (!(*known == sig) || (idx < explicitTypes && !infos[idx].isFunc)))
      return fail("inline function type");
    sig = *known;
    return true;
  }
  uint32_t typeOf(const Sig& sig) {
    for (size_t i = 0; i < infos.size(); i++)
      if (infos[i].isPlain && infos[i].sig == sig)
        return (uint32_t)i;
    infos.push_back({sig, true, true, {}});
    return (uint32_t)infos.size() - 1;
  }
  void funcType(const Sig& sig, Bytes& out) {
    out.u8(0x60);
    for (const auto* list : {&sig.params, &sig.results}) {
      out.num(list->size());
      for (const Bytes& t : *list)
        out.add(t);
    }
  }
  bool fieldType(Cursor& c, Bytes& out) {
    const SExpr* mut = c.takeList("mut");
    Cursor in = mut ? Cursor(mut->items, 1) : c;
    if (in.take("i8"))
      out.u8(0x78);
    else if (in.take("i16"))
      out.u8(0x77);
    else if (!valType(in, out))
      return false;
    if (!mut)
      c = in;
    else if (!in.done())
      return unexpected(in);
    out.u8(mut ? 1 : 0);
    return true;
  }
  bool compositeType(Cursor& c, TypeInfo& info, Bytes& out) {
    for (const auto& [word, code] : {std::pair<const char*, uint8_t>{"describes", 0x4C}, {"descriptor", 0x4D}})
      if (const SExpr* l = c.takeList(word)) {
        Cursor in(l->items, 1);
        out.u8(code);
        info.isPlain = false;
        if (!index(in, types, out) || (!in.done() && !unexpected(in)))
          return false;
      }
    if (const SExpr* l = c.takeList("func")) {
      Cursor in(l->items, 1);
      Names names;
      if (!signature(in, info.sig, &names) || (!in.done() && !unexpected(in)))
        return false;
      info.isFunc = true;
      funcType(info.sig, out);
      return true;
    }
    info.isPlain = false;
    if (const SExpr* l = c.takeList("array")) {
      Cursor in(l->items, 1);
      out.u8(0x5E);
      return fieldType(in, out) && (in.done() || unexpected(in));
    }
    if (const SExpr* l = c.takeList("struct")) {
      Bytes fields;
      uint32_t n = 0;
      for (Cursor in(l->items, 1); !in.done();) {
        const SExpr* field = in.takeList("field");
        if (!field)
          return unexpected(in);
        Cursor f(field->items, 1);
        const std::string id = f.id();
        if (!id.empty() && (!info.fields.emplace(id, n).second || f.end - f.p != 1))
          return fail("duplicate field " + id);
        for (; !f.done(); n++)
          if (!fieldType(f, fields))
            return false;
      }
      out.u8(0x5F);
      out.num(n);
      out.add(fields);
      return true;
    }
    return unexpected(c);
  }
  bool typeDef(const SExpr& def, bool isAlone, Bytes& out) {
    Cursor c(def.items, 1);
    c.id();
    TypeInfo info;
    info.isPlain = isAlone;
    if (const SExpr* sub = c.takeList("sub")) {
      Cursor in(sub->items, 1);
      const bool isFinal = in.take("final");
      Bytes supers;
      uint32_t n = 0;
      for (; in.isIndex(); n++)
        if (!index(in, types, supers))
          return false;
      info.isPlain = isAlone && isFinal && !n;
      out.u8(isFinal ? 0x4F : 0x50);
      out.num(n);
      out.add(supers);
      if (!compositeType(in, info, out) || (!in.done() && !unexpected(in)))
        return false;
    } else if (!compositeType(c, info, out)) {
      return false;
    }
    infos.push_back(std::move(info));
    return c.done() || unexpected(c);
  }

  // ---- instructions
  bool label(Cursor& c, Bytes& out) {
    if (c.isIndex() && c.p->isId()) {
      for (size_t i = labels.size(); i-- > 0;)
        if (labels[i] == c.p->text) {
          out.num(labels.size() - 1 - i);
          c.p++;
          return true;
        }
      return fail("unknown label " + c.p->text);
    }
    uint32_t i = 0;
    if (!index(c, Names(), "label", i))
      return false;
    out.num(i);
    return true;
  }
  bool blockType(Cursor& c, Bytes& out) {
    if (!c.list("type") && !c.list("param")) {
      Cursor at = c;
      const SExpr* result = at.takeList("result");
      if (!result) {
        out.u8(0x40);
        return true;
      }
      if (result->items.size() == 2 && !at.list("result")) {
        c = at;
        Cursor in(result->items, 1);
        return valType(in, out);
      }
    }
    uint32_t idx = 0;
    Sig sig;
    if (!typeUse(c, idx, sig))
      return false;
    out.snum(idx);
    return true;
  }
  bool optionalIndex(Cursor& c, const Space& s, uint32_t& out) { return !c.isIndex() || index(c, s, out); }
  bool memArg(Cursor& c, const OpInfo& op, Bytes& out) {
    uint32_t mem = 0;
    if (c.isIndex()) {
      Cursor next = c;
      next.p++;
      const bool more = next.isIndex() || (!next.done() && next.p->kind == SExpr::Word && (next.p->text.rfind("offset=", 0) == 0 || next.p->text.rfind("align=", 0) == 0));
      if ((op.imm != Imm::MemLane || more) && !index(c, mems, mem))
        return false;
    }
    uint64_t offset = 0, align = (uint64_t)1 << op.align;
    const auto take = [&](std::string_view key, uint64_t& v) {
      if (c.done() || c.p->kind != SExpr::Word || c.p->text.rfind(key, 0) != 0)
        return true;
      return readInt(std::string_view((c.p++)->text).substr(key.size()), 64, false, v) || fail("malformed offset or alignment");
    };
    if (!take("offset=", offset) || !take("align=", align))
      return false;
    if (!align || align & (align - 1))
      return fail("alignment must be a power of two");
    uint32_t log = 0;
    while (align >> log > 1)
      log++;
    out.num(log | (mem ? 0x40 : 0));
    if (mem)
      out.num(mem);
    out.num(offset);
    return true;
  }
  bool lane(Cursor& c, Bytes& out) {
    uint64_t v = 0;
    if (c.done() || c.p->kind != SExpr::Word || !readInt(c.p->text, 8, false, v))
      return fail("malformed lane index");
    c.p++;
    out.u8((uint8_t)v);
    return true;
  }
  // What follows the name of an instruction; a few have it in front of the code
  bool immediates(const OpInfo& op, Cursor& c, Bytes& out) {
    const auto code = [&](uint16_t v) {
      if (op.prefix)
        out.u8(op.prefix);
      op.prefix ? out.num(v) : out.u8((uint8_t)v);
    };
    if (op.imm == Imm::Select) {
      if (!c.list("result"))
        return code(0x1B), true;
      Bytes types;
      uint32_t n = 0;
      while (const SExpr* r = c.takeList("result"))
        for (Cursor in(r->items, 1); !in.done(); n++)
          if (!valType(in, types))
            return false;
      code(0x1C);
      out.num(n);
      out.add(types);
      return true;
    }
    if (op.imm == Imm::Test || op.imm == Imm::Cast) {
      bool nullable = false;
      Bytes heap;
      if (!refParts(c, nullable, heap))
        return false;
      code(op.code + nullable);
      out.add(heap);
      return true;
    }
    code(op.code);
    const auto two = [&](const Space& a, const Space& b) { return index(c, a, out) && index(c, b, out); };
    const auto word = [&] { return !c.done() && c.p->kind == SExpr::Word ? std::string_view((c.p++)->text) : std::string_view(); };
    uint32_t a = 0, b = 0;
    uint64_t v = 0;
    switch (op.imm) {
    case Imm::None: return true;
    case Imm::Zero: return out.u8(0), true;
    case Imm::Label: return label(c, out);
    case Imm::Labels: {
      Bytes list;
      uint32_t n = 0;
      for (; c.isIndex(); n++)
        if (!label(c, list))
          return false;
      if (!n)
        return unexpected(c);
      out.num(n - 1);
      out.add(list);
      return true;
    }
    case Imm::Func: return index(c, funcs, out);
    case Imm::CallIndirect: {
      Sig sig;
      if (!optionalIndex(c, tables, b) || !typeUse(c, a, sig))
        return false;
      out.num(a);
      out.num(b);
      return true;
    }
    case Imm::Type: return index(c, types, out);
    case Imm::Local:
      if (!index(c, locals, "local", a))
        return false;
      out.num(a);
      return true;
    case Imm::Global: return index(c, globals, out);
    case Imm::Tag: return index(c, tags, out);
    case Imm::Elem: return index(c, elems, out);
    case Imm::Data: return index(c, datas, out);
    case Imm::Table:
      if (!optionalIndex(c, tables, a))
        return false;
      out.num(a);
      return true;
    case Imm::Mem:
      if (!optionalIndex(c, mems, a))
        return false;
      out.num(a);
      return true;
    case Imm::TableInit:
    case Imm::MemInit: {
      const bool isTable = op.imm == Imm::TableInit;
      Cursor next = c;
      if (c.isIndex() && (next.p++, next.isIndex()) && !index(c, isTable ? tables : mems, a))
        return false;
      if (!index(c, isTable ? elems : datas, out))
        return false;
      out.num(a);
      return true;
    }
    case Imm::TableCopy:
    case Imm::MemCopy: {
      const Space& s = op.imm == Imm::TableCopy ? tables : mems;
      if (c.isIndex() && (!index(c, s, a) || !index(c, s, b)))
        return false;
      out.num(a);
      out.num(b);
      return true;
    }
    case Imm::MemArg: return memArg(c, op, out);
    case Imm::MemLane: return memArg(c, op, out) && lane(c, out);
    case Imm::Lane: return lane(c, out);
    case Imm::Shuffle:
      for (int i = 0; i < 16; i++)
        if (!lane(c, out))
          return false;
      return true;
    case Imm::I32:
      if (!readInt(word(), 32, true, v))
        return fail("malformed i32 constant, or out of range");
      out.snum((int32_t)(uint32_t)v);
      return true;
    case Imm::I64:
      if (!readInt(word(), 64, true, v))
        return fail("malformed i64 constant, or out of range");
      out.snum((int64_t)v);
      return true;
    case Imm::F32:
      if (!readF32(word(), a))
        return fail("malformed f32 constant, or out of range");
      for (int i = 0; i < 4; i++)
        out.u8((uint8_t)(a >> 8 * i));
      return true;
    case Imm::F64:
      if (!readF64(word(), v))
        return fail("malformed f64 constant, or out of range");
      for (int i = 0; i < 8; i++)
        out.u8((uint8_t)(v >> 8 * i));
      return true;
    case Imm::V128: {
      uint8_t bytes[16];
      size_t used = 0;
      if (!readV128(c.p, c.end, bytes, used))
        return fail("malformed v128 constant, or out of range");
      c.p += used;
      out.insert(out.end(), bytes, bytes + sizeof bytes);
      return true;
    }
    case Imm::Heap: return heapType(c, out);
    case Imm::Branch: {
      Bytes to, from, into;
      bool n1 = false, n2 = false;
      if (!label(c, to) || !refParts(c, n1, from) || !refParts(c, n2, into))
        return false;
      out.u8((uint8_t)(n1 | n2 << 1));
      out.add(to);
      out.add(from);
      out.add(into);
      return true;
    }
    case Imm::Field:
      if (!index(c, types, a) || !index(c, a < infos.size() ? infos[a].fields : Names(), "field", b))
        return false;
      out.num(a);
      out.num(b);
      return true;
    case Imm::NewFixed:
      if (!index(c, types, out) || !readInt(word(), 32, false, v))
        return fail("malformed array.new_fixed");
      out.num(v);
      return true;
    case Imm::TypeData: return two(types, datas);
    case Imm::TypeElem: return two(types, elems);
    case Imm::TypeType: return two(types, types);
    default: return fail("unexpected instruction");
    }
  }
  bool catches(Cursor& c, Bytes& out) {
    Bytes list;
    uint32_t n = 0;
    for (;; n++) {
      static constexpr const char* kinds[] = {"catch", "catch_ref", "catch_all", "catch_all_ref"};
      size_t k = 0;
      while (k < std::size(kinds) && !c.list(kinds[k]))
        k++;
      if (k == std::size(kinds))
        break;
      Cursor in((c.p++)->items, 1);
      list.u8((uint8_t)k);
      if ((k < 2 && !index(in, tags, list)) || !label(in, list) || (!in.done() && !unexpected(in)))
        return false;
    }
    out.num(n);
    out.add(list);
    return true;
  }
  const OpInfo* info(const std::string& word) {
    const auto& ops = opInfos();
    const auto it = ops.find(word);
    return it == ops.end() ? (fail("unknown operator " + word), nullptr) : &it->second;
  }
  static bool isStructured(Imm i) { return i == Imm::Block || i == Imm::If || i == Imm::Try || i == Imm::TryTable; }
  // The start of a block, whose label counts from behind its type
  bool begin(const OpInfo& op, Cursor& c, Bytes& out) {
    const std::string id = c.id();
    out.u8((uint8_t)op.code);
    if (!blockType(c, out) || (op.imm == Imm::TryTable && !catches(c, out)))
      return false;
    labels.push_back(id);
    return true;
  }
  void end(Bytes& out) {
    out.u8(0x0B);
    labels.pop_back();
  }
  bool folded(const SExpr& e, Bytes& out) {
    if (e.head().empty())
      return fail("unexpected token");
    const OpInfo* const op = info(e.items[0].text);
    if (!op)
      return false;
    Cursor c(e.items, 1);
    if (!isStructured(op->imm)) {
      Bytes self;
      if (!immediates(*op, c, self))
        return false;
      for (; !c.done(); c.p++)
        if (c.p->kind != SExpr::List ? !unexpected(c) : !folded(*c.p, out))
          return false;
      out.add(self);
      return true;
    }
    if (op->imm == Imm::If) {
      Bytes start;
      if (!begin(*op, c, start))
        return false;
      const std::string id = labels.back();
      labels.pop_back();  // the condition is outside
      for (; !c.done() && !c.list("then"); c.p++)
        if (c.p->kind != SExpr::List ? !unexpected(c) : !folded(*c.p, out))
          return false;
      labels.push_back(id);
      out.add(start);
      const SExpr* const then = c.takeList("then");
      if (!then)
        return unexpected(c);
      if (!instrs(Cursor(then->items, 1), out))
        return false;
      if (const SExpr* other = c.takeList("else")) {
        out.u8(0x05);
        if (!instrs(Cursor(other->items, 1), out))
          return false;
      }
      end(out);
      return c.done() || unexpected(c);
    }
    if (!begin(*op, c, out))
      return false;
    if (op->imm != Imm::Try) {
      if (!instrs(c, out))
        return false;
      end(out);
      return true;
    }
    const SExpr* const body = c.takeList("do");
    if (!body)
      return unexpected(c);
    if (!instrs(Cursor(body->items, 1), out))
      return false;
    if (const SExpr* to = c.takeList("delegate")) {
      labels.pop_back();
      out.u8(0x18);
      Cursor in(to->items, 1);
      return label(in, out) && ((in.done() && c.done()) || unexpected(in.done() ? c : in));
    }
    while (const SExpr* handler = c.takeList("catch")) {
      Cursor in(handler->items, 1);
      out.u8(0x07);
      if (!index(in, tags, out) || !instrs(in, out))
        return false;
    }
    if (const SExpr* handler = c.takeList("catch_all")) {
      out.u8(0x19);
      if (!instrs(Cursor(handler->items, 1), out))
        return false;
    }
    end(out);
    return c.done() || unexpected(c);
  }
  bool instrs(Cursor c, Bytes& out) {
    struct Open {
      Imm kind;
      bool hasElse;
    };
    std::vector<Open> open;
    const auto closes = [&](Cursor& at) {
      const std::string id = at.id();
      return id.empty() || id == labels.back() || fail("mismatching label " + id);
    };
    while (!c.done()) {
      if (c.p->kind == SExpr::List) {
        if (!folded(*c.p++, out))
          return false;
        continue;
      }
      if (c.p->kind == SExpr::String)
        return unexpected(c);
      const std::string& word = (c.p++)->text;
      if (!open.empty()) {
        Open& o = open.back();
        if (word == "end") {
          if (!closes(c))
            return false;
          end(out);
          open.pop_back();
          continue;
        }
        if (word == "else" && o.kind == Imm::If && !o.hasElse) {
          if (!closes(c))
            return false;
          o.hasElse = true;
          out.u8(0x05);
          continue;
        }
        if (o.kind == Imm::Try && (word == "catch" || word == "catch_all") && !o.hasElse) {
          o.hasElse = word == "catch_all";
          out.u8(word == "catch" ? 0x07 : 0x19);
          if (word == "catch" && !index(c, tags, out))
            return false;
          continue;
        }
        if (o.kind == Imm::Try && word == "delegate") {
          labels.pop_back();
          open.pop_back();
          out.u8(0x18);
          if (!label(c, out))
            return false;
          continue;
        }
      }
      const OpInfo* const op = info(word);
      if (!op)
        return false;
      if (isStructured(op->imm)) {
        if (!begin(*op, c, out))
          return false;
        open.push_back({op->imm, false});
      } else if (!immediates(*op, c, out)) {
        return false;
      }
    }
    return open.empty() || fail("unexpected end: a block is open");
  }
  bool constExpr(Cursor c, Bytes& out) {
    locals.clear();
    labels.clear();
    if (!instrs(c, out))
      return false;
    out.u8(0x0B);
    return true;
  }

  // ---- fields of a module
  struct Inline {  // what may stand between the name of a definition and what it is
    std::string id;
    const SExpr* import = nullptr;
  };
  bool inlines(Cursor& c, Inline& in, int kind, uint32_t idx) {
    in.id = c.id();
    while (const SExpr* e = c.takeList("export")) {
      Cursor at(e->items, 1);
      std::string as;
      if (!string(at, as) || (!at.done() && !unexpected(at)))
        return false;
      if (kind < 0)
        continue;
      secExport.str(as);
      secExport.u8((uint8_t)kind);
      secExport.num(idx);
      nExport++;
    }
    in.import = c.takeList("import");
    return true;
  }
  bool limits(Cursor& c, Bytes& out, bool isMem) {
    const bool is64 = c.take("i64");
    if (!is64)
      c.take("i32");
    uint64_t min = 0, max = 0, page = 0;
    const auto number = [&](uint64_t& v) { return (c.isIndex() && readInt((c.p++)->text, 64, false, v)) || fail("malformed limit"); };
    if (!number(min))
      return false;
    const bool hasMax = c.isIndex();
    if (hasMax && !number(max))
      return false;
    const bool isShared = c.take("shared");
    if (isShared && !isMem)
      return unexpected(c);
    const SExpr* const size = isMem ? c.takeList("pagesize") : nullptr;
    uint32_t log = 0;
    if (size && !pageSize(*size, log))
      return false;
    (void)page;
    out.u8((uint8_t)(hasMax | isShared << 1 | is64 << 2 | (size != nullptr) << 3));
    out.num(min);
    if (hasMax)
      out.num(max);
    if (size)
      out.num(log);
    return true;
  }
  bool pageSize(const SExpr& e, uint32_t& log) {
    uint64_t v = 0;
    if (e.items.size() != 2 || e.items[1].kind != SExpr::Word || !readInt(e.items[1].text, 32, false, v) || !v || v & (v - 1))
      return fail("invalid custom page size");
    for (log = 0; v >> log > 1;)
      log++;
    return true;
  }
  bool globalType(Cursor& c, Bytes& out) {
    const SExpr* mut = c.takeList("mut");
    Cursor in = mut ? Cursor(mut->items, 1) : c;
    if (!valType(in, out))
      return false;
    if (!mut)
      c = in;
    else if (!in.done())
      return unexpected(in);
    out.u8(mut ? 1 : 0);
    return true;
  }
  // What an import is, behind its names
  bool externType(const std::string& kind, Cursor& c, Bytes& out) {
    Sig sig;
    uint32_t idx = 0;
    Names names;
    if (kind == "func") {
      const SExpr* const exact = c.takeList("exact");
      Cursor in = exact ? Cursor(exact->items, 1) : c;
      if (!typeUse(in, idx, sig, &names) || (exact && !in.done() && !unexpected(in)))
        return false;
      if (!exact)
        c = in;
      out.u8(exact ? 0x20 : 0);
      out.num(idx);
    } else if (kind == "table") {
      out.u8(1);
      Bytes lim;
      if (!limits(c, lim, false) || !refType(c, out))
        return false;
      out.add(lim);
    } else if (kind == "memory") {
      out.u8(2);
      if (!limits(c, out, true))
        return false;
    } else if (kind == "global") {
      out.u8(3);
      if (!globalType(c, out))
        return false;
    } else if (kind == "tag") {
      if (!typeUse(c, idx, sig, &names))
        return false;
      out.u8(4);
      out.u8(0);
      out.num(idx);
    } else {
      return fail("unexpected token " + kind);
    }
    return c.done() || unexpected(c);
  }
  bool importNames(Cursor& c, Bytes& out) {
    std::string module, field;
    if (!string(c, module) || !string(c, field))
      return false;
    out.str(module);
    out.str(field);
    return true;
  }
  bool inlineImport(const Inline& in, const std::string& kind, Cursor& c) {
    Cursor names(in.import->items, 1);
    nImport++;
    return importNames(names, secImport) && (names.done() || unexpected(names)) && externType(kind, c, secImport);
  }

  bool import(Cursor c) {
    if (!importNames(c, secImport))
      return false;
    nImport++;
    if (c.done() || c.p->kind != SExpr::List || c.end - c.p != 1)
      return unexpected(c);
    Cursor in(c.p->items, 1);
    in.id();
    return externType(std::string(c.p->head()), in, secImport);
  }
  bool func(Cursor c, uint32_t idx) {
    Inline in;
    if (!inlines(c, in, 0, idx))
      return false;
    if (in.import)
      return inlineImport(in, "func", c);
    Sig sig;
    uint32_t type = 0;
    Names names;
    if (!typeUse(c, type, sig, &names))
      return false;
    secFunc.num(type);
    nFunc++;
    numLocals = (uint32_t)sig.params.size();
    std::vector<std::pair<uint32_t, Bytes>> groups;
    while (const SExpr* local = c.takeList("local")) {
      Cursor l(local->items, 1);
      if (const std::string id = l.id(); !id.empty()) {
        if (!names.emplace(id, numLocals).second)
          return fail("duplicate local " + id);
        if (l.end - l.p != 1)
          return unexpected(l);
      }
      for (; !l.done(); numLocals++) {
        Bytes t;
        if (!valType(l, t))
          return false;
        if (!groups.empty() && groups.back().second == t)
          groups.back().first++;
        else
          groups.push_back({1, t});
      }
    }
    Bytes body;
    body.num(groups.size());
    for (const auto& [n, t] : groups) {
      body.num(n);
      body.add(t);
    }
    locals = std::move(names);
    labels.assign(1, std::string());
    if (!instrs(c, body))
      return false;
    body.u8(0x0B);
    secCode.num(body.size());
    secCode.add(body);
    return true;
  }
  static bool isFuncref(const Bytes& type) { return type.size() == 1 && type[0] == 0x70; }
  void funcIndexElems(uint32_t table, const Bytes& offset, const Bytes& list, uint32_t n) {
    secElem.num(table ? 2 : 0);
    if (table)
      secElem.num(table);
    secElem.add(offset);
    if (table)
      secElem.u8(0);
    secElem.num(n);
    secElem.add(list);
  }
  // Elements as expressions, up to the end
  bool exprElems(Cursor c, Bytes& out) {
    Bytes list;
    uint32_t n = 0;
    for (; !c.done(); c.p++, n++) {
      if (c.p->kind != SExpr::List)
        return unexpected(c);
      if (!constExpr(c.p->isList("item") ? Cursor(c.p->items, 1) : Cursor(c.p, c.p + 1), list))
        return false;
    }
    out.num(n);
    out.add(list);
    return true;
  }
  bool table(Cursor c, uint32_t idx) {
    Inline in;
    if (!inlines(c, in, 1, idx))
      return false;
    if (in.import)
      return inlineImport(in, "table", c);
    nTable++;
    Cursor at = c;
    const bool is64 = at.take("i64");
    if (!is64)
      at.take("i32");
    if (at.isIndex()) {
      Bytes lim, type, init;
      if (!limits(c, lim, false) || !refType(c, type) || (!c.done() && !constExpr(c, init)))
        return false;
      if (!init.empty()) {
        secTable.u8(0x40);
        secTable.u8(0);
      }
      secTable.add(type);
      secTable.add(lim);
      secTable.add(init);
      return true;
    }
    Bytes type, offset;
    if (!refType(at, type))
      return false;
    const SExpr* const list = at.takeList("elem");
    if (!list || !at.done())
      return unexpected(at);
    offset.u8(is64 ? 0x42 : 0x41);
    offset.u8(0);
    offset.u8(0x0B);
    uint32_t n = 0;
    Cursor e(list->items, 1);
    elems.n++;
    const bool isIndex = e.isIndex(), isShort = isIndex && isFuncref(type);
    Bytes values;
    if (isIndex) {
      for (; !e.done(); n++) {
        if (!isShort)
          values.u8(0xD2);
        if (!index(e, funcs, values))
          return false;
        if (!isShort)
          values.u8(0x0B);
      }
    } else {
      n = (uint32_t)(e.end - e.p);
    }
    if (isShort) {
      funcIndexElems(idx, offset, values, n);
    } else {
      secElem.num(6);
      secElem.num(idx);
      secElem.add(offset);
      secElem.add(type);
      if (isIndex)
        secElem.num(n), secElem.add(values);
      else if (!exprElems(e, secElem))
        return false;
    }
    secTable.add(type);
    secTable.u8((uint8_t)(1 | is64 << 2));
    secTable.num(n);
    secTable.num(n);
    return true;
  }
  bool dataBytes(Cursor c, std::string& out) {
    for (; !c.done(); c.p++) {
      if (c.p->kind != SExpr::String)
        return unexpected(c);
      out += c.p->text;
    }
    return true;
  }
  bool memory(Cursor c, uint32_t idx) {
    Inline in;
    if (!inlines(c, in, 2, idx))
      return false;
    if (in.import)
      return inlineImport(in, "memory", c);
    nMem++;
    Cursor at = c;
    const bool is64 = at.take("i64");
    if (!is64)
      at.take("i32");
    const SExpr* const size = at.takeList("pagesize");
    const SExpr* const data = at.takeList("data");
    if (!data)
      return limits(c, secMem, true) && (c.done() || unexpected(c));
    std::string bytes;
    uint32_t log = 16;
    if (!at.done())
      return unexpected(at);
    if (!dataBytes(Cursor(data->items, 1), bytes) || (size && !pageSize(*size, log)))
      return false;
    const uint64_t pages = (bytes.size() + ((uint64_t)1 << log) - 1) >> log;
    secMem.u8((uint8_t)(1 | is64 << 2 | (size != nullptr) << 3));
    secMem.num(pages);
    secMem.num(pages);
    if (size)
      secMem.num(log);
    datas.n++;
    secData.num(idx ? 2 : 0);
    if (idx)
      secData.num(idx);
    secData.u8(is64 ? 0x42 : 0x41);
    secData.u8(0);
    secData.u8(0x0B);
    secData.str(bytes);
    return true;
  }
  bool global(Cursor c, uint32_t idx) {
    Inline in;
    if (!inlines(c, in, 3, idx))
      return false;
    if (in.import)
      return inlineImport(in, "global", c);
    nGlobal++;
    return globalType(c, secGlobal) && constExpr(c, secGlobal);
  }
  bool tag(Cursor c, uint32_t idx) {
    Inline in;
    if (!inlines(c, in, 4, idx))
      return false;
    if (in.import)
      return inlineImport(in, "tag", c);
    nTag++;
    uint32_t type = 0;
    Sig sig;
    Names names;
    if (!typeUse(c, type, sig, &names))
      return false;
    secTag.u8(0);
    secTag.num(type);
    return c.done() || unexpected(c);
  }
  bool exported(Cursor c) {
    std::string as;
    if (!string(c, as))
      return false;
    if (c.done() || c.p->kind != SExpr::List || c.end - c.p != 1)
      return unexpected(c);
    const std::pair<const char*, const Space*> kinds[] = {{"func", &funcs}, {"table", &tables}, {"memory", &mems}, {"global", &globals}, {"tag", &tags}};
    for (size_t k = 0; k < std::size(kinds); k++)
      if (c.list(kinds[k].first)) {
        Cursor in(c.p->items, 1);
        secExport.str(as);
        secExport.u8((uint8_t)k);
        nExport++;
        return index(in, *kinds[k].second, secExport) && (in.done() || unexpected(in));
      }
    return unexpected(c);
  }
  // The place that a segment goes to: (table 1), or only the number as it was written at first
  const SExpr* segmentOf(Cursor& c, const char* what) {
    if (const SExpr* const in = c.takeList(what))
      return in;
    if (c.isIndex() && c.p + 1 != c.end && c.p[1].kind == SExpr::List)
      return c.p++;
    return nullptr;
  }
  bool segmentIndex(const SExpr& in, const Space& s, uint32_t& out) {
    Cursor at = in.kind == SExpr::List ? Cursor(in.items, 1) : Cursor(&in, &in + 1);
    return index(at, s, out) && (at.done() || unexpected(at));
  }
  // (offset ..), or one instruction
  bool offset(Cursor& c, Bytes& out) {
    const SExpr& e = *c.p++;
    return constExpr(e.isList("offset") ? Cursor(e.items, 1) : Cursor(&e, &e + 1), out);
  }
  bool elem(Cursor c) {
    c.id();
    const bool isDeclared = c.take("declare");
    uint32_t idx = 0;
    const SExpr* const in = isDeclared ? nullptr : segmentOf(c, "table");
    if (in && !segmentIndex(*in, tables, idx))
      return false;
    Bytes at;
    const bool isActive = in || (!isDeclared && !c.done() && c.p->kind == SExpr::List && !c.list("ref"));
    if (isActive && (c.done() || !offset(c, at)))
      return unexpected(c);
    const bool isFuncs = c.take("func") || (isActive && (c.isIndex() || (c.done() && !in)));
    Bytes type;
    if (!isFuncs && !refType(c, type))
      return false;
    if (isFuncs) {
      Bytes list;
      uint32_t n = 0;
      for (; !c.done(); n++)
        if (!index(c, funcs, list))
          return false;
      if (isActive) {
        funcIndexElems(idx, at, list, n);
        return true;
      }
      secElem.num(isDeclared ? 3 : 1);
      secElem.u8(0);
      secElem.num(n);
      secElem.add(list);
      return true;
    }
    const bool isShort = isActive && !idx && isFuncref(type);
    secElem.num(isShort ? 4 : isActive ? 6 : isDeclared ? 7 : 5);
    if (isActive && !isShort)
      secElem.num(idx);
    secElem.add(at);
    if (!isShort)
      secElem.add(type);
    return exprElems(c, secElem);
  }
  bool data(Cursor c) {
    c.id();
    uint32_t idx = 0;
    const SExpr* const in = segmentOf(c, "memory");
    if (in && !segmentIndex(*in, mems, idx))
      return false;
    Bytes at;
    const bool isActive = in || (!c.done() && c.p->kind == SExpr::List);
    if (isActive && (c.done() || !offset(c, at)))
      return unexpected(c);
    std::string bytes;
    if (!dataBytes(c, bytes))
      return false;
    secData.num(!isActive ? 1 : idx ? 2 : 0);
    if (idx)
      secData.num(idx);
    secData.add(at);
    secData.str(bytes);
    return true;
  }

  // The names of everything, as they may be used in front of the definition
  bool declare(const SExpr* fields, size_t n) {
    bool isDefined = false;
    for (size_t i = 0; i < n; i++) {
      const SExpr* f = &fields[i];
      if (f->kind != SExpr::List)
        return fail("unexpected token " + f->text);
      std::string_view kind = f->head();
      if (kind == "rec") {
        for (size_t k = 1; k < f->items.size(); k++)
          if (!f->items[k].isList("type"))
            return fail("unexpected token in rec");
          else if (Cursor c(f->items[k].items, 1); !name(types, c.id()))
            return false;
        continue;
      }
      Cursor c(f->items, 1);
      if (kind == "type") {
        if (!name(types, c.id()))
          return false;
        continue;
      }
      if (kind == "elem" || kind == "data") {
        continue;  // those of tables and memories have numbers, too
      }
      bool isImport = kind == "import";
      if (isImport) {
        if (c.end - c.p != 3 || c.p[2].kind != SExpr::List)
          return unexpected(c);
        kind = c.p[2].head();
        c = Cursor(c.p[2].items, 1);
      }
      Space* const s = kind == "func" ? &funcs : kind == "table" ? &tables : kind == "memory" ? &mems : kind == "global" ? &globals : kind == "tag" ? &tags : nullptr;
      if (!s) {
        if (kind == "export" || kind == "start")
          continue;
        return fail("unexpected token " + std::string(kind));
      }
      const std::string id = c.id();
      while (c.takeList("export")) {
      }
      isImport = isImport || c.list("import");
      if (isImport && isDefined)
        return fail("import after a definition");
      isDefined = isDefined || !isImport;
      if (!name(*s, id))
        return false;
    }
    // Segments: those within tables and memories have no name
    for (size_t i = 0; i < n; i++) {
      const std::string_view kind = fields[i].head();
      Cursor c(fields[i].items, 1);
      if (kind == "elem" || kind == "data") {
        if (!name(kind == "elem" ? elems : datas, c.id()))
          return false;
      } else if (kind == "table" || kind == "memory") {
        const char* const inner = kind == "table" ? "elem" : "data";
        while (!c.done() && !c.list(inner))
          c.p++;
        if (!c.done())
          (kind == "table" ? elems : datas).n++;
      }
    }
    return true;
  }

  bool run(const SExpr* fields, size_t n) {
    if (!declare(fields, n))
      return false;
    for (size_t i = 0; i < n; i++) {
      const SExpr& f = fields[i];
      if (f.isList("type")) {
        nType++;
        if (!typeDef(f, true, secType))
          return false;
      } else if (f.isList("rec")) {
        nType++;
        secType.u8(0x4E);
        secType.num(f.items.size() - 1);
        for (size_t k = 1; k < f.items.size(); k++)
          if (!typeDef(f.items[k], false, secType))
            return false;
      }
    }
    explicitTypes = infos.size();
    const uint32_t nElems = elems.n, nDatas = datas.n;
    uint32_t iFunc = 0, iTable = 0, iMem = 0, iGlobal = 0, iTag = 0;
    for (size_t i = 0; i < n && !bad; i++) {
      const SExpr& f = fields[i];
      const std::string_view kind = f.head();
      const Cursor c(f.items, 1);
      if (kind == "import") {
        const std::string_view what = f.items[3].head();
        (what == "func" ? iFunc : what == "table" ? iTable : what == "memory" ? iMem : what == "global" ? iGlobal : iTag)++;
        import(c);
      } else if (kind == "func") {
        func(c, iFunc++);
      } else if (kind == "table") {
        table(c, iTable++);
      } else if (kind == "memory") {
        memory(c, iMem++);
      } else if (kind == "global") {
        global(c, iGlobal++);
      } else if (kind == "tag") {
        tag(c, iTag++);
      } else if (kind == "export") {
        exported(c);
      } else if (kind == "start") {
        Cursor at = c;
        if (nStart++)
          fail("multiple start sections");
        else if (index(at, funcs, secStart) && !at.done())
          unexpected(at);
      } else if (kind == "elem") {
        elem(c);
      } else if (kind == "data") {
        data(c);
      }
    }
    elems.n = nElems;
    datas.n = nDatas;
    for (size_t i = explicitTypes; i < infos.size(); i++, nType++)
      funcType(infos[i].sig, secType);
    return !bad;
  }

  void finish(std::vector<uint8_t>& out) {
    Bytes b;
    for (const char c : std::string_view("\0asm\1\0\0\0", 8))
      b.u8((uint8_t)c);
    const auto section = [&](uint8_t id, uint32_t n, const Bytes& content) {
      if (!n)
        return;
      Bytes count;
      if (id != 8)
        count.num(n);
      b.u8(id);
      b.num(count.size() + content.size());
      b.add(count);
      b.add(content);
    };
    section(1, nType, secType);
    section(2, nImport, secImport);
    section(3, nFunc, secFunc);
    section(4, nTable, secTable);
    section(5, nMem, secMem);
    section(13, nTag, secTag);
    section(6, nGlobal, secGlobal);
    section(7, nExport, secExport);
    section(8, nStart, secStart);
    section(9, elems.n, secElem);
    if (datas.n) {
      Bytes count;
      count.num(datas.n);
      b.u8(12);
      b.num(count.size());
      b.add(count);
    }
    section(10, nFunc, secCode);
    section(11, datas.n, secData);
    out = std::move(b);
  }
};

// Digits with single underscores between them. Gives them without these
bool readDigits(std::string_view& s, bool isHex, std::string& out) {
  size_t i = 0;
  for (bool isGap = true; i < s.size(); i++) {
    if (s[i] == '_') {
      if (isGap)
        return false;
      isGap = true;
      continue;
    }
    const int d = hexDigit(s[i]);
    if (d < 0 || (!isHex && d > 9))
      break;
    out += s[i];
    isGap = false;
  }
  if (!i || s[i - 1] == '_')
    return false;
  s.remove_prefix(i);
  return true;
}

// The value without its sign: what strtod() and strtof() read, or the bits of a NaN
bool readFloat(std::string_view s, bool& isNegative, std::string& number, bool& isNan, std::string& payload) {
  isNegative = false;
  isNan = false;
  if (!s.empty() && (s[0] == '-' || s[0] == '+')) {
    isNegative = s[0] == '-';
    s.remove_prefix(1);
  }
  if (s == "inf") {
    number = "inf";
    return true;
  }
  if (s.substr(0, 3) == "nan") {
    isNan = true;
    s.remove_prefix(3);
    if (s.empty())
      return true;
    if (s.substr(0, 3) != ":0x")
      return false;
    payload = std::string(s.substr(1));
    return true;
  }
  const bool isHex = s.substr(0, 2) == "0x";
  if (isHex) {
    s.remove_prefix(2);
    number = "0x";
  }
  if (!readDigits(s, isHex, number))
    return false;
  if (!s.empty() && s[0] == '.') {
    number += '.';
    s.remove_prefix(1);
    if (!s.empty() && hexDigit(s[0]) >= 0 && (isHex || hexDigit(s[0]) <= 9) && !readDigits(s, isHex, number))
      return false;
  }
  if (!s.empty() && (isHex ? s[0] == 'p' || s[0] == 'P' : s[0] == 'e' || s[0] == 'E')) {
    number += isHex ? 'p' : 'e';
    s.remove_prefix(1);
    if (!s.empty() && (s[0] == '-' || s[0] == '+')) {
      number += s[0];
      s.remove_prefix(1);
    }
    if (!readDigits(s, false, number))
      return false;
  }
  return s.empty();
}

}  // namespace

bool readInt(std::string_view s, unsigned bits, bool hasSign, uint64_t& out) {
  bool isNegative = false;
  if (hasSign && !s.empty() && (s[0] == '-' || s[0] == '+')) {
    isNegative = s[0] == '-';
    s.remove_prefix(1);
  }
  const bool isHex = s.substr(0, 2) == "0x";
  if (isHex)
    s.remove_prefix(2);
  std::string digits;
  if (!readDigits(s, isHex, digits) || !s.empty())
    return false;
  const uint64_t max = ~(uint64_t)0 >> (64 - bits), base = isHex ? 16 : 10;
  uint64_t v = 0;
  for (const char c : digits) {
    const uint64_t d = (uint64_t)hexDigit(c);
    if (v > (max - d) / base)
      return false;
    v = v * base + d;
  }
  if (isNegative && v > max / 2 + 1)
    return false;
  out = isNegative ? (0 - v) & max : v;
  return true;
}

bool readF32(std::string_view s, uint32_t& bits) {
  bool isNegative = false, isNan = false;
  std::string number, payload;
  if (!readFloat(s, isNegative, number, isNan, payload))
    return false;
  if (isNan) {
    uint64_t v = 1u << 22;
    if (!payload.empty() && (!readInt(payload, 32, false, v) || !v || v >= 1u << 23))
      return false;
    bits = 0xFFu << 23 | (uint32_t)v;
  } else {
    const float f = std::strtof(number.c_str(), nullptr);
    if (std::isinf(f) && number != "inf")
      return false;
    std::memcpy(&bits, &f, sizeof bits);
  }
  bits |= (uint32_t)isNegative << 31;
  return true;
}

bool readF64(std::string_view s, uint64_t& bits) {
  bool isNegative = false, isNan = false;
  std::string number, payload;
  if (!readFloat(s, isNegative, number, isNan, payload))
    return false;
  if (isNan) {
    uint64_t v = (uint64_t)1 << 51;
    if (!payload.empty() && (!readInt(payload, 64, false, v) || !v || v >= (uint64_t)1 << 52))
      return false;
    bits = (uint64_t)0x7FF << 52 | v;
  } else {
    const double d = std::strtod(number.c_str(), nullptr);
    if (std::isinf(d) && number != "inf")
      return false;
    std::memcpy(&bits, &d, sizeof bits);
  }
  bits |= (uint64_t)isNegative << 63;
  return true;
}

bool readV128(const SExpr* p, const SExpr* end, uint8_t (&bytes)[16], size_t& used) {
  static constexpr struct {
    const char* shape;
    unsigned bits;
    bool isFloat;
  } shapes[] = {{"i8x16", 8, false}, {"i16x8", 16, false}, {"i32x4", 32, false}, {"i64x2", 64, false}, {"f32x4", 32, true}, {"f64x2", 64, true}};
  for (const auto& shape : shapes) {
    if (p == end || !p->is(shape.shape))
      continue;
    const unsigned lanes = 128 / shape.bits;
    for (unsigned i = 0; i < lanes; i++) {
      if (++p == end || p->kind != SExpr::Word)
        return false;
      uint64_t v = 0;
      uint32_t f = 0;
      if (!shape.isFloat ? !readInt(p->text, shape.bits, true, v) : shape.bits == 64 ? !readF64(p->text, v) : !readF32(p->text, f))
        return false;
      if (shape.isFloat && shape.bits == 32)
        v = f;
      for (unsigned b = 0; b < shape.bits / 8; b++)
        bytes[i * shape.bits / 8 + b] = (uint8_t)(v >> 8 * b);
    }
    used = lanes + 1;
    return true;
  }
  return false;
}

bool readText(std::string_view text, std::vector<SExpr>& out, std::string& err) {
  TextReader r{text, err};
  if (!utf8::is_valid(text.data(), text.size()))
    return r.fail("malformed UTF-8 encoding", 0);
  return r.readItems(out, std::string_view::npos, false);
}

bool encodeModule(const SExpr* fields, size_t n, std::vector<uint8_t>& out, std::string& err) {
  Encoder first(err);
  const bool ok = first.run(fields, n);
  if (!first.looksAhead) {
    if (ok)
      first.finish(out);
    return ok;
  }
  if (!ok)
    return false;
  Encoder second(err);  // with the types that the first one has made for what comes later
  for (const auto& t : first.infos)
    second.ahead.push_back(t.sig);
  if (!second.run(fields, n))
    return false;
  second.finish(out);
  return true;
}

}  // namespace rivr_wasm
