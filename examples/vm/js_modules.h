// Module records of ECMA-262 16.2.1: parse, load, link and evaluate. Included by jsjit.cc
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

// Marks what the modules hold: in a major collection those of a global object only once that object is marked.
// True if there was something new
static bool markModules(JSRuntime* rt, bool minor, bool scoped) {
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
static void dropModules(JSRuntime* rt) {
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
  JSVal syntaxError(const JSModule& m, u32 pos, const std::string& text) {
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
    void statement(const Ast* s) {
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
          addExport("default", named ? d->str : "*default*", s->pos);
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
    void addIndirect(const std::string& name, JSModule::Indirect&& i) {
      if (const u32 pos = i.pos; m.localExports.count(name) || !m.indirectExports.emplace(name, std::move(i)).second)
        fail(pos, "Duplicate export of '" + name + "'");
    }
    void run() {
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
      if (m.scope)
        own(Compiler::kScriptGlobal, false, true);
      if (eval || all.count("__import_meta"))
        own("__import_meta", false, true);
      for (const std::string& name : order)
        if (const Decl& d = decls.at(name); !d.import && (eval || shared.count(name)))
          own(name, d.lexical, d.constant);
      m.ownNames = m.names.size();
      m.waits = Compiler::hasTopLevelAwait(m.prog);
    }
  };
  static bool fromElsewhere(const Ast* s) { return s->num != 0; }

  JSModule* parse(std::string_view src, std::string_view url, JSVal globalObject) {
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
  [[noreturn]] void fail(JSVal err) {
    rt.thrownVal = err;  // keeps the place where it was thrown
    rt.throwVal(err);
  }
  JSModule* data(std::string_view url, const std::vector<std::pair<std::string, JSVal>>& exports, JSVal globalObject) {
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
  void pump(const std::shared_ptr<Graph>& g) {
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
  void finished(u32 id, JSModule* m) {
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
  void failed(u32 id, JSVal error) {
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
  JSVal native(JSNativeFn f, JSVal a, JSVal b = JS_UNDEF) {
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
  static JSVal natReady(JSRuntime* rt, JSVal, const JSVal*, u32) {
    ModuleLoader(rt).ready((u32)asNum(rt->curNativeCl->upvals[0]->val));
    return JS_UNDEF;
  }
  void ready(u32 gid) {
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
  // ResolveExport(). `seen` are the pairs of module and name that were asked before
  Binding resolve(JSModule* m, std::string name) {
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
  std::vector<std::string> exportedNames(JSModule* m) {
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
  JSVal namespaceOf(JSModule* m) {
    if (!m->nsCell)
      makeNamespaces(m);
    return m->nsCell->val;
  }
  // Also of those that it has as members
  void makeNamespaces(JSModule* first) {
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
  std::vector<JSModule*> unlinked(JSModule* root) {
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
  bool link(JSModule* root, JSVal& err) {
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
  void makeCells(JSModule* m) {
    if (!m->cells.empty())
      return;
    for (size_t i = 0; i < m->ownNames; i++) {
      Upval* const u = rt.newUpval(m->names[i].lexical ? JS_TDZ : JS_UNDEF);
      m->cells.push_back(u);
      m->dirty = true;
      if (m->names[i].name == Compiler::kScriptGlobal) {
        u->val = rt.scriptScopeObj(m->scope);
        JSRuntime::wbUpvalVal(u, u->val);
      }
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
  bool compile(JSModule* m, const std::vector<Binding>& bound, JSVal& err) {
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
  // The promise for the end of the evaluation
  JSVal evaluate(JSModule* m) {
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
  bool evaluateAll(JSModule* root, JSVal& err) {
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
  void runAsync(JSModule* m) {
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
  void asyncDone(JSModule* m) {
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
  void asyncFailed(JSModule* first, JSVal error) {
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

  // --- import()
  JSVal import(JSVal spec, JSVal options, const std::string& referrer) {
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
  void readRequest(JSModuleRequest& req, JSVal* roots) {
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
};

JSModule* JSRuntime::parseModule(std::string_view src, std::string_view url, JSVal globalObject) {
  return ModuleLoader(this).parse(src, url, globalObject);
}
JSModule* JSRuntime::newDataModule(std::string_view url, const std::vector<std::pair<std::string, JSVal>>& exports, JSVal globalObject) {
  return ModuleLoader(this).data(url, exports, globalObject);
}
void JSRuntime::finishModuleLoad(u32 loadId, JSModule* m) { ModuleLoader(this).finished(loadId, m); }
void JSRuntime::failModuleLoad(u32 loadId, JSVal error) { ModuleLoader(this).failed(loadId, error); }
JSVal JSRuntime::importModule(JSModule* m) {
  ModuleLoader ld(this);
  ModuleLoader::KeepScope keep(*this, m->scope);
  JSVal promise = fromPtr(TAG_OBJ, newPromise());
  GcFrame gf{gcTop, &promise, 1};
  gcTop = &gf;
  ld.start(m, promise);
  gcTop = gf.prev;
  return promise;
}
JSVal JSRuntime::moduleNamespace(JSModule* m) {
  if (m->status < JSModule::Linked)
    throwTypeError("The module is not linked");
  return ModuleLoader(this).namespaceOf(m);
}
const std::vector<JSModuleRequest>& JSRuntime::moduleRequests(const JSModule* m) const { return m->requests; }
const std::string& JSRuntime::moduleUrl(const JSModule* m) const { return m->url; }
