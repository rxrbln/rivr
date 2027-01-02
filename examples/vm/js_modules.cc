// rivr - modules, eval() and new Function() of JavaScript
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

// --- eval, new Function & CommonJS require ---

JSVal natEval(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  rt->hasEval = true;
  if (n == 0)
    return JS_UNDEF;
  JSVal code = evalText(rt, a[0]);
  if (!isTag(code, TAG_STR))
    return code;
  GcFrame gf{rt->gcTop, &code, 1};
  rt->gcTop = &gf;
  std::string_view src = strView(asPtr<JSString>(code));
  rt->checkEvalAllowed(src);
  const JSVal out = rt->evalInScope(src, true, rt->activeReferrerId(), rt->scopeOfCall(th), JSRuntime::CodeKind::Eval);
  rt->gcTop = gf.prev;
  return out;
}

JSVal makeDynFunc(JSRuntime* rt, const char* prefix, const JSVal* a, u32 n) {
  OnFrame<std::string> params(rt), body(rt);
  if (n > 0) {
    body = rt->toText(a[n - 1]);
    if (body.size() > (16u << 20))
      rt->throwRangeError("Invalid string length");
    for (u32 i = 0; i + 1 < n; i++) {
      if (i)
        params += ',';
      const OnFrame<std::string> p(rt, rt->toText(a[i]));
      if (params.size() + p.size() + body.size() > (16u << 20))
        rt->throwRangeError("Invalid string length");
      params += p;
    }
  }
  const auto textWith = [&](const std::string& inner) { return "(" + std::string(prefix) + " anonymous(" + params + "\n) {\n" + inner + "\n})"; };
  const OnFrame<std::string> src(rt, textWith(body));
  rt->checkEvalAllowed(src);
  // The parameters have to be complete on their own; then the body cannot be anything else either
  const bool plain = params.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_$, ") == std::string::npos;
  if (!plain)
    checkOneFunction(rt, OnFrame<std::string>(rt, textWith("")));
  return rt->evalInScope(src, true, rt->activeReferrerId(), rt->activeScope(), JSRuntime::CodeKind::Function);
}

JSVal natRequireResolve(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (!rt->enableNodeHostAPIs)
    rt->throwVal(rt->newErrorObj("Error", "Host module loading is disabled"));
  if (n == 0)
    rt->throwTypeError("require.resolve() expects a module path");
  std::string spec = rt->toString(a[0]);
  std::string_view mod = spec;
  if (mod.size() > 5 && mod.compare(0, 5, "node:") == 0)
    mod.remove_prefix(5);
  if (rt->getBuiltinModule(mod) != JS_UNDEF)
    return fromPtr(TAG_STR, rt->newString(spec));
  std::string p = rt->resolveModulePath(spec, rt->currentDir);
  if (p.empty())
    rt->throwVal(rt->newErrorObj("Error", "Cannot find module '" + spec + "'"));
  return fromPtr(TAG_STR, rt->newString(p));
}

[[gnu::noinline]] JSObject* newBuiltinObjH(JSRuntime* rt, JSObject* parent, bool isProto) {
  // Objects of another realm have the shape that theirs had in the first one
  if (rt->realmGlobals) {
    JSObject* o = rt->newObject(rt->builtinShapes[rt->nextBuiltinShape++], parent);
    o->proto = parent;
    if (isProto)
      o->flags |= OBJ_PROTO;
    return o;
  }
  Shape sh;
  sh.multiProto = true;
  sh.hasSlowSet = true;
  sh.slowSetClone = (u32)rt->shapes.size();
  rt->pushShapeMeta(0);
  JSObject* o = rt->newObject(rt->shapes.add(std::move(sh)), parent);
  if (!rt->lazyGlobalsReady)
    rt->builtinObjs.push_back(o);
  o->proto = parent;
  if (isProto)
    o->flags |= OBJ_PROTO;
  return o;
}

[[gnu::noinline]] void setBuiltinPropH(JSRuntime* rt, JSObject* o, u32 pid, JSVal val) {
  Shape& sh = rt->shapes[o->shapeId];
  u32 slot = sh.propSlot.find(pid);
  if (slot == SmallU32Map::EMPTY) {
    if (rt->realmGlobals)
      std::abort();  // the realms differ
    slot = sh.nslots++;
    rt->shapeNslots[o->shapeId] = sh.nslots;
    sh.propSlot.set(pid, slot);
    sh.propOrder.push_back(pid);
    rt->shapes.from[o->shapeId].parent = ShapeTable::FIXED;  // has more now than its parent and key tell
    if (pid == rt->propToJSON)
      sh.hasToJSON = true;
    if (!sh.hasIdxKey) {
      u32 tmpIdx = 0;
      if (rt->isArrayIndexPid(pid, tmpIdx))
        sh.hasIdxKey = true;
    }
    if (o->flags & OBJ_HAS_ACC)
      rt->recordOwnKey(o, pid);
    if (slot >= o->cap) {
      u32 ncap = std::max(o->cap * 2, slot + 1), acap = 0;
      bool pooled = false;
      JSVal* ns = rt->allocObjExtSlots(ncap, acap, pooled);
      memcpy(ns, o->slots, o->cap * sizeof(JSVal));
      std::fill(ns + o->cap, ns + acap, JS_UNDEF);
      rt->freeObjExtSlots(*o);
      o->slots = ns;
      o->cap = acap;
      o->flags = (o->flags & ~OBJ_POOLED_SLOTS) | OBJ_EXT_SLOTS | (pooled ? OBJ_POOLED_SLOTS : 0u);
      ObjSlabPool::markSlow(o);
    }
  }
  o->slots[slot] = val;
  if (isHeapVal(val))
    o->flags |= OBJ_HAS_HEAP;
  if (!isNum(val)) {
    if (slot < 64) {
      sh.nonNumMask |= (1ULL << slot);
      rt->shapeNonNum[o->shapeId] |= (1ULL << slot);
    } else if (slot < MAX_NUM_TRACK_SLOTS) {
      u32 wi = (slot - 64u) >> 6;
      if (sh.nonNumExt.size() <= wi)
        sh.nonNumExt.resize(wi + 1u, 0ULL);
      sh.nonNumExt[wi] |= (1ULL << (slot & 63u));
    }
  }
  if (val != JS_TRUE && val != JS_FALSE && slot < 64)
    sh.nonBoolMask |= (1ULL << slot);
}

