// rivr - WebAssembly official spec test runner (wast2json)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "wasm.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rivr_wasm {

namespace {

// ============================================================================
// Minimal recursive-descent JSON parser
// ============================================================================

struct JVal {
  enum Kind { Null,
              Bool,
              Num,
              Str,
              Arr,
              Obj } kind = Null;
  bool b = false;
  double num = 0;
  std::string str;
  std::vector<JVal> arr;
  std::unordered_map<std::string, JVal> obj;

  const JVal* get(const std::string& key) const {
    if (kind != Obj)
      return nullptr;
    auto it = obj.find(key);
    return it != obj.end() ? &it->second : nullptr;
  }
  const std::string* getStr(const std::string& key) const {
    const JVal* v = get(key);
    return (v && v->kind == Str) ? &v->str : nullptr;
  }
  int64_t getInt(const std::string& key, int64_t def = 0) const {
    const JVal* v = get(key);
    return (v && v->kind == Num) ? (int64_t)v->num : def;
  }
};

struct JsonParser {
  const char* s;
  size_t n;
  size_t p = 0;

  void skipWs() {
    while (p < n && (s[p] == ' ' || s[p] == '\t' || s[p] == '\r' || s[p] == '\n'))
      p++;
  }
  bool consume(char c) {
    skipWs();
    if (p < n && s[p] == c) {
      p++;
      return true;
    }
    return false;
  }
  static bool parseHex4(const char* h, uint32_t& out) {
    out = 0;
    for (int i = 0; i < 4; i++) {
      char c = h[i];
      uint32_t d;
      if (c >= '0' && c <= '9')
        d = (uint32_t)(c - '0');
      else if (c >= 'a' && c <= 'f')
        d = (uint32_t)(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F')
        d = (uint32_t)(c - 'A' + 10);
      else
        return false;
      out = (out << 4) | d;
    }
    return true;
  }
  static void appendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7Fu) {
      out.push_back((char)cp);
    } else if (cp <= 0x7FFu) {
      out.push_back((char)(0xC0u | (cp >> 6)));
      out.push_back((char)(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
      out.push_back((char)(0xE0u | (cp >> 12)));
      out.push_back((char)(0x80u | ((cp >> 6) & 0x3Fu)));
      out.push_back((char)(0x80u | (cp & 0x3Fu)));
    } else {
      out.push_back((char)(0xF0u | (cp >> 18)));
      out.push_back((char)(0x80u | ((cp >> 12) & 0x3Fu)));
      out.push_back((char)(0x80u | ((cp >> 6) & 0x3Fu)));
      out.push_back((char)(0x80u | (cp & 0x3Fu)));
    }
  }
  bool parseString(std::string& out) {
    skipWs();
    if (p >= n || s[p] != '"')
      return false;
    p++;
    out.clear();
    while (p < n) {
      char c = s[p++];
      if (c == '"')
        return true;
      if (c == '\\') {
        if (p >= n)
          return false;
        char e = s[p++];
        switch (e) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          if (p + 4 > n)
            return false;
          uint32_t cp = 0;
          if (!parseHex4(s + p, cp))
            return false;
          p += 4;
          if (cp >= 0xD800u && cp <= 0xDBFFu && p + 6 <= n && s[p] == '\\' && s[p + 1] == 'u') {
            uint32_t lo = 0;
            if (parseHex4(s + p + 2, lo) && lo >= 0xDC00u && lo <= 0xDFFFu) {
              p += 6;
              cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
            }
          }
          appendUtf8(out, cp);
          break;
        }
        default: return false;
        }
      } else {
        out.push_back(c);
      }
    }
    return false;
  }
  bool parseValue(JVal& out) {
    skipWs();
    if (p >= n)
      return false;
    char c = s[p];
    if (c == '"') {
      out.kind = JVal::Str;
      return parseString(out.str);
    }
    if (c == '{') {
      p++;
      out.kind = JVal::Obj;
      if (consume('}'))
        return true;
      for (;;) {
        std::string key;
        if (!parseString(key) || !consume(':'))
          return false;
        JVal val;
        if (!parseValue(val))
          return false;
        out.obj.emplace(std::move(key), std::move(val));
        if (consume('}'))
          return true;
        if (!consume(','))
          return false;
      }
    }
    if (c == '[') {
      p++;
      out.kind = JVal::Arr;
      if (consume(']'))
        return true;
      for (;;) {
        JVal val;
        if (!parseValue(val))
          return false;
        out.arr.push_back(std::move(val));
        if (consume(']'))
          return true;
        if (!consume(','))
          return false;
      }
    }
    if (c == 't' && p + 4 <= n && std::string_view(s + p, 4) == "true") {
      p += 4;
      out.kind = JVal::Bool;
      out.b = true;
      return true;
    }
    if (c == 'f' && p + 5 <= n && std::string_view(s + p, 5) == "false") {
      p += 5;
      out.kind = JVal::Bool;
      out.b = false;
      return true;
    }
    if (c == 'n' && p + 4 <= n && std::string_view(s + p, 4) == "null") {
      p += 4;
      out.kind = JVal::Null;
      return true;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
      char* end = nullptr;
      out.num = std::strtod(s + p, &end);
      if (end == s + p)
        return false;
      p = (size_t)(end - s);
      out.kind = JVal::Num;
      return true;
    }
    return false;
  }
};

