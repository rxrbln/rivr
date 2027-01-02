// The official tests of WebAssembly: scripts in the text format (*.wast), each in a process of its own
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "wasm.h"
#include "wasm_gc.h"
#include "wasm_spec.h"
#include "wasm_text.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#ifndef _WIN32
#include <csignal>
#include <poll.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace rivr_wasm {

namespace {

const char* const kTierNames[] = {"both", "first", "quick", "optimized"};

bool readFile(const std::string& path, std::string& out) {
  FILE* fp = std::fopen(path.c_str(), "rb");
  if (!fp)
    return false;
  char buf[1 << 16];
  for (size_t n; (n = std::fread(buf, 1, sizeof buf, fp)) > 0;)
    out.append(buf, n);
  const bool ok = !std::ferror(fp);
  std::fclose(fp);
  return ok;
}

bool startsWith(std::string_view s, std::string_view with) { return s.substr(0, with.size()) == with; }

// Whether the code ended in the trap that the test names. Some of its names say more than ours
bool isTrap(std::string_view want, std::string_view got) {
  static constexpr std::pair<std::string_view, std::string_view> others[] = {
      {"uninitialized element", "undefined element"},
      {"undefined element", "out of bounds table access"},
      {"null exception reference", "null exception reference"},
      {"null ", "dereferencing a null reference"},
      {"cast failure", "illegal cast"},
      {"descriptor cast failure", "illegal cast"},
      {"out of bounds array access", "array element access out of bounds"},
      {"out of bounds array access", "access beyond the end of a segment"},
      {"out of bounds memory access", "access beyond the end of a segment"},
      {"out of bounds memory access", "data segment out of bounds"},
      {"out of bounds table access", "element segment out of bounds"},
      {"out of bounds table access", "access beyond the end of a segment"},
      {"allocation size too large", "requested new array is too large"},
  };
  constexpr std::string_view prefix = "wasm trap: ";
  if (startsWith(got, prefix))
    got.remove_prefix(prefix.size());
  if (startsWith(got, want) || startsWith(want, got))
    return true;
  return std::any_of(std::begin(others), std::end(others), [&](const auto& o) { return startsWith(want, o.first) && startsWith(got, o.second); });
}

class Script {
public:
  Script(std::string name, std::string_view text, const SpecOptions& options) : _name(std::move(name)), _text(text), _options(options) { addHost(); }

  SpecResult run() {
    std::vector<SExpr> cmds;
    std::string err;
    if (!readText(_text, cmds, err)) {
      fail(0, err);
      return _res;
    }
    static constexpr std::string_view fields[] = {"type", "rec", "import", "func", "table", "memory", "global", "export", "start", "elem", "data", "tag"};
    if (!cmds.empty() && std::find(std::begin(fields), std::end(fields), cmds[0].head()) != std::end(fields)) {
      std::vector<uint8_t> bytes;
      check(cmds[0], encodeModule(cmds.data(), cmds.size(), bytes, err) && define(bytes, err) && instantiate(_lastDef, err), err);
      return _res;
    }
    for (const SExpr& cmd : cmds)
      command(cmd);
    return _res;
  }

private:
  struct Extern {
    std::shared_ptr<Instance> inst;  // null: the host
    uint8_t kind = 0;
    uint32_t index = 0;
    HostFunc func;
    FuncType type;
    std::shared_ptr<Global> global;
    std::shared_ptr<Table> table;
    std::shared_ptr<Memory> memory;
  };
  using Exports = std::unordered_map<std::string, Extern>;

  std::string _name;
  std::string_view _text;
  SpecOptions _options;
  SpecResult _res;
  std::unordered_map<std::string, Exports> _registered;
  std::unordered_map<std::string, std::shared_ptr<Instance>> _named;
  std::unordered_map<std::string, std::shared_ptr<Module>> _defs;
  std::vector<std::shared_ptr<Instance>> _all;  // tables and globals may refer to them, also if they failed
  std::shared_ptr<Instance> _last;
  std::shared_ptr<Module> _lastDef;