[[gnu::noinline]] void addBuiltinMethodH(JSRuntime* rt, JSObject* o, const char* name, JSNativeFn fn, int8_t len) {
  u32 pid = rt->internProp(name);
  JSClosure* cl = rt->newClosure(nullptr, fn);
  cl->nativeName = name;
  cl->nativeLen = len;
  setBuiltinPropH(rt, o, pid, fromPtr(TAG_FUNC, cl));
  if (o == rt->objProto || o == rt->arrProto || o == rt->fnProto) {
    o->flags |= OBJ_HAS_META;
    ObjSlabPool::markSlow(o);
    rt->propMeta[o][pid] = PropMeta{true, false, true};
  }
}

[[gnu::noinline]] void addBuiltinMethodsH(JSRuntime* rt, JSObject* o, std::initializer_list<BuiltinMethodSpec> ms) {
  for (const auto& m : ms)
    addBuiltinMethodH(rt, o, m.name, m.fn, m.len);
}

[[gnu::noinline]] JSClosure* mkBuiltinCtorH(JSRuntime* rt, const char* name, JSNativeFn fn, JSObject* protoObj) {
  JSClosure* cl = rt->newClosure(nullptr, fn);
  cl->flags |= CL_CTOR;
  cl->nativeName = name;
  cl->props = newBuiltinObjH(rt, rt->fnProto, false);
  setBuiltinPropH(rt, cl->props, rt->propPrototype, fromPtr(TAG_OBJ, protoObj));
  cl->props->flags |= OBJ_HAS_META;
  ObjSlabPool::markSlow(cl->props);
  rt->propMeta[cl->props][rt->propPrototype] = PropMeta{false, false, false};
  // That of Iterator.prototype is an accessor, which the caller defines
  if (protoObj && protoObj != rt->iterProto && (!rt->objHasOwn(protoObj, rt->propConstructor) || (rt->realmGlobals && rt->getObjProp(protoObj, rt->propConstructor) == JS_UNDEF))) {
    setBuiltinPropH(rt, protoObj, rt->propConstructor, fromPtr(TAG_FUNC, cl));
    protoObj->flags |= OBJ_HAS_META;
    ObjSlabPool::markSlow(protoObj);
    rt->propMeta[protoObj][rt->propConstructor] = PropMeta{true, false, true};
  }
  rt->setBuiltinGlobal(name, fromPtr(TAG_FUNC, cl));
  return cl;
}

[[gnu::noinline]] JSClosure* mkHiddenCtorH(JSRuntime* rt, const char* name, JSNativeFn fn, JSObject* protoObj) {
  JSClosure* cl = rt->newClosure(nullptr, fn);
  cl->flags |= CL_CTOR;
  cl->props = newBuiltinObjH(rt, rt->fnProto, false);
  setBuiltinPropH(rt, cl->props, rt->propPrototype, fromPtr(TAG_OBJ, protoObj));
  setBuiltinPropH(rt, cl->props, rt->propName, fromPtr(TAG_STR, rt->newString(name, !rt->curRealm)));
  cl->props->flags |= OBJ_HAS_META;
  ObjSlabPool::markSlow(cl->props);
  rt->propMeta[cl->props][rt->propPrototype] = PropMeta{false, false, false};
  rt->propMeta[cl->props][rt->propName] = PropMeta{false, false, true};
  setBuiltinPropH(rt, protoObj, rt->propConstructor, fromPtr(TAG_FUNC, cl));
  protoObj->flags |= OBJ_HAS_META;
  ObjSlabPool::markSlow(protoObj);
  rt->propMeta[protoObj][rt->propConstructor] = PropMeta{true, false, true};
  return cl;
}

[[gnu::noinline]] JSVal newBuiltinAccFn(JSRuntime* rt, u32 pid, JSNativeFn fn, bool isSet) {
  std::string name = rt->propKeyText(pid);
  if (rt->propIsSym[pid] == 1)
    name = "[" + name.substr(7, name.size() - 8) + "]";
  JSClosure* cl = rt->newClosure(nullptr, fn);
  cl->nativeName = rt->builtinAccNames.emplace((isSet ? "set " : "get ") + name).first->c_str();
  cl->nativeLen = isSet;
  return fromPtr(TAG_FUNC, cl);
}

[[gnu::noinline]] void defineBuiltinAccH(JSRuntime* rt, JSObject* o, u32 pid, JSNativeFn fn, bool isSet) {
  rt->defineAccessor(o, pid, newBuiltinAccFn(rt, pid, fn, isSet), isSet);
}

[[gnu::noinline]] void defBuiltinAccH(JSRuntime* rt, JSObject* o, const char* name, JSNativeFn fn, bool isSet) {
  u32 pid = rt->internProp(name);
  rt->recordOwnKey(o, pid);
  o->flags |= OBJ_HAS_ACC;
  ObjSlabPool::markSlow(o);
  if (pid >= rt->pidHasAccessor.size())
    rt->pidHasAccessor.resize(pid + 1, 0);
  rt->pidHasAccessor[pid] = 1;
  rt->invalidateMegaSetTrans();
  Accessor& acc = rt->accessors[o][pid];
  JSVal fv = newBuiltinAccFn(rt, pid, fn, isSet);
  if (isSet)
    acc.setter = fv;
  else
    acc.getter = fv;
}

[[gnu::noinline]] void addBuiltinAccsH(JSRuntime* rt, JSObject* o, std::initializer_list<BuiltinAccSpec> as) {
  for (const auto& a : as) {
    if (a.get)
      defBuiltinAccH(rt, o, a.name, a.get, false);
    if (a.set)
      defBuiltinAccH(rt, o, a.name, a.set, true);
  }
}

