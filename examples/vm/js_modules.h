// Module records of ECMA-262 16.2.1: parse, load, link and evaluate. Included by jsjit.h
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

struct JSModule {
  enum Status : u8 { New, Unlinked, Linked, Evaluating, EvaluatingAsync, Evaluated };
  static constexpr u64 kDone = ~0ull;
  u32 id = 0, scope = 0;
  Status status = New;
  bool waits = false;    // has await at its top level
  bool inCycle = false;  // imports itself, directly or through others
  bool failed = false;   // `error` is set
  bool dirty = true;     // holds values that a minor collection has not seen
  u32 gcSeen = 0;        // JSModuleTable::gcNo
  std::string url;
  std::shared_ptr<const std::string> src;
  std::unique_ptr<Parser> parser;  // until it is linked
  const Ast* prog = nullptr;

  std::vector<JSModuleRequest> requests;
  std::vector<JSModule*> loaded;  // for each of them
  std::vector<u32> loadIds;       // that are open
  struct Import {
    u32 req;
    bool ns;
    u32 pos;
    std::string name, local;
  };
  struct Indirect {
    u32 req;
    bool ns;
    u32 pos;
    std::string name;
  };
  std::vector<Import> imports;
  std::unordered_map<std::string, std::string> localExports;  // by exported name, the local one
  std::unordered_map<std::string, Indirect> indirectExports;
  std::vector<u32> starExports;  // requests

  std::vector<Compiler::ModuleName> names;  // its own ones, behind them those of the imports
  std::vector<Upval*> cells;                // for each of them
  std::unordered_map<std::string, u32> nameAt;
  size_t ownNames = 0;
  Upval* nsCell = nullptr;  // the namespace object
  JSVal body = JS_UNDEF, error = JS_UNDEF, top = JS_UNDEF;

  u32 dfsIndex = 0, dfsLow = 0;
  JSModule* cycleRoot = nullptr;
  u32 pendingAsync = 0;
  u64 asyncOrder = 0;  // 0: not asynchronous, kDone: no more
  std::vector<JSModule*> asyncParents;
};

struct JSModuleTable {
  u32 lastModule = 0, lastLoad = 0, lastGraph = 0, gcNo = 0;
  u64 lastAsync = 0;
  std::unordered_map<u32, std::unique_ptr<JSModule>> all;
  // import() and importModule(): all modules that `root` needs
  struct Graph {
    u32 id, scope;
    JSModule* root;
    JSVal promise;
    u32 pending = 1;
    bool busy = false, gone = false;
    std::unordered_set<JSModule*> seen;
    std::deque<JSModule*> todo;
  };
  std::unordered_map<u32, std::shared_ptr<Graph>> graphs;
  // A call of JSModuleHost::load() without an answer
  struct Load {
    u32 scope;
    JSModule* from = nullptr;  // null for import()
    u32 req = 0;
    std::vector<u32> graphs;
    JSVal promise = JS_UNDEF;
  };
  std::unordered_map<u32, Load> loads;
};

bool markModules(JSRuntime* rt, bool minor, bool scoped);
void dropModules(JSRuntime* rt);

struct ModuleLoader {
  JSRuntime& rt;
  JSModuleTable& t;
  using Graph = JSModuleTable::Graph;
  explicit ModuleLoader(JSRuntime* r) : rt(*r), t(table(r)) {}
  static JSModuleTable& table(JSRuntime* r) {
    if (!r->modules)
      r->modules = std::make_shared<JSModuleTable>();
    return *r->modules;
  }

  // Keeps the global object of a scope, and with it the modules, while the loader works on them
  struct KeepScope {
    JSRuntime& rt;
    JSVal obj;
    GcFrame gf;
    KeepScope(JSRuntime& r, u32 scope) : rt(r), obj(scope ? r.scriptScopeObj(scope) : JS_UNDEF), gf{r.gcTop, &obj, 1} { rt.gcTop = &gf; }
    ~KeepScope() { rt.gcTop = gf.prev; }
    KeepScope(const KeepScope&) = delete;
  };
  // Runs f; false and the exception in `err` if it throws. f must not own anything then
  template <class F>
  [[gnu::noinline]] bool tryTo(JSVal& err, F&& f) {
    ErrFrame ef;
    rt.pushErrFrame(ef);
    if (setjmp(ef.env) == 0) {
      f();
      rt.errTop = ef.prev;
      return true;
    }
    rt.errTop = ef.prev;
    err = rt.thrownVal;
    return false;
  }
  JSModule* find(u32 id) const {
    const auto it = t.all.find(id);
    return it == t.all.end() ? nullptr : it->second.get();
  }
  JSModule* add(std::string_view url, u32 scope) {
    auto m = std::make_unique<JSModule>();
    m->id = ++t.lastModule;
    m->url = url;
    m->scope = scope;
    JSModule* p = m.get();
    t.all.emplace(p->id, std::move(m));
    return p;
  }