  void fail(size_t pos, const std::string& why) {
    _res.failed++;
    if (!_options.verbose)
      return;
    const size_t line = 1 + (size_t)std::count(_text.begin(), _text.begin() + (ptrdiff_t)std::min(pos, _text.size()), '\n');
    std::printf("FAIL %s:%zu [%s]: %s\n", _name.c_str(), line, kTierNames[(size_t)_options.tier], why.c_str());
    std::fflush(stdout);
  }
  void check(const SExpr& at, bool ok, const std::string& why) {
    if (ok)
      _res.passed++;
    else
      fail(at.pos, why);
  }

  void addHost() {
    Exports& host = _registered["spectest"];
    const auto func = [&](const char* name, std::vector<ValType> params) {
      Extern& e = host[name];
      e.func = [](const std::vector<Val>&, std::vector<Val>&) { return true; };
      e.type.params = std::move(params);
    };
    func("print", {});
    func("print_i32", {ValType::I32});
    func("print_i64", {ValType::I64});
    func("print_f32", {ValType::F32});
    func("print_f64", {ValType::F64});
    func("print_i32_f32", {ValType::I32, ValType::F32});
    func("print_f64_f64", {ValType::F64, ValType::F64});
    const auto global = [&](const char* name, const Val& v) {
      Extern& e = host[name];
      e.kind = 3;
      e.global = std::make_shared<Global>(v.type, false, v);
    };
    global("global_i32", Val::makeI32(666));
    global("global_i64", Val::makeI64(666));
    global("global_f32", Val::makeF32(666.6f));
    global("global_f64", Val::makeF64(666.6));
    const auto table = [&](const char* name, bool is64) {
      Extern& e = host[name];
      e.kind = 1;
      e.table = std::make_shared<Table>(ValType::FuncRef, 10, 20, true, is64);
    };
    table("table", false);
    table("table64", true);
    const auto memory = [&](const char* name, bool isShared) {
      Extern& e = host[name];
      e.kind = 2;
      e.memory = std::make_shared<Memory>();
      e.memory->init(1, 2, true, isShared);
    };
    memory("memory", false);
    memory("shared_memory", true);
  }

  // ---- modules
  // The bytes of (module ..), behind an optional name. False if the text is wrong
  bool encode(const SExpr& mod, size_t at, std::vector<uint8_t>& out, std::string& err) {
    const SExpr* p = mod.items.data() + at;
    const size_t n = mod.items.size() - at;
    if (!n || (!p->is("binary") && !p->is("quote")))
      return encodeModule(p, n, out, err);
    std::string text;
    for (size_t i = 1; i < n; i++)
      text += p[i].text;
    if (p->is("binary")) {
      out.assign(text.begin(), text.end());
      return true;
    }
    std::vector<SExpr> fields;
    if (!readText(text, fields, err))
      return false;
    if (fields.size() == 1 && fields[0].isList("module"))
      return encode(fields[0], fields[0].items.size() > 1 && fields[0].items[1].isId() ? 2 : 1, out, err);
    return encodeModule(fields.data(), fields.size(), out, err);
  }
  bool define(const std::vector<uint8_t>& bytes, std::string& err) {
    auto mod = std::make_shared<Module>();
    err.clear();
    if (!parseModule(bytes.data(), bytes.size(), *mod, &err) || !validateModule(*mod, &err))
      return false;
    _lastDef = std::move(mod);
    return true;
  }
  // (module definition? $name? ..)
  bool defineModule(const SExpr& mod, std::string& name, std::string& err) {
    size_t at = 1;
    if (mod.items.size() > at && mod.items[at].is("definition"))
      at++;
    if (mod.items.size() > at && mod.items[at].isId())
      name = mod.items[at++].text;
    std::vector<uint8_t> bytes;
    if (!encode(mod, at, bytes, err) || !define(bytes, err))
      return false;
    _defs[name] = _lastDef;
    return true;
  }
  bool instantiate(const std::shared_ptr<Module>& mod, std::string& err) {
    HostImports imports;
    imports.isByNumber = true;
    imports.tier = _options.tier;
    for (size_t i = 0; i < mod->imports.size(); i++) {
      const Import& imp = mod->imports[i];
      const auto from = _registered.find(imp.module);
      if (from == _registered.end())
        continue;
      const auto it = from->second.find(imp.name);
      if (it == from->second.end() || it->second.kind != imp.kind)
        continue;
      const Extern& e = it->second;
      const std::string key = std::to_string(i);
      switch (e.kind) {
      case 0:
        if (e.inst) {
          imports.funcRefs[key] = e.inst->funcRef(e.index);
        } else {
          imports.funcs[key] = e.func;
          imports.funcTypes[key] = e.type;
        }
        break;
      case 1: imports.tables[key] = e.inst ? e.inst->table(e.index) : e.table; break;
      case 2: imports.memories[key] = e.inst ? e.inst->memory(e.index) : e.memory; break;
      case 3: imports.globals[key] = e.inst ? e.inst->global(e.index) : e.global; break;
      case 4: imports.tags[key] = e.inst->tag(e.index); break;
      default: break;
      }
    }
    _all.push_back(std::make_shared<Instance>());
    err.clear();
    return _all.back()->instantiate(mod, imports, &err, _options.verifyIR);
  }