// What an object of ECMA-262 has is not enumerable; `fixed`: its numbers and symbols are constants, too
[[gnu::noinline, gnu::cold]] void hideBuiltinPropsH(JSRuntime* rt, JSObject* o, bool fixed) {
  if (!o)
    return;
  o->flags |= OBJ_HAS_META;
  ObjSlabPool::markSlow(o);
  auto& meta = rt->propMeta[o];
  for (u32 pid : rt->objOwnKeys(o)) {
    const JSVal v = rt->getObjProp(o, pid);
    const bool constant = fixed && (isNum(v) || isSym(v));
    meta.emplace(pid, PropMeta{!constant && pid != rt->propSymToStringTag, false, !constant});
  }
  if (auto it = rt->accessors.find(o); it != rt->accessors.end())
    for (const auto& kv : it->second)
      meta.emplace(kv.first, PropMeta{true, false, true});
}

// A prototype and the constructor that it names
[[gnu::noinline, gnu::cold]] void hideBuiltinClassH(JSRuntime* rt, JSObject* proto, bool fixed) {
  hideBuiltinPropsH(rt, proto, fixed);
  if (const JSVal c = proto ? rt->getObjProp(proto, rt->propConstructor) : JS_UNDEF; isTag(c, TAG_FUNC) && asPtr<JSClosure>(c)->props)
    hideBuiltinPropsH(rt, asPtr<JSClosure>(c)->props, fixed);
}

JSVal natExportStar(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2 || !isTag(a[0], TAG_OBJ) || !isTag(a[1], TAG_OBJ))
    return JS_UNDEF;
  JSVal roots[2] = {a[0], a[1]};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  JSObject* dst = asPtr<JSObject>(roots[0]);
  JSObject* src = asPtr<JSObject>(roots[1]);
  auto keys = rt->objOwnKeys(src);
  if (src->flags & OBJ_HAS_ACC) {
    auto ait = rt->accessors.find(src);
    if (ait != rt->accessors.end()) {
      for (const auto& kv : ait->second)
        if (std::find(keys.begin(), keys.end(), kv.first) == keys.end())
          keys.push_back(kv.first);
    }
  }
  for (u32 pid : keys) {
    if (rt->propIsSym[pid] != 0 || pid == rt->propDefault || pid == rt->propEsModule)
      continue;
    if (!rt->isPropEnumerable(src, pid))
      continue;
    dst = asPtr<JSObject>(roots[0]);
    if (rt->objHasOwn(dst, pid))
      continue;
    if (rt->objHasOwnAcc(dst, pid))
      continue;
    JSClosure* gcl = rt->newClosure(nullptr, natExportStarGetter, 2);
    gcl->upvals[0] = rt->newUpval(roots[1]);
    gcl->upvals[1] = rt->newUpval(rt->propKeyToVal(pid));
    dst = asPtr<JSObject>(roots[0]);
    rt->defineAccessor(dst, pid, fromPtr(TAG_FUNC, gcl), false);
    rt->setObjSlowFlags(dst, OBJ_HAS_META);
    rt->propMeta[dst][pid] = PropMeta{true, true, true};
  }
  rt->gcTop = gf.prev;
  return JS_UNDEF;
}

// Marks what the modules hold: in a major collection those of a global object only once that object is marked.
// True if there was something new
bool markModules(JSRuntime* rt, bool minor, bool scoped) {
  JSModuleTable* t = rt->modules.get();
  if (!t)
    return false;
  if (!scoped)
    t->gcNo++;
  const auto wanted = [&](u32 scope) {
    if (minor || !scope)
      return !scoped;
    return scoped && rt->scriptScopes[scope].obj && rt->isValMarked(fromPtr(TAG_OBJ, rt->scriptScopes[scope].obj));
  };
  bool any = false;
  for (const auto& kv : t->all) {
    JSModule& m = *kv.second;
    if (m.gcSeen == t->gcNo || !wanted(m.scope) || (minor && !m.dirty))
      continue;
    m.gcSeen = t->gcNo;
    m.dirty = false;
    any = true;
    for (Upval* u : m.cells)
      if (u)
        rt->markVal(fromPtr(TAG_UPVAL, u));
    if (m.nsCell)
      rt->markVal(fromPtr(TAG_UPVAL, m.nsCell));
    for (JSVal v : {m.body, m.error, m.top})
      rt->markVal(v);
  }
  const auto promise = [&](u32 scope, JSVal p) {
    if (isHeapVal(p) && wanted(scope) && !rt->isValMarked(p)) {
      rt->markVal(p);
      any = true;
    }
  };
  for (const auto& kv : t->graphs)
    promise(kv.second->scope, kv.second->promise);
  for (const auto& kv : t->loads)
    promise(kv.second.scope, kv.second.promise);
  return any;
}

// Global objects are gone, and with them their modules
void dropModules(JSRuntime* rt) {
  JSModuleTable* t = rt->modules.get();
  if (!t)
    return;
  const auto dead = [&](u32 scope) { return scope && !rt->scriptScopes[scope].obj; };
  for (auto it = t->loads.begin(); it != t->loads.end();)
    it = dead(it->second.scope) ? t->loads.erase(it) : std::next(it);
  for (auto it = t->graphs.begin(); it != t->graphs.end();) {
    it->second->gone |= dead(it->second->scope);
    it = it->second->gone ? t->graphs.erase(it) : std::next(it);
  }
  for (auto it = t->all.begin(); it != t->all.end();)
    it = dead(it->second->scope) ? t->all.erase(it) : std::next(it);
}