// ============================================================================
// File & value helpers
// ============================================================================

static bool readFileBytes(const std::string& path, std::vector<uint8_t>& out) {
  FILE* fp = std::fopen(path.c_str(), "rb");
  if (!fp)
    return false;
  std::fseek(fp, 0, SEEK_END);
  long sz = std::ftell(fp);
  std::fseek(fp, 0, SEEK_SET);
  if (sz < 0) {
    std::fclose(fp);
    return false;
  }
  out.resize((size_t)sz);
  bool ok = sz == 0 || std::fread(out.data(), 1, (size_t)sz, fp) == (size_t)sz;
  std::fclose(fp);
  return ok;
}

static uint64_t parseU64(const std::string& s) { return std::strtoull(s.c_str(), nullptr, 10); }

static bool isNanPattern(const std::string& s) { return s == "nan:canonical" || s == "nan:arithmetic"; }

static bool parseArgVal(const JVal& j, Val& out) {
  const std::string* ty = j.getStr("type");
  if (!ty)
    return false;
  if (*ty == "i32") {
    const std::string* v = j.getStr("value");
    if (!v)
      return false;
    out = Val::makeI32((int32_t)(uint32_t)parseU64(*v));
    return true;
  }
  if (*ty == "i64") {
    const std::string* v = j.getStr("value");
    if (!v)
      return false;
    out = Val::makeI64((int64_t)parseU64(*v));
    return true;
  }
  if (*ty == "f32") {
    const std::string* v = j.getStr("value");
    if (!v)
      return false;
    out = Val::makeF32Bits(isNanPattern(*v) ? 0x7FC00000u : (uint32_t)parseU64(*v));
    return true;
  }
  if (*ty == "f64") {
    const std::string* v = j.getStr("value");
    if (!v)
      return false;
    out = Val::makeF64Bits(isNanPattern(*v) ? 0x7FF8000000000000ull : parseU64(*v));
    return true;
  }
  if (*ty == "v128") {
    const std::string* lt = j.getStr("lane_type");
    const JVal* arr = j.get("value");
    if (!lt || !arr || arr->kind != JVal::Arr)
      return false;
    V128 v;
    if (*lt == "i8" && arr->arr.size() == 16)
      for (size_t i = 0; i < 16; i++)
        v.u8[i] = (uint8_t)parseU64(arr->arr[i].str);
    else if (*lt == "i16" && arr->arr.size() == 8)
      for (size_t i = 0; i < 8; i++)
        v.setU16((int)i, (uint16_t)parseU64(arr->arr[i].str));
    else if (*lt == "i32" && arr->arr.size() == 4)
      for (size_t i = 0; i < 4; i++)
        v.setU32((int)i, (uint32_t)parseU64(arr->arr[i].str));
    else if (*lt == "i64" && arr->arr.size() == 2)
      for (size_t i = 0; i < 2; i++)
        v.setU64((int)i, parseU64(arr->arr[i].str));
    else if (*lt == "f32" && arr->arr.size() == 4)
      for (size_t i = 0; i < 4; i++)
        v.setU32((int)i, isNanPattern(arr->arr[i].str) ? 0x7FC00000u : (uint32_t)parseU64(arr->arr[i].str));
    else if (*lt == "f64" && arr->arr.size() == 2)
      for (size_t i = 0; i < 2; i++)
        v.setU64((int)i, isNanPattern(arr->arr[i].str) ? 0x7FF8000000000000ull : parseU64(arr->arr[i].str));
    else
      return false;
    out = Val::makeV128(v);
    return true;
  }
  if (*ty == "funcref" || *ty == "externref" || *ty == "exnref") {
    const std::string* v = j.getStr("value");
    uint64_t ref = (!v || *v == "null") ? REF_NULL : parseU64(*v);
    if (*ty == "funcref")
      out = Val::makeFuncRef(ref);
    else if (*ty == "externref")
      out = Val::makeExternRef(ref);
    else
      out = Val::makeExnRef(ref);
    return true;
  }
  return false;
}