  // ---- values
  static bool isNanPattern(std::string_view s) { return s == "nan:canonical" || s == "nan:arithmetic"; }
  static uint64_t lowBits(unsigned n) { return ((uint64_t)1 << n) - 1; }
  // `frac` bits behind the exponent
  static bool isNan(uint64_t bits, unsigned frac, unsigned exp, bool isCanonical) {
    const uint64_t quiet = (uint64_t)1 << (frac - 1), low = bits & lowBits(frac);
    return (bits >> frac & lowBits(exp)) == lowBits(exp) && (isCanonical ? low == quiet : (low & quiet) != 0);
  }
  bool argument(const SExpr& e, Val& out) {
    const std::string_view op = e.head();
    const std::string_view word = e.items.size() > 1 ? std::string_view(e.items[1].text) : std::string_view();
    uint64_t v = 0;
    uint32_t f = 0;
    if (op == "i32.const")
      return readInt(word, 32, true, v) && (out = Val::makeI32((int32_t)(uint32_t)v), true);
    if (op == "i64.const")
      return readInt(word, 64, true, v) && (out = Val::makeI64((int64_t)v), true);
    if (op == "f32.const")
      return readF32(word, f) && (out = Val::makeF32Bits(f), true);
    if (op == "f64.const")
      return readF64(word, v) && (out = Val::makeF64Bits(v), true);
    if (op == "v128.const") {
      V128 x;
      size_t used = 0;
      if (!readV128(e.items.data() + 1, e.items.data() + e.items.size(), x.u8, used))
        return false;
      out = Val::makeV128(x);
      return true;
    }
    if (op == "ref.null") {
      const bool isFunc = word == "func" || word == "nofunc", isExtern = word == "extern" || word == "noextern", isExn = word == "exn" || word == "noexn";
      out = Val::zeroOf(isFunc ? ValType::FuncRef : isExtern ? ValType::ExternRef : isExn ? ValType::ExnRef : ValType::AnyRef);
      return true;
    }
    if (op == "ref.extern" || op == "ref.host") {
      if (!readInt(word, 32, false, v))
        return false;
      out = Val::makeExternRef(makeHostRef(v));
      if (op == "ref.host")
        out.type = ValType::AnyRef;
      return true;
    }
    return false;
  }
  bool matches(const SExpr& want, const Val& got) {
    const std::string_view op = want.head();
    const std::string_view word = want.items.size() > 1 ? std::string_view(want.items[1].text) : std::string_view();
    if (op == "either")
      return std::any_of(want.items.begin() + 1, want.items.end(), [&](const SExpr& e) { return matches(e, got); });
    if (op == "v128.const")
      return got.type == ValType::V128 && matchesLanes(want, got.v128);
    if (op == "f32.const" && isNanPattern(word))
      return got.type == ValType::F32 && isNan(got.f32Bits(), 23, 8, word == "nan:canonical");
    if (op == "f64.const" && isNanPattern(word))
      return got.type == ValType::F64 && isNan(got.u.raw, 52, 11, word == "nan:canonical");
    if (startsWith(op, "ref.")) {
      if (!isRefType(got.type))
        return false;
      const uint64_t ref = got.u.raw;
      const ValType top = topOf(got.type);
      if (op == "ref.null")
        return ref == REF_NULL;
      if (ref == REF_NULL)
        return false;
      if (op == "ref.func")
        return top == ValType::FuncRef;
      if (op == "ref.exn")
        return top == ValType::ExnRef;
      if (op == "ref.extern" || op == "ref.host") {
        uint64_t v = 0;
        return top == (op == "ref.host" ? ValType::AnyRef : ValType::ExternRef) && (word.empty() || (readInt(word, 32, false, v) && ref == makeHostRef(v)));
      }
      if (top != ValType::AnyRef)
        return false;
      if (op == "ref.any")
        return true;
      if (op == "ref.i31")
        return isI31(ref);
      const bool isObject = !isI31(ref) && !isHostRef(ref);
      if (op == "ref.eq")
        return isI31(ref) || isObject;
      return isObject && gcObject(ref)->rtt->kind == (op == "ref.struct" ? Rtt::Struct : Rtt::Array);
    }
    Val v;
    return argument(want, v) && v.type == got.type && v.toRawSlot() == got.toRawSlot();
  }
  bool matchesLanes(const SExpr& want, const V128& got) {
    if (want.items.size() < 2)
      return false;
    const std::string& shape = want.items[1].text;
    const unsigned bytes = shape == "f32x4" ? 4 : shape == "f64x2" ? 8 : 0;
    SExpr plain = want;  // with a number in place of each pattern
    std::vector<bool> isPattern(want.items.size());
    for (size_t i = 2; i < want.items.size(); i++)
      if (isNanPattern(want.items[i].text)) {
        const size_t lane = i - 2;
        if (!bytes || (lane + 1) * bytes > sizeof got.u8)
          return false;
        const uint64_t bits = bytes == 4 ? got.getU32((int)lane) : got.getU64((int)lane);
        if (!isNan(bits, bytes == 4 ? 23 : 52, bytes == 4 ? 8 : 11, want.items[i].text == "nan:canonical"))
          return false;
        isPattern[i] = true;
        plain.items[i].text = "0";
      }
    uint8_t x[16];
    size_t used = 0;
    if (!readV128(plain.items.data() + 1, plain.items.data() + plain.items.size(), x, used))
      return false;
    for (size_t i = 0; i < sizeof x; i++)
      if ((!bytes || !isPattern[2 + i / bytes]) && x[i] != got.u8[i])
        return false;
    return true;
  }
  static std::string shown(const Val& v) {
    char buf[64];
    if (v.type == ValType::V128)
      std::snprintf(buf, sizeof buf, "v128 %016llx%016llx", (unsigned long long)v.v128.getU64(1), (unsigned long long)v.v128.getU64(0));
    else
      std::snprintf(buf, sizeof buf, "%02x:%llx", (unsigned)v.type, (unsigned long long)v.toRawSlot());
    return buf;
  }