JSVal ModuleLoader::syntaxError(const JSModule& m, u32 pos, const std::string& text) {
  JSVal e = rt.newErrorObj("SyntaxError", text);
  GcFrame gf{rt.gcTop, &e, 1};
  rt.gcTop = &gf;
  u32 line = 0, column = 0;
  rt.sourcePlace(m.src, pos, line, column);
  std::string stack = rt.toString(rt.getProp(e, rt.propStack));
  stack.insert(std::min(stack.size(), text.size() + 13), "\n    at " + m.url + ":" + std::to_string(line) + ":" + std::to_string(column));
  rt.setHiddenProp(asPtr<JSObject>(e), rt.propStack, fromPtr(TAG_STR, rt.newString(stack)));
  rt.gcTop = gf.prev;
  rt.thrownVal = rt.placedVal = e;
  rt.throwPlace = {nullptr, ~0u, m.url, line, column};
  return e;
}

void ModuleLoader::Analysis::statement(const Ast* s) {
  if (s->kind == AstKind::Import) {
    const u32 req = request(s);
    for (const ImportSpec& i : s->imports()) {
      declare(i.local, true, true, i.pos, true);
      m.imports.push_back({req, i.isNamespace, i.pos, i.imported, i.local});
    }
    return;
  }
  const Ast* d = s;
  if (s->kind == AstKind::Export) {
    if (ld.fromElsewhere(s)) {
      const u32 req = request(s);
      for (const ImportSpec& i : s->imports())
        addIndirect(i.imported, {req, false, i.pos, i.local});
      if (!s->imports().empty())
        return;
      if (!s->str2().empty())
        addIndirect(s->str2(), {req, true, s->pos, ""});
      else if (m.parser->importSources[s].star)
        m.starExports.push_back(req);
      return;
    }
    for (const ImportSpec& i : s->imports())
      addExport(i.imported, i.local, i.pos);
    if (!(d = s->a))
      return;
    if (s->flag) {
      const bool named = s->flag2 && !d->str.empty();
      addExport("default", named ? std::string(d->str) : "*default*", s->pos);
      if (!named)
        return declare("*default*", true, true, s->pos, false, s->flag2 && d->kind == AstKind::Func);
    } else {
      eachName(d, [&](const std::string& nm) { addExport(nm, nm, s->pos); });
    }
  }
  if (d->kind == AstKind::VarDecl ? d->op != T_VAR : d->kind == AstKind::Class || (d->kind == AstKind::Func && !d->str.empty())) {
    const bool constant = d->kind == AstKind::VarDecl && d->op != T_LET;
    eachName(d, [&](const std::string& nm) { declare(nm, true, constant, d->pos, false, d->kind == AstKind::Func); });
  }
}

void ModuleLoader::Analysis::run() {
  for (const Ast* s : m.prog->list)
    statement(s);
  std::vector<std::string> vars;
  Compiler::hoistVarDecls(m.prog, vars);
  for (const std::string& v : vars)
    declare(v, false, false, 0);
  for (const Export& e : exports) {
    const auto d = decls.find(e.local);
    if (d == decls.end()) {
      fail(e.pos, "Export '" + e.local + "' is not defined in module");
      continue;
    }
    if (d->second.import) {
      const auto i = std::find_if(m.imports.begin(), m.imports.end(), [&](const auto& x) { return x.local == e.local; });
      if (i != m.imports.end() && !i->ns) {
        addIndirect(e.name, {i->req, false, i->pos, i->name});
        continue;
      }
    }
    if (m.indirectExports.count(e.name) || !m.localExports.emplace(e.name, e.local).second)
      fail(e.pos, "Duplicate export of '" + e.name + "'");
  }
  if (error != JS_UNDEF)
    return;
  // Names that only the body uses are locals of it
  std::unordered_set<std::string_view> shared, all;
  Compiler::collectRefs(m.prog, shared, false);
  Compiler::collectRefs(m.prog, all, true);
  for (const auto& e : m.localExports)
    shared.insert(e.second);
  const bool eval = Compiler::hasDirectEval(m.prog);
  const auto own = [&](const std::string& name, bool lexical, bool constant) {
    m.nameAt.emplace(name, (u32)m.names.size());
    Compiler::ModuleName n;
    n.name = name;
    n.lexical = lexical;
    n.isConst = constant;
    n.ready = !lexical;
    m.names.push_back(std::move(n));
  };
  own("<this>", false, true);
  if (eval || all.count("__import_meta"))
    own("__import_meta", false, true);
  for (const std::string& name : order)
    if (const Decl& d = decls.at(name); !d.import && (eval || shared.count(name)))
      own(name, d.lexical, d.constant);
  m.ownNames = m.names.size();
  m.waits = Compiler::hasTopLevelAwait(m.prog);
}

JSModule* ModuleLoader::parse(std::string_view src, std::string_view url, JSVal globalObject) {
  KeepScope keepGlobal(rt, 0);
  keepGlobal.obj = globalObject;
  const u32 scope = rt.scriptScopeFor(globalObject, JS_UNDEF);
  JSModule* m = add(url, scope);
  m->src = std::make_shared<const std::string>(src);
  const std::string prevFile = std::exchange(rt.currentParseFile, m->url);
  JSVal err = JS_UNDEF;
  const bool ok = tryTo(err, [&] {
    m->parser = std::make_unique<Parser>(std::string_view(*m->src), &rt, true);
    m->parser->sharedSrc = m->src;
    m->prog = m->parser->parseProgram();
  });
  if (ok) {
    Analysis a{*this, *m, {}, {}, {}};
    a.run();
    err = a.error;
  }
  rt.currentParseFile = prevFile;
  if (!ok || err != JS_UNDEF) {
    t.all.erase(m->id);
    GcFrame gf{rt.gcTop, &err, 1};
    rt.gcTop = &gf;
    fail(err);
  }
  m->loaded.resize(m->requests.size());
  m->loadIds.resize(m->requests.size());
  return m;
}