static bool matchExpectedVal(const JVal& exp, const Val& actual) {
  const std::string* ty = exp.getStr("type");
  if (!ty)
    return false;
  if (*ty == "either") {
    const JVal* vals = exp.get("values");
    if (!vals || vals->kind != JVal::Arr)
      return false;
    for (const JVal& alt : vals->arr)
      if (matchExpectedVal(alt, actual))
        return true;
    return false;
  }
  if (*ty == "i32") {
    const std::string* v = exp.getStr("value");
    return actual.type == ValType::I32 && v && (uint32_t)actual.u.i32 == (uint32_t)parseU64(*v);
  }
  if (*ty == "i64") {
    const std::string* v = exp.getStr("value");
    return actual.type == ValType::I64 && v && (uint64_t)actual.u.i64 == parseU64(*v);
  }
  if (*ty == "f32") {
    const std::string* v = exp.getStr("value");
    if (actual.type != ValType::F32 || !v)
      return false;
    if (isNanPattern(*v))
      return std::isnan(actual.u.f32);
    return actual.f32Bits() == (uint32_t)parseU64(*v);
  }
  if (*ty == "f64") {
    const std::string* v = exp.getStr("value");
    if (actual.type != ValType::F64 || !v)
      return false;
    if (isNanPattern(*v))
      return std::isnan(actual.u.f64);
    return actual.u.raw == parseU64(*v);
  }
  if (*ty == "v128") {
    const std::string* lt = exp.getStr("lane_type");
    const JVal* arr = exp.get("value");
    if (actual.type != ValType::V128 || !lt || !arr || arr->kind != JVal::Arr)
      return false;
    if (*lt == "i8" && arr->arr.size() == 16) {
      for (size_t i = 0; i < 16; i++)
        if (actual.v128.u8[i] != (uint8_t)parseU64(arr->arr[i].str))
          return false;
      return true;
    }
    if (*lt == "i16" && arr->arr.size() == 8) {
      for (size_t i = 0; i < 8; i++)
        if (actual.v128.getU16((int)i) != (uint16_t)parseU64(arr->arr[i].str))
          return false;
      return true;
    }
    if (*lt == "i32" && arr->arr.size() == 4) {
      for (size_t i = 0; i < 4; i++)
        if (actual.v128.getU32((int)i) != (uint32_t)parseU64(arr->arr[i].str))
          return false;
      return true;
    }
    if (*lt == "i64" && arr->arr.size() == 2) {
      for (size_t i = 0; i < 2; i++)
        if (actual.v128.getU64((int)i) != parseU64(arr->arr[i].str))
          return false;
      return true;
    }
    if (*lt == "f32" && arr->arr.size() == 4) {
      for (size_t i = 0; i < 4; i++) {
        const std::string& ls = arr->arr[i].str;
        if (isNanPattern(ls)) {
          if (!std::isnan(actual.v128.getF32((int)i)))
            return false;
        } else if (actual.v128.getU32((int)i) != (uint32_t)parseU64(ls)) {
          return false;
        }
      }
      return true;
    }
    if (*lt == "f64" && arr->arr.size() == 2) {
      for (size_t i = 0; i < 2; i++) {
        const std::string& ls = arr->arr[i].str;
        if (isNanPattern(ls)) {
          if (!std::isnan(actual.v128.getF64((int)i)))
            return false;
        } else if (actual.v128.getU64((int)i) != parseU64(ls)) {
          return false;
        }
      }
      return true;
    }
    return false;
  }
  if (*ty == "funcref" || *ty == "externref" || *ty == "exnref") {
    ValType want = (*ty == "funcref") ? ValType::FuncRef : (*ty == "externref") ? ValType::ExternRef
                                                                                : ValType::ExnRef;
    if (actual.type != want)
      return false;
    const std::string* v = exp.getStr("value");
    if (!v)
      return actual.u.raw != REF_NULL;
    if (*v == "null")
      return actual.u.raw == REF_NULL;
    if (want == ValType::ExternRef)
      return actual.u.raw == parseU64(*v);
    return actual.u.raw != REF_NULL;
  }
  return false;
}