  // ---- commands
  std::shared_ptr<Instance> instance(const SExpr& e, size_t& at) {
    if (e.items.size() <= at || !e.items[at].isId())
      return _last;
    const auto it = _named.find(e.items[at++].text);
    return it == _named.end() ? nullptr : it->second;
  }
  enum class Outcome { Returned,
                       Trapped,
                       Wrong };
  Outcome act(const SExpr& e, std::vector<Val>& results, std::shared_ptr<Instance>& inst, std::string& err) {
    size_t at = 1;
    inst = instance(e, at);
    if (!inst || e.items.size() <= at) {
      err = "no instance";
      return Outcome::Wrong;
    }
    const std::string& name = e.items[at++].text;
    const bool isGet = e.isList("get");
    results.clear();
    for (const Export& x : inst->module()->exports) {
      if (x.name != name || x.kind != (isGet ? 3 : 0))
        continue;
      if (isGet) {
        results.push_back(inst->global(x.index)->getVal());
        return Outcome::Returned;
      }
      std::vector<Val> args;
      for (; at < e.items.size(); at++)
        if (!argument(e.items[at], args.emplace_back())) {
          err = "unknown argument";
          return Outcome::Wrong;
        }
      return inst->callFuncIndex(x.index, args, results, &err) ? Outcome::Returned : Outcome::Trapped;
    }
    err = "no export \"" + name + "\"";
    return Outcome::Wrong;
  }