JSModule* ModuleLoader::data(std::string_view url, const std::vector<std::pair<std::string, JSVal>>& exports, JSVal globalObject) {
  KeepScope keepGlobal(rt, 0);
  keepGlobal.obj = globalObject;
  JSModule* m = add(url, rt.scriptScopeFor(globalObject, JS_UNDEF));
  std::vector<JSVal> vals;
  for (const auto& e : exports)
    vals.push_back(e.second);
  GcFrame gf{rt.gcTop, vals.data(), vals.size()};
  rt.gcTop = &gf;
  for (size_t i = 0; i < exports.size(); i++) {
    if (!m->localExports.emplace(exports[i].first, exports[i].first).second)
      continue;
    m->nameAt.emplace(exports[i].first, (u32)m->names.size());
    Compiler::ModuleName n;
    n.name = exports[i].first;
    n.fixed = true;
    m->names.push_back(std::move(n));
    m->cells.push_back(nullptr);
    m->cells.back() = rt.newUpval(vals[i]);
    m->dirty = true;
  }
  rt.gcTop = gf.prev;
  m->ownNames = m->names.size();
  m->status = JSModule::Linked;
  m->cycleRoot = m;
  return m;
}

void ModuleLoader::pump(const std::shared_ptr<Graph>& g) {
  if (g->busy || g->gone)
    return;
  KeepScope keep(rt, g->scope);
  g->busy = true;
  while (!g->todo.empty()) {
    JSModule* m = g->todo.front();
    g->todo.pop_front();
    if (m->status == JSModule::New && g->seen.insert(m).second) {
      g->pending += (u32)m->requests.size();
      if (!m->requests.empty() && rt.moduleHost.prepare)
        rt.moduleHost.prepare(&rt, m, rt.moduleHost.data);
      for (u32 i = 0; i < (u32)m->requests.size() && !g->gone; i++) {
        if (m->loaded[i]) {
          g->todo.push_back(m->loaded[i]);
        } else if (m->loadIds[i]) {
          t.loads.at(m->loadIds[i]).graphs.push_back(g->id);
        } else {
          const u32 id = m->loadIds[i] = ++t.lastLoad;
          JSModuleTable::Load l;
          l.scope = m->scope;
          l.from = m;
          l.req = i;
          l.graphs.push_back(g->id);
          t.loads.emplace(id, std::move(l));
          ask(id, m->requests[i], m->url, m->scope);
        }
      }
    }
    if (g->gone)
      return;
    g->pending--;
  }
  g->busy = false;
  if (g->pending)
    return;
  // Another graph can have linked and run it since
  for (JSModule* m : g->seen)
    if (m->status == JSModule::New)
      m->status = JSModule::Unlinked;
  // Linked and evaluated in a job of its own, as import() must not run the module
  JSVal roots[2] = {JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt.gcTop, roots, 2};
  rt.gcTop = &gf;
  JSObject* p = rt.newPromise();
  roots[0] = fromPtr(TAG_OBJ, p);
  roots[1] = native(natReady, fromNum(g->id));
  rt.resolvePromise(asPtr<JSObject>(roots[0]), JS_UNDEF);
  rt.promiseThen(asPtr<JSObject>(roots[0]), roots[1], JS_UNDEF);
  rt.gcTop = gf.prev;
}

void ModuleLoader::finished(u32 id, JSModule* m) {
  const auto it = t.loads.find(id);
  if (it == t.loads.end())
    return;
  if (!m || m->scope != it->second.scope)
    return failed(id, rt.newErrorObj("TypeError", "Failed to load module"));
  const JSModuleTable::Load l = std::move(it->second);
  t.loads.erase(it);
  KeepScope keep(rt, l.scope);
  if (!l.from) {
    JSVal promise = l.promise;
    GcFrame gf{rt.gcTop, &promise, 1};
    rt.gcTop = &gf;
    start(m, promise);
    rt.gcTop = gf.prev;
    return;
  }
  l.from->loaded[l.req] = m;
  l.from->loadIds[l.req] = 0;
  for (const u32 gid : l.graphs)
    if (const auto g = t.graphs.find(gid); g != t.graphs.end()) {
      const std::shared_ptr<Graph> graph = g->second;
      graph->todo.push_back(m);
      pump(graph);
    }
}

void ModuleLoader::failed(u32 id, JSVal error) {
  const auto it = t.loads.find(id);
  if (it == t.loads.end())
    return;
  const JSModuleTable::Load l = std::move(it->second);
  t.loads.erase(it);
  KeepScope keep(rt, l.scope);
  JSVal roots[2] = {error, l.promise};
  GcFrame gf{rt.gcTop, roots, 2};
  rt.gcTop = &gf;
  if (!l.from) {
    rt.rejectPromise(asPtr<JSObject>(l.promise), error);
  } else {
    l.from->loadIds[l.req] = 0;
    for (const u32 gid : l.graphs)
      if (const auto g = t.graphs.find(gid); g != t.graphs.end()) {
        const std::shared_ptr<Graph> graph = g->second;
        graph->gone = true;
        t.graphs.erase(g);
        rt.rejectPromise(asPtr<JSObject>(graph->promise), error);
      }
  }
  rt.gcTop = gf.prev;
}

JSVal ModuleLoader::native(JSNativeFn f, JSVal a, JSVal b) {
  JSVal roots[3] = {a, b, JS_UNDEF};
  GcFrame gf{rt.gcTop, roots, 3};
  rt.gcTop = &gf;
  JSClosure* cl = rt.newClosure(nullptr, f, 2);
  roots[2] = fromPtr(TAG_FUNC, cl);
  for (u32 i = 0; i < 2; i++) {
    Upval* u = rt.newUpval(roots[i]);
    cl->upvals[i] = u;
    JSRuntime::wbClosure(cl);
  }
  rt.gcTop = gf.prev;
  return roots[2];
}

void ModuleLoader::ready(u32 gid) {
  const auto it = t.graphs.find(gid);
  if (it == t.graphs.end())
    return;
  const std::shared_ptr<Graph> g = it->second;
  t.graphs.erase(it);
  KeepScope keep(rt, g->scope);
  JSVal roots[4] = {g->promise, JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt.gcTop, roots, 4};
  rt.gcTop = &gf;
  if (!link(g->root, roots[1])) {
    rt.rejectPromise(asPtr<JSObject>(roots[0]), roots[1]);
  } else {
    roots[1] = evaluate(g->root);
    roots[2] = native(natImported, roots[0], fromNum(g->root->id));
    roots[3] = native(natNotImported, roots[0]);
    rt.promiseThen(asPtr<JSObject>(roots[1]), roots[2], roots[3]);
  }
  rt.gcTop = gf.prev;
}