  // --- parse
  JSVal syntaxError(const JSModule& m, u32 pos, const std::string& text);
  // What a module declares, imports and exports
  struct Analysis {
    ModuleLoader& ld;
    JSModule& m;
    struct Decl {
      bool lexical, constant, import, function;
    };
    std::unordered_map<std::string, Decl> decls;
    std::vector<std::string> order;
    struct Export {
      std::string name, local;
      u32 pos;
    };
    std::vector<Export> exports;
    JSVal error = JS_UNDEF;

    void fail(u32 pos, const std::string& text) {
      if (error == JS_UNDEF)
        error = ld.syntaxError(m, pos, text);
    }
    void declare(const std::string& name, bool lexical, bool constant, u32 pos, bool import = false, bool function = false) {
      if (Compiler::isStrictBadIdent(name))
        return fail(pos, "Unexpected eval or arguments in strict mode");
      const auto [it, isNew] = decls.emplace(name, Decl{lexical && !function, constant, import, function});
      if (isNew)
        order.push_back(name);
      else if (lexical || it->second.lexical || it->second.function)
        fail(pos, "Identifier '" + name + "' has already been declared");
    }
    void addExport(const std::string& name, const std::string& local, u32 pos) { exports.push_back({name, local, pos}); }
    u32 request(const Ast* n) {
      const ImportSource& from = m.parser->importSources[n];
      for (u32 i = 0; i < (u32)m.requests.size(); i++)
        if (m.requests[i].specifier == n->str && m.requests[i].attributes == from.attributes)
          return i;
      JSModuleRequest r{n->str, from.attributes, 0, 0};
      ld.rt.sourcePlace(m.src, from.pos, r.line, r.column);
      m.requests.push_back(std::move(r));
      return (u32)m.requests.size() - 1;
    }
    template <class F>
    static void eachName(const Ast* d, F&& f) {
      if (d->kind != AstKind::VarDecl)
        return f(d->str);
      for (const auto& v : d->vars())
        if (v.pat)
          Compiler::forEachPatName(v.pat, f);
        else
          f(v.name);
    }
    void statement(const Ast* s);
    void addIndirect(const std::string& name, JSModule::Indirect&& i) {
      if (const u32 pos = i.pos; m.localExports.count(name) || !m.indirectExports.emplace(name, std::move(i)).second)
        fail(pos, "Duplicate export of '" + name + "'");
    }
    void run();
  };
  static bool fromElsewhere(const Ast* s) { return s->num != 0; }

  JSModule* parse(std::string_view src, std::string_view url, JSVal globalObject);
  [[noreturn]] void fail(JSVal err) {
    rt.thrownVal = err;  // keeps the place where it was thrown
    rt.throwVal(err);
  }
  JSModule* data(std::string_view url, const std::vector<std::pair<std::string, JSVal>>& exports, JSVal globalObject);

  // --- load
  JSVal start(JSModule* m, JSVal promise) {
    auto g = std::make_shared<Graph>();
    g->id = ++t.lastGraph;
    g->scope = m->scope;
    g->root = m;
    g->promise = promise;
    g->todo.push_back(m);
    t.graphs.emplace(g->id, g);
    pump(g);
    return promise;
  }
  void pump(const std::shared_ptr<Graph>& g);
  void ask(u32 id, const JSModuleRequest& req, const std::string& referrer, u32 scope) {
    JSVal err = JS_UNDEF;
    const bool ok = tryTo(err, [&] {
      if (!rt.moduleHost.load)
        rt.throwTypeError("Failed to load module '" + req.specifier + "'");
      rt.moduleHost.load(&rt, id, req, referrer, scope ? rt.scriptScopeObj(scope) : JS_UNDEF, rt.moduleHost.data);
    });
    if (!ok)
      failed(id, err);
  }
  void finished(u32 id, JSModule* m);
  void failed(u32 id, JSVal error);
  JSVal native(JSNativeFn f, JSVal a, JSVal b = JS_UNDEF);
  static JSVal natReady(JSRuntime* rt, JSVal, const JSVal*, u32) {
    ModuleLoader(rt).ready((u32)asNum(rt->curNativeCl->upvals[0]->val));
    return JS_UNDEF;
  }
  void ready(u32 gid);
  static JSVal natImported(JSRuntime* rt, JSVal, const JSVal*, u32) {
    JSVal promise = rt->curNativeCl->upvals[0]->val;
    ModuleLoader ld(rt);
    if (JSModule* m = ld.find((u32)asNum(rt->curNativeCl->upvals[1]->val))) {
      GcFrame gf{rt->gcTop, &promise, 1};
      rt->gcTop = &gf;
      const JSVal ns = ld.namespaceOf(m);
      rt->resolvePromise(asPtr<JSObject>(promise), ns);
      rt->gcTop = gf.prev;
    }
    return JS_UNDEF;
  }
  static JSVal natNotImported(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
    rt->rejectPromise(asPtr<JSObject>(rt->curNativeCl->upvals[0]->val), n ? a[0] : JS_UNDEF);
    return JS_UNDEF;
  }