static HostImports makeSpectestImports() {
  HostImports hi;
  auto noop = [](const std::vector<Val>&, std::vector<Val>&) { return true; };
  hi.funcs["spectest.print"] = noop;
  hi.funcTypes["spectest.print"] = FuncType{{}, {}};
  hi.funcs["spectest.print_i32"] = noop;
  hi.funcTypes["spectest.print_i32"] = FuncType{{ValType::I32}, {}};
  hi.funcs["spectest.print_i64"] = noop;
  hi.funcTypes["spectest.print_i64"] = FuncType{{ValType::I64}, {}};
  hi.funcs["spectest.print_f32"] = noop;
  hi.funcTypes["spectest.print_f32"] = FuncType{{ValType::F32}, {}};
  hi.funcs["spectest.print_f64"] = noop;
  hi.funcTypes["spectest.print_f64"] = FuncType{{ValType::F64}, {}};
  hi.funcs["spectest.print_i32_f32"] = noop;
  hi.funcTypes["spectest.print_i32_f32"] = FuncType{{ValType::I32, ValType::F32}, {}};
  hi.funcs["spectest.print_f64_f64"] = noop;
  hi.funcTypes["spectest.print_f64_f64"] = FuncType{{ValType::F64, ValType::F64}, {}};

  hi.globals["spectest.global_i32"] = std::make_shared<Global>(ValType::I32, false, Val::makeI32(666));
  hi.globals["spectest.global_i64"] = std::make_shared<Global>(ValType::I64, false, Val::makeI64(666));
  hi.globals["spectest.global_f32"] = std::make_shared<Global>(ValType::F32, false, Val::makeF32(666.6f));
  hi.globals["spectest.global_f64"] = std::make_shared<Global>(ValType::F64, false, Val::makeF64(666.6));

  hi.tables["spectest.table"] = std::make_shared<Table>(ValType::FuncRef, 10, 20, true);
  auto mem = std::make_shared<Memory>();
  mem->init(1, 2, true, false, false);
  hi.memories["spectest.memory"] = std::move(mem);
  return hi;
}

static void registerInstanceExports(const std::shared_ptr<Instance>& inst, const std::string& as, HostImports& reg) {
  if (!inst || !inst->module())
    return;
  for (const Export& exp : inst->module()->exports) {
    std::string key = as + "." + exp.name;
    switch (exp.kind) {
    case 0: {
      uint32_t fidx = exp.index;
      reg.funcs[key] = [inst, fidx](const std::vector<Val>& args, std::vector<Val>& results) -> bool {
        return inst->callFuncIndex(fidx, args, results, nullptr);
      };
      const Module* m = inst->module().get();
      uint32_t tidx = UINT32_MAX;
      if (fidx < m->numImportedFuncs) {
        uint32_t k = 0;
        for (const Import& imp : m->imports)
          if (imp.kind == 0 && k++ == fidx) {
            tidx = imp.typeIdx;
            break;
          }
      } else if (fidx - m->numImportedFuncs < m->funcs.size()) {
        tidx = m->funcs[fidx - m->numImportedFuncs].typeIdx;
      }
      if (tidx < m->types.size())
        reg.funcTypes[key] = m->types[tidx];
      break;
    }
    case 1: reg.tables[key] = inst->table(exp.index); break;
    case 2: reg.memories[key] = inst->memory(exp.index); break;
    case 3: reg.globals[key] = inst->global(exp.index); break;
    case 4: reg.tags[key] = inst->tag(exp.index); break;
    default: break;
    }
  }
}

}  // namespace