// ResolveExport(). `seen` are the pairs of module and name that were asked before
auto ModuleLoader::resolve(JSModule* m, std::string name) -> Binding {
  std::unordered_map<JSModule*, std::unordered_set<std::string>> seen;
  Binding found;
  std::vector<std::pair<JSModule*, std::string>> todo{{m, std::move(name)}};  // a stack: star exports in their order
  while (!todo.empty()) {
    auto [cur, nm] = std::move(todo.back());
    todo.pop_back();
    Binding b;
    for (;;) {
      if (!seen[cur].insert(nm).second) {
        cur = nullptr;  // a circle, or known from another star
        break;
      }
      if (const auto l = cur->localExports.find(nm); l != cur->localExports.end()) {
        b = {cur, l->second, false};
        break;
      }
      const auto i = cur->indirectExports.find(nm);
      if (i == cur->indirectExports.end())
        break;
      JSModule* const from = cur->loaded[i->second.req];
      if (i->second.ns) {
        b = {from, "", false};
        break;
      }
      nm = i->second.name;
      cur = from;
    }
    if (!cur)
      continue;
    if (b.m) {
      // An imported namespace object that is exported again is the one of its module
      if (!b.local.empty())
        for (const auto& i : b.m->imports)
          if (i.ns && i.local == b.local) {
            b = {b.m->loaded[i.req], "", false};
            break;
          }
      if (found.m && (found.m != b.m || found.local != b.local))
        return {nullptr, "", true};
      found = b;
      continue;
    }
    if (nm != "default")
      for (size_t k = cur->starExports.size(); k-- > 0;)
        todo.push_back({cur->loaded[cur->starExports[k]], nm});
  }
  return found;
}

std::vector<std::string> ModuleLoader::exportedNames(JSModule* m) {
  std::unordered_set<JSModule*> seen{m};
  std::unordered_set<std::string> names;
  std::vector<JSModule*> todo{m};
  while (!todo.empty()) {
    JSModule* const cur = todo.back();
    todo.pop_back();
    for (const auto& e : cur->localExports)
      if (cur == m || e.first != "default")
        names.insert(e.first);
    for (const auto& e : cur->indirectExports)
      if (cur == m || e.first != "default")
        names.insert(e.first);
    for (const u32 r : cur->starExports)
      if (JSModule* from = cur->loaded[r]; seen.insert(from).second)
        todo.push_back(from);
  }
  std::vector<std::string> out(names.begin(), names.end());
  std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return utf16Compare(a, b) < 0; });
  return out;
}

// Also of those that it has as members
void ModuleLoader::makeNamespaces(JSModule* first) {
  std::vector<JSModule*> todo;
  const auto cellOf = [&](JSModule* m) {
    if (m->nsCell)
      return m->nsCell;
    JSVal roots[2] = {JS_UNDEF, JS_UNDEF};
    GcFrame gf{rt.gcTop, roots, 2};
    rt.gcTop = &gf;
    JSObject* target = rt.newObject(0, nullptr);
    target->proto = nullptr;
    roots[0] = fromPtr(TAG_OBJ, target);
    JSObject* p = rt.newObject(rt.proxyShapeId, nullptr);
    p->flags |= OBJ_PROXY;
    roots[1] = fromPtr(TAG_OBJ, p);
    attachNative<JSProxy, NK_PROXY>(p, JSProxy{roots[0], roots[0], false, false})->ns = std::make_shared<JSModuleNs>();
    m->nsCell = rt.newUpval(roots[1]);
    m->dirty = true;
    rt.gcTop = gf.prev;
    todo.push_back(m);
    return m->nsCell;
  };
  cellOf(first);
  while (!todo.empty()) {
    JSModule* const m = todo.back();
    todo.pop_back();
    JSObject* const o = asPtr<JSObject>(m->nsCell->val);
    JSModuleNs& ns = *static_cast<JSProxy*>(o->nativeData)->ns;
    for (const std::string& name : exportedNames(m)) {
      const Binding b = resolve(m, name);
      if (!b.m)
        continue;
      Upval* const cell = b.local.empty() ? cellOf(b.m) : b.m->cells[b.m->nameAt.at(b.local)];
      const u32 pid = rt.internProp(name);
      ns.at.emplace(pid, (u32)ns.members.size());
      ns.members.push_back({pid, cell});
      JSRuntime::wbObj(o);
    }
  }
}

// The modules below `root` that are not linked, each behind those that it needs; sets inCycle
std::vector<JSModule*> ModuleLoader::unlinked(JSModule* root) {
  std::vector<JSModule*> out, stack;
  std::vector<std::pair<JSModule*, size_t>> path;
  std::unordered_map<JSModule*, std::pair<u32, u32>> at;  // index, lowest index reached
  std::unordered_set<JSModule*> onStack;
  const auto enter = [&](JSModule* m) {
    const u32 i = (u32)at.size();
    at[m] = {i, i};
    stack.push_back(m);
    onStack.insert(m);
    path.push_back({m, 0});
  };
  if (root->status == JSModule::Unlinked)
    enter(root);
  while (!path.empty()) {
    JSModule* const m = path.back().first;
    if (path.back().second < m->loaded.size()) {
      JSModule* const r = m->loaded[path.back().second++];
      if (r->status != JSModule::Unlinked)
        continue;
      if (r == m)
        m->inCycle = true;
      if (!at.count(r))
        enter(r);
      else if (onStack.count(r))
        at[m].second = std::min(at[m].second, at[r].first);
      continue;
    }
    path.pop_back();
    out.push_back(m);
    if (!path.empty())
      at[path.back().first].second = std::min(at[path.back().first].second, at[m].second);
    if (at[m].first != at[m].second)
      continue;
    const bool alone = stack.back() == m;
    for (bool more = true; more;) {
      more = stack.back() != m;
      stack.back()->inCycle |= !alone;
      onStack.erase(stack.back());
      stack.pop_back();
    }
  }
  return out;
}