  void command(const SExpr& cmd) {
    const std::string_view what = cmd.head();
    std::string err;
    if (what == "module") {
      size_t at = 1;
      if (cmd.items.size() > 1 && cmd.items[1].is("instance")) {
        at = 2;
        const std::string name = cmd.items.size() > at && cmd.items[at].isId() ? cmd.items[at++].text : std::string();
        const auto def = _defs.find(cmd.items.size() > at ? cmd.items[at].text : std::string());
        place(cmd, name, def == _defs.end() ? nullptr : def->second);
        return;
      }
      std::string name;
      if (!defineModule(cmd, name, err))
        return fail(cmd.pos, "module rejected: " + err);
      if (cmd.items.size() > 1 && cmd.items[1].is("definition"))
        _res.passed++;
      else
        place(cmd, name, _lastDef);
    } else if (what == "register") {
      size_t at = 2;
      const auto inst = instance(cmd, at);
      if (!inst)
        return fail(cmd.pos, "no instance to register");
      Exports& out = _registered[cmd.items[1].text];
      out.clear();
      for (const Export& x : inst->module()->exports) {
        Extern& e = out[x.name];
        e.inst = inst;
        e.kind = x.kind;
        e.index = x.index;
      }
    } else if (what == "invoke" || what == "get") {
      std::vector<Val> results;
      std::shared_ptr<Instance> inst;
      const bool ok = act(cmd, results, inst, err) == Outcome::Returned;
      check(cmd, ok, "action failed: " + err);
    } else if (what == "assert_return") {
      std::vector<Val> results;
      std::shared_ptr<Instance> inst;
      if (act(cmd.items[1], results, inst, err) != Outcome::Returned)
        return fail(cmd.pos, "did not return: " + err);
      bool ok = results.size() == cmd.items.size() - 2;
      for (size_t i = 0; ok && i < results.size(); i++)
        ok = matches(cmd.items[i + 2], results[i]);
      std::string got = "wrong result:";
      for (const Val& v : results)
        got += " " + shown(v);
      check(cmd, ok, got);
    } else if (what == "assert_trap" || what == "assert_exhaustion") {
      const std::string& want = cmd.items.back().text;
      if (cmd.items[1].isList("module"))
        return failsToStart(cmd, want, Instance::Failure::Trap);
      std::vector<Val> results;
      std::shared_ptr<Instance> inst;
      const Outcome o = act(cmd.items[1], results, inst, err);
      check(cmd, o == Outcome::Trapped && isTrap(want, err), o == Outcome::Returned ? "did not trap: " + want : "other trap: " + err + " instead of " + want);
    } else if (what == "assert_exception") {
      std::vector<Val> results;
      std::shared_ptr<Instance> inst;
      const Outcome o = act(cmd.items[1], results, inst, err);
      check(cmd, o == Outcome::Trapped && inst->lastException(), o == Outcome::Returned ? "did not throw" : "no exception: " + err);
    } else if (what == "assert_invalid" && (cmd.items.back().text == "multiple memories" || cmd.items.back().text == "multiple tables")) {
      _res.skipped++;  // was so before modules could have several of them
    } else if (what == "assert_malformed" || what == "assert_invalid") {
      std::string name;
      const auto before = _lastDef;
      check(cmd, !defineModule(cmd.items[1], name, err), "accepted, but it is " + std::string(what.substr(7)) + ": " + cmd.items.back().text);
      _lastDef = before;
    } else if (what == "assert_unlinkable") {
      failsToStart(cmd, cmd.items.back().text, Instance::Failure::Link);
    } else if (what == "assert_malformed_custom" || what == "assert_invalid_custom") {
      _res.skipped++;  // about annotations, which only tools read
    } else {
      fail(cmd.pos, "unknown command " + std::string(what));
    }
  }
  void place(const SExpr& cmd, const std::string& name, const std::shared_ptr<Module>& def) {
    std::string err;
    _last.reset();
    if (!def || !instantiate(def, err))
      return fail(cmd.pos, "not instantiated: " + err);
    _res.passed++;
    _last = _all.back();
    if (!name.empty())
      _named[name] = _last;
  }
  void failsToStart(const SExpr& cmd, const std::string& want, Instance::Failure how) {
    std::string name, err;
    const auto before = _lastDef;
    if (!defineModule(cmd.items[1], name, err))
      return fail(cmd.pos, "module rejected: " + err);
    const bool ok = instantiate(_lastDef, err);
    _lastDef = before;
    if (ok)
      return fail(cmd.pos, "was instantiated, but: " + want);
    const bool isSame = _all.back()->failure() == how && (how == Instance::Failure::Link || isTrap(want, err));
    check(cmd, isSame, "failed in another way: " + err + " instead of " + want);
  }
};

// The proposal, or the part of the standard, that a file is about
std::string groupOf(const std::string& path, const std::string& base) {
  const auto has = [&](std::string_view s) { return base.find(s) != std::string::npos; };
  if (const size_t at = path.find("proposals/"); at != std::string::npos) {
    const size_t from = at + std::strlen("proposals/");
    return path.substr(from, path.find('/', from) - from);
  }
  if (path.find("legacy/") != std::string::npos)
    return "exceptions of old";
  if (path.find("custom/") != std::string::npos || has("annotations"))
    return "annotations";
  if (has("relaxed"))
    return "relaxed SIMD";
  if (has("simd"))
    return "SIMD";
  if (has("return_call"))
    return "tail calls";
  if (startsWith(base, "throw") || startsWith(base, "try_table") || startsWith(base, "tag."))
    return "exceptions";
  for (const char* s : {"array", "struct", "i31", "br_on_cast", "ref_cast", "ref_test", "ref_eq", "extern.", "type-", "binary-gc", "cast."})
    if (startsWith(base, s))
      return "GC";
  for (const char* s : {"br_on_n", "call_ref", "ref_as", "ref.", "local_init"})
    if (startsWith(base, s))
      return "typed references";
  if (has("64") && !startsWith(base, "i64") && !startsWith(base, "f64"))
    return "memory64";
  if (has("-multi") || has("_mixed") || (base.size() > 6 && base[base.size() - 6] >= '0' && base[base.size() - 6] <= '9' && !startsWith(base, "i") && !startsWith(base, "f")) || startsWith(base, "imports") || startsWith(base, "float_exprs") || startsWith(base, "float_memory"))
    return base.size() > 6 && base[base.size() - 6] >= '0' && base[base.size() - 6] <= '9' ? "multi memory" : "core";
  return "core";
}

struct Job {
  std::string path;
  Tier tier = Tier::Both;
  SpecResult res;
  std::string state;  // what ended the process, if it was not its end
};

SpecResult runFile(const Job& job, SpecOptions options) {
  std::string text;
  options.tier = job.tier;
  if (!readFile(job.path, text)) {
    std::printf("FAIL %s: cannot be read\n", job.path.c_str());
    SpecResult res;
    res.failed = 1;
    return res;
  }
  return Script(job.path, text, options).run();
}

#ifdef _WIN32
void runJobs(std::vector<Job>& jobs, const SpecOptions& options) {
  for (Job& job : jobs)
    job.res = runFile(job, options);
}
#else
void runJobs(std::vector<Job>& jobs, const SpecOptions& options) {
  using Clock = std::chrono::steady_clock;
  struct Running {
    Job* job;
    pid_t pid;
    int fd;
    Clock::time_point since;
    bool isLate;
  };
  std::vector<Running> running;
  size_t next = 0;
  while (next < jobs.size() || !running.empty()) {
    while (next < jobs.size() && running.size() < options.jobs) {
      int fds[2];
      if (pipe(fds))
        return;
      std::fflush(nullptr);
      Job& job = jobs[next++];
      const pid_t pid = fork();
      if (!pid) {
        close(fds[0]);
        const rlimit none{0, 0};
        setrlimit(RLIMIT_CORE, &none);
        SpecResult res = runFile(job, options);
        res.first = codeCounts.first, res.quick = codeCounts.quick, res.optimized = codeCounts.optimized;
        std::fflush(nullptr);
        _exit(write(fds[1], &res, sizeof res) == (ssize_t)sizeof res ? 0 : 1);
      }
      close(fds[1]);
      if (pid < 0) {
        close(fds[0]);
        job.state = "no process";
        continue;
      }
      running.push_back({&job, pid, fds[0], Clock::now(), false});
    }
    std::vector<pollfd> fds;
    for (const Running& r : running)
      fds.push_back({r.fd, POLLIN, 0});
    poll(fds.data(), (nfds_t)fds.size(), 200);
    for (size_t i = running.size(); i-- > 0;) {
      Running& r = running[i];
      if (!r.isLate && std::chrono::duration<double>(Clock::now() - r.since).count() > options.seconds) {
        r.isLate = true;
        kill(r.pid, SIGKILL);
      }
      int status = 0;
      if (!fds[i].revents && !r.isLate)
        continue;
      const bool hasResult = !r.isLate && read(r.fd, &r.job->res, sizeof r.job->res) == (ssize_t)sizeof r.job->res;
      waitpid(r.pid, &status, 0);
      close(r.fd);
      if (r.isLate)
        r.job->state = "too slow";
      else if (!hasResult)
        r.job->state = WIFSIGNALED(status) ? std::string("crash: ") + strsignal(WTERMSIG(status)) : "ended early";
      running.erase(running.begin() + (ptrdiff_t)i);
    }
  }
}
#endif

}  // namespace