  // --- link
  struct Binding {
    JSModule* m = nullptr;  // null: none, or several if `ambiguous`
    std::string local;      // empty: the namespace object of m
    bool ambiguous = false;
  };
  Binding resolve(JSModule* m, std::string name);
  std::vector<std::string> exportedNames(JSModule* m);
  JSVal namespaceOf(JSModule* m) {
    if (!m->nsCell)
      makeNamespaces(m);
    return m->nsCell->val;
  }
  void makeNamespaces(JSModule* first);
  std::vector<JSModule*> unlinked(JSModule* root);
  bool link(JSModule* root, JSVal& err);
  void makeCells(JSModule* m);
  bool compile(JSModule* m, const std::vector<Binding>& bound, JSVal& err);
  void namespaceIfNeeded(const Binding& b) {
    if (b.local.empty())
      namespaceOf(b.m);
  }
  JSVal closure(JSModule* m, JSProto* p) {
    JSClosure* const cl = rt.newClosure(p, nullptr, (u32)p->upvalDescs.size());
    for (u32 i = 0; i < cl->nupvals; i++)
      cl->upvals[i] = m->cells[p->upvalDescs[i].idx];
    JSRuntime::wbClosure(cl);
    return fromPtr(TAG_FUNC, cl);
  }

  // --- evaluate
  JSObject* topPromise(JSModule* m) const { return m->top == JS_UNDEF ? nullptr : asPtr<JSObject>(m->top); }
  void setError(JSModule* m, JSVal err) {
    m->status = JSModule::Evaluated;
    m->failed = true;
    m->error = err;
    m->dirty = true;
    if (m->asyncOrder)
      m->asyncOrder = JSModule::kDone;
  }
  JSVal evaluate(JSModule* m);
  bool evaluateAll(JSModule* root, JSVal& err);
  bool run(JSModule* m, JSVal& err) {
    JSVal f = std::exchange(m->body, JS_UNDEF);
    if (f == JS_UNDEF)
      return true;
    GcFrame gf{rt.gcTop, &f, 1};
    rt.gcTop = &gf;
    const bool ok = tryTo(err, [&] { rt.runFunc(asPtr<JSClosure>(f), JS_UNDEF, nullptr, 0); });
    rt.gcTop = gf.prev;
    return ok;
  }
  void runAsync(JSModule* m);
  static JSVal natRan(JSRuntime* rt, JSVal, const JSVal*, u32) {
    ModuleLoader ld(rt);
    if (JSModule* m = ld.find((u32)asNum(rt->curNativeCl->upvals[0]->val)))
      ld.asyncDone(m);
    return JS_UNDEF;
  }
  static JSVal natThrew(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
    ModuleLoader ld(rt);
    if (JSModule* m = ld.find((u32)asNum(rt->curNativeCl->upvals[0]->val)))
      ld.asyncFailed(m, n ? a[0] : JS_UNDEF);
    return JS_UNDEF;
  }
  void done(JSModule* m) {
    m->asyncOrder = JSModule::kDone;
    m->status = JSModule::Evaluated;
    if (JSObject* p = topPromise(m))
      rt.resolvePromise(p, JS_UNDEF);
  }
  void asyncDone(JSModule* m);
  void asyncFailed(JSModule* first, JSVal error);

  // --- import()
  JSVal import(JSVal spec, JSVal options, const std::string& referrer);
  void readRequest(JSModuleRequest& req, JSVal* roots);
};

inline JSModule* JSRuntime::parseModule(std::string_view src, std::string_view url, JSVal globalObject) {
  return ModuleLoader(this).parse(src, url, globalObject);
}
inline JSModule* JSRuntime::newDataModule(std::string_view url, const std::vector<std::pair<std::string, JSVal>>& exports, JSVal globalObject) {
  return ModuleLoader(this).data(url, exports, globalObject);
}
inline void JSRuntime::finishModuleLoad(u32 loadId, JSModule* m) { ModuleLoader(this).finished(loadId, m); }
inline void JSRuntime::failModuleLoad(u32 loadId, JSVal error) { ModuleLoader(this).failed(loadId, error); }
inline JSVal JSRuntime::importModule(JSModule* m) {
  ModuleLoader ld(this);
  ModuleLoader::KeepScope keep(*this, m->scope);
  JSVal promise = fromPtr(TAG_OBJ, newPromise());
  GcFrame gf{gcTop, &promise, 1};
  gcTop = &gf;
  ld.start(m, promise);
  gcTop = gf.prev;
  return promise;
}
inline JSVal JSRuntime::moduleNamespace(JSModule* m) {
  if (m->status < JSModule::Linked)
    throwTypeError("The module is not linked");
  return ModuleLoader(this).namespaceOf(m);
}
inline const std::vector<JSModuleRequest>& JSRuntime::moduleRequests(const JSModule* m) const { return m->requests; }
inline const std::string& JSRuntime::moduleUrl(const JSModule* m) const { return m->url; }