bool ModuleLoader::link(JSModule* root, JSVal& err) {
  const std::vector<JSModule*> mods = unlinked(root);
  const auto missing = [&](JSModule* m, const Binding& b, u32 req, const std::string& name, u32 pos) {
    err = syntaxError(*m, pos, "The requested module '" + m->requests[req].specifier + (b.ambiguous ? "' contains conflicting star exports for name '" + name + "'" : "' does not provide an export named '" + name + "'"));
    return false;
  };
  std::vector<std::vector<Binding>> bound(mods.size());
  for (size_t k = 0; k < mods.size(); k++) {
    JSModule* const m = mods[k];
    if (m->failed) {
      err = m->error;
      return false;
    }
    for (const auto& e : m->indirectExports)
      if (!e.second.ns)
        if (const Binding b = resolve(m, e.first); !b.m)
          return missing(m, b, e.second.req, e.second.name, e.second.pos);
    for (const auto& i : m->imports) {
      bound[k].push_back(i.ns ? Binding{m->loaded[i.req], "", false} : resolve(m->loaded[i.req], i.name));
      if (!bound[k].back().m)
        return missing(m, bound[k].back(), i.req, i.name, i.pos);
    }
  }
  for (JSModule* m : mods)
    makeCells(m);
  for (size_t k = 0; k < mods.size(); k++)
    if (!compile(mods[k], bound[k], err))
      return false;
  return true;
}

void ModuleLoader::makeCells(JSModule* m) {
  if (!m->cells.empty())
    return;
  for (size_t i = 0; i < m->ownNames; i++) {
    Upval* const u = rt.newUpval(m->names[i].lexical ? JS_TDZ : JS_UNDEF);
    m->cells.push_back(u);
    m->dirty = true;
    if (m->names[i].name != "__import_meta")
      continue;
    JSObject* const meta = rt.newObject(0, nullptr);
    meta->proto = nullptr;
    u->val = fromPtr(TAG_OBJ, meta);
    JSRuntime::wbUpvalVal(u, u->val);
    JSVal err;
    if (rt.moduleHost.meta)
      tryTo(err, [&] { rt.moduleHost.meta(&rt, m, meta, rt.moduleHost.data); });
  }
}

bool ModuleLoader::compile(JSModule* m, const std::vector<Binding>& bound, JSVal& err) {
  for (size_t i = 0; i < bound.size(); i++) {
    const Binding& b = bound[i];
    Compiler::ModuleName n;
    n.name = m->imports[i].local;
    n.isImport = n.lexical = true;
    n.ready = b.local.empty() || !m->inCycle;
    u32 at = 0;
    if (!b.local.empty())
      at = b.m->nameAt.at(b.local);
    // Whether it changes is known once its module is compiled
    n.isConst = b.local.empty() || (b.m->status >= JSModule::Linked && b.m->names[at].fixed) ? 1 : 3;
    namespaceIfNeeded(b);
    m->cells.push_back(b.local.empty() ? b.m->nsCell : b.m->cells[at]);
    m->nameAt.emplace(n.name, (u32)m->names.size());
    m->names.push_back(std::move(n));
    m->dirty = true;
  }
  const std::string prevFile = std::exchange(rt.currentParseFile, m->url);
  const JSRuntime::RealmOf realm(&rt, m->scope);
  const u32 prevScope = std::exchange(rt.compileScope, m->scope), prevReferrer = std::exchange(rt.compileReferrer, ~0u);
  JSProto *init = nullptr, *body = nullptr;
  const bool ok = tryTo(err, [&] {
    OnFrame<Compiler> c(&rt, rt);
    c.compileModule(m->prog, m->names, init, body);
  });
  rt.currentParseFile = prevFile;
  rt.compileScope = prevScope;
  rt.compileReferrer = prevReferrer;
  m->prog = nullptr;
  m->parser.reset();
  if (!ok) {
    m->failed = true;
    m->error = err;
    m->dirty = true;
    return false;
  }
  m->body = closure(m, body);
  m->dirty = true;
  m->status = JSModule::Linked;
  return tryTo(err, [&] { rt.runFunc(asPtr<JSClosure>(closure(m, init)), JS_UNDEF, nullptr, 0); });
}

// The promise for the end of the evaluation
JSVal ModuleLoader::evaluate(JSModule* m) {
  if (m->status >= JSModule::EvaluatingAsync && m->cycleRoot)
    m = m->cycleRoot;
  if (m->top != JS_UNDEF)
    return m->top;
  m->top = fromPtr(TAG_OBJ, rt.newPromise());
  m->dirty = true;
  JSVal err = m->error;
  GcFrame gf{rt.gcTop, &err, 1};
  rt.gcTop = &gf;
  if (m->failed || !evaluateAll(m, err))
    rt.rejectPromise(topPromise(m), err);
  else if (m->status == JSModule::Evaluated)
    rt.resolvePromise(topPromise(m), JS_UNDEF);
  rt.gcTop = gf.prev;
  return m->top;
}