int runSpecJson(const char* jsonPath, bool verifyIR, bool verbose) {
  std::string pathStr(jsonPath);
  size_t slash = pathStr.find_last_of('/');
  std::string dir = (slash == std::string::npos) ? "" : pathStr.substr(0, slash + 1);
  std::string base = (slash == std::string::npos) ? pathStr : pathStr.substr(slash + 1);

  std::vector<uint8_t> raw;
  if (!readFileBytes(pathStr, raw)) {
    std::fprintf(stderr, "spec %s: failed to read file\n", base.c_str());
    return 1;
  }

  JsonParser jp{reinterpret_cast<const char*>(raw.data()), raw.size(), 0};
  JVal root;
  if (!jp.parseValue(root) || root.kind != JVal::Obj) {
    std::fprintf(stderr, "spec %s: failed to parse JSON\n", base.c_str());
    return 1;
  }
  const JVal* cmds = root.get("commands");
  if (!cmds || cmds->kind != JVal::Arr) {
    std::fprintf(stderr, "spec %s: missing commands array\n", base.c_str());
    return 1;
  }

  std::unordered_map<std::string, std::shared_ptr<Instance>> named;
  std::vector<std::shared_ptr<Instance>> allInsts;
  std::shared_ptr<Instance> lastInst;
  HostImports registered = makeSpectestImports();

  int pass = 0, fail = 0, skip = 0;

  auto resolveInst = [&](const std::string* modName) -> std::shared_ptr<Instance> {
    if (modName) {
      auto it = named.find(*modName);
      return it != named.end() ? it->second : nullptr;
    }
    return lastInst;
  };

  auto execAction = [&](const JVal& act, std::vector<Val>& results, std::shared_ptr<Instance>& outInst,
                        std::string& err) -> bool {
    const std::string* actType = act.getStr("type");
    const std::string* field = act.getStr("field");
    if (!actType || !field) {
      err = "malformed action";
      return false;
    }
    outInst = resolveInst(act.getStr("module"));
    if (!outInst) {
      err = "target module instance not found";
      return false;
    }
    results.clear();
    if (*actType == "invoke") {
      std::vector<Val> args;
      if (const JVal* jargs = act.get("args")) {
        if (jargs->kind != JVal::Arr) {
          err = "invalid args array";
          return false;
        }
        for (const JVal& a : jargs->arr) {
          Val v;
          if (!parseArgVal(a, v)) {
            err = "unsupported arg value";
            return false;
          }
          args.push_back(v);
        }
      }
      return outInst->call(*field, args, results, &err);
    }
    if (*actType == "get") {
      for (const Export& exp : outInst->module()->exports) {
        if (exp.kind == 3 && exp.name == *field) {
          auto g = outInst->global(exp.index);
          if (!g) {
            err = "missing global export";
            return false;
          }
          results.push_back(g->getVal());
          return true;
        }
      }
      err = "global export not found: " + *field;
      return false;
    }
    err = "unknown action type: " + *actType;
    return false;
  };

  auto recordFail = [&](int64_t line, const std::string& reason) {
    fail++;
    if (verbose)
      std::fprintf(stderr, "  FAIL %s:%lld: %s\n", base.c_str(), (long long)line, reason.c_str());
  };

  for (const JVal& cmd : cmds->arr) {
    const std::string* type = cmd.getStr("type");
    if (!type)
      continue;
    int64_t line = cmd.getInt("line", 0);

    if (*type == "module") {
      const std::string* fname = cmd.getStr("filename");
      if (!fname) {
        recordFail(line, "module command missing filename");
        continue;
      }
      std::vector<uint8_t> wasmBytes;
      if (!readFileBytes(dir + *fname, wasmBytes)) {
        recordFail(line, "cannot read " + *fname);
        continue;
      }
      auto mod = std::make_shared<Module>();
      std::string err;
      if (!parseModule(wasmBytes.data(), wasmBytes.size(), *mod, &err) || !validateModule(*mod, &err)) {
        recordFail(line, "module rejected: " + err);
        continue;
      }
      auto inst = std::make_shared<Instance>();
      if (!inst->instantiate(mod, registered, &err, verifyIR)) {
        recordFail(line, "instantiate failed: " + err);
        continue;
      }
      allInsts.push_back(inst);
      lastInst = inst;
      if (const std::string* name = cmd.getStr("name"))
        named[*name] = inst;
      pass++;
    } else if (*type == "register") {
      const std::string* as = cmd.getStr("as");
      auto inst = resolveInst(cmd.getStr("name"));
      if (!as || !inst) {
        recordFail(line, "register failed: missing instance or alias");
        continue;
      }
      registerInstanceExports(inst, *as, registered);
    } else if (*type == "action") {
      const JVal* act = cmd.get("action");
      std::vector<Val> results;
      std::shared_ptr<Instance> inst;
      std::string err;
      if (!act || !execAction(*act, results, inst, err))
        recordFail(line, "action failed: " + err);
      else
        pass++;
    } else if (*type == "assert_return") {
      const JVal* act = cmd.get("action");
      const JVal* expected = cmd.get("expected");
      if (!act || !expected || expected->kind != JVal::Arr) {
        recordFail(line, "malformed assert_return");
        continue;
      }
      std::vector<Val> results;
      std::shared_ptr<Instance> inst;
      std::string err;
      if (!execAction(*act, results, inst, err)) {
        recordFail(line, "assert_return trapped: " + err);
        continue;
      }
      if (results.size() != expected->arr.size()) {
        recordFail(line, "assert_return arity mismatch");
        continue;
      }
      bool ok = true;
      for (size_t i = 0; i < results.size(); i++) {
        if (!matchExpectedVal(expected->arr[i], results[i])) {
          ok = false;
          break;
        }
      }
      if (ok)
        pass++;
      else
        recordFail(line, "assert_return value mismatch");
    } else if (*type == "assert_trap" || *type == "assert_exhaustion") {
      const JVal* act = cmd.get("action");
      if (!act) {
        recordFail(line, "malformed " + *type);
        continue;
      }
      std::vector<Val> results;
      std::shared_ptr<Instance> inst;
      std::string err;
      bool ok = execAction(*act, results, inst, err);
      if (inst && !ok)
        pass++;
      else if (!inst)
        recordFail(line, *type + ": " + err);
      else
        recordFail(line, *type + " did not trap");
    } else if (*type == "assert_exception") {
      const JVal* act = cmd.get("action");
      if (!act) {
        recordFail(line, "malformed assert_exception");
        continue;
      }
      std::vector<Val> results;
      std::shared_ptr<Instance> inst;
      std::string err;
      bool ok = execAction(*act, results, inst, err);
      if (inst && !ok && inst->lastException() != nullptr)
        pass++;
      else if (!inst)
        recordFail(line, "assert_exception: " + err);
      else if (ok)
        recordFail(line, "assert_exception did not throw");
      else
        recordFail(line, "assert_exception trapped without exception: " + err);
    } else if (*type == "assert_invalid" || *type == "assert_malformed") {
      const std::string* mtype = cmd.getStr("module_type");
      if (!mtype || *mtype != "binary") {
        skip++;
        continue;
      }
      const std::string* fname = cmd.getStr("filename");
      if (!fname) {
        recordFail(line, *type + " missing filename");
        continue;
      }
      std::vector<uint8_t> wasmBytes;
      if (!readFileBytes(dir + *fname, wasmBytes)) {
        recordFail(line, "cannot read " + *fname);
        continue;
      }
      std::string err;
      if (!validate(wasmBytes.data(), wasmBytes.size(), &err))
        pass++;
      else
        recordFail(line, *type + " unexpectedly validated: " + *fname);
    } else if (*type == "assert_unlinkable" || *type == "assert_uninstantiable") {
      const std::string* mtype = cmd.getStr("module_type");
      if (mtype && *mtype != "binary") {
        skip++;
        continue;
      }
      const std::string* fname = cmd.getStr("filename");
      if (!fname) {
        recordFail(line, *type + " missing filename");
        continue;
      }
      std::vector<uint8_t> wasmBytes;
      if (!readFileBytes(dir + *fname, wasmBytes)) {
        recordFail(line, "cannot read " + *fname);
        continue;
      }
      auto mod = std::make_shared<Module>();
      auto inst = std::make_shared<Instance>();
      allInsts.push_back(inst);
      std::string err;
      bool ok = parseModule(wasmBytes.data(), wasmBytes.size(), *mod, &err) &&
                inst->instantiate(mod, registered, &err, verifyIR);
      if (!ok)
        pass++;
      else
        recordFail(line, *type + " unexpectedly succeeded: " + *fname);
    } else {
      skip++;
    }
  }

  std::printf("spec %s: %d passed, %d failed (%d skipped)\n", base.c_str(), pass, fail, skip);
  return fail ? 1 : 0;
}

}  // namespace rivr_wasm