int runSpec(const std::vector<std::string>& paths, const SpecOptions& options, bool bothTiers) {
  namespace fs = std::filesystem;
  std::vector<std::string> files;
  for (const std::string& p : paths) {
    std::error_code ec;
    if (!fs::is_directory(p, ec)) {
      files.push_back(p);
      continue;
    }
    for (fs::recursive_directory_iterator it(p, ec), end; !ec && it != end; it.increment(ec))
      if (it->path().extension() == ".wast")
        files.push_back(it->path().generic_string());
  }
  std::sort(files.begin(), files.end());
  std::vector<Job> jobs;
  for (const std::string& f : files)
    for (const Tier tier : bothTiers ? std::vector<Tier>{Tier::First, Tier::Quick, Tier::Optimized} : std::vector<Tier>{options.tier})
      jobs.push_back({f, tier, {}, {}});
  runJobs(jobs, options);

  struct Group {
    std::string name;
    uint32_t files = 0, clean = 0;
    SpecResult sum;
    uint32_t ended = 0;
  };
  std::vector<Group> groups;
  const auto group = [&](const std::string& name) -> Group& {
    for (Group& g : groups)
      if (g.name == name)
        return g;
    groups.push_back({name, 0, 0, {}, 0});
    return groups.back();
  };
  Group all{"all", 0, 0, {}, 0};
  for (const Job& job : jobs) {
    const std::string base = job.path.substr(job.path.find_last_of('/') + 1);
    const bool ok = !job.res.failed && job.state.empty();
    if (!ok)
      std::printf("%s [%s]: %u passed, %u failed%s%s\n", job.path.c_str(), kTierNames[(size_t)job.tier], job.res.passed, job.res.failed, job.state.empty() ? "" : ", ", job.state.c_str());
    for (Group* g : {&group(groupOf(job.path, base)), &all}) {
      g->files++;
      g->clean += ok;
      g->sum.passed += job.res.passed;
      g->sum.failed += job.res.failed;
      g->sum.skipped += job.res.skipped;
      g->sum.first += job.res.first;
      g->sum.quick += job.res.quick;
      g->sum.optimized += job.res.optimized;
      g->ended += !job.state.empty();
    }
  }
  std::sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) { return a.name < b.name; });
  groups.push_back(all);
  std::printf("%-24s %7s %7s %8s %7s %7s %6s %17s\n", "", "files", "clean", "passed", "failed", "skipped", "ended", "functions: first, quick, optimized");
  for (const Group& g : groups)
    std::printf("%-24s %7u %7u %8u %7u %7u %6u %17u %6u %10u\n", g.name.c_str(), g.files, g.clean, g.sum.passed, g.sum.failed, g.sum.skipped, g.ended, g.sum.first, g.sum.quick, g.sum.optimized);
  return all.files && all.clean == all.files ? 0 : 1;
}

}  // namespace rivr_wasm