// InnerModuleEvaluation() with a stack of its own
bool ModuleLoader::evaluateAll(JSModule* root, JSVal& err) {
  std::vector<JSModule*> stack;
  std::vector<std::pair<JSModule*, size_t>> path;
  u32 index = 0;
  const auto enter = [&](JSModule* m) {
    m->status = JSModule::Evaluating;
    m->dfsIndex = m->dfsLow = index++;
    m->pendingAsync = 0;
    stack.push_back(m);
    path.push_back({m, 0});
  };
  // After r was evaluated, or is found to be
  const auto needs = [&](JSModule* m, JSModule* r) {
    if (r->status == JSModule::Evaluating) {
      m->dfsLow = std::min(m->dfsLow, r->dfsLow);
    } else {
      if (r->cycleRoot)
        r = r->cycleRoot;
      if (r->failed) {
        err = r->error;
        return false;
      }
    }
    if (r->asyncOrder && r->asyncOrder != JSModule::kDone) {
      m->pendingAsync++;
      r->asyncParents.push_back(m);
    }
    return true;
  };
  bool ok = true;
  if (root->status == JSModule::Linked)
    enter(root);
  while (ok && !path.empty()) {
    JSModule* const m = path.back().first;
    if (path.back().second < m->loaded.size()) {
      JSModule* const r = m->loaded[path.back().second++];
      if (r->status == JSModule::Linked)
        enter(r);
      else
        ok = needs(m, r);
      continue;
    }
    if (m->pendingAsync || m->waits) {
      m->asyncOrder = ++t.lastAsync;
      if (!m->pendingAsync)
        runAsync(m);
    } else if (!run(m, err)) {
      ok = false;
      break;
    }
    path.pop_back();
    if (m->dfsIndex == m->dfsLow)
      for (bool more = true; more;) {
        JSModule* const r = stack.back();
        stack.pop_back();
        more = r != m;
        r->status = r->asyncOrder && r->asyncOrder != JSModule::kDone ? JSModule::EvaluatingAsync : JSModule::Evaluated;
        r->cycleRoot = m;
      }
    if (!path.empty())
      ok = needs(path.back().first, m);
  }
  if (!ok)
    for (JSModule* m : stack)
      setError(m, err);
  return ok;
}

void ModuleLoader::runAsync(JSModule* m) {
  JSVal roots[3] = {std::exchange(m->body, JS_UNDEF), JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt.gcTop, roots, 3};
  rt.gcTop = &gf;
  JSVal err = JS_UNDEF;
  if (!tryTo(err, [&] { roots[0] = rt.runFunc(asPtr<JSClosure>(roots[0]), JS_UNDEF, nullptr, 0); })) {
    roots[1] = err;
    roots[0] = fromPtr(TAG_OBJ, rt.newPromise());
    rt.rejectPromise(asPtr<JSObject>(roots[0]), roots[1]);
  }
  roots[1] = native(natRan, fromNum(m->id));
  roots[2] = native(natThrew, fromNum(m->id));
  rt.promiseThen(asPtr<JSObject>(roots[0]), roots[1], roots[2]);
  rt.gcTop = gf.prev;
}

void ModuleLoader::asyncDone(JSModule* m) {
  if (m->status == JSModule::Evaluated)
    return;
  KeepScope keep(rt, m->scope);
  done(m);
  // Those that waited for it alone, and the ones above them that run at once
  std::vector<JSModule*> next, todo{m};
  while (!todo.empty()) {
    JSModule* const cur = todo.back();
    todo.pop_back();
    for (JSModule* p : cur->asyncParents)
      if (!(p->cycleRoot && p->cycleRoot->failed) && !p->failed && --p->pendingAsync == 0) {
        next.push_back(p);
        if (!p->waits)
          todo.push_back(p);
      }
  }
  std::sort(next.begin(), next.end(), [](const JSModule* a, const JSModule* b) { return a->asyncOrder < b->asyncOrder; });
  for (JSModule* p : next) {
    if (p->status == JSModule::Evaluated)
      continue;
    JSVal err = JS_UNDEF;
    if (p->waits)
      runAsync(p);
    else if (run(p, err))
      done(p);
    else
      asyncFailed(p, err);
  }
}

void ModuleLoader::asyncFailed(JSModule* first, JSVal error) {
  KeepScope keep(rt, first->scope);
  GcFrame gf{rt.gcTop, &error, 1};
  rt.gcTop = &gf;
  std::vector<JSModule*> todo{first};
  while (!todo.empty()) {
    JSModule* const m = todo.back();
    todo.pop_back();
    if (m->status == JSModule::Evaluated)
      continue;
    setError(m, error);
    if (JSObject* p = topPromise(m))
      rt.rejectPromise(p, error);
    for (size_t i = m->asyncParents.size(); i-- > 0;)
      todo.push_back(m->asyncParents[i]);
  }
  rt.gcTop = gf.prev;
}

JSVal ModuleLoader::import(JSVal spec, JSVal options, const std::string& referrer) {
  JSVal roots[5] = {spec, options, JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt.gcTop, roots, 5};
  rt.gcTop = &gf;
  roots[2] = fromPtr(TAG_OBJ, rt.newPromise());
  const auto req = std::make_unique<JSModuleRequest>();
  const bool ok = tryTo(roots[3], [&] { readRequest(*req, roots); });
  if (!ok) {
    rt.rejectPromise(asPtr<JSObject>(roots[2]), roots[3]);
  } else {
    const u32 id = ++t.lastLoad;
    JSModuleTable::Load l;
    l.scope = rt.curScope;
    l.promise = roots[2];
    t.loads.emplace(id, std::move(l));
    ask(id, *req, referrer, rt.curScope);
  }
  rt.gcTop = gf.prev;
  return roots[2];
}

void ModuleLoader::readRequest(JSModuleRequest& req, JSVal* roots) {
  req.specifier = rt.toText(roots[0]);
  if (roots[1] == JS_UNDEF)
    return;
  if (!isObjectLike(roots[1]))
    rt.throwTypeError("The second argument of import() must be an object");
  roots[3] = rt.getProp(roots[1], rt.internProp("with"));
  if (roots[3] == JS_UNDEF)
    return;
  if (!isObjectLike(roots[3]))
    rt.throwTypeError("The 'with' option must be an object");
  roots[4] = natObjectKeys(&rt, JS_UNDEF, &roots[3], 1);
  for (u32 i = 0; i < asPtr<JSArray>(roots[4])->len; i++) {
    const JSVal key = rt.arrGetAt(asPtr<JSArray>(roots[4]), i);
    const JSVal v = rt.getElem(roots[3], key);
    if (!isTag(v, TAG_STR))
      rt.throwTypeError("Import attribute value must be a string");
    req.attributes.push_back({std::string(strView(asPtr<JSString>(key))), std::string(strView(asPtr<JSString>(v)))});
  }
}
