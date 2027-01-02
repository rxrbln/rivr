// rivr - JavaScript values, objects, properties and collection of garbage
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

// --- NaN-boxed 64-bit JSVal, GC Slab Allocator & Hidden Classes (Shapes) ---

[[gnu::noinline]] u32 arrValFlags(JSVal v) {
  if (isInt32Val(v))
    return 0u;
  if (isNum(v))
    return ARR_HAS_NON_INT;
  return isHeapVal(v) ? (ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT) : (ARR_HAS_NON_NUM | ARR_HAS_NON_INT);
}

void JSDict::rehash(size_t ncap) {
  u32 nc = (u32)ncap, nm = nc - 1;
  Entry* nt = (Entry*)std::malloc(nc * sizeof(Entry));
  tableGrowth += nc > cap ? (nc - cap) * sizeof(Entry) : 0;
  for (u32 i = 0; i < nc; i++)
    nt[i] = Entry{EMPTY, 0, JS_UNDEF};
  u32 nused = 0;
  for (u32 i = 0; i < cap; i++) {
    const Entry& e = tbl[i];
    if (e.pid >= TOMB)
      continue;
    u32 p = hashPid(e.pid) & nm;
    while (nt[p].pid != EMPTY)
      p = (p + 1) & nm;
    nt[p] = e;
    nused++;
  }
  std::free(tbl);
  tbl = nt;
  cap = nc;
  mask = nm;
  used = nused;
  lastSlot = ~0u;
}

void JSDict::set(u32 pid, JSVal v) {
  if (lastSlot < cap && tbl[lastSlot].pid == pid) {
    tbl[lastSlot].val = v;
    return;
  }
  if ((used + 1) * 3 >= cap * 2)
    rehash(count * 3 >= cap ? (size_t)cap * 2 : (size_t)cap);
  u32 p = hashPid(pid) & mask, tomb = ~0u;
  for (;;) {
    u32 tp = tbl[p].pid;
    if (tp == pid) {
      tbl[p].val = v;
      lastSlot = p;
      return;
    }
    if (tp == EMPTY) {
      u32 dst = tomb != ~0u ? tomb : p;
      if (tomb == ~0u)
        used++;
      tbl[dst] = Entry{pid, nextOrder++, v};
      lastSlot = dst;
      count++;
      return;
    }
    if (tp == TOMB && tomb == ~0u)
      tomb = p;
    p = (p + 1) & mask;
  }
}

bool JSDict::erase(u32 pid) {
  u32 p = hashPid(pid) & mask;
  for (;;) {
    u32 tp = tbl[p].pid;
    if (tp == pid) {
      tbl[p].pid = TOMB;
      tbl[p].val = JS_UNDEF;
      if (lastSlot == p)
        lastSlot = ~0u;
      count--;
          return true;
    }
    if (tp == EMPTY)
      return false;
    p = (p + 1) & mask;
  }
}

std::vector<u32> JSDict::orderedKeys() const {
  std::vector<std::pair<u32, u32>> tmp;
  tmp.reserve(count);
  for (u32 i = 0; i < cap; i++)
    if (tbl[i].pid < TOMB)
      tmp.push_back({tbl[i].order, tbl[i].pid});
  std::sort(tmp.begin(), tmp.end());
  std::vector<u32> out;
  out.reserve(tmp.size());
  for (auto& kv : tmp)
    out.push_back(kv.second);
  return out;
}

char* jsStrCopyRope(const JSString* root, char* dst, const char* begin) {
  const JSString* smallStk[64];
  u32 sp = 0;
  std::vector<const JSString*> overflow;
  char* out = dst;
  if (!begin)
    begin = dst;
  const JSString* cur = root;
  auto pushNode = [&](const JSString* p) {
    if (sp < countof(smallStk))
      smallStk[sp++] = p;
    else
      overflow.push_back(p);
  };
  for (;;) {
    if (cur->flags & STR_ROPE) {
      if (cur->rope.tail)
        pushNode(cur->rope.tail);
      if (cur->rope.right)
        pushNode(cur->rope.right);
      if (cur->rope.left) {
        cur = cur->rope.left;
        continue;
      }
    } else if (cur->len) {
      out = jsStrPut(begin, out, cur->data, cur->len);
    }
    if (!overflow.empty()) {
      cur = overflow.back();
      overflow.pop_back();
    } else if (sp > 0) {
      cur = smallStk[--sp];
    } else {
      return out;
    }
  }
}

[[gnu::noinline]] void jsStrFlattenMalloc(JSString* s) {
  if (__builtin_expect(!(s->flags & STR_ROPE), 1))
    return;
  u32 len = s->len;
  bool isAsc = (s->flags & STR_ROPE_ASCII) != 0;
  if (len <= STR_INLINE_MAX) {
    char tmp[STR_INLINE_MAX + 1];
    jsStrCopyRope(s, tmp);
    static constexpr uint64_t kZero[3] = {0, 0, 0};
    std::memcpy(s->inlineBuf, kZero, sizeof(kZero));
    if (len)
      std::memcpy(s->inlineBuf, tmp, len);
    s->data = s->inlineBuf;
    s->flags = (s->flags & ~(STR_ROPE | STR_ROPE_ASCII)) | (isAsc ? STR_ASCII : 0u);
    return;
  }
  char* mem = (char*)std::malloc((size_t)len + 1);
  if (!mem)
    std::abort();
  jsStrCopyRope(s, mem);
  mem[len] = '\0';
  tableGrowth += len;
  if (StrSlabPool::isMarkedBit(s))
    oldTextGrowth += len;
  s->data = mem;
  s->flags = (s->flags & ~(STR_ROPE | STR_ROPE_ASCII)) | (isAsc ? STR_ASCII : 0u);
  StrSlabPool::markDirty(s);
}

// --- Bytecode ISA & Polymorphic Inline Caches ---

JSRuntime::LitPool::Slot& JSRuntime::LitPool::slotOf(std::string_view s, size_t hash) {
  size_t i = hash & (table.size() - 1);
  while (table[i].str && (table[i].hash != hash || std::string_view(table[i].str->data, table[i].str->len) != s))
    i = (i + 1) & (table.size() - 1);
  return table[i];
}
JSString* JSRuntime::internLitStr(std::string_view s, size_t hash) {
  if (s.size() > 64u)
    return newStringRaw(s.data(), (u32)s.size(), true);
  LitPool& pool = strLitPool;
  if (pool.count * 2 >= pool.table.size()) {
    std::vector<LitPool::Slot> old(std::max<size_t>(pool.table.size() * 2, 256));
    old.swap(pool.table);
    for (const LitPool::Slot& o : old)
      if (o.str) {
        size_t i = o.hash & (pool.table.size() - 1);
        while (pool.table[i].str)
          i = (i + 1) & (pool.table.size() - 1);
        pool.table[i] = o;
      }
  }
  if (JSString* const known = pool.slotOf(s, hash).str)
    return known;
  JSString* const st = newStringRaw(s.data(), (u32)s.size(), true);
  st->flags |= STR_LIT_ATOM;
  pool.slotOf(s, hash) = {st, hash};
  pool.count++;
  return st;
}

const AstName* NameTable::add(std::string_view s) {
  const size_t hash = std::hash<std::string_view>()(s);
  if (!table.empty())
    if (const u32 t = table[slotOf(s, hash)].id1)
      return &names[t - 1];
  if (names.size() * 2 >= table.size()) {
    table.assign(std::max<size_t>(table.size() * 2, 16), Slot{});
    for (const AstName& n : names) {
      size_t i = n.hash & (table.size() - 1);
      while (table[i].id1)
        i = (i + 1) & (table.size() - 1);
      table[i] = {n.id + 1, (u32)((u64)n.hash >> 32)};
    }
  }
  names.push_back({std::string(s), hash, (u32)names.size()});
  table[slotOf(s, hash)] = {(u32)names.size(), (u32)((u64)hash >> 32)};
  return &names.back();
}

void JSProto::shrinkVectors() {
  code.shrink_to_fit();
  nums.shrink_to_fit();
  vals.shrink_to_fit();
  objLits.shrink_to_fit();
  objLitShapes.shrink_to_fit();
  regexLits.shrink_to_fit();
  upvalDescs.shrink_to_fit();
  subProtos.shrink_to_fit();
  propICs.shrink_to_fit();
  elemICs.shrink_to_fit();
  callICs.shrink_to_fit();
  callees.shrink_to_fit();
  places.shrink_to_fit();
  loops.shrink_to_fit();
  splits.shrink_to_fit();
  switches.shrink_to_fit();
  evalSites.shrink_to_fit();
}

// Undoes a compilation that ended early, the captured variables stay
void JSProto::resetCode() {
  nlocals = 0;
  code.clear();
  nums.clear();
  vals.clear();
  objLits.clear();
  objLitShapes.clear();
  regexLits.clear();
  subProtos.clear();
  propICs.clear();
  elemICs.clear();
  callICs.clear();
  callees.clear();
  places.clear();
  calleeBuf.reset();
  loops.clear();
  splits.clear();
  switches.clear();
  evalSites.clear();
  mappedArgSlots.clear();
}

// Joins the places of the lowering with those of the inliner, and keeps the ones that calls have
void JitCode::packPlaces(const IRModule& M, Obj& o) {
  std::vector<u32> ids(lowered.size(), 0);  // by index in `lowered`: place + 1
  std::unordered_map<const JSProto*, u32> fromIdx;
  std::vector<CodePlace> out;
  std::map<std::tuple<const JSProto*, u32, u32>, u32> have;
  const auto add = [&](const CodePlace& p) {
    auto [it, ins] = have.emplace(std::make_tuple(p.proto, p.off, p.parent), (u32)out.size() + 1);
    if (ins)
      out.push_back(p);
    return it->second;
  };
  // The place of a Loc::line, inlined at `outer`
  const auto placeOf = [&](u32 line, u32 outer) {
    if (line <= NO_PLACE)
      return outer;
    std::vector<u32> chain;
    for (u32 i = line - 1; i; i = lowered[i - 1].parent)
      chain.push_back(i - 1);
    for (size_t k = chain.size(); k-- > 0;)
      outer = add(CodePlace{lowered[chain[k]].proto, lowered[chain[k]].off, outer});
    return outer;
  };
  std::vector<std::pair<u32, u32>> rows;
  const auto row = [&](u32 off, u32 id) {
    if (!rows.empty() && rows.back().first == off)
      rows.back().second = id;
    else if (!rows.empty() ? rows.back().second != id : id != 0)
      rows.push_back({off, id});
  };
  std::vector<std::pair<u32, u32>> lines;
  for (u32 i = 0; i < o.lines.n; i++)
    lines.push_back({o.lines[i].off, o.lines[i].line});
  std::sort(lines.begin(), lines.end());
  std::vector<u32> order;
  for (u32 i = 0; i < o.funcs.n; i++)
    if (o.funcs[i].emitted)
      order.push_back(i);
  std::sort(order.begin(), order.end(), [&](u32 a, u32 b) { return o.funcs[a].off < o.funcs[b].off; });
  for (const u32 fi : order) {
    const ObjFunc& f = o.funcs[fi];
    const auto& sites = M.funcs[fi]->sites;
    std::vector<std::pair<u32, u32>> starts;  // offset, line (+ 1) or site (+ 1, with the top bit)
    std::vector<u32> outer(sites.n + 1, ~0u);
    const auto outerOf = [&](u32 site) {
      std::vector<u32> todo;
      for (u32 s = site; s && outer[s] == ~0u; s = sites[s - 1].parent)
        todo.push_back(s);
      outer[0] = 0;
      for (size_t k = todo.size(); k-- > 0;)
        outer[todo[k]] = placeOf(sites[todo[k] - 1].call.line, outer[sites[todo[k] - 1].parent]);
      return outer[site];
    };
    u32 line = 0, site = 0;
    auto l = std::lower_bound(lines.begin(), lines.end(), std::make_pair(f.off, 0u));
    row(f.off, 0);
    for (u32 k = 0, in = 0; l != lines.end() || k < f.sites.n;) {
      const u32 siteAt = k < f.sites.n ? (in ? f.sites[k].end : f.sites[k].start) : ~0u;
      const u32 at = std::min(siteAt, l != lines.end() ? l->first : ~0u);
      if (at >= f.off + f.size)
        break;
      if (at == siteAt) {
        site = in ? 0 : f.sites[k].site;
        k += in;
        in ^= 1;
      } else
        line = (l++)->second;
      row(at, placeOf(line, outerOf(site)));
    }
  }
  u32 prevOff = 0;
  putVarint(packed, (u32)out.size());
  for (u32 i = 0; i < out.size(); i++) {
    auto [it, ins] = fromIdx.emplace(out[i].proto, (u32)from.size());
    if (ins)
      from.push_back(out[i].proto);
    putVarint(packed, it->second);
    putVarint(packed, zigzag((i32)(out[i].off - prevOff)));
    putVarint(packed, out[i].parent ? i + 1 - out[i].parent : 0);
    prevOff = out[i].off;
  }
  std::pair<u32, u32> last{0, 0};
  for (const auto& r : rows) {
    putVarint(packed, r.first - last.first);
    putVarint(packed, zigzag((i32)(r.second - last.second)));
    last = r;
  }
  packed.shrink_to_fit();
  std::vector<CodePlace>().swap(lowered);
  o.lines.reset();
}

const JitCode::Places& JitCode::placeTable() {
  if (!unpacked) {
    unpacked = std::make_unique<Places>();
    size_t at = 0;
    u32 n = packed.empty() ? 0 : getVarint(packed, at), off = 0;
    unpacked->places.reserve(n);
    for (u32 i = 0; i < n; i++) {
      const JSProto* p = from[getVarint(packed, at)];
      off += (u32)unzigzag(getVarint(packed, at));
      const u32 up = getVarint(packed, at);
      unpacked->places.push_back(CodePlace{p, off, up ? i + 1 - up : 0});
    }
    for (std::pair<u32, u32> r{0, 0}; at < packed.size();) {
      r.first += getVarint(packed, at);
      r.second += (u32)unzigzag(getVarint(packed, at));
      unpacked->rows.push_back(r);
    }
  }
  return *unpacked;
}

void JSArrayBuffer::addView(JSTypedArray* t) {
  if (!resizable) {
    manyViews |= view && view != t;
    view = t;
    return;
  }
  if (views.size() == views.capacity() && !views.empty()) {
    std::sort(views.begin(), views.end());
    views.erase(std::unique(views.begin(), views.end()), views.end());
    views.erase(std::remove_if(views.begin(), views.end(), [this](const JSTypedArray* v) { return !has(v); }), views.end());
    views.reserve(std::max<size_t>(8, views.size() * 2));
  }
  views.push_back(t);
}

void JSIntlLocale::rebuildStrings() {
  baseName = language;
  if (!script.empty()) {
    baseName.push_back('-');
    baseName += script;
  }
  if (!region.empty()) {
    baseName.push_back('-');
    baseName += region;
  }
  for (const auto& v : variants) {
    baseName.push_back('-');
    baseName += v;
  }
  tag = baseName;
  bool hasU = !uAttrs.empty() || !uKeys.empty();
  bool emittedU = false;
  auto emitU = [&]() {
    if (!hasU || emittedU)
      return;
    emittedU = true;
    tag += "-u";
    for (const auto& a : uAttrs) {
      tag.push_back('-');
      tag += a;
    }
    for (const auto& kv : uKeys) {
      tag.push_back('-');
      tag += kv.first;
      if (!kv.second.empty()) {
        tag.push_back('-');
        tag += kv.second;
      }
    }
  };
  for (const auto& ext : otherExts) {
    if (ext.first > 'u')
      emitU();
    tag.push_back('-');
    tag.push_back(ext.first);
    for (const auto& sub : ext.second) {
      tag.push_back('-');
      tag += sub;
    }
  }
  emitU();
  if (!privUse.empty()) {
    tag += "-x";
    for (const auto& sub : privUse) {
      tag.push_back('-');
      tag += sub;
    }
  }
}

void JSPromise::add(JobKind kind, JSObject* child, JSVal onFulfilled, JSVal onRejected, JSVal alsSnap) {
  if (hasFirst) {
    if (!more)
      more = std::make_unique<std::vector<Reaction>>();
    more->push_back({child, onFulfilled, onRejected, alsSnap, kind});
    return;
  }
  hasFirst = true;
  firstKind = kind;
  firstChild = child;
  firstFulfilled = onFulfilled;
  firstRejected = onRejected;
  firstAls = alsSnap;
}

// False without memory
bool GenLocals::growIn(SmallArrDataPool& pool, u32 m) {
  if (m <= cap)
    return true;
  u32 newCap = m;
  JSVal* q = m <= SmallArrDataPool::kMaxCap ? pool.alloc(m, newCap) : (JSVal*)std::malloc((size_t)m * sizeof(JSVal));
  if (!q)
    return false;
  std::copy(p, p + n, q);
  if (p != inl && cap > SmallArrDataPool::kMaxCap)
    std::free(p);
  giveBack(pool);
  p = q;
  cap = newCap;
  return true;
}

bool JSFinalizationReg::unregister(JSVal token) {
  auto it = lastOf.find(token);
  if (it == lastOf.end())
    return false;
  const size_t had = gone;
  for (size_t i = it->second; i != kNone; i = entries[i].before)
    if (entries[i].target != JS_UNDEF)
      drop(entries[i]);
  lastOf.erase(it);
  const bool removed = gone != had;
  compact();
  return removed;
}

void JSFinalizationReg::compact() {
  if (gone <= entries.size() / 2)
    return;
  std::vector<Entry> all = std::move(entries);
  entries.clear();
  lastOf.clear();
  gone = 0;
  for (Entry& e : all)
    if (e.target != JS_UNDEF) {
      e.before = kNone;
      add(e);
    }
}

// --- Modules (ECMA-262 16.2.1). The engine opens no file and no address: the host finds and fetches ---

[[gnu::noinline, gnu::cold]] void JSRuntime::noteConstObjMut(JSObject* o, u32 pid) {
  if (pid != UINT32_MAX) {
    markPropMutInFn(pid);
    bumpProtoEpochProp(pid);
  } else {
    bumpProtoEpochAll();
  }
  o->flags |= OBJ_CONST_TAINTED;
  noteObjShapeGuardMut(o);
  std::vector<JSProto*> victims;
  if (auto it = constObjDeps.find(o); it != constObjDeps.end()) {
    if (pid == UINT32_MAX) {
      for (const auto& e : it->second)
        addDepProto(victims, e.second);
      constObjDeps.erase(it);
      o->flags &= ~OBJ_CONST_FOLDED;
    } else {
      auto& vec = it->second;
      size_t w = 0;
      for (size_t i = 0; i < vec.size(); i++)
        if (vec[i].first == pid || vec[i].first == UINT32_MAX)
          addDepProto(victims, vec[i].second);
        else
          vec[w++] = vec[i];
      vec.resize(w);
      if (vec.empty()) {
        constObjDeps.erase(it);
        o->flags &= ~OBJ_CONST_FOLDED;
      }
    }
  } else {
    o->flags &= ~OBJ_CONST_FOLDED;
  }
  if (!victims.empty())
    invalidateProtos(victims);
}

[[gnu::noinline, gnu::cold]] void JSRuntime::invalidateSharedConstUv(JSProto* target) {
  target->sharedConstUvWatchedMask = 0;
  std::vector<JSProto*> victims;
  if (auto it = sharedConstUvDeps.find(target); it != sharedConstUvDeps.end()) {
    victims = std::move(it->second);
    sharedConstUvDeps.erase(it);
  }
  addDepProto(victims, target);
  invalidateProtos(victims);
}

[[gnu::noinline, gnu::cold]] void JSRuntime::invalidateSingleClosure(JSProto* target) {
  std::vector<JSProto*> victims;
  if (auto it = singleClosureDeps.find(target); it != singleClosureDeps.end()) {
    victims = std::move(it->second);
    singleClosureDeps.erase(it);
  }
  addDepProto(victims, target);
  invalidateProtos(victims);
}

[[gnu::noinline, gnu::cold]] void JSRuntime::invalidateGlobalWatched(u32 gid) {
  if (gid < globalWatched.size())
    globalWatched[gid] = 0;
  if (auto it = globalFoldDeps.find(gid); it != globalFoldDeps.end()) {
    auto victims = std::move(it->second);
    globalFoldDeps.erase(it);
    invalidateProtos(victims);
  }
}

[[gnu::noinline, gnu::cold]] void JSRuntime::noteGlobalDeleted(u32 gid) {
  if (gid >= globalDeleted.size())
    globalDeleted.resize(std::max<size_t>(globals.size(), (size_t)gid + 1), 0);
  globalDeleted[gid] = 1;
  if (gid < globalFolded.size())
    globalFolded[gid] = 0;
  if (gid < globalWatched.size())
    globalWatched[gid] = 0;
  std::vector<JSProto*> victims;
  if (auto it = globalFoldDeps.find(gid); it != globalFoldDeps.end()) {
    for (JSProto* p : it->second)
      addDepProto(victims, p);
    globalFoldDeps.erase(it);
  }
  if (!victims.empty())
    invalidateProtos(victims);
}

void JSRuntime::shutdownGcWorkers() {
  waitConcurrentSweep();
  if (gcWorkers.empty())
    return;
  {
    std::lock_guard<std::mutex> lk(gcMu);
    gcStop = true;
  }
  gcCv.notify_all();
  for (auto& t : gcWorkers)
    t.join();
  gcWorkers.clear();
}

// The function that an address lies in, or null
JSProto* JSRuntime::protoAt(uintptr_t a) {
  if (protosSeen == protos.size() && (protosByAddr.empty() || a < (uintptr_t)protosByAddr.front() || a >= (uintptr_t)(protosByAddr.back() + 1)))
    return nullptr;
  if (protosSeen != protos.size()) {
    const size_t mid = protosByAddr.size();
    for (; protosSeen < protos.size(); protosSeen++)
      if (protos[protosSeen])
        protosByAddr.push_back(protos[protosSeen].get());
    const auto less = std::less<JSProto*>();
    std::sort(protosByAddr.begin() + mid, protosByAddr.end(), less);
    std::inplace_merge(protosByAddr.begin(), protosByAddr.begin() + mid, protosByAddr.end(), less);
  }
  const auto it = std::upper_bound(protosByAddr.begin(), protosByAddr.end(), a, [](uintptr_t a, const JSProto* p) { return a < (uintptr_t)p; });
  return it != protosByAddr.begin() && a < (uintptr_t)(it[-1] + 1) ? it[-1] : nullptr;
}

// Moves `m` to `end`; with `marks` leaves one every kilobyte
void JSRuntime::SourceLines::walk(const std::string& s, Mark& m, u32 end, std::vector<Mark>* marks) {
  u32 next = m.off + 1024;
  for (; m.off < end; m.off++) {
    const u8 c = (u8)s[m.off];
    if ((c & 0xc0) == 0x80)
      continue;
    if (marks && m.off >= next) {
      marks->push_back(m);
      next = m.off + 1024;
    }
    const bool sep = c == 0xe2 && m.off + 2 < s.size() && (u8)s[m.off + 1] == 0x80 && ((u8)s[m.off + 2] | 1) == 0xa9;
    if (c == '\n' || (c == '\r' && !(m.off + 1 < s.size() && s[m.off + 1] == '\n')) || sep)
      m.line++, m.column = 1;
    else
      m.column += c >= 0xf0 ? 2 : 1;
  }
}

[[gnu::noinline, gnu::cold]] void JSRuntime::sourcePlace(const std::shared_ptr<const std::string>& src, u32 off, u32& line, u32& column) {
  auto it = sourceLines.find(src.get());
  if (it == sourceLines.end() || it->second.src.expired()) {
    for (auto i = sourceLines.begin(); i != sourceLines.end();)
      i = i->second.src.expired() ? sourceLines.erase(i) : std::next(i);
    it = sourceLines.emplace(src.get(), SourceLines{src, {SourceLines::Mark{}}}).first;
    SourceLines::Mark m;
    SourceLines::walk(*src, m, (u32)src->size(), &it->second.marks);
  }
  const auto& marks = it->second.marks;
  off = std::min(off, (u32)src->size());
  SourceLines::Mark m = *std::prev(std::upper_bound(marks.begin(), marks.end(), off, [](u32 o, const SourceLines::Mark& k) { return o < k.off; }));
  SourceLines::walk(*src, m, off);
  line = m.line;
  column = m.column;
}

void JSRuntime::FrameWalk::code(uintptr_t ip) {
  JitCode* const c = rt->codeOfAddress(ip);
  if (!c)
    return;
  compiled = true;
  const JitCode::Places& t = c->placeTable();
  const u32 off = (u32)(ip - (uintptr_t)c->img->base);
  auto r = std::upper_bound(t.rows.begin(), t.rows.end(), std::make_pair(off, ~0u));
  if (r != t.rows.begin())
    for (u32 i = std::prev(r)->second; i && out.size() < limit; i = t.places[i - 1].parent)
      add(t.places[i - 1].proto, t.places[i - 1].off);
}

// The innermost first. Functions of host scripts are no more to be seen by a page than native ones
[[gnu::noinline, gnu::cold]] auto JSRuntime::framesNow(size_t limit, bool withHost) -> std::vector<PlacedFrame> {
  FrameWalk w{this, limit, callStack.size(), withHost};
#ifdef JS_UNWIND
  if (!jitCodeAt.empty() && limit) {
    for (const auto& c : jitCodeAt)
      if (!c.second->frames && c.second->obj) {
        c.second->frames = std::make_unique<JitFrames>();
        c.second->frames->add(*c.second->img, *c.second->obj, *jitTarget);
      }
    _Unwind_Backtrace([](_Unwind_Context* ctx, void* arg) -> _Unwind_Reason_Code {
      FrameWalk& w = *static_cast<FrameWalk*>(arg);
      w.entriesTo(_Unwind_GetCFA(ctx));
      if (w.out.size() < w.limit)
        w.code(_Unwind_GetIP(ctx) - 1);
      return w.out.size() < w.limit && w.next ? _URC_NO_REASON : _URC_END_OF_STACK;
    },
                      &w);
  }
#endif
  w.entriesTo(UINTPTR_MAX);
  return std::move(w.out);
}

JSVal JSRuntime::getProtoVal(JSVal v) {
  if (isTag(v, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(v);
    if (o->flags & OBJ_PROXY)
      return proxyGetProtoOf(o);
    if (o->flags & OBJ_EXOTIC_PROTO) {
      auto it = exoticProtos.find(o);
      return it != exoticProtos.end() ? it->second : JS_NULL;
    }
    return o->proto ? fromPtr(TAG_OBJ, o->proto) : JS_NULL;
  }
  if (isTag(v, TAG_ARR))
    return arrProtoValFor(asPtr<JSArray>(v));
  if (isTag(v, TAG_TYPED))
    return taProtoValFor(asPtr<JSTypedArray>(v));
  if (isTag(v, TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(v);
    if (isTag(cl->superCtor, TAG_FUNC))
      return cl->superCtor;
    if (cl->props)
      return getProtoVal(fromPtr(TAG_OBJ, cl->props));
    return fromPtr(TAG_OBJ, funcProtoFor(cl));
  }
  if (isTag(v, TAG_STR))
    return fromPtr(TAG_OBJ, strProto);
  if (isNum(v))
    return fromPtr(TAG_OBJ, numProto);
  if (v == JS_TRUE || v == JS_FALSE)
    return fromPtr(TAG_OBJ, boolProto);
  if (isSym(v))
    return fromPtr(TAG_OBJ, symProto);
  if (isBigInt(v))
    return fromPtr(TAG_OBJ, bigIntProto);
  return JS_NULL;
}

// Lengthens an array with holes, what is behind the dense part goes to arrSparse
[[gnu::noinline, gnu::cold]] void JSRuntime::arrGrowSparse(JSArray* a, u32 len) {
  arrClearObjMono(a);
  if (a->flags & ARR_I32)
    arrUnpackI32(a);
  if (a->flags & ARR_RE_MATCH)
    materializeReMatchProps(a);
  if (u32 dEnd = std::min(len, a->cap); a->len < dEnd) {
    std::fill(a->data + a->len, a->data + dEnd, JS_HOLE);
    a->holeCount += dEnd - a->len;
  }
  a->flags |= ARR_SPARSE | ARR_BIG_SPARSE;
  ArraySlabPool::markDirty(a);
  a->len = len;
}

// An array of holes only
[[gnu::noinline, gnu::cold]] void JSRuntime::arrSetHoles(JSArray* a, u32 len) {
  a->flags &= ~ARR_OBJ_MONO;
  a->len = a->holeCount = 0;
  if ((a->flags & ARR_BIG_SPARSE) || len > kMaxDenseHoles) {
    arrSparse.erase(a);
    arrGrowSparse(a, len);
  } else if (len) {
    arrEnsure(a, len);
    std::fill(a->data, a->data + len, JS_HOLE);
    a->flags |= ARR_SPARSE;
    a->len = a->holeCount = len;
  }
}

// Puts ins holes in place of del elements at start and moves the elements behind them
[[gnu::noinline, gnu::cold]] void JSRuntime::arrSpliceSparse(JSArray* a, u32 start, u32 del, u32 ins) {
  arrGrowSparse(a, a->len);
  const int64_t cap = a->cap, tail = (int64_t)start + del, delta = (int64_t)ins - del, len = a->len + delta;
  const int64_t dEnd = std::min<int64_t>(a->len, cap), stay = std::min(dEnd, cap - delta);
  std::unordered_map<u32, JSVal>& far = arrSparse[a];
  std::unordered_map<u32, JSVal> moved;
  for (const auto& [k, v] : far)
    if (k < start || k >= tail)
      moved.emplace(k < start ? k : (u32)(k + delta), v);
  for (int64_t i = std::max(stay, tail); i < dEnd; i++)
    if (a->data[i] != JS_HOLE)
      moved.emplace((u32)(i + delta), a->data[i]);
  if (stay > tail)
    memmove(a->data + tail + delta, a->data + tail, (size_t)(stay - tail) * sizeof(JSVal));
  auto fillHoles = [&](int64_t from, int64_t to) {
    if (to = std::min({to, len, cap}); from < to)
      std::fill(a->data + from, a->data + to, JS_HOLE);
  };
  fillHoles(start, tail + delta);
  fillHoles(std::max(stay, tail) + delta, len);
  for (auto it = moved.begin(); it != moved.end();)
    if (it->first < cap) {
      a->data[it->first] = it->second;
      it = moved.erase(it);
    } else {
      ++it;
    }
  far = std::move(moved);
  a->len = (u32)len;
}

// The indices of all elements of an array in order
std::vector<u32> JSRuntime::arrOwnIdxs(JSArray* a) const {
  std::vector<u32> out = arrOddIdxs(a);
  const u32 dense = std::min(a->len, a->cap);
  if (!(a->flags & ARR_SPARSE))
    out.reserve(dense);
  for (u32 i = 0; i < dense; i++)
    if (!isArrHole(a, i))
      out.push_back(i);
  if (a->flags & ARR_BIG_SPARSE) {
    if (auto it = arrSparse.find(a); it != arrSparse.end())
      for (const auto& kv : it->second)
        if (kv.first < a->len)
          out.push_back(kv.first);
    std::sort(out.begin(), out.end());
  }
  return out;
}

[[gnu::noinline, gnu::cold]] bool JSRuntime::customArrProtoHasElem(JSArray* a) const {
  for (JSVal v = arrProtoValFor(a); v != JS_NULL;) {
    if (!isTag(v, TAG_OBJ))
      return true;
    const JSObject* o = asPtr<JSObject>(v);
    if (o == arrProto)
      return false;
    if ((o->flags & (OBJ_PROXY | OBJ_EXOTIC_PROTO | OBJ_DICT | OBJ_NATIVE)) || shapes[o->shapeId].hasIdxKey)
      return true;
    if (o->flags & OBJ_HAS_ACC)
      if (auto it = accessors.find(const_cast<JSObject*>(o)); it != accessors.end())
        for (const auto& kv : it->second)
          if (kv.first < propArrIdx.size() && propArrIdx[kv.first] != UINT32_MAX)
            return true;
    v = o->proto ? fromPtr(TAG_OBJ, o->proto) : JS_NULL;
  }
  return false;
}

// Later frames would find what an error left on the stack wherever they do not write all of their frame
[[gnu::noinline]] void JSRuntime::clearDeadStack() {
  constexpr size_t kBelow = 4096;  // also what throwVal() and the collector called
  const uintptr_t sp = vmFrameBottom();
  if (sp <= thrownFrom || !thrownFrom)
    return;
  const size_t n = sp - thrownFrom + kBelow;
  void* volatile dead = __builtin_alloca(n);
  memset(dead, 0, n);
  thrownFrom = 0;
}

void JSRuntime::markShapeObjSlotPoly(u32 sid, u32 slot) {
  if (slot >= 64u || sid >= shapes.size())
    return;
  u64 bit = 1ULL << slot;
  std::vector<u32> wl = {sid};
  std::vector<JSProto*> victims;
  while (!wl.empty()) {
    u32 cur = wl.back();
    wl.pop_back();
    Shape& sh = shapes[cur];
    if (!(sh.objSlotMonoMask & bit) && (slot >= sh.slotObjShape.size() || sh.slotObjShape[slot] == UINT32_MAX))
      continue;
    sh.objSlotMonoMask &= ~bit;
    if (slot < sh.slotObjShape.size())
      sh.slotObjShape[slot] = UINT32_MAX;
    if (sh.objSlotWatchedMask & bit) {
      if (auto it = shapeObjDeps.find(cur); it != shapeObjDeps.end()) {
        auto& vec = it->second;
        size_t w = 0;
        u64 remMask = 0;
        for (size_t i = 0; i < vec.size(); i++) {
          if (vec[i].first & bit) {
            addDepProto(victims, vec[i].second);
          } else {
            remMask |= vec[i].first;
            vec[w++] = vec[i];
          }
        }
        vec.resize(w);
        sh.objSlotWatchedMask = remMask;
        if (vec.empty())
          shapeObjDeps.erase(it);
      } else {
        sh.objSlotWatchedMask &= ~bit;
      }
      if (shapeObjDeps.empty())
        anyObjSlotWatched = false;
    }
    if (sh.slowSetClone != 0 && sh.slowSetClone != cur)
      wl.push_back(sh.slowSetClone);
    sh.trans.forEachVal([&](u32 nsid) { wl.push_back(nsid); });
  }
  if (__builtin_expect(!victims.empty(), 0)) {
    protoEpoch++;
    protoWatch.invalidate();
    invalidateProtos(victims);
  }
}

void JSRuntime::invalidateObjSlotTarget(u32 targetSid) {
  if (targetSid >= shapes.size() || !shapes[targetSid].objSlotTargetWatched)
    return;
  shapes[targetSid].objSlotTargetWatched = false;
  invalidateMegaSetTrans();
  auto it = objSlotTargetDeps.find(targetSid);
  if (it != objSlotTargetDeps.end()) {
    auto deps = std::move(it->second);
    objSlotTargetDeps.erase(it);
    for (auto [ownerSid, sl] : deps)
      markShapeObjSlotPoly(ownerSid, sl);
  }
  if (auto pit = objTargetProtoDeps.find(targetSid); pit != objTargetProtoDeps.end()) {
    auto victims = std::move(pit->second);
    objTargetProtoDeps.erase(pit);
    if (!victims.empty()) {
      protoEpoch++;
      protoWatch.invalidate();
      invalidateProtos(victims);
    }
  }
}

[[gnu::noinline]] JSVal* JSRuntime::globalSlotAddr(u32 idx) { return &globals[idx]; }

void JSRuntime::invalidateAllJit(const char*) {
  jitInvalidEpoch++;
  icRecompileCount = 0;
  tier3Compiles = 0;
  tier3TokensAt = 0.0;
  icRecompileTokensAt = 0.0;
  hasNoDeadlineJit = false;
  std::fill(propFolded.begin(), propFolded.end(), 0);
  std::fill(std::begin(protoPropBucketCnt), std::end(protoPropBucketCnt), (u16)0);
  protoPropDeps.clear();
  allProtoDeps.clear();
  arrProtoDeps.clear();
  customHasInstDeps.clear();
  noTaDeps.clear();
  anyProtoWatched = false;
  if (anyNumSlotWatched) {
    shapes.forEach([](Shape& sh) {
      sh.numSlotWatchedMask = 0;
      sh.numExtWatched = false;
    });
    shapeNumDeps.clear();
    shapeNumExtDeps.clear();
    anyNumSlotWatched = false;
  }
  if (anyBoolSlotWatched) {
    shapes.forEach([](Shape& sh) { sh.boolSlotWatchedMask = 0; });
    shapeBoolDeps.clear();
    anyBoolSlotWatched = false;
  }
  if (anyObjSlotWatched) {
    shapes.forEach([](Shape& sh) {
      sh.objSlotWatchedMask = 0;
      sh.objSlotTargetWatched = false;
    });
    shapeObjDeps.clear();
    objSlotTargetDeps.clear();
    objTargetProtoDeps.clear();
    anyObjSlotWatched = false;
  }
  shapeProtoDeps.clear();
  constObjDeps.clear();
  globalFoldDeps.clear();
  singleClosureDeps.clear();
  sharedConstUvDeps.clear();
  for (auto& p : protos) {
    if (!p)
      continue;
    p->sharedConstUvWatchedMask = 0;
    dropJitCode(p.get());
    p->jitNoProtoMut = false;
    p->jitNoShapeMut = false;
    p->jitTier3Tried = false;
    p->icRecompiles = 0;
    p->icMisses = 0;
    p->tier1Hits = 0;
    for (auto& pic : p->propICs)
      pic.icFlags = (pic.icFlags & ~3u) | (pic.mega ? 0u : 1u);
    for (auto& cic : p->callICs)
      cic.icFlags = (u8)((cic.icFlags & ~3u) | (cic.mega ? 0u : 1u));
  }
}

[[gnu::noinline, gnu::cold]] void JSRuntime::noteIcStaleHit(JSProto* owner) {
  if (__builtin_expect(jitCodeReady(), 0))
    installAsyncJit();
  if (!owner || !canJitTry(owner) || verifyIr || dumpIr)
    return;
  if (owner->suspends())
    return renewJitGen(owner);
  if (!owner->jitEntry) {
    if (owner->batchCallers.empty() || owner->icRecompiles >= 2 || isOwnAsyncJitFull())
      return;
    if (++owner->icMisses < (owner->hasLoops ? (protos.size() >= 480u ? 512u : 128u) : 512u))
      return;
    owner->icMisses = 0;
    if (!hasIcRecompileBudget())
      return;
    bool queued = false;
    for (size_t ci = 0, cn = owner->batchCallers.size(); ci < cn; ci++) {
      JSProto* caller = owner->batchCallers[ci];
      if (caller && caller != owner && caller->jitEntry && caller->jitTier >= 2 && !caller->asyncQueued &&
          caller->icRecompiles < 2 && caller->code.size() <= 1536u && !isOwnAsyncJitFull() && hasIcRecompileBudget()) {
        u8 reTier = std::max<u8>(2u, caller->jitTier);
        if (jitCompileBatch(caller, UINT32_MAX, true, reTier, true, true)) {
          caller->icRecompiles++;
          spendIcRecompileToken();
          queued = true;
        }
      }
    }
    if (queued) {
      owner->icRecompiles++;
      clearIcStale(owner);
    }
    return;
  }
  if (owner->jitTier < 2) {
    if (owner->asyncQueued || owner->code.size() > 1536u || isOwnAsyncJitFull())
      return;
    u16 t1IcThresh = owner->hasLoops ? 64u : (protos.size() >= 600u ? 1024u : 256u);
    if (++owner->icMisses < t1IcThresh)
      return;
    owner->icMisses = 0;
    if (jitCompileBatch(owner, UINT32_MAX, true, 2u, false, true))
      clearIcStale(owner);
    return;
  }
  if (owner->asyncQueued)
    return;
  if (owner->icRecompiles >= 2) {
    clearIcStale(owner);
    return;
  }
  if (owner->code.size() > 1536u) {
    owner->icRecompiles = 2;
    clearIcStale(owner);
    return;
  }
  if (isOwnAsyncJitFull())
    return;
  u16 thresh = owner->hasLoops ? (protos.size() >= 480u ? 512u : 128u) : (protos.size() >= 480u ? 4096u : 2048u);
  if (++owner->icMisses < thresh)
    return;
  owner->icMisses = 0;
  if (!hasIcRecompileBudget())
    return;
  bool anyStale = false;
  for (const CallIC& cic : owner->callICs)
    if (!cic.mega && (cic.icFlags & 2u))
      anyStale = true;
  for (const PropIC& pic : owner->propICs)
    if (pic.icFlags & 2u)
      anyStale = true;
  for (const ElemIC& eic : owner->elemICs)
    if (eic.seen() != eic.compiledFor)
      anyStale = true;
  if (!anyStale) {
    clearIcStale(owner);
    return;
  }
  u8 reTier = std::max<u8>(2u, owner->jitTier);
  if (!jitCompileBatch(owner, UINT32_MAX, true, reTier, true, true)) {
    if (!isOwnAsyncJitFull()) {
      owner->icRecompiles++;
      clearIcStale(owner);
    }
  } else {
    owner->icRecompiles++;
    spendIcRecompileToken();
  }
}

[[gnu::noinline, gnu::cold]] void JSRuntime::onMegaGetOwn(PropIC* ic, u32 sid, u32 slot) {
  if (ic->icFlags & 1) {
    recPropOwn(ic, sid, slot);
    if (ic->mega)
      ic->icFlags &= (u8)~1u;
  }
  if (ic->icFlags & 2)
    noteIcStaleHit(ic->owner);
}

[[gnu::noinline, gnu::cold]] void JSRuntime::onMegaGetProto(PropIC* ic, u32 sid, JSObject* proto, JSVal val) {
  if (ic->icFlags & 1) {
    recPropProto(ic, sid, proto, val);
    if (ic->mega)
      ic->icFlags &= (u8)~1u;
  }
  if (ic->icFlags & 2)
    noteIcStaleHit(ic->owner);
}

[[gnu::noinline, gnu::cold]] void JSRuntime::onCallIcTrack(CallIC* ic, JSVal callee) {
  if (ic->icFlags & 1) {
    if (!recCall(ic, callee))
      ic->icFlags &= (u8)~1u;
  }
  if (ic->icFlags & 2)
    noteIcStaleHit(ic->owner);
}

[[gnu::noinline, gnu::cold]] void JSRuntime::onMegaGetFuncOwn(PropIC* ic, u32 sid, u32 slot) {
  if (ic->icFlags & 1) {
    recPropFuncOwn(ic, sid, slot);
    if (ic->mega)
      ic->icFlags &= (u8)~1u;
  }
  if (ic->icFlags & 2)
    noteIcStaleHit(ic->owner);
}

void JSRuntime::indexJitPatchSites(JitImage& img) {
  patchIdx.index(img, [](Sym s) {
    const char* nm = S(s);
    return nm && nm[0] == 'j' && nm[1] == 's' && nm[2] == '_' && nm[3] == 'p' && (nm[4] == 'e' || nm[4] == 'f') && nm[5] == '_';
  });
}

void JSRuntime::patchJitCallers(JSProto* p, void* entryPtr, void* fastPtr) {
  if (entryPtr)
    patchIdx.patchSym(strtab.internf("js_pe_%u", p->id), entryPtr);
  if (fastPtr)
    patchIdx.patchSym(strtab.internf("js_pf_%u", p->id), fastPtr);
}

[[gnu::noinline, gnu::cold]] bool JSRuntime::jitPaceReady() {
  if (++jitAsked % jitPace)
    return false;
  asyncJit.flush();
  return asyncJit.hasReady.load(std::memory_order_relaxed);
}

[[gnu::noinline, gnu::cold]] void JSRuntime::installAsyncJit() {
  std::vector<std::unique_ptr<VmAsyncResult>> ready;
  if (!asyncJit.drainReady(ready))
    return;
  u64 curEp = jitEpoch();
  for (auto& res : ready) {
    if (!res)
      continue;
    const auto note = [&](const char* what) {
      if (stats && !res->exports.empty() && res->exports[0].target)
        fprintf(stderr, "  [jit] %-20s osr=%4d tier=%d %s\n", reinterpret_cast<JSProto*>(res->exports[0].target)->name.c_str(), (int)(u32)res->tag,
                res->tier, what);
    };
    if (res->epoch != curEp) {
      note("out of date with everything");
      asyncEpochDrops++;
      continue;
    }
    bool batchStale = res->failed || res->dropped;
    for (const auto& ex : res->exports) {
      if (!ex.target)
        continue;
      JSProto* p = reinterpret_cast<JSProto*>(ex.target);
      if (!ex.ptr || ex.protoEpoch != p->jitProtoEpoch) {
        batchStale = true;
        break;
      }
    }
    note(res->failed ? "failed" : res->dropped ? "made place" : batchStale ? "out of date" : "installed");
    if (batchStale) {
      u64 lastDec = 0;
      for (const auto& ex : res->exports) {
        if (!ex.target || ex.target == lastDec)
          continue;
        lastDec = ex.target;
        JSProto* p = reinterpret_cast<JSProto*>(ex.target);
        if (p->asyncQueued)
          p->asyncQueued--;
        if (ex.kind & 64u)
          p->jitGenTried = res->failed;
      }
      if (auto* c = static_cast<JitCode*>(res->user.get()))
        c->made.clear();  // it does not come any more
      // The loop may ask again, for code that failed nobody does
      if (!res->exports.empty()) {
        JSProto* const p = reinterpret_cast<JSProto*>(res->exports.back().target);
        if (p && p->osr && !res->failed && (res->exports.back().kind & 3u) == 2u)
          p->osr->osrTried.erase((u32)res->tag);
        if (JSProto* const root = reinterpret_cast<JSProto*>(res->exports[0].target); root && res->failed)
          root->jitTooLarge = true;
      }
      asyncEpochDrops++;
      continue;
    }
    if (auto* c = static_cast<JitCode*>(res->user.get()))
      placeJitCode(*c, res->img, res->obj);
    u64 lastDec = 0;
    for (size_t ei = 0; ei < res->exports.size(); ei++) {
      const auto& ex = res->exports[ei];
      if (!ex.target)
        continue;
      JSProto* p = reinterpret_cast<JSProto*>(ex.target);
      if (ex.target != lastDec) {
        lastDec = ex.target;
        if (p->asyncQueued)
          p->asyncQueued--;
      }
      u8 ek = ex.kind & 3u;
      bool forceInst = (ex.kind & 16u) != 0;
      if (ex.kind & 64u) {
        p->jitGen = (JitGenFn)ex.ptr;
        p->jitCanAlloc = (ex.kind & 32u) == 0;
        p->genEntries = static_cast<JitCode*>(res->user.get())->genLoops;
        clearIcStale(p);
      } else if (ek == 0) {
        if (!forceInst && res->tier < p->jitTier)
          continue;
        if (p->jitEntry && p->jitTier == 1 && res->tier >= 2)
          p->preserveBaseline(jitInvalidEpoch);
        p->jitEntry = (JitEntryFn)ex.ptr;
        p->jitTried = true;
        p->jitTier = (ex.kind & 128u) ? std::min<u8>(res->tier, 2u) : res->tier;
        p->deoptState.resetForTierUp();
        if (res->tier == 1 || (p->noSpecDeopt && !p->baselineEntry))
          p->preserveBaseline(jitInvalidEpoch);
        if (res->tier == 2 && p->jitTier2Ms == 0)
          p->jitTier2Ms = (u32)std::max(1.0, vmNowMs() - startTimeMs);
        if (res->tier >= 2)
          p->tier1Hits = 0;
        p->jitCanAlloc = (ex.kind & 32u) == 0;
        p->jitNoProtoMut = (ex.kind & 4u) != 0;
        p->jitNoShapeMut = (ex.kind & 8u) != 0;
        if (p->icGen == ex.icGen || res->tier < 2 || !p->hasLoops) {
          clearIcStale(p);
        } else {
          // ICs learned new shapes/targets while this async compile was in flight; re-mark them stale.
          u8 staleBit = (p->icRecompiles < 2u) ? 2u : 0u;
          for (PropIC& pic : p->propICs)
            pic.icFlags = (u8)((pic.icFlags & ~3u) | (pic.mega ? 0u : 1u) | (pic.count > 0 ? staleBit : 0u));
          for (CallIC& cic : p->callICs)
            cic.icFlags = (u8)((cic.mega ? 0u : 1u) | (!cic.mega && cic.count > 0 ? staleBit : 0u));
        }
        bool hasFastEx = (ei + 1 < res->exports.size() && res->exports[ei + 1].target == ex.target &&
                          (res->exports[ei + 1].kind & 3u) == 1u);
        void* ffb = nullptr;
        if (!hasFastEx) {
          p->jitFast = nullptr;
          p->jitFastFixed = false;
          ffb = reenterFixedFor(p->nparams);
        }
        p->updateJitFastKey();
        patchJitCallers(p, (void*)p->jitEntry, ffb);
      } else if (ek == 1) {
        if (!forceInst && res->tier < p->jitTier)
          continue;
        p->jitFast = ex.ptr;
        p->jitFastFixed = true;
        p->jitCanAlloc = (ex.kind & 32u) == 0;
        if (p->baselineEntry == p->jitEntry && p->deoptState.baselineEpoch == jitInvalidEpoch) {
          p->baselineFast = ex.ptr;
          p->baselineFastFixed = true;
        }
        p->updateJitFastKey();
        patchJitCallers(p, nullptr, ex.ptr);
      } else if (ek == 2) {
        p->ensureOsr().osrEntries[(u32)res->tag] = (JitOsrFn)ex.ptr;
      }
    }
    indexJitPatchSites(res->img);
    reconcileJitPatchSites(res->img);
    asyncBundles.push_back(std::move(res));
  }
}

JSRuntime::JitShare::~JitShare() {
  const double now = vmNowMs();
  const double took = now - from;
  rt->jitBusy = inner;
  if (inner)
    return;
  if (rt->jitShareAt > 0.0)
    rt->jitShareMs = std::min(50.0, rt->jitShareMs + (from - rt->jitShareAt) * 0.2);
  rt->jitShareAt = now;
  rt->jitShareMs = std::max(-10.0, rt->jitShareMs - took);
  if (rt->execDeadlineMs > 0.0)  // this is not the time of the script
    rt->execDeadlineMs += took;
}

[[gnu::noinline]] bool JSRuntime::jitShareLeft() {
  const double now = vmNowMs();
  jitShareMs = std::min(50.0, jitShareMs + (now - jitShareAt) * 0.2);
  jitShareAt = now;
  return jitShareMs > 0.0;
}

[[gnu::noinline, gnu::cold]] void JSRuntime::checkExecDeadlineSlow() {
  syncHostLengths();  // a loop can wait for it
  if (pastDeadline()) {
    execTimedOut = true;
    execTickCounter = UINT32_MAX;  // the next tick of compiled code looks again: a host function can have caught the error
    throwRangeError("Script execution timed out");
  }
}

[[gnu::noinline, gnu::cold]] JSRuntime::JSRuntime(bool enableNodeHost,
                                                bool autoInitBuiltins)
    : enableNodeHostAPIs(enableNodeHost), startTimeMs(vmNowMs()) {
  {
    std::lock_guard<std::mutex> lk(gJsAsyncRegMu);
    gJsAsyncRegRts.push_back(this);
  }
  takeReserves();
  vstack.resize(4096, JS_UNDEF);
  shapeNslots.reserve(256);
  shapeNonNum.reserve(256);
  gcMarkQ.reserve(4096);
  for (bool ok : {gcArrQ.reserve(kMinMarkList), gcClQ.reserve(kMinMarkList), gcUvQ.reserve(kMinMarkList), gcStrQ.reserve(kMinMarkList)})
    if (!ok)
      std::abort();
  propTbl.assign(2048, PropBucket{0, ~0u});
  propNames.reserve(1024);
  propJsonKeys.reserve(1024);
  propStrs.reserve(1024);
  cStackLimit = vmGetStackLimit();
  propIsSym.reserve(1024);
  propSymId.reserve(1024);
  propArrIdx.reserve(1024);
  shapes.add(Shape{});
  shapes[0].multiProto = true;
  pushShapeMeta(0);
  Shape psh;
  psh.multiProto = true;
  psh.hasSlowSet = true;
  psh.slowSetClone = 1;
  shapes.add(std::move(psh));
  pushShapeMeta(0);
  proxyShapeId = 1;
  Shape dsh;
  dsh.multiProto = true;
  dsh.hasSlowSet = true;
  dsh.slowSetClone = 2;
  shapes.add(std::move(dsh));
  pushShapeMeta(0);
  dictShapeId = 2;
  emptyStr = newStringRaw("", 0, true);
  for (u32 i = 0; i < 128; i++) {
    char c = (char)i;
    asciiStrs[i] = newStringRaw(&c, 1, true, true);
  }
  for (u32 i = 128; i < 256; i++) {
    char c[2] = {(char)(0xc0u | (i >> 6)), (char)(0x80u | (i & 0x3fu))};
    asciiStrs[i] = newStringRaw(c, 2, true, false);
  }
  hasNonAsciiStr = false;
  shortStrCache = std::make_unique<ShortStrCache>();
  megaGetCache = std::make_unique<MegaGetEntry[]>(MEGA_GET_MASK + 1u);
  std::fill(std::begin(protoPropEpoch), std::end(protoPropEpoch), 1ULL);
  std::fill(std::begin(shapeNumEpoch), std::end(shapeNumEpoch), 1ULL);
  std::fill(std::begin(numPropIds), std::end(numPropIds), ~0u);
  megaSetCache = std::make_unique<MegaSetEntry[]>(MEGA_SET_MASK + 1u);
  propLength = internProp("length");
  propByteLength = internProp("byteLength");
  propByteOffset = internProp("byteOffset");
  propBuffer = internProp("buffer");
  propPrototype = internProp("prototype");
  propConstructor = internProp("constructor");
  propProto = internProp("__proto__");
  propMessage = internProp("message");
  propName = internProp("name");
  propStack = internProp("stack");
  propCause = internProp("cause");
  propValue = internProp("value");
  propDone = internProp("done");
  propNext = internProp("next");
  propReturn = internProp("return");
  propThen = internProp("then");
  propDefault = internProp("default");
  propEsModule = internProp("__esModule");
  propGet = internProp("get");
  propWritable = internProp("writable");
  propEnumerable = internProp("enumerable");
  propConfigurable = internProp("configurable");
  propSet = internProp("set");
  propHas = internProp("has");
  propDeleteProperty = internProp("deleteProperty");
  propApply = internProp("apply");
  propConstruct = internProp("construct");
  propOwnKeys = internProp("ownKeys");
  propGetProtoOf = internProp("getPrototypeOf");
  propSetProtoOf = internProp("setPrototypeOf");
  propIsExtensible = internProp("isExtensible");
  propPreventExtensions = internProp("preventExtensions");
  propGetOwnPropDesc = internProp("getOwnPropertyDescriptor");
  propDefineProperty = internProp("defineProperty");
  propPush = internProp("push");
  propPop = internProp("pop");
  propForEach = internProp("forEach");
  propCharCodeAt = internProp("charCodeAt");
  propCharAt = internProp("charAt");
  propIndexOf = internProp("indexOf");
  propSlice = internProp("slice");
  propSubstring = internProp("substring");
  propReplace = internProp("replace");
  propLastIndex = internProp("lastIndex");
  propExec = internProp("exec");
  propTest = internProp("test");
  propIndex = internProp("index");
  propInput = internProp("input");
  propGroups = internProp("groups");
  propIndices = internProp("indices");
  propToJSON = internProp("toJSON");
  iterResultShapeId = transitionShape(transitionShape(0, propValue), propDone);
  markShapeNonNum(iterResultShapeId, 3ULL);
  markShapeNonBool(iterResultShapeId, 1ULL);
  shapes[iterResultShapeId].objSlotMonoMask = 0;
  for (const bool acc : {false, true}) {
    u32 sid = transitionShape(transitionShape(0, acc ? propGet : propValue), acc ? propSet : propWritable);
    sid = transitionShape(transitionShape(sid, propEnumerable), propConfigurable);
    markShapeNonNum(sid, 15ULL);
    markShapeNonBool(sid, acc ? 3ULL : 1ULL);
    shapes[sid].objSlotMonoMask = 0;
    (acc ? accDescShapeId : dataDescShapeId) = sid;
  }
  matchPropsShapeId = transitionShape(transitionShape(transitionShape(0, propIndex), propInput), propGroups);
  markShapeNonNum(matchPropsShapeId, 6ULL);
  markShapeNonBool(matchPropsShapeId, 7ULL);
  shapes[matchPropsShapeId].objSlotMonoMask = 0;
  if (autoInitBuiltins)
    initBuiltins();
}

JSRuntime::~JSRuntime() {
  shutdownAsyncJit();
  cancelAllAtomicWaiters();
  shutdownGcWorkers();
  {
    std::lock_guard<std::mutex> lk(gJsAsyncRegMu);
    gJsAsyncRegRts.erase(std::remove(gJsAsyncRegRts.begin(), gJsAsyncRegRts.end(), this), gJsAsyncRegRts.end());
  }
  safeCleanupTier1();
  ObjSlabPool::syncBump(objBumpStart, objBump);
  objPool.forEachDirtySlot([this](JSObject& o) {
    constexpr u32 kNeedFin = OBJ_NATIVE | OBJ_DICT | OBJ_EXT_SLOTS;
    u32 fl = o.flags;
    if (!(fl & GC_LIVE) || !(fl & kNeedFin))
      return;
    if (fl & OBJ_NATIVE)
      dropNative(o);
    if (fl & OBJ_DICT)
      delete reinterpret_cast<JSDict*>(o.slots);
    else if (!(fl & OBJ_POOLED_SLOTS) && o.slots && o.slots != o.inlineSlots)
      delete[] o.slots;
  });
  ArraySlabPool::syncBump(arrBumpStart, arrBump);
  arrPool.forEachDirtySlot([](JSArray& a) {
    if ((a.flags & GC_LIVE) && !(a.flags & ARR_POOLED_DATA) && a.data && a.data != a.inlineData)
      std::free(a.data);
  });
  taPool.forEachChunk([](JSTypedArray* c, size_t n) {
    for (size_t i = 0; i < n; i++)
      if ((c[i].flags & GC_LIVE) && c[i].data && !c[i].backing && !c[i].bufferObj)
        std::free(c[i].data);
  });
  StrSlabPool::syncBump(strBumpStart, strBump);
  strPool.forEachDirtySlot([this](JSString& s) {
    if (s.flags & GC_LIVE)
      freeStrData(s);
  });
  ClosureSlabPool::syncBump(clBumpStart, clBump);
  clPool.forEachDirtySlot([this](JSClosure& cl) {
    if (cl.flags & GC_LIVE)
      freeUpvals(cl);
  });
  biPool.forEachChunk([](JSBigInt* c, size_t n) {
    for (size_t i = 0; i < n; i++)
      if ((c[i].flags & GC_LIVE) && c[i].limbs)
        std::free(c[i].limbs);
  });
#ifdef RIVR_JS_WASM
  destroyWasmState(wasmState);
  wasmState = nullptr;
#endif
}

bool JSRuntime::isValMarked(JSVal v) const {
  if (isNum(v))
    return true;
  if (isTag(v, TAG_PRIM))
    return !isBigIntPtr(v) || (asBigIntPtr(v)->flags & (GC_MARK | GC_PIN)) != 0;
  JSVal t = v & TAG_MASK;
  if (t == TAG_OBJ)
    return ObjSlabPool::isMarkedBit(asPtr<JSObject>(v));
  if (t == TAG_ARR) {
    JSArray* a = asPtr<JSArray>(v);
    return (a->flags & GC_PIN) != 0 || ArraySlabPool::isMarkedBit(a);
  }
  if (t == TAG_TYPED)
    return (asPtr<JSTypedArray>(v)->flags & (GC_MARK | GC_PIN)) != 0;
  if (t == TAG_STR) {
    JSString* s = asPtr<JSString>(v);
    return (s->flags & GC_PIN) != 0 || StrSlabPool::isMarkedBit(s);
  }
  if (t == TAG_FUNC) {
    JSClosure* c = asPtr<JSClosure>(v);
    return (c->flags & (CL_STACK | GC_PIN)) != 0 || ClosureSlabPool::isMarkedBit(c);
  }
  if (t == TAG_UPVAL) {
    Upval* u = asPtr<Upval>(v);
    return (u->flags & GC_PIN) != 0 || UpvalSlabPool::isMarkedBit(u);
  }
  return true;
}

[[gnu::noinline]] void JSRuntime::markObjDict(JSObject* o) {
  JSDict* d = reinterpret_cast<JSDict*>(o->slots);
  for (u32 i = 0; i < d->cap; i++) {
    const auto& e = d->tbl[i];
    if (e.pid >= JSDict::TOMB)
      continue;
    JSVal v = e.val;
    if (v >= TAG_OBJ)
      markVal(v);
    else if (isBigIntPtr(v))
      markBigInt(asBigIntPtr(v));
  }
}

[[gnu::noinline]] void JSRuntime::markObjExtra(JSObject* o) {
  if ((o->flags & OBJ_HOST) && hostMarkStep)
    hostMarked.push_back(o);
  if (o->flags & OBJ_EXOTIC_PROTO) {
    auto it = exoticProtos.find(o);
    if (it != exoticProtos.end())
      markVal(it->second);
  }
  if (o->flags & OBJ_HAS_ACC) {
    auto it = accessors.find(o);
    if (it != accessors.end())
      for (auto& kv : it->second) {
        markVal(kv.second.getter);
        markVal(kv.second.setter);
      }
  }
  if (o->flags & OBJ_NATIVE) {
    switch ((NativeKind)o->nativeKind) {
    case NK_MAP: {
      auto* m = static_cast<JSMap*>(o->nativeData);
      gcMarkedElems += m->bytes();
      for (u32 i = 0; i < m->entLen; i++)
        if (m->alive[i]) {
          markVal(m->entries[i].first);
          markVal(m->entries[i].second);
        }
      break;
    }
    case NK_SET: {
      auto* s = static_cast<JSSet*>(o->nativeData);
      gcMarkedElems += s->bytes();
      for (u32 i = 0; i < s->entLen; i++)
        if (s->alive[i])
          markVal(s->entries[i]);
      break;
    }
    case NK_WEAKMAP:
    case NK_WEAKSET:
    case NK_WEAKREF:
      break;
    case NK_DATAVIEW:
      markObj(static_cast<JSDataView*>(o->nativeData)->bufferObj);
      break;
    case NK_ARRAYBUFFER:
      markObj(static_cast<JSArrayBuffer*>(o->nativeData)->owner);
      break;
    case NK_PROXY: {
      auto* pr = static_cast<JSProxy*>(o->nativeData);
      markVal(pr->target);
      markVal(pr->handler);
      if (pr->ns)
        for (const auto& m : pr->ns->members)
          markVal(fromPtr(TAG_UPVAL, m.second));
      break;
    }
    case NK_PROMISE: {
      auto* pr = static_cast<JSPromise*>(o->nativeData);
      markVal(pr->result);
      pr->forEachReaction([&](JobKind, JSObject* child, JSVal onFulfilled, JSVal onRejected, JSVal alsSnap) {
        markObj(child);
        markVal(onFulfilled);
        markVal(onRejected);
        markVal(alsSnap);
      });
      break;
    }
    case NK_GEN: {
      const auto* g = static_cast<JSGenObj*>(o->nativeData);
      markClosure(g->cl);
      if (g->scope)
        markObj(scriptScopes[g->scope].obj);
      markVal(g->thisVal);
      markVal(g->returnVal);
      markObj(g->promiseObj);
      for (JSVal v : g->locals)
        markVal(v);
      for (JSVal v : g->stack)
        markVal(v);
      if (const auto* r = g->rarely.get()) {
        for (JSVal v : r->restArgs)
          markVal(v);
        for (const OpenIter& oi : r->openIters)
          markVal(oi.next);  // the iterator is in a local
        for (const auto& rq : r->reqQueue) {
          markVal(rq.arg);
          markObj(rq.promiseObj);
        }
      }
      break;
    }
    case NK_URL:
      markObj(static_cast<JSUrl*>(o->nativeData)->paramsObj);
      break;
    case NK_URL_PARAMS:
      markObj(static_cast<JSUrlParams*>(o->nativeData)->parentUrl);
      break;
    case NK_PRIM_BOX:
      markVal(static_cast<JSPrimBox*>(o->nativeData)->val);
      break;
    case NK_ITER_STATE: {
      const auto* st = static_cast<JSIterState*>(o->nativeData);
      markVal(st->next);
      break;
    }
    case NK_ITER_HELPER: {
      const auto* h = static_cast<JSIterHelper*>(o->nativeData);
      for (const JSVal v : {h->iter, h->next, h->fn, h->inner, h->innerNext})
        markVal(v);
      break;
    }
    case NK_FINALIZATION_REG: {
      auto* fr = static_cast<JSFinalizationReg*>(o->nativeData);
      markVal(fr->cleanupCb);
      for (const auto& e : fr->entries)
        markVal(e.held);
      break;
    }
    case NK_DISPOSABLE_STACK: {
      auto* ds = static_cast<JSDisposableStack*>(o->nativeData);
      for (const auto& e : ds->stack) {
        markVal(e.val);
        markVal(e.fn);
      }
      break;
    }
    case NK_EVENT_EMITTER: {
      auto* ee = static_cast<JSEventEmitter*>(o->nativeData);
      for (const auto& kv : ee->events) {
        markVal(kv.first);
        for (const auto& l : kv.second)
          markVal(l.fn);
      }
      break;
    }
    case NK_EVENT_TARGET: {
      auto* et = static_cast<JSEventTarget*>(o->nativeData);
      for (const auto& kv : et->listeners)
        for (const auto& l : kv.second)
          markVal(l.fn);
      break;
    }
    case NK_ABORT_SIGNAL: {
      auto* as = static_cast<JSAbortSignal*>(o->nativeData);
      markVal(as->reason);
      markVal(as->onabort);
      for (const auto& kv : as->target.listeners)
        for (const auto& l : kv.second)
          markVal(l.fn);
      for (JSObject* dep : as->dependents)
        markObj(dep);
      break;
    }
    case NK_ARGS: {
      auto* ma = static_cast<JSMappedArgs*>(o->nativeData);
      for (Upval* uv : ma->cells)
        if (uv)
          markUpval(uv);
      break;
    }
#ifdef RIVR_JS_WASM
    case NK_WASM_MODULE:
    case NK_WASM_INSTANCE:
    case NK_WASM_MEMORY:
    case NK_WASM_TABLE:
    case NK_WASM_GLOBAL:
    case NK_WASM_FUNC:
    case NK_WASM_TAG:
    case NK_WASM_EXCEPTION:
    case NK_WASM_GC:
      markWasmNativeObj(this, o);
      break;
#endif
    case NK_SEQ_ITER: {
      markVal(static_cast<JSSeqIter*>(o->nativeData)->src);
      break;
    }
    case NK_INTL_NUM: markVal(static_cast<JSIntlNumFmt*>(o->nativeData)->bound); break;
    case NK_INTL_DT: markVal(static_cast<JSIntlDateFmt*>(o->nativeData)->bound); break;
    case NK_INTL_COL: markVal(static_cast<JSIntlCollator*>(o->nativeData)->bound); break;
    case NK_INTL_SEGMENTS: markVal(static_cast<JSIntlSegments*>(o->nativeData)->text); break;
    case NK_JSON_SOURCE:
      if (auto* js = static_cast<JSJsonSource*>(o->nativeData); js->complete)
        for (const auto& r : js->recs)
          markVal(r.val);
      break;
    default: break;
    }
  }
}

[[gnu::noinline, gnu::cold]] void JSRuntime::markNonObjVal(JSVal v) { markVal(v); }

[[gnu::noinline]] void JSRuntime::parallelMarkWorker(u32 tid) {
  GcWorkerState& st = gcWorkerStates[tid];
  st.slowObjs.clear();
  st.slowArrs.clear();
  st.slowVals.clear();
  st.marked = 0;
  const u32* nsArr = shapeNslots.data();
  const u64* nnArr = shapeNonNum.data();
  VmMarkList<JSObject*> objQ(gcLeftOut);
  VmMarkList<JSArray*> arrQ(gcLeftOut);
  VmMarkList<JSString*> strQ(gcLeftOut);
  objQ.reserve(512);
  arrQ.reserve(128);
  constexpr u32 kSlowObjMask = OBJ_MARK_EXTRA | OBJ_DICT;
  auto markStrPar = [&](JSString* cs) {
    if (!(cs->flags & GC_PIN) && StrSlabPool::atomicTestAndSetMark(cs)) {
      st.marked++;
      if (__builtin_expect(cs->flags & STR_ROPE, 0)) {
        JSString* rch[3] = {cs->rope.left, cs->rope.right, cs->rope.tail};
        for (JSString* rc : rch)
          if (rc && !(rc->flags & GC_PIN) && StrSlabPool::atomicTestAndSetMark(rc)) {
            st.marked++;
            if (__builtin_expect(rc->flags & STR_ROPE, 0))
              strQ.push_back(rc);
          }
      }
    }
  };
  for (;;) {
    while (!objQ.empty() || !arrQ.empty() || !strQ.empty()) {
      while (!objQ.empty()) {
        if (objQ.size() >= 24 && gcSharedBatchCount.load(std::memory_order_relaxed) < 24) {
          std::lock_guard<std::mutex> lk(gcMu);
          if (gcSharedBatches.size() < 32) {
            VmMarkList<JSObject*> batch(gcLeftOut);
            if (objQ.moveLast(objQ.size() >> 1, batch)) {
              gcSharedBatches.push_back(std::move(batch));
              gcSharedBatchCount.store(gcSharedBatches.size(), std::memory_order_relaxed);
              gcCv.notify_one();
            }
          }
        }
        JSObject* cur = objQ.back();
        objQ.pop_back();
        while (cur) {
          JSObject* next = nullptr;
          u32 fl = cur->flags;
          JSObject* pr = cur->proto;
          if (__builtin_expect(pr && pr != objProto && !(pr->flags & GC_PIN), 0)) {
            if (ObjSlabPool::atomicTestAndSetMark(pr)) {
              st.marked++;
              objQ.push_back(pr);
            }
          }
          if (__builtin_expect((fl & kSlowObjMask) != 0, 0)) {
            st.slowObjs.push_back(cur);
            if (!(fl & OBJ_DICT)) {
              u32 n = nsArr[cur->shapeId];
              JSVal* sl = cur->slots;
              for (u32 i = 0; i < n; i++) {
                JSVal v = sl[i];
                if (v >= TAG_OBJ) {
                  JSVal tag = v & TAG_MASK;
                  if (tag == TAG_OBJ) {
                    JSObject* ch = asPtr<JSObject>(v);
                    if (ObjSlabPool::atomicTestAndSetMark(ch)) {
                      st.marked++;
                      objQ.push_back(ch);
                    }
                  } else if (tag == TAG_STR) {
                    markStrPar(asPtr<JSString>(v));
                  } else if (tag == TAG_ARR) {
                    JSArray* ca = asPtr<JSArray>(v);
                    if (ArraySlabPool::atomicTestAndSetMark(ca)) {
                      st.marked++;
                      if (ca->flags & ARR_MARK_MASK)
                        arrQ.push_back(ca);
                    }
                  } else {
                    st.slowVals.push_back(v);
                  }
                } else if (__builtin_expect(isBigIntPtr(v), 0)) {
                  st.slowVals.push_back(v);
                }
              }
            }
            cur = next;
            continue;
          }
          u64 curNn = nnArr[cur->shapeId];
          if ((fl & OBJ_HAS_HEAP) || curNn) {
            u32 n = nsArr[cur->shapeId];
            JSVal* sl = (fl & OBJ_EXT_SLOTS) ? cur->slots : cur->inlineSlots;
            for (u32 i = 0; i < n; i++) {
              if (!(fl & OBJ_HAS_HEAP) && i < 64 && !(curNn & (1ULL << i)))
                continue;
              if (i + 1 < n && sl[i + 1] >= TAG_OBJ)
                __builtin_prefetch(asPtr<void>(sl[i + 1]), 0, 1);
              JSVal v = sl[i];
              if (v >= TAG_OBJ) {
                JSVal tag = v & TAG_MASK;
                if (__builtin_expect(tag == TAG_OBJ, 1)) {
                  JSObject* ch = asPtr<JSObject>(v);
                  if (ObjSlabPool::atomicTestAndSetMark(ch)) {
                    st.marked++;
                    u32 cfl = ch->flags;
                    if ((cfl & (OBJ_HAS_HEAP | kSlowObjMask)) || nnArr[ch->shapeId]) {
                      if (next)
                        objQ.push_back(next);
                      next = ch;
                      __builtin_prefetch(ch->inlineSlots, 0, 1);
                    } else if (JSObject* cpr = ch->proto; __builtin_expect(cpr && cpr != objProto && !(cpr->flags & GC_PIN), 0)) {
                      if (ObjSlabPool::atomicTestAndSetMark(cpr)) {
                        st.marked++;
                        objQ.push_back(cpr);
                      }
                    }
                  }
                } else if (tag == TAG_STR) {
                  markStrPar(asPtr<JSString>(v));
                } else if (tag == TAG_ARR) {
                  JSArray* ca = asPtr<JSArray>(v);
                  if (ArraySlabPool::atomicTestAndSetMark(ca)) {
                    st.marked++;
                    if (ca->flags & ARR_MARK_MASK)
                      arrQ.push_back(ca);
                  }
                } else {
                  st.slowVals.push_back(v);
                }
              } else if (__builtin_expect(isBigIntPtr(v), 0)) {
                st.slowVals.push_back(v);
              }
            }
          }
          if (!next && !objQ.empty())
            __builtin_prefetch(objQ.back(), 0, 1);
          cur = next;
        }
      }
      while (!arrQ.empty()) {
        if (arrQ.size() >= 2)
          __builtin_prefetch(arrQ[arrQ.size() - 2], 0, 1);
        JSArray* a = arrQ.back();
        arrQ.pop_back();
        u32 afl = a->flags;
        if (afl & ARR_HAS_HEAP) {
          u32 dlen = std::min(a->len, a->cap);
          JSVal* data = a->data;
          for (u32 i = 0; i < dlen; i++) {
            JSVal v = data[i];
            if (v >= TAG_OBJ) {
              JSVal tag = v & TAG_MASK;
              if (tag == TAG_OBJ) {
                JSObject* ch = asPtr<JSObject>(v);
                if (ObjSlabPool::atomicTestAndSetMark(ch)) {
                  st.marked++;
                  u32 cfl = ch->flags;
                  if ((cfl & (OBJ_HAS_HEAP | kSlowObjMask)) || nnArr[ch->shapeId])
                    objQ.push_back(ch);
                  else if (JSObject* cpr = ch->proto; __builtin_expect(cpr && !(cpr->flags & GC_PIN), 0)) {
                    if (ObjSlabPool::atomicTestAndSetMark(cpr)) {
                      st.marked++;
                      objQ.push_back(cpr);
                    }
                  }
                }
              } else if (tag == TAG_STR) {
                markStrPar(asPtr<JSString>(v));
              } else if (tag == TAG_ARR) {
                JSArray* ca = asPtr<JSArray>(v);
                if (ArraySlabPool::atomicTestAndSetMark(ca)) {
                  st.marked++;
                  if (ca->flags & ARR_MARK_MASK)
                    arrQ.push_back(ca);
                }
              } else {
                st.slowVals.push_back(v);
              }
            } else if (__builtin_expect(isBigIntPtr(v), 0)) {
              st.slowVals.push_back(v);
            }
          }
        }
        if (afl & (ARR_BIG_SPARSE | ARR_CUSTOM_PROTO | ARR_REALM_MASK))
          st.slowArrs.push_back(a);
        if (afl & ARR_HAS_PROPS) {
          if (a->propsObj && ObjSlabPool::atomicTestAndSetMark(a->propsObj)) {
            st.marked++;
            objQ.push_back(a->propsObj);
          }
        } else if (afl & ARR_RE_MATCH) {
          if (a->reInput && !(a->reInput->flags & GC_PIN) && StrSlabPool::atomicTestAndSetMark(a->reInput)) {
            st.marked++;
            if (__builtin_expect(a->reInput->flags & STR_ROPE, 0))
              strQ.push_back(a->reInput);
          }
        }
      }
      while (!strQ.empty()) {
        JSString* rs = strQ.back();
        strQ.pop_back();
        JSString* ch[3] = {rs->rope.left, rs->rope.right, rs->rope.tail};
        for (JSString* c : ch) {
          if (c && !(c->flags & GC_PIN) && StrSlabPool::atomicTestAndSetMark(c)) {
            st.marked++;
            if (__builtin_expect(c->flags & STR_ROPE, 0))
              strQ.push_back(c);
          }
        }
      }
    }
    std::unique_lock<std::mutex> lk(gcMu);
    if (!gcSharedBatches.empty()) {
      objQ = std::move(gcSharedBatches.back());
      gcSharedBatches.pop_back();
      gcSharedBatchCount.store(gcSharedBatches.size(), std::memory_order_relaxed);
      continue;
    }
    if (--gcActive == 0) {
      gcCv.notify_all();
      return;
    }
    gcCv.wait(lk, [&]() { return !gcSharedBatches.empty() || gcActive == 0; });
    if (gcActive == 0 && gcSharedBatches.empty())
      return;
    gcActive++;
    objQ = std::move(gcSharedBatches.back());
    gcSharedBatches.pop_back();
    gcSharedBatchCount.store(gcSharedBatches.size(), std::memory_order_relaxed);
  }
}

void JSRuntime::concurrentSweepWorker() {
  constexpr size_t kSweepBatch = 3;
  const auto done = [&](const auto& swept, auto& list, std::atomic<bool>& has) {
    std::lock_guard<std::mutex> lk(gcMu);
    list.push_back(swept);
    has.store(true, std::memory_order_release);
  };
  for (;;) {
    size_t lo = 0, hi = 0;
    {
      std::lock_guard<std::mutex> lk(gcMu);
      if (gcSweepCursor >= gcSweepJobs.size())
        return;
      lo = gcSweepCursor;
      hi = std::min(lo + kSweepBatch, gcSweepJobs.size());
      gcSweepCursor = hi;
    }
    for (size_t ji = lo; ji < hi; ji++) {
      const ConcSweepJob& job = gcSweepJobs[ji];
      if (job.poolKind == 0) {
        SweptObjChunk wo{};
        wo.sc = ObjSlabPool::sweepChunkOffline(
            job.ci, static_cast<ObjChunkHdr*>(job.hdr), job.dirty, GC_LIVE,
            [&](JSObject& o, u32 fl) -> bool {
              if (fl & (OBJ_HAS_ACC | OBJ_HAS_META | OBJ_KEPT_META | OBJ_NATIVE | OBJ_DICT | OBJ_EXOTIC_PROTO))
                return false;
              if (o.slots && o.slots != o.inlineSlots) {
                if (fl & OBJ_POOLED_SLOTS) {
                  u32 b = SmallObjSlotsPool::bucketFor(o.cap);
                  void* p = o.slots;
                  std::memcpy(p, &wo.bufHead[b], sizeof(void*));
                  wo.bufHead[b] = p;
                  if (!wo.bufTail[b])
                    wo.bufTail[b] = p;
                } else {
                  delete[] o.slots;
                }
              }
              o.slots = nullptr;
              return true;
            },
            job.buildFree, gcSweepSticky, !gcSweepSticky);
        done(wo, gcSweptObjs, gcHasSweptObjs);
      } else if (job.poolKind == 1) {
        SweptArrChunk wa{};
        wa.sc = ArraySlabPool::sweepChunkOffline(
            job.ci, static_cast<ArrayChunkHdr*>(job.hdr), job.dirty, GC_LIVE,
            [&](JSArray& a, u32 fl) -> bool {
              if (fl & (ARR_BIG_SPARSE | ARR_CUSTOM_PROTO))
                return false;
              if (a.data && a.data != a.inlineData) {
                if (fl & ARR_POOLED_DATA) {
                  u32 b = SmallArrDataPool::bucketFor((fl & ARR_I32) ? (a.cap >> 1) : a.cap);
                  void* p = a.data;
                  std::memcpy(p, &wa.bufHead[b], sizeof(void*));
                  wa.bufHead[b] = p;
                  if (!wa.bufTail[b])
                    wa.bufTail[b] = p;
                } else {
                  std::free(a.data);
                }
              }
              a.data = nullptr;
              a.len = a.cap = 0;
              return true;
            },
            job.buildFree, gcSweepSticky, !gcSweepSticky);
        done(wa, gcSweptArrs, gcHasSweptArrs);
      } else {
        SweptStrChunk ws{};
        ws.sc = StrSlabPool::sweepChunkOffline(
            job.ci, static_cast<StrSlabPool::ChunkHdr*>(job.hdr), job.dirty, GC_LIVE,
            [&](JSString& s, u32 fl) -> bool {
              if (fl & STR_HAS_U16)
                return false;
              if (fl & STR_BUF) {
                if (s.data) {
                  StrChunk* ch = strChunk(s);
                  u32 bkt = (fl >> STR_BKT_SHIFT) & 7u;
                  if (__builtin_expect(!(fl & STR_BUF_SHARED), 1) ||
                      (__atomic_sub_fetch(&ch->refCount, 1u, __ATOMIC_ACQ_REL) & 0x0fffffffu) == 0) {
                    if (bkt > 0) {
                      u32 b = bkt - 1u;
                      void* p = ch;
                      std::memcpy(p, &ws.bufHead[b], sizeof(void*));
                      ws.bufHead[b] = p;
                      if (!ws.bufTail[b])
                        ws.bufTail[b] = p;
                    } else {
                      std::free(ch);
                    }
                  }
                }
              } else if (s.data && s.data != s.inlineBuf) {
                std::free(s.data);
              }
              s.data = nullptr;
              s.len = 0;
              return true;
            },
            job.buildFree, gcSweepSticky, !gcSweepSticky);
        done(ws, gcSweptStrs, gcHasSweptStrs);
      }
    }
  }
}

void JSRuntime::launchConcurrentSweep() {
  size_t totalUnswept = objPool.unsweptChunks.size() + arrPool.unsweptChunks.size() + strPool.unsweptChunks.size();
  if (totalUnswept < 8)
    return;
  if (gcWorkers.empty()) {
    u32 hw = std::thread::hardware_concurrency();
    u32 nWorkers = hw >= 2u ? std::min<u32>(3u, hw - 1u) : 0u;
    if (!nWorkers)
      return;
    startGcWorkers(nWorkers);
    if (gcWorkers.empty())
      return;
  }
  gcSweepJobs.clear();
  const size_t nObj = objPool.unsweptChunks.size(), nArr = arrPool.unsweptChunks.size(), nStr = strPool.unsweptChunks.size();
  VmList<ConcSweepJob> poolJobs[3];
  struct Cand {
    size_t live, ci;
  };
  VmList<Cand> cleanCands;
  if (!poolJobs[0].reserve(nObj) || !poolJobs[1].reserve(nArr) || !poolJobs[2].reserve(nStr) || !gcSweptObjs.reserve(nObj) ||
      !gcSweptArrs.reserve(nArr) || !gcSweptStrs.reserve(nStr) || !gcSweepJobs.reserve(totalUnswept) ||
      !cleanCands.reserve(std::max({nObj, nArr, nStr})))
    return;  // this thread sweeps when it allocates
  constexpr size_t kMaxDirtyFree = 6;
  constexpr size_t kMaxCleanConc = 12;
  auto extractNonPinned = [&](auto& pool, u8 kind) {
    using PoolT = std::decay_t<decltype(pool)>;
    auto& dst = poolJobs[kind];
    cleanCands.clear();
    size_t dirtyFreeCnt = 0;
    size_t w = 0;
    for (size_t i = 0; i < pool.unsweptChunks.size(); i++) {
      size_t ci = pool.unsweptChunks[i];
      auto* h = pool.chunks[ci];
      if (h->hasPinned) {
        pool.unsweptChunks[w++] = ci;
        continue;
      }
      if (h->hasDirty) {
        bool bf = dirtyFreeCnt < kMaxDirtyFree;
        if (bf)
          dirtyFreeCnt++;
        dst.push_back(ConcSweepJob{ci, h, kind, true, bf});
        continue;
      }
      size_t lv = pool.chunkLiveCount(ci);
      if (lv == 0) {
        // O(1) reclaim of empty clean chunk without waking workers or touching slots.
        u32 nWords = (h->bumpUsed + 63u) >> 6;
        if (h->hasMarked)
          std::memset(h->markBits, 0, nWords * sizeof(u64));
        h->hasMarked = 0;
        h->bumpUsed = 0;
        h->hasOld = 0;
        h->hasYoung = 0;
        PoolT::clearCards(h);
        pool.chunkEmpty[ci] = 1;
        pool.emptyChunks.push_back(ci);
        continue;
      }
      if (lv * 4 <= PoolT::CHUNK * 3)
        cleanCands.push_back({lv, ci});
      else
        pool.unsweptChunks[w++] = ci;
    }
    if (cleanCands.size() > kMaxCleanConc) {
      std::nth_element(cleanCands.begin(), cleanCands.begin() + kMaxCleanConc, cleanCands.end(), [](const Cand& a, const Cand& b) { return a.live < b.live; });
      for (size_t i = kMaxCleanConc; i < cleanCands.size(); i++)
        pool.unsweptChunks[w++] = cleanCands[i].ci;
      cleanCands.truncate(kMaxCleanConc);
    }
    for (const auto& kv : cleanCands)
      dst.push_back(ConcSweepJob{kv.ci, pool.chunks[kv.ci], kind, false, true});
    pool.unsweptChunks.truncate(w);
  };
  extractNonPinned(objPool, 0);
  extractNonPinned(arrPool, 1);
  extractNonPinned(strPool, 2);
  size_t maxJobs = std::max({poolJobs[0].size(), poolJobs[1].size(), poolJobs[2].size()});
  for (size_t i = 0; i < maxJobs; i++) {
    for (u8 k = 0; k < 3; k++)
      if (i < poolJobs[k].size())
        gcSweepJobs.push_back(poolJobs[k][i]);
  }
  if (gcSweepJobs.size() < 4) {
    for (const ConcSweepJob& j : gcSweepJobs)
      if (j.poolKind == 0)
        objPool.unsweptChunks.push_back(j.ci);
      else if (j.poolKind == 1)
        arrPool.unsweptChunks.push_back(j.ci);
      else
        strPool.unsweptChunks.push_back(j.ci);
    gcSweepJobs.clear();
    return;
  }
  {
    std::lock_guard<std::mutex> lk(gcMu);
    gcSweepCursor = 0;
    gcDoneWorkers = 0;
    gcTaskKind = 2;
    gcSweepRunning.store(true, std::memory_order_release);
    gcGen++;
  }
  gcCv.notify_all();
}

void JSRuntime::startGcWorkers(u32 nWorkers) {
  gcSharedBatches.reserve(64);
  while (gcWorkerStates.size() < nWorkers + 1u)
    gcWorkerStates.emplace_back(gcLeftOut);
  gcWorkers.reserve(nWorkers);
  for (u32 wi = 0; wi < nWorkers; wi++) {
    u32 tid = wi + 1u;
    const bool started = VmThread::start(gcWorkers, [this, tid]() {
      u64 myGen = 0;
      for (;;) {
        u32 task = 0;
        {
          std::unique_lock<std::mutex> lk(gcMu);
          gcCv.wait(lk, [&]() { return gcStop || gcGen != myGen; });
          if (gcStop)
            return;
          myGen = gcGen;
          task = gcTaskKind;
        }
        if (task == 1)
          parallelMarkWorker(tid);
        else if (task == 2)
          concurrentSweepWorker();
        {
          std::lock_guard<std::mutex> lk(gcMu);
          gcDoneWorkers++;
          if (gcDoneWorkers == (u32)gcWorkers.size()) {
            if (task == 2)
              gcSweepRunning.store(false, std::memory_order_release);
            gcCv.notify_all();
          }
        }
      }
    });
    if (!started)
      break;
  }
}

[[gnu::noinline]] void JSRuntime::drainMarkQParallel() {
  u32 hw = std::thread::hardware_concurrency();
  u32 nWorkers = hw >= 2u ? std::min<u32>(3u, hw - 1u) : 0u;
  if (!nWorkers)
    return;
  if (gcWorkers.empty())
    startGcWorkers(nWorkers);
  nWorkers = (u32)gcWorkers.size();
  gcSharedBatches.clear();
  size_t n = gcMarkQ.size();
  size_t nChunks = std::min<size_t>(n, (size_t)(nWorkers + 1u) * 4u);
  size_t step = (n + nChunks - 1u) / nChunks;
  while (!gcMarkQ.empty()) {
    VmMarkList<JSObject*> batch(gcLeftOut);
    if (!gcMarkQ.moveLast(std::min(step, gcMarkQ.size()), batch))
      break;  // the rest stays with the caller
    gcSharedBatches.push_back(std::move(batch));
  }
  std::reverse(gcSharedBatches.begin(), gcSharedBatches.end());
  gcSharedBatchCount.store(gcSharedBatches.size(), std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> lk(gcMu);
    gcActive = nWorkers + 1u;
    gcDoneWorkers = 0;
    gcTaskKind = 1;
    gcGen++;
  }
  gcCv.notify_all();
  parallelMarkWorker(0);
  {
    std::unique_lock<std::mutex> lk(gcMu);
    gcCv.wait(lk, [&]() { return gcDoneWorkers == nWorkers; });
  }
  for (auto& st : gcWorkerStates) {
    gcMarkedLive += st.marked;
    for (JSObject* o : st.slowObjs) {
      if (o->flags & OBJ_DICT)
        markObjDict(o);
      if (o->flags & OBJ_MARK_EXTRA)
        markObjExtra(o);
    }
    for (JSArray* a : st.slowArrs) {
      if (a->flags & ARR_BIG_SPARSE) {
        auto it = arrSparse.find(a);
        if (it != arrSparse.end())
          for (const auto& kv : it->second)
            markNonObjVal(kv.second);
      }
      markArrProto(a);
    }
    for (JSVal v : st.slowVals)
      markNonObjVal(v);
    st.slowObjs.clear();
    st.slowArrs.clear();
    st.slowVals.clear();
    st.marked = 0;
  }
}

// There was no memory for all cells in the lists. They are marked, so their contents are marked again with those of
// all others. Each round marks at least one cell more, or is the last
[[gnu::noinline, gnu::cold]] void JSRuntime::markLeftOut() {
  while (gcLeftOut.exchange(false, std::memory_order_relaxed)) {
    const auto again = [&](auto& pool, auto& list, auto hasContents) {
      using Pool = std::decay_t<decltype(pool)>;
      for (size_t ci = 0; ci < pool.chunks.size(); ci++)
        for (auto *c = Pool::elemsOf(pool.chunks[ci]), *e = c + Pool::CHUNK; c < e; c++)
          if (Pool::isMarkedBit(c) && hasContents(c)) {
            list.push_back(c);
            if (list.size() >= kMinMarkList / 2)
              drainMarkLists(false);
          }
      drainMarkLists(false);
    };
    const auto all = [](const auto*) { return true; };
    again(objPool, gcMarkQ, all);
    again(arrPool, gcArrQ, all);
    again(clPool, gcClQ, all);
    again(uvPool, gcUvQ, all);
    again(strPool, gcStrQ, [](const JSString* s) { return (s->flags & STR_ROPE) != 0; });
  }
}

[[gnu::noinline]] void JSRuntime::drainMarkLists(bool minor) {
  gcMarking = true;
  const u32* nsArr = shapeNslots.data();
  const u64* nnArr = shapeNonNum.data();
  bool tryPar = objPool.chunks.size() >= 16 && std::thread::hardware_concurrency() >= 2;
  size_t parMinSeed = minor ? 1024u : 16u;
  size_t bfsSeedCap = minor ? 1024u : 64u;
  size_t bfsStepCap = minor ? 2048u : 256u;
  size_t arrH = 0, clH = 0, uvH = 0, strH = 0;
  // True BFS seed expansion so binary trees (like Splay) immediately fan out across all worker cores
  if (tryPar && !gcMarkQ.empty()) {
    size_t qh = 0;
    while (qh < gcMarkQ.size() && (gcMarkQ.size() - qh) < bfsSeedCap && qh < bfsStepCap) {
      JSObject* cur = gcMarkQ[qh++];
      u32 fl = cur->flags;
      JSObject* pr = cur->proto;
      if (__builtin_expect(pr && !(pr->flags & GC_PIN) && ObjSlabPool::testAndSetMark(pr), 0)) {
        gcMarkedLive++;
        gcMarkQ.push_back(pr);
      }
      u64 curNn = (!(fl & OBJ_DICT)) ? nnArr[cur->shapeId] : 0ULL;
      if ((fl & OBJ_HAS_HEAP) || curNn) {
        if (__builtin_expect(!(fl & OBJ_DICT), 1)) {
          u32 n = nsArr[cur->shapeId];
          JSVal* sl = cur->slots;
          for (u32 i = 0; i < n; i++) {
            if (!(fl & OBJ_HAS_HEAP) && i < 64 && !(curNn & (1ULL << i)))
              continue;
            JSVal v = sl[i];
            if (v >= TAG_OBJ) {
              JSVal tag = v & TAG_MASK;
              if (tag == TAG_OBJ) {
                JSObject* ch = asPtr<JSObject>(v);
                if (ObjSlabPool::testAndSetMark(ch)) {
                  gcMarkedLive++;
                  gcMarkQ.push_back(ch);
                }
              } else if (tag == TAG_STR) {
                JSString* cs = asPtr<JSString>(v);
                if (!(cs->flags & GC_PIN) && StrSlabPool::testAndSetMark(cs)) {
                  noteMarkedStr(cs);
                }
              } else if (tag == TAG_ARR) {
                JSArray* ca = asPtr<JSArray>(v);
                u32 afl = ca->flags;
                if (ArraySlabPool::testAndSetMark(ca)) {
                  gcMarkedLive++;
                  if (afl & ARR_MARK_MASK)
                    gcArrQ.push_back(ca);
                }
              } else if (tag == TAG_FUNC) {
                JSClosure* cc = asPtr<JSClosure>(v);
                if (!(cc->flags & (CL_STACK | GC_PIN)) && ClosureSlabPool::testAndSetMark(cc)) {
                  gcMarkedLive++;
                  gcClQ.push_back(cc);
                }
              } else {
                markNonObjVal(v);
              }
            } else if (__builtin_expect(isBigIntPtr(v), 0)) {
              markNonObjVal(v);
            }
          }
        } else {
          markObjDict(cur);
        }
      }
      if (__builtin_expect((fl & OBJ_MARK_EXTRA) != 0, 0))
        markObjExtra(cur);
    }
    if (qh > 0)
      gcMarkQ.eraseFirst(qh);
    if (gcMarkQ.size() >= parMinSeed) {
      drainMarkQParallel();
      tryPar = false;
    }
  }
  while (!gcMarkQ.empty() || arrH < gcArrQ.size() || clH < gcClQ.size() || uvH < gcUvQ.size() || strH < gcStrQ.size()) {
    if (tryPar && gcMarkQ.size() >= parMinSeed * 2u) {
      drainMarkQParallel();
      tryPar = false;
    }
    u32 stepCap = tryPar ? 256u : UINT32_MAX;
    u32 steps = 0;
    while (!gcMarkQ.empty() && steps < stepCap) {
      steps++;
      JSObject* cur = gcMarkQ.back();
      gcMarkQ.pop_back();
      while (cur) {
        JSObject* next = nullptr;
        u32 fl = cur->flags;
        JSObject* pr = cur->proto;
        if (__builtin_expect(pr && !(pr->flags & GC_PIN) && ObjSlabPool::testAndSetMark(pr), 0)) {
          gcMarkedLive++;
          gcMarkQ.push_back(pr);
        }
        u64 curNn = (!(fl & OBJ_DICT)) ? nnArr[cur->shapeId] : 0ULL;
        if ((fl & OBJ_HAS_HEAP) || curNn) {
          if (__builtin_expect(!(fl & OBJ_DICT), 1)) {
            u32 n = nsArr[cur->shapeId];
            JSVal* sl = cur->slots;
            for (u32 i = 0; i < n; i++) {
              if (!(fl & OBJ_HAS_HEAP) && i < 64 && !(curNn & (1ULL << i)))
                continue;
              if (i + 1 < n && (sl[i + 1] & TAG_MASK) == TAG_OBJ)
                __builtin_prefetch(asPtr<JSObject>(sl[i + 1]), 0, 1);
              JSVal v = sl[i];
              if (v >= TAG_OBJ) {
                JSVal tag = v & TAG_MASK;
                if (__builtin_expect(tag == TAG_OBJ, 1)) {
                  JSObject* ch = asPtr<JSObject>(v);
                  if (ObjSlabPool::testAndSetMark(ch)) {
                    gcMarkedLive++;
                    u32 cfl = ch->flags;
                    if ((cfl & (OBJ_HAS_HEAP | OBJ_MARK_EXTRA)) ||
                        (!(cfl & OBJ_DICT) && nnArr[ch->shapeId])) {
                      if (next)
                        gcMarkQ.push_back(next);
                      next = ch;
                      __builtin_prefetch(ch->inlineSlots, 0, 1);
                    } else if (JSObject* cpr = ch->proto; __builtin_expect(cpr && !(cpr->flags & GC_PIN) && ObjSlabPool::testAndSetMark(cpr), 0)) {
                      gcMarkedLive++;
                      gcMarkQ.push_back(cpr);
                    }
                  }
                } else if (tag == TAG_STR) {
                  JSString* cs = asPtr<JSString>(v);
                  if (!(cs->flags & GC_PIN) && StrSlabPool::testAndSetMark(cs)) {
                    noteMarkedStr(cs);
                  }
                } else if (tag == TAG_ARR) {
                  JSArray* ca = asPtr<JSArray>(v);
                  u32 afl = ca->flags;
                  if (ArraySlabPool::testAndSetMark(ca)) {
                    gcMarkedLive++;
                    if (afl & ARR_MARK_MASK)
                      gcArrQ.push_back(ca);
                  }
                } else if (tag == TAG_FUNC) {
                  JSClosure* cc = asPtr<JSClosure>(v);
                  if (!(cc->flags & (CL_STACK | GC_PIN)) && ClosureSlabPool::testAndSetMark(cc)) {
                    gcMarkedLive++;
                    gcClQ.push_back(cc);
                  }
                } else {
                  markNonObjVal(v);
                }
              } else if (__builtin_expect(isBigIntPtr(v), 0)) {
                markNonObjVal(v);
              }
            }
          } else {
            markObjDict(cur);
          }
        }
        if (__builtin_expect((fl & OBJ_MARK_EXTRA) != 0, 0))
          markObjExtra(cur);
        if (!next && !gcMarkQ.empty())
          __builtin_prefetch(gcMarkQ.back(), 0, 1);
        cur = next;
        if (tryPar && gcMarkQ.size() >= 128) {
          if (cur)
            gcMarkQ.push_back(cur);
          break;
        }
      }
    }
    if (tryPar && gcMarkQ.size() >= 128)
      continue;
    while (arrH < gcArrQ.size()) {
      JSArray* a = gcArrQ[arrH++];
      if (arrH + 2 < gcArrQ.size())
        __builtin_prefetch(gcArrQ[arrH + 2]->data, 0, 1);
      if (a->flags & ARR_HAS_HEAP) {
        u32 dlen = std::min(a->len, a->cap);
        JSVal* data = a->data;
        for (u32 i = 0; i < dlen; i++) {
          if (i + 4 < dlen) {
            JSVal pv = data[i + 4];
            if (pv >= TAG_OBJ)
              __builtin_prefetch(asPtr<void>(pv), 0, 1);
          }
          JSVal v = data[i];
          if (v >= TAG_OBJ) {
            JSVal tag = v & TAG_MASK;
            if (tag == TAG_OBJ) {
              JSObject* ch = asPtr<JSObject>(v);
              if (ObjSlabPool::testAndSetMark(ch)) {
                gcMarkedLive++;
                u32 cfl = ch->flags;
                if ((cfl & (OBJ_HAS_HEAP | OBJ_MARK_EXTRA)) ||
                    (!(cfl & OBJ_DICT) && nnArr[ch->shapeId])) {
                  gcMarkQ.push_back(ch);
                } else if (JSObject* cpr = ch->proto; __builtin_expect(cpr && !(cpr->flags & GC_PIN) && ObjSlabPool::testAndSetMark(cpr), 0)) {
                  gcMarkedLive++;
                  gcMarkQ.push_back(cpr);
                }
              }
            } else if (tag == TAG_STR) {
              JSString* cs = asPtr<JSString>(v);
              if (!(cs->flags & GC_PIN) && StrSlabPool::testAndSetMark(cs)) {
                noteMarkedStr(cs);
              }
            } else if (tag == TAG_ARR) {
              JSArray* ca = asPtr<JSArray>(v);
              u32 afl = ca->flags;
              if (ArraySlabPool::testAndSetMark(ca)) {
                gcMarkedLive++;
                if (afl & ARR_MARK_MASK)
                  gcArrQ.push_back(ca);
              }
            } else if (tag == TAG_FUNC) {
              JSClosure* cc = asPtr<JSClosure>(v);
              if (!(cc->flags & (CL_STACK | GC_PIN)) && ClosureSlabPool::testAndSetMark(cc)) {
                gcMarkedLive++;
                gcClQ.push_back(cc);
              }
            } else {
              markNonObjVal(v);
            }
          } else if (__builtin_expect(isBigIntPtr(v), 0)) {
            markNonObjVal(v);
          }
        }
      }
      if (a->flags & ARR_BIG_SPARSE) {
        auto it = arrSparse.find(a);
        if (it != arrSparse.end())
          for (const auto& kv : it->second)
            markNonObjVal(kv.second);
      }
      if (a->flags & ARR_HAS_PROPS) {
        if (a->propsObj)
          markObj(a->propsObj);
      } else if (a->flags & ARR_RE_MATCH) {
        if (a->reInput)
          markStr(a->reInput);
      }
      markArrProto(a);
    }
    while (clH < gcClQ.size()) {
      JSClosure* c = gcClQ[clH++];
      if (c->props)
        markObj(c->props);
      if (c->superProto)
        markObj(c->superProto);
      if (__builtin_expect(c->superCtor >= TAG_OBJ, 0))
        markNonObjVal(c->superCtor);
      if (__builtin_expect(c->homeObj >= TAG_OBJ, 0))
        markNonObjVal(c->homeObj);
      if (c->upvals)
        for (u32 i = 0; i < c->nupvals; i++)
          markUpval(c->upvals[i]);
      if (!scriptScopes.empty() && c->proto && c->proto->scope && scriptScopes[c->proto->scope].obj)
        markObj(scriptScopes[c->proto->scope].obj);
      markRealm(c->realm);
    }
    while (uvH < gcUvQ.size()) {
      JSVal v = gcUvQ[uvH++]->val;
      if (v >= TAG_OBJ) {
        JSVal tag = v & TAG_MASK;
        if (tag == TAG_OBJ) {
          JSObject* ch = asPtr<JSObject>(v);
          if (ObjSlabPool::testAndSetMark(ch)) {
            gcMarkedLive++;
            gcMarkQ.push_back(ch);
          }
        } else if (tag == TAG_STR) {
          JSString* cs = asPtr<JSString>(v);
          if (!(cs->flags & GC_PIN) && StrSlabPool::testAndSetMark(cs)) {
            noteMarkedStr(cs);
          }
        } else if (tag == TAG_FUNC) {
          JSClosure* cc = asPtr<JSClosure>(v);
          if (!(cc->flags & (CL_STACK | GC_PIN)) && ClosureSlabPool::testAndSetMark(cc)) {
            gcMarkedLive++;
            gcClQ.push_back(cc);
          }
        } else {
          markNonObjVal(v);
        }
      } else if (__builtin_expect(isBigIntPtr(v), 0)) {
        markNonObjVal(v);
      }
    }
    while (strH < gcStrQ.size()) {
      JSString* rs = gcStrQ[strH++];
      JSString* ch[3] = {rs->rope.left, rs->rope.right, rs->rope.tail};
      for (JSString* c : ch) {
        if (c && !(c->flags & GC_PIN) && StrSlabPool::testAndSetMark(c)) {
          noteMarkedStr(c);
        }
      }
    }
  }
  gcArrQ.clear();
  gcClQ.clear();
  gcUvQ.clear();
  gcStrQ.clear();
  gcMarking = false;
}

void JSRuntime::markTyped(JSTypedArray* t) {
  while (t && !(t->flags & GC_MARK)) {
    t->flags |= GC_MARK;
    if (t->backing)
      markTyped(t->backing);
    if (t->bufferObj)
      markObj(t->bufferObj);
    if (t->namedProps)
      markObj(t->namedProps);
    markRealm(t->flags >> ARR_REALM_SHIFT);
    if (!(t->flags & TA_CUSTOM_PROTO))
      return;
    const auto it = exoticProtos.find(t);
    if (it == exoticProtos.end())
      return;
    if (!isTag(it->second, TAG_TYPED)) {
      markVal(it->second);
      return;
    }
    t = asPtr<JSTypedArray>(it->second);
  }
}

void JSRuntime::markUpval(Upval* u) {
  if (!u)
    return;
  if (__builtin_expect((u->flags & UV_STACK) != 0, 0)) {
    if (isHeapVal(u->val))
      markVal(u->val);
    return;
  }
  if ((u->flags & GC_PIN) || !UpvalSlabPool::testAndSetMark(u))
    return;
  gcMarkedLive++;
  gcUvQ.push_back(u);
  if (!gcMarking)
    drainMarkQ();
}

void JSRuntime::markVal(JSVal v) {
  if (isNum(v))
    return;
  if (isTag(v, TAG_PRIM)) {
    if (isBigIntPtr(v))
      markBigInt(asBigIntPtr(v));
    return;
  }
  JSVal t = v & TAG_MASK;
  if (t == TAG_OBJ)
    markObj(asPtr<JSObject>(v));
  else if (t == TAG_ARR)
    markArr(asPtr<JSArray>(v));
  else if (t == TAG_TYPED)
    markTyped(asPtr<JSTypedArray>(v));
  else if (t == TAG_STR)
    markStr(asPtr<JSString>(v));
  else if (t == TAG_FUNC)
    markClosure(asPtr<JSClosure>(v));
  else if (t == TAG_UPVAL)
    markUpval(asPtr<Upval>(v));
}

void JSRuntime::dropNative(JSObject& o) {
  if (o.flags & OBJ_PACKED)
    static_cast<JSPromise*>(o.nativeData)->~JSPromise();
  else if (o.nativeKind == NK_PROMISE && o.nativeData)
    recordPool.free(static_cast<JSPromise*>(o.nativeData));
  else if (o.nativeKind == NK_GEN && o.nativeData)
    static_cast<JSGenObj*>(o.nativeData)->locals.giveBack(arrDataPool), recordPool.free(static_cast<JSGenObj*>(o.nativeData));
  else if (o.nativeKind == NK_SEQ_ITER && o.nativeData)
    recordPool.free(static_cast<JSSeqIter*>(o.nativeData));
  else if (o.nativeKind == NK_REGEXP && o.nativeData)
    recordPool.free(static_cast<JSRegExp*>(o.nativeData));
  else
    destroyNativeObj(o);
}

[[gnu::noinline]] void JSRuntime::finalizeSlowObj(JSObject& o) {
  if (o.flags & (OBJ_HAS_ACC | OBJ_HAS_META | OBJ_KEPT_META | OBJ_NATIVE | OBJ_EXOTIC_PROTO)) {
    if (o.flags & OBJ_HAS_ACC) {
      accessors.erase(&o);
      ownPropOrder.erase(&o);
    }
    if (o.flags & (OBJ_HAS_META | OBJ_KEPT_META))
      propMeta.erase(&o);
    if (o.flags & OBJ_EXOTIC_PROTO)
      eraseExoticProto(&o);
    if (o.flags & OBJ_NATIVE)
      dropNative(o);
  }
  if (o.flags & OBJ_DICT)
    delete reinterpret_cast<JSDict*>(o.slots);
  else
    freeObjExtSlots(o);
  o.slots = nullptr;
}

void JSRuntime::finalizeArr(JSArray& a) {
  u32 fl = a.flags;
  if (fl & ARR_BIG_SPARSE)
    arrSparse.erase(&a);
  if (fl & ARR_CUSTOM_PROTO)
    eraseExoticProto(&a);
  if (a.data && a.data != a.inlineData) {
    if (fl & ARR_POOLED_DATA)
      arrDataPool.free(a.data, (fl & ARR_I32) ? (a.cap >> 1) : a.cap);
    else
      std::free(a.data);
  }
  a.data = nullptr;
  a.len = a.cap = 0;
}

// Finds the code that has a frame on the stack, by the return addresses there: all are below the function that entered
// the first one. Above, in the frames of the host, are only old ones. False if that is on another stack
#if defined(__GNUC__) || defined(__clang__)
__attribute__((no_sanitize_address, no_sanitize_thread))
#endif
[[gnu::noinline, gnu::cold]] bool JSRuntime::findRunningCode() {
  jitRunNo++;
  jitRunning.clear();
  for (JSProto* p : jitUseLog.protos)
    p->jitRunStamp = jitRunNo;
  std::vector<std::pair<uintptr_t, const JitCode*>> at;
  uintptr_t hi = 0;
  for (const auto& c : jitCode)
    if (c->img) {
      at.push_back({(uintptr_t)c->img->base, c.get()});
      hi = std::max(hi, (uintptr_t)c->img->base + (uintptr_t)c->img->size);
    }
  if (at.empty() || !jitOuter)
    return true;
  const uintptr_t top = jitOuter;
#if defined(__GNUC__) && !defined(__rivr__)
  uintptr_t sp = (uintptr_t)__builtin_frame_address(0);  // not the variables here, which point to code as well
#else
  uintptr_t sp = vmCurrentStackPtr();
#endif
  sp &= ~(uintptr_t)(alignof(void*) - 1);
  if (sp >= top)
    return false;
#if defined(__GNUC__) && !defined(__clang__) && !defined(__rivr__)
  __builtin_unwind_init();  // register windows too
#endif
  std::sort(at.begin(), at.end());
  const uintptr_t lo = at[0].first;
  for (; sp + sizeof(uintptr_t) <= top; sp += alignof(void*)) {
    uintptr_t w = *(const volatile uintptr_t*)sp;
#ifdef __aarch64__
    w &= 0x0000ffffffffffffULL;  // signed return addresses
#endif
    if (w < lo || w > hi)
      continue;
    auto it = std::upper_bound(at.begin(), at.end(), w, [](uintptr_t a, const auto& e) { return a < e.first; });
    if (const JitCode* c = (--it)->second; w <= it->first + c->img->size) {
      if (jitRunning.empty() || jitRunning.back() != c)
        jitRunning.push_back(c);
      for (JSProto* p : c->uses)
        p->jitRunStamp = jitRunNo;
    }
  }
  return true;
}

// Compiled code calls a function that usually allocates nothing without a list of its values, and natives hold new ones
// while they make others. They are in a frame or in registers: whatever looks like a cell is a root, from the start of
// the collection to where the first script or native was called, but for the frames of the interpreter. The host lists
// its values, and what is left on its part of the stack would stay there for as long as the page idles
#if defined(__GNUC__) || defined(__clang__)
__attribute__((no_sanitize_address, no_sanitize_thread))
#endif
[[gnu::noinline]] void JSRuntime::markStack(bool major) {
  if (!gcStackFrom)
    return;
  const uintptr_t mask = ~(uintptr_t)(alignof(void*) - 1);
  const uintptr_t end = std::max(gcStackFrom, jitOuter) & mask;
  objPool.sortChunks();
  arrPool.sortChunks();
  strPool.sortChunks();
  clPool.sortChunks();
  uvPool.sortChunks();
  taPool.sortChunks();
  biPool.sortChunks();
  uintptr_t last = 0;
  const InterpLoop* loop = interpLoops;
  // Registers as they were at a setjmp(): the function that called it has all that it needs later in its frame
  const ErrFrame* ef = errTop;
  for (uintptr_t sp = std::min(gcStackFrom, jitOuter) & mask; sp < end; sp += alignof(void*)) {
    for (; loop && sp >= loop->from; loop = loop->prev)
      sp = std::max(sp, loop->to);
    while (ef && ((uintptr_t)ef < sp || (uintptr_t)ef >= end))  // those of the interpreter are not on the stack
      ef = ef->prev;
    if (ef && sp >= (uintptr_t)&ef->env && sp < (uintptr_t)(&ef->env + 1)) {
      sp = (uintptr_t)(&ef->env + 1) - alignof(void*);
      continue;
    }
    if (sp >= end)
      break;
    const uintptr_t w = *(const volatile uintptr_t*)sp;
    if (w == last)
      continue;
    last = w;
    uintptr_t p = w;
    JSVal t = 0;  // 0: an address without a tag
    if constexpr (sizeof(uintptr_t) == 8) {
      if (const JSVal v = w; v >> 48) {
        if (!isHeapVal(v))
          continue;
        t = isBigIntPtr(v) ? TAG_BIGINT_PREFIX : v & TAG_MASK;
        p = isBigIntPtr(v) ? (uintptr_t)asBigIntPtr(v) : (uintptr_t)(v & PTR_MASK);
      }
    }
    const auto cell = [&](const auto& pool, JSVal tag) {
      return t && t != tag ? nullptr : pool.cellAt(p, GC_LIVE, major, gcMarksSticky);
    };
    if (JSObject* o = cell(objPool, TAG_OBJ))
      markObj(o);
    else if (JSArray* a = cell(arrPool, TAG_ARR))
      markArr(a);
    else if (JSString* s = cell(strPool, TAG_STR))
      markStr(s);
    else if (JSClosure* c = cell(clPool, TAG_FUNC))
      markClosure(c);
    else if (Upval* u = cell(uvPool, TAG_UPVAL))
      markUpval(u);
    else if (JSTypedArray* ta = t && t != TAG_TYPED ? nullptr : taPool.cellAt(p, GC_LIVE))
      markTyped(ta);
    else if (JSBigInt* b = t && t != TAG_BIGINT_PREFIX ? nullptr : biPool.cellAt(p, GC_LIVE))
      markBigInt(b);
  }
}

// Ends the program at a root that is neither a value nor a cell of ours, and at a frame that its function left behind
[[gnu::noinline, gnu::cold]] void JSRuntime::checkRoots() const {
  std::vector<std::pair<uintptr_t, JSVal>> chunks;
  const auto add = [&](const auto& pool, JSVal tag) {
    using Pool = std::decay_t<decltype(pool)>;
    for (const auto* h : pool.chunks)
      chunks.push_back({(uintptr_t)Pool::elemsOf(h), tag});
  };
  add(objPool, TAG_OBJ);
  add(arrPool, TAG_ARR);
  add(strPool, TAG_STR);
  add(clPool, TAG_FUNC);
  add(uvPool, TAG_UPVAL);
  std::sort(chunks.begin(), chunks.end());
  const uintptr_t here = vmCurrentStackPtr(), top = vmGetStackTop();
  const auto onOurStack = [&](const void* p) { return top && (here < top ? (uintptr_t)p >= here && (uintptr_t)p < top : (uintptr_t)p <= here); };
  const auto cells = [](JSVal tag) -> size_t {
    return tag == TAG_OBJ   ? ObjSlabPool::CHUNK * sizeof(JSObject)
           : tag == TAG_ARR ? ArraySlabPool::CHUNK * sizeof(JSArray)
           : tag == TAG_STR ? StrSlabPool::CHUNK * sizeof(JSString)
           : tag == TAG_FUNC ? ClosureSlabPool::CHUNK * sizeof(JSClosure)
                             : UpvalSlabPool::CHUNK * sizeof(Upval);
  };
  const auto check = [&](JSVal v, const char* where, size_t frame, u64 i) {
    const JSVal tag = v & TAG_MASK;
    if (isNum(v) || (tag != TAG_OBJ && tag != TAG_ARR && tag != TAG_STR && tag != TAG_FUNC && tag != TAG_UPVAL))
      return;
    const uintptr_t p = (uintptr_t)asPtr<void>(v);
    auto it = std::upper_bound(chunks.begin(), chunks.end(), std::make_pair(p, ~(JSVal)0));
    if (!p || onOurStack((const void*)p) || (it != chunks.begin() && (--it)->second == tag && p - it->first < cells(tag)))
      return;
    fprintf(stderr, "a root is no cell: %016llx in slot %llu of %s %zu\n", (unsigned long long)v, (unsigned long long)i, where, frame);
    std::abort();
  };
  for (size_t i = 0; i < vtop; i++)
    check(vstack[i], "the stack", 0, i);
  size_t k = 0;
  for (const GcFrame* f = gcTop; f; f = f->prev, k++) {
#ifndef __SANITIZE_ADDRESS__
    if (top && !onOurStack(f)) {
      fprintf(stderr, "frame %zu with roots was left behind\n", k);
      std::abort();
    }
#endif
    for (u64 i = 0; i < f->count; i++)
      check(f->slots[i], "frame", k, i);
  }
}

void JSRuntime::markAllRoots(bool minor) {
  if (__builtin_expect(checksRoots, 0))
    checkRoots();
  gcWeakCaches = !minor;
  markStack(!minor);
  jitAllHeld = !minor && !findRunningCode();
  markVal(lastReInputVal);
  for (size_t i = 0; i < globals.size(); i++)
    if (minor || !globalScope[i])
      markVal(globals[i]);
  for (size_t i = 0; i < vtop; i++)
    markVal(vstack[i]);
  for (GcFrame* f = gcTop; f; f = f->prev)
    for (u64 i = 0; i < f->count; i++)
      markVal(f->slots[i]);
  if (!minor)
    for (JSString* s : propStrs)
      markStr(s);
  markIntrinsics(*this);
  markObj(requireCacheObj);
  if (curRealm)
    markIntrinsics(realms[0]->own);
  for (JSClosure* c : hostClasses)
    markVal(fromPtr(TAG_FUNC, c));
  if (!minor || hostKindsYoung) {
    hostKindsYoung = minor;
    for (const auto& [pid, v] : hostMembers)
      markVal(v);
    for (const auto& [v, kind] : hostKinds) {
      markVal(v);
      markVal(kind.parent);
      for (const HostKind::Prop& p : kind.props) {
        markVal(p.val);
        markVal(p.setter);
      }
    }
  }
  markVal(valObjToStr);
  for (JSVal f : settleFns)
    markVal(f);
  for (JSArray* ja : joinActive)
    markArr(ja);
  for (JSVal jv : jsonVisited)
    markVal(jv);
  for (JSVal jpr : jitPinnedRoots)
    if (holdsPinned(jpr))
      markVal(jpr);
  markClosure(curNativeCl);
  markClosure(pendingNewTargetCl);
  for (const auto& aw : atomicWaiters)
    if (!aw.resolved)
      markObj(aw.promiseObj);
  for (const auto& oi : openIters) {
    markVal(oi.iter);
    markVal(oi.next);
  }
  if (!pendingNewTargetCl)
    pendingNewTarget = JS_UNDEF;  // the constructor has it
  for (JSVal v : {pendingNewTarget, alsContext, globalThisVal, processVal, processEnvVal, scriptArgsVal, requireVal, moduleVal, exportsVal, fsModVal,
                  fsPromisesModVal, pathModVal, eventsModVal, cryptoModVal, bufferModVal, urlModVal, utilModVal, osModVal, zlibModVal, cpModVal,
                  streamModVal, netModVal, httpModVal, webStreamsVal, webFetchVal, tcpNativeVal, ioTickFn, thrownVal, valTypeUndef, valTypeBool,
                  valTypeNum, valTypeStr, valTypeObj, valTypeFunc, valTypeSym, valTypeBigint})
    markVal(v);
  markTier1Roots();
  for (JSObject* uo : unhandledRejections)
    markObj(uo);
  for (JSObject* go : activeGenObjs)
    if (auto* g = asNative<JSGenObj, NK_GEN>(go)) {
      markObj(go);
      markClosure(g->cl);
      if (g->scope)
        markObj(scriptScopes[g->scope].obj);
      markVal(g->thisVal);
      markVal(g->returnVal);
      markObj(g->promiseObj);
      for (JSVal v : g->locals)
        markVal(v);
      for (JSVal v : g->stack)
        markVal(v);
      if (const auto* r = g->rarely.get()) {
        for (JSVal v : r->restArgs)
          markVal(v);
        for (const OpenIter& oi : r->openIters)
          markVal(oi.next);  // the iterator is in a local
        for (const auto& rq : r->reqQueue) {
          markVal(rq.arg);
          markObj(rq.promiseObj);
        }
      }
    }
#ifdef RIVR_JS_WASM
  markWasmRoots(this, minor);
#endif
  markModules(this, minor, false);
  if (hostMarkRoots)
    hostMarkRoots(this, hostMarkData);
  auto markMtQueue = [&](const MicrotaskRing& q) {
    q.forEach([&](const Microtask& mt) {
      markVal(mt.fn);
      markVal(mt.arg);
      markVal(mt.onFulfilled);
      markVal(mt.onRejected);
      markVal(mt.alsSnap);
      markObj(mt.child);
      if (mt.args)
        for (JSVal a : *mt.args)
          markVal(a);
    });
  };
  markMtQueue(nextTicks);
  markMtQueue(microtasks);
  for (const auto& tm : timers) {
    if (!tm.cancelled) {
      markVal(tm.fn);
      markVal(tm.alsSnap);
      for (JSVal a : tm.args)
        markVal(a);
    }
  }
  gcScopedProtos.clear();
  gcColdProtos.clear();
  if (minor) {
    for (JSProto* p : minorDirtyProtos) {
      p->minorDirty = false;
      if (!p->inRootProtos)
        continue;
      if (p->scope)
        gcScopedProtos.push_back(p);
      else
        markRootProto(p);
    }
    minorDirtyProtos.clear();
  } else {
    for (JSProto* p : minorDirtyProtos)
      p->minorDirty = false;
    minorDirtyProtos.clear();
    for (JSProto* p : rootProtos)
      if (p->scope)
        gcScopedProtos.push_back(p);
      else
        markRootProto(p);
  }
  if (curScope)
    markObj(scriptScopes[curScope].obj);
  for (const ScopeSwitch* s = scopeTop; s; s = s->up)
    if (s->prev)
      markObj(scriptScopes[s->prev].obj);
}

void JSRuntime::markRootProto(JSProto* p) {
  p->minorDirty = false;
  if (p->hasUnpinnedVals)
    for (JSVal v : p->vals)
      markVal(v);
  if (gcWeakCaches && !holdsCaches(p)) {
    gcColdProtos.push_back(p);
    return;
  }
  for (Upval* uv : p->sharedUpvals)
    if (uv && uv != JSProto::kMultiUpval())
      markUpval(uv);
  if (p->singleClosure)
    markClosure(p->singleClosure);
  for (const PropIC& ic : p->propICs)
    for (u8 i = 0; i < ic.count; i++) {
      if (ic.entries[i].proto)
        markObj(ic.entries[i].proto);
      if (isHeapVal(ic.entries[i].cachedVal))
        markVal(ic.entries[i].cachedVal);
    }
  for (const CallIC& ic : p->callICs)
    for (u8 i = 0; i < ic.count; i++)
      markVal(ic.targets[i]);
}

// The caches forget what nothing else holds, and code with pointers to it goes. Call targets that the compiler has
// read go to gcShells
void JSRuntime::dropDeadCaches() {
  std::vector<JSProto*> lost, victims;
  const auto lose = [&](JSProto* p) {
    if (p->jitSeen && !p->jitLost) {
      p->jitLost = true;
      lost.push_back(p);
    }
  };
  // What comes and goes all the time is not worth code of its own
  const auto empty = [&](auto& ic, JSProto* p) {
    ic.count = 0;
    if (!p->jitSeen)
      return;
    lose(p);
    ic.mega |= ++ic.losses >= 2;
    ic.icFlags = ic.mega ? 0 : 1;
  };
  bool anyPrunedProto = false;
  for (JSProto* p : gcColdProtos) {
    bool lostSharedUv = false;
    for (size_t u = 0; u < p->sharedUpvals.size(); u++) {
      Upval* uv = p->sharedUpvals[u];
      if (uv && uv != JSProto::kMultiUpval() && !(uv->flags & (GC_PIN | UV_STACK)) && !UpvalSlabPool::isMarkedBit(uv)) {
        p->sharedUpvals[u] = nullptr;
        lose(p);
        if (u < 64 && (p->sharedConstUvWatchedMask & (1ULL << u)))
          lostSharedUv = true;
      }
    }
    if (lostSharedUv) {
      p->sharedConstUvWatchedMask = 0;
      if (auto it = sharedConstUvDeps.find(p); it != sharedConstUvDeps.end()) {
        for (JSProto* d : it->second)
          addDepProto(victims, d);
        sharedConstUvDeps.erase(it);
      }
    }
    if (p->singleClosure && !isValMarked(fromPtr(TAG_FUNC, p->singleClosure))) {
      p->singleClosure = nullptr;
      p->singleClosurePinned = false;
      lose(p);
      if (p->singleClosureSpec) {
        p->singleClosureSpec = false;
        if (auto it = singleClosureDeps.find(p); it != singleClosureDeps.end()) {
          for (JSProto* d : it->second)
            addDepProto(victims, d);
          singleClosureDeps.erase(it);
        }
      }
    }
    for (PropIC& ic : p->propICs)
      for (u8 i = 0; i < ic.count; i++)
        if (const PropICEntry& e = ic.entries[i]; (e.proto && !(e.proto->flags & GC_PIN) && !ObjSlabPool::isMarkedBit(e.proto)) || !isValMarked(e.cachedVal))
          empty(ic, p);
    for (CallIC& ic : p->callICs)
      for (u8 i = 0; i < ic.count; i++)
        if (!isValMarked(ic.targets[i])) {
          if (p->jitSeen && canBeShell(ic.targets[i]))
            gcShells.push_back(asPtr<JSClosure>(ic.targets[i]));
          else
            empty(ic, p);
        }
    if (!p->hasUnpinnedVals && !p->singleClosure) {
      bool hasRoot = false;
      for (Upval* uv : p->sharedUpvals)
        if (uv && uv != JSProto::kMultiUpval()) {
          hasRoot = true;
          break;
        }
      if (!hasRoot)
        for (const PropIC& ic : p->propICs)
          for (u8 i = 0; i < ic.count; i++)
            if (ic.entries[i].proto || isHeapVal(ic.entries[i].cachedVal)) {
              hasRoot = true;
              break;
            }
      if (!hasRoot)
        for (const CallIC& ic : p->callICs)
          if (ic.count > 0) {
            hasRoot = true;
            break;
          }
      if (!hasRoot) {
        p->inRootProtos = false;
        anyPrunedProto = true;
      }
    }
  }
  gcColdProtos.clear();
  if (anyPrunedProto) {
    size_t w = 0;
    for (JSProto* p : rootProtos)
      if (p->inRootProtos)
        rootProtos[w++] = p;
    rootProtos.resize(w);
  }
  if (!gcWeakCaches)
    return;
  const auto dropPinned = [&](std::vector<JSVal>& pins) {
    size_t w = 0;
    for (JSVal v : pins)
      if (isTag(v, TAG_FUNC) && !isValMarked(v))
        lose(asPtr<JSClosure>(v)->proto);
      else
        pins[w++] = v;
    pins.resize(w);
  };
  dropPinned(jitPinnedRoots);
  for (ScriptScope& sc : scriptScopes)
    dropPinned(sc.pinned);
  if (!lost.empty())
    for (const auto& c : jitCode)
      if (std::any_of(c->uses.begin(), c->uses.end(), [](const JSProto* p) { return p->jitLost; }))
        for (const auto& m : c->made)
          if (isCodeOf(*c, m))
            victims.push_back(m.first);
  for (JSProto* p : lost)
    p->jitLost = false;
  invalidateProtos(victims);
}

// Functions of a global object that is gone never run again
void JSRuntime::dropScopedProtos() {
  for (const auto& p : protos)
    if (p && p->scope && !scriptScopes[p->scope].obj)
      p->held = false;
  for (auto it = evalCodes.begin(); it != evalCodes.end();)
    it = it->second.code->scope && !scriptScopes[it->second.code->scope].obj ? evalCodes.erase(it) : std::next(it);
  size_t w = 0;
  for (JSProto* p : rootProtos) {
    if (!p->scope || scriptScopes[p->scope].obj) {
      rootProtos[w++] = p;
      continue;
    }
    p->inRootProtos = false;
    p->minorDirty = false;
    p->singleClosure = nullptr;
    p->jitTried = true;
    std::fill(p->vals.begin(), p->vals.end(), JS_UNDEF);
    for (PropIC& ic : p->propICs)
      ic.count = 0;
    for (CallIC& ic : p->callICs)
      ic.count = 0;
  }
  rootProtos.resize(w);
}

void JSRuntime::scanOldObj(JSObject* cur) {
  u32 fl = cur->flags;
  JSObject* pr = cur->proto;
  if (__builtin_expect(pr && !(pr->flags & GC_PIN), 0))
    markObj(pr);
  u64 curNn = (!(fl & OBJ_DICT)) ? shapeNonNum[cur->shapeId] : 0ULL;
  if ((fl & OBJ_HAS_HEAP) || curNn) {
    if (__builtin_expect(!(fl & OBJ_DICT), 1)) {
      u32 n = shapeNslots[cur->shapeId];
      JSVal* sl = cur->slots;
      for (u32 i = 0; i < n; i++) {
        if (!(fl & OBJ_HAS_HEAP) && i < 64 && !(curNn & (1ULL << i)))
          continue;
        JSVal v = sl[i];
        if (v >= TAG_OBJ || isBigIntPtr(v))
          markVal(v);
      }
    } else {
      markObjDict(cur);
    }
  }
  if (__builtin_expect((fl & OBJ_MARK_EXTRA) != 0, 0))
    markObjExtra(cur);
}

void JSRuntime::scanOldArr(JSArray* a) {
  u32 afl = a->flags;
  if (afl & ARR_HAS_HEAP) {
    u32 dlen = std::min(a->len, a->cap);
    JSVal* data = a->data;
    for (u32 i = 0; i < dlen; i++) {
      JSVal v = data[i];
      if (v >= TAG_OBJ || isBigIntPtr(v))
        markVal(v);
    }
  }
  if (afl & ARR_BIG_SPARSE) {
    auto it = arrSparse.find(a);
    if (it != arrSparse.end())
      for (const auto& kv : it->second)
        markVal(kv.second);
  }
  if (afl & ARR_HAS_PROPS) {
    if (a->propsObj)
      markObj(a->propsObj);
  } else if (afl & ARR_RE_MATCH) {
    if (a->reInput)
      markStr(a->reInput);
  }
  markArrProto(a);
}

void JSRuntime::scanOldClosure(JSClosure* c) {
  if (c->props)
    markObj(c->props);
  if (c->superProto)
    markObj(c->superProto);
  if (c->superCtor >= TAG_OBJ)
    markVal(c->superCtor);
  if (c->homeObj >= TAG_OBJ)
    markVal(c->homeObj);
  if (c->upvals)
    for (u32 i = 0; i < c->nupvals; i++)
      markUpval(c->upvals[i]);
}

void JSRuntime::markRememberedCards() {
  objPool.forEachDirtyOld([&](JSObject* o) { scanOldObj(o); });
  arrPool.forEachDirtyOld([&](JSArray* a) { scanOldArr(a); });
  clPool.forEachDirtyOld([&](JSClosure* c) { scanOldClosure(c); });
  uvPool.forEachDirtyOld([&](Upval* u) { scanOldUpval(u); });
  strPool.forEachDirtyOld([&](JSString* s) {
    if (s->flags & STR_ROPE) {
      if (s->rope.left)
        markStr(s->rope.left);
      if (s->rope.right)
        markStr(s->rope.right);
      if (s->rope.tail)
        markStr(s->rope.tail);
    }
  });
  for (JSTypedArray* t : dirtyTAs) {
    if ((t->flags & (GC_LIVE | GC_MARK)) != (GC_LIVE | GC_MARK))
      continue;
    if (t->flags & TA_CUSTOM_PROTO) {
      auto it = exoticProtos.find(t);
      if (it != exoticProtos.end())
        markVal(it->second);
    }
    if (t->backing)
      markTyped(t->backing);
    if (t->bufferObj)
      markObj(t->bufferObj);
    if (t->namedProps)
      markObj(t->namedProps);
  }
  dirtyTAs.clear();
}

size_t JSRuntime::sweepOneObjChunk(bool buildFree) {
  if (buildFree)
    objPool.selectSparsestUnswept();
  return objPool.sweepOneChunk(
      GC_LIVE, GC_MARK | GC_PIN, GC_MARK,
      [&](JSObject& o) {
        if (__builtin_expect((o.flags & (OBJ_HAS_ACC | OBJ_HAS_META | OBJ_KEPT_META | OBJ_NATIVE | OBJ_DICT | OBJ_EXT_SLOTS | OBJ_EXOTIC_PROTO)) != 0, 0))
          finalizeSlowObj(o);
      },
      [](const JSObject&, u32 fl) {
        return (fl & (GC_PIN | OBJ_HAS_ACC | OBJ_HAS_META | OBJ_KEPT_META | OBJ_NATIVE | OBJ_DICT | OBJ_EXT_SLOTS | OBJ_EXOTIC_PROTO)) != 0;
      },
      buildFree, gcSweepSticky, !gcSweepSticky);
}

size_t JSRuntime::sweepOneClChunk(bool buildFree) {
  if (buildFree)
    clPool.selectSparsestUnswept();
  return clPool.sweepOneChunk(
      GC_LIVE, GC_MARK | GC_PIN, GC_MARK,
      [this](JSClosure& cl) {
        freeUpvals(cl);
        cl.upvals = nullptr;
        cl.nupvals = 0;
        cl.proto = nullptr;
        cl.native = nullptr;
        cl.props = nullptr;
        cl.superCtor = JS_UNDEF;
        cl.superProto = nullptr;
        cl.homeObj = JS_UNDEF;
      },
      [](const JSClosure& cl, u32 fl) { return (fl & GC_PIN) != 0 || (cl.upvals && cl.upvals != cl.inlineUpvals); },
      buildFree, gcSweepSticky, !gcSweepSticky);
}

void JSRuntime::finishAllLazySweeps() {
  waitConcurrentSweep();
  drainSweptObjs(true);
  drainSweptArrs(true);
  drainSweptStrs(true);
  while (objPool.hasUnswept())
    sweepOneObjChunk(false);
  while (arrPool.hasUnswept())
    sweepOneArrChunk(false);
  while (strPool.hasUnswept())
    sweepOneStrChunk(false);
  while (clPool.hasUnswept())
    sweepOneClChunk(false);
  while (uvPool.hasUnswept())
    sweepOneUvChunk(false);
}

void JSRuntime::sweepLazyBackground(u32 budget) {
  for (u32 i = 0; i < budget; i++) {
    size_t no = objPool.unsweptChunks.size(), na = arrPool.unsweptChunks.size(), ns = strPool.unsweptChunks.size(),
           nc = clPool.unsweptChunks.size(), nu = uvPool.unsweptChunks.size();
    size_t mx = std::max({no, na, ns, nc, nu});
    if (!mx)
      return;
    if (no == mx)
      sweepOneObjChunk(true);
    else if (na == mx)
      sweepOneArrChunk(true);
    else if (ns == mx)
      sweepOneStrChunk(true);
    else if (nc == mx)
      sweepOneClChunk(true);
    else
      sweepOneUvChunk(true);
  }
}

// Calls leave old addresses in their frames. Later ones come to the same place, and what they do not write in their own
// frames would be found as values by a collection in there. So that is cleared around each, see collectDue()
[[gnu::noinline]] void JSRuntime::clearStackBelow() {
  volatile uintptr_t old[4096 / sizeof(uintptr_t)];
  for (volatile uintptr_t& w : old)
    w = 0;
}

[[gnu::noinline]] void JSRuntime::collectGC(bool forceMajor) {
  if (!jitOuter)
    return runGC(forceMajor);
#if defined(__GNUC__) && !defined(__rivr__)
  __builtin_unwind_init();  // saves the registers that belong to the callers
#else
  std::jmp_buf regs;
  (void)setjmp(regs);
#endif
  runGC(forceMajor);
  gcStackFrom = 0;
  clearStackBelow();
}

[[gnu::noinline]] void JSRuntime::runGC(bool forceMajor) {
  const u64 gcBeginNs = vmThreadNs();
  if (jitOuter && !gcStackFrom)
    gcStackFrom = vmCurrentStackPtr();  // the frame that called this one is above, with the registers
  for (MatchText& t : matchTexts)
    if (t.str)
      t = MatchText();
  for (auto& k : noKeys)
    k = {};
  if (__builtin_expect(jitCodeReady(), 0))
    installAsyncJit();
  std::free(std::exchange(gcSpare.p, nullptr));  // for the lists of cells to mark
  // Finish any remaining unswept chunks from previous GC before setting new mark bits.
  finishAllLazySweeps();
  ObjSlabPool::syncBump(objBumpStart, objBump);
  ArraySlabPool::syncBump(arrBumpStart, arrBump);
  StrSlabPool::syncBump(strBumpStart, strBump);
  ClosureSlabPool::syncBump(clBumpStart, clBump);
  UpvalSlabPool::syncBump(uvBumpStart, uvBump);

  size_t oldChunks = objPool.oldChunkCount() + arrPool.oldChunkCount() + strPool.oldChunkCount() +
                     clPool.oldChunkCount() + uvPool.oldChunkCount();
  size_t majorObjLimit = std::clamp<size_t>(gcLastMajorLive * 3, gcMinObjThreshold, gcMaxObjThreshold);
  size_t majorChunkLimit = gcLastMajorChunks * 2 + 48;
  size_t majorElemLimit = std::max(gcLastMajorElems, gcMinByteThreshold) * 2;
  gcOldElems += std::exchange(oldTextGrowth, 0);
  const bool onlyBytes = allocSinceGC < gcThreshold && allocBytes >= gcByteThreshold;
  bool skipMinor = gcHighSurvival && gcHighSurvMajors < 32u && gcLastMajorLive >= gcMinObjThreshold;
  // Old cells that died are only seen by a major collection, also if no further ones get old
  gcCellsSinceMajor += allocSinceGC;
  gcBytesSinceMajor += allocBytes;
  const bool oldWaits = (gcOldLive >= gcMinObjThreshold || gcOldElems >= gcMinByteThreshold) && gcCellsSinceMajor / gcOldWait >= gcOldLive &&
                        (gcCellsSinceMajor * sizeof(JSObject) + gcBytesSinceMajor) / gcOldWait >= gcOldElems;
  bool isMajor = forceMajor || memoryLow || oldWaits || shapes.live >= shapeSweepAt || !gcMarksSticky || gcMajorRuns == 0 || skipMinor || gcOldLive >= majorObjLimit || gcOldElems >= majorElemLimit ||
                 oldChunks >= majorChunkLimit || taAllocBytes >= (32u << 20) ||
                 (gcOldLive + taPool.live + biPool.live) >= (gcHardMaxObjs * 3) / 4;
  if (std::exchange(gcWasMajor, isMajor) || gcStress)
    giveMemoryBack();
  objPool.nTaken = arrPool.nTaken = strPool.nTaken = clPool.nTaken = uvPool.nTaken = 0;
  if (isMajor && skipMinor)
    gcHighSurvMajors++;
  else if (!isMajor)
    gcHighSurvMajors = 0;

  size_t prevAlloc = allocSinceGC;
  gcRuns++;
  if (isMajor)
    gcMajorRuns++, gcCellsSinceMajor = gcBytesSinceMajor = 0;
  else
    gcMinorRuns++;
  gcMarkedLive = gcMarkedElems = 0;
  valArr = nullptr;
  if (isMajor) {
    if (gcMarksSticky) {
      objPool.clearAllMarksForMajor();
      arrPool.clearAllMarksForMajor();
      strPool.clearAllMarksForMajor();
      clPool.clearAllMarksForMajor();
      uvPool.clearAllMarksForMajor();
      if (taPool.live)
        taPool.clearFlagMask(GC_LIVE, GC_MARK);
      if (biPool.live)
        biPool.clearFlagMask(GC_LIVE, GC_MARK);
    }
    dirtyTAs.clear();
  }

  hostMarked.clear();
  // Batch all remembered-card & root pushes before draining the mark stack once
  gcMarking = true;
  if (!isMajor) {
    markRememberedCards();
    for (JSObject* fo : liveFinRegs) {
      if (!ObjSlabPool::isMarkedBit(fo))
        continue;
      auto* fr = static_cast<JSFinalizationReg*>(fo->nativeData);
      markVal(fr->cleanupCb);
      for (const auto& e : fr->entries)
        markVal(e.held);
    }
  }
  for (const auto& r : realms)
    if (r)
      r->marked = false;
  markAllRoots(!isMajor);
  gcMarking = false;
  drainMarkQ(!isMajor);

  // Ephemeron fixed-point marking for live WeakMaps & objects of the host
  if (!liveWeakMaps.empty() || hostMarkStep || !scriptScopeIds.empty()) {
    for (bool chg = true; chg;) {
      chg = false;
      for (const auto& so : scriptScopeIds)
        if (ObjSlabPool::isMarkedBit(so.first)) {
          const ScriptScope& sc = scriptScopes[so.second];
          if (Realm* r = sc.realm ? realms[sc.realm].get() : nullptr; r && !r->marked) {
            r->marked = chg = true;
            markIntrinsics(r->own);
            markObj(r->globals);
            for (const auto& c : r->copies)
              markVal(c.second);
            for (const auto& c : r->callees) {
              markVal(c.first);
              markVal(c.second);
            }
          }
          if (isHeapVal(sc.self) && !isValMarked(sc.self)) {
            markVal(sc.self);
            chg = true;
          }
          for (const auto& g : sc.gids)
            if (isHeapVal(globals[g.second]) && !isValMarked(globals[g.second])) {
              markVal(globals[g.second]);
              chg = true;
            }
          for (JSVal v : sc.pinned)
            if (holdsPinned(v) && !isValMarked(v)) {
              markVal(v);
              chg = true;
            }
        }
      chg |= markModules(this, false, true);
      for (size_t i = 0; i < gcScopedProtos.size();)
        if (JSProto* p = gcScopedProtos[i]; scriptScopes[p->scope].obj && ObjSlabPool::isMarkedBit(scriptScopes[p->scope].obj)) {
          gcScopedProtos[i] = gcScopedProtos.back();
          gcScopedProtos.pop_back();
          markRootProto(p);
          chg = true;
        } else {
          i++;
        }
      for (size_t wi = 0; wi < liveWeakMaps.size(); wi++) {
        JSObject* wo = liveWeakMaps[wi];
        if (!ObjSlabPool::isMarkedBit(wo))
          continue;
        auto* wm = static_cast<JSWeakMap*>(wo->nativeData);
        for (const auto& e : wm->entries) {
          if (isValMarked(e.first) && !isValMarked(e.second)) {
            markVal(e.second);
            chg = true;
          }
        }
      }
      if (hostMarkStep) {
        gcMarking = true;
        chg |= hostMarkStep(this, hostMarkData);
        gcMarking = false;
        drainMarkQ(!isMajor);
      }
    }
  }
  // Prune dead weak containers on BOTH minor and major GCs before inspecting
  // their nativeData (sticky markBits stay 1 for live old containers on minor GC).
  auto pruneWeakVec = [](std::vector<JSObject*>& vec) {
    size_t w = 0;
    for (size_t i = 0; i < vec.size(); i++)
      if (ObjSlabPool::isMarkedBit(vec[i]))
        vec[w++] = vec[i];
    vec.resize(w);
  };
  dropDeadCaches();
  const size_t nScopes = scriptScopeIds.size();
  for (auto it = scriptScopeIds.begin(); it != scriptScopeIds.end();)
    if (!ObjSlabPool::isMarkedBit(it->first)) {
      ScriptScope& sc = scriptScopes[it->second];
      for (const auto& g : sc.gids) {
        globals[g.second] = JS_TDZ;
        deadGlobals[it->second].push_back(g.second);
      }
      if (sc.realm)
        forgetRealm(sc.realm);
      sc = ScriptScope{};
      it = scriptScopeIds.erase(it);
    } else {
      ++it;
    }
  if (scriptScopeIds.size() != nScopes) {
    dropScopedProtos();
    dropModules(this);
  }
  if (isHeapVal(placedVal) && !isValMarked(placedVal))
    placedVal = JS_TDZ;
  pruneWeakVec(liveWeakMaps);
  pruneWeakVec(liveWeakSets);
  pruneWeakVec(liveWeakRefs);
  pruneWeakVec(liveFinRegs);

  for (JSObject* wo : liveWeakMaps) {
    auto& mp = static_cast<JSWeakMap*>(wo->nativeData)->entries;
    for (auto it = mp.begin(); it != mp.end();)
      if (!isValMarked(it->first))
        it = mp.erase(it);
      else
        ++it;
  }
  for (JSObject* wo : liveWeakSets) {
    auto& st = static_cast<JSWeakSet*>(wo->nativeData)->entries;
    for (auto it = st.begin(); it != st.end();)
      if (!isValMarked(*it))
        it = st.erase(it);
      else
        ++it;
  }
  for (JSObject* wo : liveWeakRefs) {
    auto* wr = static_cast<JSWeakRef*>(wo->nativeData);
    if (wr->target != JS_UNDEF && !isValMarked(wr->target))
      wr->target = JS_UNDEF;
  }
  for (JSObject* fo : liveFinRegs) {
    auto* fr = static_cast<JSFinalizationReg*>(fo->nativeData);
    for (auto& e : fr->entries) {
      if (e.hasToken && !isValMarked(e.token)) {
        fr->lastOf.erase(e.token);
        e.hasToken = false;
        e.token = JS_UNDEF;
      }
      if (e.target != JS_UNDEF && !isValMarked(e.target)) {
        Microtask mt;
        mt.kind = JOB_CALL_ARGS;
        mt.fn = fr->cleanupCb;
        mt.addArg(e.held);
        microtasks.push_back(std::move(mt));
        fr->drop(e);
      }
    }
    fr->compact();
  }
  // Prune unmarked PK_PROTO entries in megaGetCache (sticky markBits stay valid on minor GC)
  sweepMegaCaches();
  if (!constObjDeps.empty()) {
    for (auto it = constObjDeps.begin(); it != constObjDeps.end();)
      if (!ObjSlabPool::isMarkedBit(it->first))
        it = constObjDeps.erase(it);
      else
        ++it;
  }
  bool anyPrErased = false;
  for (auto it = protoRootShapes.begin(); it != protoRootShapes.end();) {
    if (!ObjSlabPool::isMarkedBit(it->first)) {
      clearDeadProtoRootShape(it->second);
      it = protoRootShapes.erase(it);
      anyPrErased = true;
    } else {
      ++it;
    }
  }
  if (anyPrErased)
    std::fill(std::begin(protoRootCache), std::end(protoRootCache), ProtoRootCacheEnt{});
#ifdef RIVR_JS_WASM
  if (isMajor)
    sweepWasmExternRefs(this);
#endif
  if (hostPostGcSweep)
    hostPostGcSweep(this, hostMarkData);

  keepShells();
  if (isMajor)
    dropDeadFunctions();
  if (isMajor && (shapes.live >= shapeSweepAt || gcStress))
    sweepShapes();
  if (isMajor && unusedPrivSets.size() >= privSweepAt)
    sweepPrivSets();

  // Weak-sweep shortStrCache while mark bits are valid so live short strings survive GC
  if (shortStrCacheDirty && shortStrCache) {
    bool anyLive = false;
    for (auto& e : shortStrCache->entries) {
      if (e.val) {
        if (!(e.val->flags & GC_PIN) && !StrSlabPool::isMarkedBit(e.val)) {
          e.key = 0;
          e.val = nullptr;
        } else {
          anyLive = true;
        }
      }
    }
    shortStrCacheDirty = anyLive;
  }

  // Decide whether this sweep keeps sticky markBits (for minor GC) or clears them off-thread (high-survival major mode)
  bool nextSkipsMinor = isMajor && gcHighSurvival && gcHighSurvMajors < 32u && gcMarkedLive >= gcMinObjThreshold;
  gcSweepSticky = !nextSkipsMinor;
  gcMarksSticky = gcSweepSticky;
  u32 taBiClearMask = gcSweepSticky ? 0u : GC_MARK;

  // Begin lazy per-chunk sweeping (minor GC sweeps ONLY chunks with hasYoung == 1; sticky markBits preserved)
  objBump = objEnd = objBumpStart = nullptr;
  objPool.beginLazySweep(!isMajor);
  allocSinceGC = 0;
  allocBytes = 0;
  if (objPool.nEmpty()) {
    JSObject* mem = objPool.allocChunk();
    objBump = objBumpStart = mem;
    objEnd = mem + objPool.chunkSize();
    allocSinceGC += objPool.chunkSize();
  }
  arrBump = arrEnd = arrBumpStart = nullptr;
  if (!arrPool.chunks.empty()) {
    arrPool.beginLazySweep(!isMajor);
    if (arrPool.nEmpty()) {
      JSArray* mem = arrPool.allocChunk();
      arrBump = arrBumpStart = mem;
      arrEnd = mem + arrPool.chunkSize();
      allocSinceGC += arrPool.chunkSize();
    }
  }
  if (taPool.live && (isMajor || taAllocSinceGC > 0)) {
    taPool.sweep(GC_LIVE, GC_MARK | GC_PIN, taBiClearMask, [&](JSTypedArray& t) { finalizeTa(t); });
    taAllocSinceGC = 0;
    if (isMajor)
      taAllocBytes = 0;
  }
  strBump = strEnd = strBumpStart = nullptr;
  if (!strPool.chunks.empty()) {
    strPool.beginLazySweep(!isMajor);
    if (strPool.nEmpty()) {
      JSString* mem = strPool.allocChunk();
      strBump = strBumpStart = mem;
      strEnd = mem + strPool.chunkSize();
      allocSinceGC += strPool.chunkSize();
    }
  }
  clBump = clEnd = clBumpStart = nullptr;
  if (!clPool.chunks.empty()) {
    clPool.beginLazySweep(!isMajor);
    if (clPool.nEmpty()) {
      JSClosure* mem = clPool.allocChunk();
      clBump = clBumpStart = mem;
      clEnd = mem + clPool.chunkSize();
      allocSinceGC += clPool.chunkSize();
    }
  }
  uvBump = uvEnd = uvBumpStart = nullptr;
  if (!uvPool.chunks.empty()) {
    uvPool.beginLazySweep(!isMajor);
    if (uvPool.nEmpty()) {
      Upval* mem = uvPool.allocChunk();
      uvBump = uvBumpStart = mem;
      uvEnd = mem + uvPool.chunkSize();
      allocSinceGC += uvPool.chunkSize();
    }
  }
  if (biPool.live && (isMajor || biAllocSinceGC > 0)) {
    biPool.sweep(GC_LIVE, GC_MARK | GC_PIN, taBiClearMask, [](JSBigInt& b) {
      std::free(b.limbs);
      b.limbs = nullptr;
      b.len = b.neg = 0;
    });
    biAllocSinceGC = 0;
  }

  size_t infantFastCap = std::min<size_t>(gcInfantObjCap * 3, gcMaxObjThreshold);
  const u64 gcEndNs = vmThreadNs(), pauseNs = gcEndNs - gcBeginNs, scriptNs = gcBeginNs - std::exchange(gcLastEndNs, gcEndNs);
  size_t arrBytes = arrPool.chunks.size() * ArraySlabPool::ALIGN;
  size_t otherBytes = objPool.chunks.size() * ObjSlabPool::ALIGN + strPool.chunks.size() * StrSlabPool::ALIGN;
  if (arrBytes > otherBytes * 4 && prevAlloc >= gcMinObjThreshold && gcMarkedLive * 16 < prevAlloc)
    infantFastCap = std::min<size_t>(infantFastCap, std::max<size_t>(gcMinObjThreshold, (32u << 20) / sizeof(JSArray)));
  if (isMajor) {
    if (gcMarkedLive * 2 <= gcOldLive || gcMarkedElems * 2 < gcOldElems)
      gcOldWait = 4;
    else if (oldWaits)
      gcOldWait = std::min<size_t>(gcOldWait * 2, 64);
    gcOldLive = gcMarkedLive;
    gcLastMajorLive = gcMarkedLive;
    gcOldElems = gcLastMajorElems = gcMarkedElems;
    gcPeakLive = std::max(gcPeakLive, gcLastMajorLive);
    gcPeakElems = std::max(gcPeakElems, gcLastMajorElems);
    gcLastMajorChunks = objPool.activeChunkCount() + arrPool.activeChunkCount() + strPool.activeChunkCount() +
                        clPool.activeChunkCount() + uvPool.activeChunkCount();
    size_t liveAll = gcOldLive + taPool.live + biPool.live;
    if (nextSkipsMinor) {
      gcThreshold =
          vmAdaptiveGcThreshold(liveAll, gcMinObjThreshold, gcMaxObjThreshold, 5, prevAlloc, gcThreshold, gcInfantObjCap);
    } else {
      gcHighSurvival = false;
      size_t cap = (prevAlloc >= gcMinObjThreshold && liveAll * 16 < prevAlloc) ? infantFastCap : gcInfantObjCap;
      gcThreshold = prevAlloc >= gcMinObjThreshold && liveAll * 4 < prevAlloc ? std::clamp(gcThreshold, gcMinObjThreshold, cap)
                                                                              : vmAdaptiveGcThreshold(liveAll, gcMinObjThreshold, cap, 2);
    }
    if (liveAll > gcMaxObjThreshold && !gcStress)
      gcThreshold = std::max(gcThreshold, liveAll >> 1);
    gcByteThreshold =
        vmAdaptiveGcThreshold(liveAll * sizeof(JSObject), gcMinByteThreshold, gcMaxByteThreshold, 5);
    gcByteThreshold = std::max(gcByteThreshold, gcOldElems);
  } else {
    gcOldLive += gcMarkedLive;
    gcOldElems += gcMarkedElems;
    if (onlyBytes) {
      // says nothing about the number of cells
    } else if (prevAlloc >= gcMinObjThreshold && gcMarkedLive * 16 < prevAlloc) {
      gcHighSurvival = false;
      // New cells in memory that is still in the cache are far cheaper, so there are only as many of them that the
      // collections take a few percent of the time
      if (pauseNs > scriptNs / 16)
        gcThreshold = std::min<size_t>(infantFastCap, std::max<size_t>(gcThreshold * 2, gcMinObjThreshold * 2));
      else if (pauseNs < scriptNs / 48)
        gcThreshold = std::max<size_t>(gcThreshold / 2, gcMinObjThreshold);
    } else if (prevAlloc >= gcMinObjThreshold && gcMarkedLive * 4 < prevAlloc) {
      gcHighSurvival = false;
      gcThreshold = std::min<size_t>(gcInfantObjCap, std::max<size_t>(gcThreshold * 2, gcMinObjThreshold * 2));
    } else if (prevAlloc >= gcMinObjThreshold && gcMarkedLive * 2 >= prevAlloc && gcLastMajorLive >= gcMinObjThreshold) {
      gcHighSurvival = true;
      gcHighSurvMajors = 0;
      size_t liveAll = gcOldLive + taPool.live + biPool.live;
      gcThreshold = std::clamp<size_t>(liveAll * 4, gcInfantObjCap, gcMaxObjThreshold);
    } else {
      gcHighSurvival = false;
      gcThreshold = std::clamp<size_t>(gcMarkedLive * 2, gcMinObjThreshold, gcInfantObjCap);
    }
    gcByteThreshold = std::max(gcMinByteThreshold, gcOldElems / 2);
  }
  size_t liveAll = gcOldLive + taPool.live + biPool.live;
  if (liveAll > gcHardMaxObjs && !isMajor) {
    runGC(true);
    return;
  }
  if (liveAll + propNames.size() + shapes.size() > gcHardMaxObjs) {
    gcStackFrom = 0;
    gcThreshold = std::max<size_t>(liveAll / 16, 4096);
    throwOutOfMemory(true);
  }
  const auto bytes = [](const auto& pool) { return pool.chunks.size() * pool.ALIGN; };
  const size_t cells = bytes(objPool) + bytes(arrPool) + bytes(strPool) + bytes(clPool) + bytes(uvPool);
  if (!gcSpare.p) {
    std::free(gcSpare.p);
    // Not touched, so it only takes addresses. Less of it has to do if there is not so much
    for (gcSpare.size = cells / 16; !(gcSpare.p = std::malloc(gcSpare.size)) && gcSpare.size > 4096;)
      gcSpare.size /= 2;
  }
  takeReserves();
  memoryLow = memoryLow && (objPool.reserveOpen || arrPool.reserveOpen || strPool.reserveOpen || clPool.reserveOpen || uvPool.reserveOpen);
  if (memoryLow)
    gcThreshold = std::min(gcThreshold, std::max<size_t>(liveAll / 16, 4096));
  launchConcurrentSweep();
}

// Before a helper that allocates: here are only few frames, and nothing old in them
[[gnu::noinline]] void JSRuntime::collectDue() {
  if (!isGcNow(3))
    return;
  clearStackBelow();
  collectGC(false);
}

[[gnu::noinline, gnu::cold]] void JSRuntime::spreadRe(JSObject* o) {
  const double at = bareRe(o)->lastIndex;
  o->flags &= ~OBJ_ODD;
  storeOwn(o, propLastIndex, fromNum(at), nullptr);
  propMeta[o][propLastIndex] = PropMeta{true, false, false};
  o->flags |= OBJ_HAS_META;
  ensureObjSlowSet(o);
  ObjSlabPool::markSlow(o);
}

[[gnu::noinline, gnu::cold]] int JSRuntime::mappedArgIdx(const JSObject* o, u32 pid) const {
  if (pid >= propNames.size() || propIsSym[pid])
    return -1;
  const std::string& nm = propNames[pid];
  if (nm.empty() || nm[0] < '0' || nm[0] > '9' || (nm.size() > 1 && nm[0] == '0'))
    return -1;
  size_t v = 0;
  for (char c : nm) {
    if (c < '0' || c > '9')
      return -1;
    v = v * 10 + (size_t)(c - '0');
    if (v > 65535)
      return -1;
  }
  auto* ma = static_cast<const JSMappedArgs*>(o->nativeData);
  return (v < ma->cells.size() && ma->cells[v] != nullptr) ? (int)v : -1;
}

[[gnu::noinline, gnu::cold]] bool JSRuntime::getMappedArg(const JSObject* o, u32 pid, JSVal& out) const {
  int mi = mappedArgIdx(o, pid);
  if (mi < 0)
    return false;
  out = static_cast<const JSMappedArgs*>(o->nativeData)->cells[(size_t)mi]->val;
  return true;
}

[[gnu::noinline, gnu::cold]] int JSRuntime::setMappedArg(JSObject* o, u32 pid, JSVal val) {
  int mi = mappedArgIdx(o, pid);
  if (mi < 0)
    return -1;
  if ((o->flags & (OBJ_HAS_META | OBJ_ARGS_META)) && !isPropWritable(o, pid))
    return 0;
  static_cast<JSMappedArgs*>(o->nativeData)->cells[(size_t)mi]->val = val;
  wbUpvalVal(static_cast<JSMappedArgs*>(o->nativeData)->cells[(size_t)mi], val);
  return 1;
}

// The element gets its own value in place of that of the parameter
Upval* JSRuntime::unmapArg(JSObject* o, u32 pid) {
  const int mi = (o->flags & OBJ_NATIVE) && o->nativeKind == NK_ARGS ? mappedArgIdx(o, pid) : -1;
  if (mi < 0)
    return nullptr;
  Upval* cell = std::exchange(static_cast<JSMappedArgs*>(o->nativeData)->cells[(size_t)mi], nullptr);
  storeOwn(o, pid, cell->val, nullptr);
  return cell;
}

// Strict arguments objects get their accessor `callee` when somebody looks at it
[[gnu::noinline, gnu::cold]] void JSRuntime::makeArgsCallee(JSObject* o) {
  if (!(o->flags & OBJ_ARGS_META) || accessors.count(o))
    return;
  std::vector<u32> ord = objOwnKeys(o);
  ord.insert(std::find(ord.begin(), ord.end(), propSymIterator), propCallee);
  ownPropOrder[o] = std::move(ord);
  Accessor& acc = accessors[o][propCallee];
  acc.getter = acc.setter = throwTypeErrorFn;
  wbObj(o);
}

void JSRuntime::recordOwnKey(JSObject* o, u32 pid) {
  auto it = ownPropOrder.find(o);
  if (it == ownPropOrder.end()) {
    auto& ord = ownPropOrder[o];
    ord = objOwnKeys(o);
    if (std::find(ord.begin(), ord.end(), pid) == ord.end())
      ord.push_back(pid);
  } else {
    auto& ord = it->second;
    if (std::find(ord.begin(), ord.end(), pid) == ord.end())
      ord.push_back(pid);
  }
}

std::vector<u32> JSRuntime::objAllOwnKeys(const JSObject* o, bool includeStr, bool includeSym) const {
  std::vector<u32> raw;
  if (__builtin_expect(bareRe(o) != nullptr, 0))
    const_cast<JSRuntime*>(this)->spreadRe(const_cast<JSObject*>(o));
  if (o->flags & OBJ_HAS_ACC) {
    const_cast<JSRuntime*>(this)->findAccessors(const_cast<JSObject*>(o), propCallee);
    auto oit = ownPropOrder.find(const_cast<JSObject*>(o));
    if (oit != ownPropOrder.end())
      raw = oit->second;
    else
      raw = objOwnKeys(o);
    auto ait = accessors.find(const_cast<JSObject*>(o));
    if (ait != accessors.end()) {
      for (const auto& kv : ait->second)
        if (std::find(raw.begin(), raw.end(), kv.first) == raw.end())
          raw.push_back(kv.first);
    }
  } else if (o->flags & OBJ_DICT) {
    raw = asDict(o)->orderedKeys();
  } else {
    raw = shapes[o->shapeId].propOrder;
  }
  std::vector<std::pair<u32, u32>> idxKeys;
  std::vector<u32> strKeys;
  std::vector<u32> symKeys;
  strKeys.reserve(raw.size());
  for (u32 pid : raw) {
    u8 sk = propIsSym[pid];
    if (sk >= 2)
      continue;
    if (sk == 0) {
      if (!includeStr)
        continue;
      u32 aidx = 0;
      if (isArrayIndexPid(pid, aidx))
        idxKeys.push_back({aidx, pid});
      else
        strKeys.push_back(pid);
    } else if (includeSym) {
      symKeys.push_back(pid);
    }
  }
  if (idxKeys.size() > 1)
    std::sort(idxKeys.begin(), idxKeys.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  std::vector<u32> out;
  out.reserve(idxKeys.size() + strKeys.size() + symKeys.size());
  for (const auto& kv : idxKeys)
    out.push_back(kv.second);
  for (u32 pid : strKeys)
    out.push_back(pid);
  for (u32 pid : symKeys)
    out.push_back(pid);
  return out;
}

void JSRuntime::convertToDict(JSObject* o) {
  if (__builtin_expect(o->flags & OBJ_CONST_FOLDED, 0))
    noteConstObjMut(o);
  if (o->flags & OBJ_DICT)
    return;
  shapes[o->shapeId].sawTrans = true;
  if (__builtin_expect(shapes[o->shapeId].objSlotTargetWatched, 0))
    invalidateObjSlotTarget(o->shapeId);
  const Shape& sh = shapes[o->shapeId];
  size_t cap = 64;
  while (cap < (size_t)sh.nslots * 2)
    cap *= 2;
  JSDict* d = new JSDict(cap);
  for (u32 pid : sh.propOrder) {
    u32 sl = sh.propSlot.find(pid);
    if (sl != SmallU32Map::EMPTY)
      d->set(pid, o->slots[sl]);
  }
  freeObjExtSlots(*o);
  o->slots = reinterpret_cast<JSVal*>(d);
  o->cap = 0;
  o->shapeId = dictShapeId;
  o->flags = (o->flags & ~(OBJ_EXT_SLOTS | OBJ_POOLED_SLOTS)) | OBJ_DICT;
  if (o->flags & OBJ_KEPT_META)
    o->flags |= OBJ_HAS_META;  // the shape told what is hidden
  ObjSlabPool::markSlow(o);
}

void JSRuntime::rehashPropTbl(size_t ncap) {
  std::vector<PropBucket> nt(ncap, PropBucket{0, ~0u});
  size_t mask = ncap - 1;
  for (const PropBucket& b : propTbl) {
    if (b.pid == ~0u)
      continue;
    size_t p = b.hash & mask;
    while (nt[p].pid != ~0u)
      p = (p + 1) & mask;
    nt[p] = b;
  }
  propTbl = std::move(nt);
}

// The id of a name or ~0u, `p` is its place in the table
u32 JSRuntime::findPropView(const char* s, u32 len, u32 h, size_t& p) const {
  const size_t mask = propTbl.size() - 1;
  for (p = h & mask; propTbl[p].pid != ~0u; p = (p + 1) & mask) {
    const PropBucket& b = propTbl[p];
    if (b.hash == h) {
      const JSString* ps = propStrs[b.pid];
      if (ps->len == len && vmStrBytesEq(ps->data, s, len))
        return b.pid;
    }
  }
  return ~0u;
}

bool JSRuntime::isNamedIndex(uint64_t i) const {
  if (i < countof(numPropIds) && numPropIds[i] != ~0u)
    return true;
  char buf[24];
  const u32 len = (u32)(std::to_chars(buf, buf + sizeof buf, i).ptr - buf);
  size_t at;
  return findPropView(buf, len, vmHashBytes(buf, len), at) != ~0u;
}

u32 JSRuntime::internPropView(const char* s, u32 len, u32 h) {
  size_t p;
  if (const u32 pid = findPropView(s, len, h, p); pid != ~0u)
    return pid;
  if ((propTblCount + 1) * 3 >= propTbl.size() * 2) {
    rehashPropTbl(propTbl.size() * 2);
    const size_t mask = propTbl.size() - 1;
    p = h & mask;
    while (propTbl[p].pid != ~0u)
      p = (p + 1) & mask;
  }
  u32 pid = (u32)propNames.size();
  if (pid >= 0x7FFFFFFFu)
    throwOutOfMemory();
  propNames.emplace_back(s, len);
  JSString* js = (len == 0 && emptyStr)                                          ? emptyStr
                 : (len == 1 && (uint8_t)s[0] < 128 && asciiStrs[(uint8_t)s[0]]) ? asciiStrs[(uint8_t)s[0]]
                                                                                 : newStringRaw(s, len, true);
  js->cachedPid = pid;
  propStrs.push_back(js);
  propIsSym.push_back(!hiddenPrefix.empty() && std::string_view(s, len).substr(0, hiddenPrefix.size()) == hiddenPrefix ? 3 : 0);
  propSymId.push_back(0);
  u32 arrIdx = UINT32_MAX;
  if (len >= 1 && len <= 10 && s[0] >= '0' && s[0] <= '9') {
    if (len == 1) {
      arrIdx = (u32)(s[0] - '0');
    } else if (s[0] != '0') {
      uint64_t v = 0;
      bool okIdx = true;
      for (u32 i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') {
          okIdx = false;
          break;
        }
        v = v * 10 + (uint64_t)(s[i] - '0');
      }
      if (okIdx && v < 4294967295ULL)
        arrIdx = (u32)v;
    }
  }
  propArrIdx.push_back(arrIdx);
  propTbl[p] = PropBucket{h, pid};
  propTblCount++;
  return pid;
}

[[gnu::noinline]] u32 JSRuntime::internProp(std::string_view s) {
  return internPropView(s.data(), (u32)s.size(), vmHashBytes(s.data(), s.size()));
}

u32 JSRuntime::propKeyId(JSVal k) {
  if (isSym(k))
    return symbols[asSym(k)].propId;
  if (isTag(k, TAG_STR)) {
    JSString* s = asPtr<JSString>(k);
    if (s->cachedPid != ~0u)
      return s->cachedPid;
    if (__builtin_expect(s->flags & STR_ROPE, 0))
      flattenRope(s);
    u32 h = jsStrHash(s);
    u32 pid = internPropView(s->data, s->len, h);
    s->cachedPid = pid;
    return pid;
  }
  if (isNum(k)) {
    double d = asNum(k);
    u32 idx = (u32)d;
    if (idx < countof(numPropIds) && (double)idx == d) {
      u32 pid = numPropIds[idx];
      if (__builtin_expect(pid != ~0u, 1))
        return pid;
      char buf[16];
      auto [e, ec] = std::to_chars(buf, buf + sizeof(buf), idx);
      pid = internPropView(buf, (u32)(e - buf), vmHashBytes(buf, (size_t)(e - buf)));
      numPropIds[idx] = pid;
      return pid;
    }
  }
  if (isObjectLike(k)) {
    k = toPrimitive(k, "string");
    if (isSym(k))
      return symbols[asSym(k)].propId;
  }
  std::string str = toString(k);
  return internPropView(str.data(), (u32)str.size(), vmHashBytes(str.data(), str.size()));
}

JSVal JSRuntime::newBigInt(const VmBigInt& bn, bool pin) {
  markHasBigInt();
  if (bn.isZero())
    return JS_BIGINT_ZERO;
  allocSinceGC++;
  biAllocSinceGC++;
  JSBigInt* b = biPool.alloc();
  b->len = (u32)bn.d.size();
  b->limbs = (uint32_t*)std::malloc(b->len * sizeof(uint32_t));
  memcpy(b->limbs, bn.d.data(), b->len * sizeof(uint32_t));
  b->neg = bn.neg ? 1u : 0u;
  b->flags = GC_LIVE | (pin ? GC_PIN : 0u);
  return fromBigIntPtr(b);
}

// A new buffer takes the memory of `from`, which is detached; without room for more bytes nothing happens
JSObject* JSRuntime::moveArrayBuffer(JSObject* from, u32 byteLen, bool resizable, u32 maxByteLen) {
  const u32 allocLen = resizable ? std::max(byteLen, maxByteLen) : byteLen;
  JSVal root = fromPtr(TAG_OBJ, from);
  GcFrame gf{gcTop, &root, 1};
  gcTop = &gf;
  JSObject* o = newObject(0, abProto);
  gcTop = gf.prev;
  auto* ab = asNative<JSArrayBuffer, NK_ARRAYBUFFER>(from);
  const u32 had = ab->resizable ? ab->maxByteLen : ab->byteLen, keep = std::min(ab->byteLen, byteLen);
  uint8_t* data = had == allocLen && ab->data ? ab->data : (uint8_t*)std::realloc(ab->data, allocLen ? allocLen : 1);
  if (!data)
    throwRangeError("Array buffer allocation failed");
  if (allocLen > keep && (allocLen > had || keep < ab->byteLen))
    memset(data + keep, 0, allocLen - keep);
  if (allocLen > had) {
    taAllocBytes += allocLen - had;
    noteBytes(allocLen - had);
  }
  attachNative<JSArrayBuffer, NK_ARRAYBUFFER>(o, JSArrayBuffer{data, byteLen, false, resizable ? allocLen : byteLen, resizable, false});
  detachArrayBuffer(from);
  return o;
}

JSObject* JSRuntime::getTypedBuffer(JSTypedArray* t) {
  if (t->bufferObj)
    return t->bufferObj;
  if (t->backing) {
    setTypedBuffer(t, getTypedBuffer(t->backing));
    return t->bufferObj;
  }
  JSObject* ab = newObject(0, abProto);
  u32 bl = t->len * taElemSize(t->kind);
  attachNative<JSArrayBuffer, NK_ARRAYBUFFER>(ab, JSArrayBuffer{(uint8_t*)t->data, bl, false, bl, false, false});
  setTypedBuffer(t, ab);
  asNative<JSArrayBuffer, NK_ARRAYBUFFER>(ab)->manyViews = (t->flags & TA_HAS_VIEWS) != 0;
  return ab;
}

JSObject* JSRuntime::newDataView(JSObject* abObj, u32 byteOff, u32 len, bool tracks) {
  JSVal root = fromPtr(TAG_OBJ, abObj);
  GcFrame gf{gcTop, &root, 1};
  gcTop = &gf;
  JSObject* o = newObject(0, dvProto);
  gcTop = gf.prev;
  JSDataView* d = attachNative<JSDataView, NK_DATAVIEW>(o);
  d->bufferObj = abObj;
  d->viewOffset = byteOff;
  d->viewLen = len;
  d->tracks = tracks;
  d->buffer = asNative<JSArrayBuffer, NK_ARRAYBUFFER>(abObj);
  d->next = d->buffer->dataViews;
  if (d->next)
    d->next->prev = d;
  d->buffer->dataViews = d;
  d->place();
  return o;
}

// The caller has freed or moved the data. The views get empty here, compiled code reads their length directly.
void JSRuntime::detachArrayBuffer(JSObject* abObj) {
  auto* ab = asNative<JSArrayBuffer, NK_ARRAYBUFFER>(abObj);
  ab->data = nullptr;
  ab->byteLen = 0;
  ab->detached = true;
  auto empty = [this, abObj](JSTypedArray& t) {
    if (!(t.flags & GC_LIVE) || (t.bufferObj != abObj && (!t.backing || t.backing->bufferObj != abObj)))
      return;
    setTypedBuffer(&t, abObj);
    t.data = nullptr;
    t.len = t.byteOffset = 0;
    t.flags |= TA_OOB;
  };
  for (JSTypedArray* t : std::exchange(ab->views, {}))
    empty(*t);
  for (JSDataView* d = ab->dataViews; d; d = d->next)
    d->place();
  taLenEpoch++;
  if (ab->manyViews)
    taPool.forEachChunk([&](JSTypedArray* c, size_t n) { std::for_each(c, c + n, empty); });
  else if (ab->view)
    empty(*ab->view);
  taEpoch++;
}

u32 JSRuntime::scriptScopeFor(JSVal obj, JSVal self) {
  if (!isTag(obj, TAG_OBJ) || obj == globalThisVal)
    return 0;
  if (scriptScopes.empty())
    scriptScopes.resize(1);
  auto [it, ins] = scriptScopeIds.emplace(asPtr<JSObject>(obj), (u32)scriptScopes.size());
  if (!hasScriptScopes)
    startScriptScopes();
  const u32 scope = it->second;
  if (ins) {
    ScriptScope& sc = scriptScopes.emplace_back();
    sc.obj = asPtr<JSObject>(obj);
    sc.self = isObjectLike(self) ? self : obj;
    makeGlobalObject(obj, scope);
  }
  return scope;
}

// From now on compiled code minds the scopes, and call caches have no functions of another one
[[gnu::noinline, gnu::cold]] void JSRuntime::startScriptScopes() {
  hasScriptScopes = true;
  for (const auto& p : protos)
    if (p)
      for (CallIC& ic : p->callICs)
        for (u8 i = 0; i < ic.count; i++)
          if (isTag(ic.targets[i], TAG_FUNC) && asPtr<JSClosure>(ic.targets[i])->proto && isOtherScope(asPtr<JSClosure>(ic.targets[i]), p->callScope)) {
            ic.mega = true;
            ic.count = 0;
            break;
          }
  invalidateAllJit("script scopes");
}

u32 JSRuntime::addGlobal(const std::string& s, u32 scope) {
  u32 gid = (u32)globals.size();
  if (!freeGlobals.empty()) {
    gid = freeGlobals.back();
    freeGlobals.pop_back();
  } else {
    globals.emplace_back();
    globalNames.emplace_back();
    globalScope.emplace_back();
  }
  globals[gid] = JS_TDZ;
  globalNames[gid] = s;
  globalScope[gid] = scope;
  for (auto* flags : {&globalConst, &globalFolded, &globalMutInFn, &globalMutCount, &globalJitMut, &globalWatched, &globalDeleted, &globalSpecFail,
                      &globalIsConst, &globalNonConfig, &globalNonEnum, &globalLexical}) {
    if (gid >= flags->size())
      flags->resize((size_t)gid + 1);
    (*flags)[gid] = 0;
  }
  return gid;
}

void JSRuntime::markShapeNonNum(u32 sid, u64 bits) {
  if (!bits)
    return;
  std::vector<u32> wl = {sid};
  std::vector<JSProto*> numVictims;
  bool bumped = false, watchedHit = false;
  while (!wl.empty()) {
    u32 cur = wl.back();
    wl.pop_back();
    Shape& sh = shapes[cur];
    if ((sh.nonNumMask & bits) == bits)
      continue;
    if (sh.hoistNumWatchedMask & bits)
      watchedHit = true;
    if (sh.numSlotWatchedMask & bits) {
      if (auto it = shapeNumDeps.find(cur); it != shapeNumDeps.end()) {
        auto& vec = it->second;
        size_t w = 0;
        u64 remMask = 0;
        for (size_t i = 0; i < vec.size(); i++) {
          if (vec[i].first & bits) {
            addDepProto(numVictims, vec[i].second);
          } else {
            remMask |= vec[i].first;
            vec[w++] = vec[i];
          }
        }
        vec.resize(w);
        sh.numSlotWatchedMask = remMask;
        if (vec.empty())
          shapeNumDeps.erase(it);
      } else {
        sh.numSlotWatchedMask &= ~bits;
      }
      if (shapeNumDeps.empty())
        anyNumSlotWatched = false;
    }
    sh.nonNumMask |= bits;
    shapeNonNum[cur] |= bits;
    shapeNumEpoch[cur & (SHAPE_NUM_EPOCHS - 1u)]++;
    bumped = true;
    if (sh.slowSetClone != 0 && sh.slowSetClone != cur)
      wl.push_back(sh.slowSetClone);
    sh.trans.forEachVal([&](u32 nsid) { wl.push_back(nsid); });
  }
  if (bumped) {
    numFieldEpoch++;
    if (__builtin_expect(watchedHit, 0))
      shapeGuardEpoch++;
    if (__builtin_expect(!numVictims.empty(), 0)) {
      protoEpoch++;
      protoWatch.invalidate();
      invalidateProtos(numVictims);
    }
    bumpObjMetaEpoch();
  }
}

void JSRuntime::markShapeNonNumExt(u32 sid, u32 wi, u64 bits) {
  if (!bits)
    return;
  std::vector<u32> wl = {sid};
  std::vector<JSProto*> numVictims;
  bool bumped = false;
  while (!wl.empty()) {
    u32 cur = wl.back();
    wl.pop_back();
    Shape& sh = shapes[cur];
    if (wi < sh.nonNumExt.size() && (sh.nonNumExt[wi] & bits) == bits)
      continue;
    if (sh.numExtWatched) {
      if (auto it = shapeNumExtDeps.find(cur); it != shapeNumExtDeps.end()) {
        for (JSProto* p : it->second)
          addDepProto(numVictims, p);
        shapeNumExtDeps.erase(it);
      }
      sh.numExtWatched = false;
      if (shapeNumDeps.empty() && shapeNumExtDeps.empty())
        anyNumSlotWatched = false;
    }
    if (sh.nonNumExt.size() <= wi)
      sh.nonNumExt.resize(wi + 1u, 0ULL);
    sh.nonNumExt[wi] |= bits;
    shapeNumEpoch[cur & (SHAPE_NUM_EPOCHS - 1u)]++;
    bumped = true;
    if (sh.slowSetClone != 0 && sh.slowSetClone != cur)
      wl.push_back(sh.slowSetClone);
    sh.trans.forEachVal([&](u32 nsid) { wl.push_back(nsid); });
  }
  if (bumped) {
    numFieldEpoch++;
    if (__builtin_expect(!numVictims.empty(), 0)) {
      protoEpoch++;
      protoWatch.invalidate();
      invalidateProtos(numVictims);
    }
    bumpObjMetaEpoch();
  }
}

void JSRuntime::markShapeNonBool(u32 sid, u64 bits) {
  if (!bits)
    return;
  std::vector<u32> wl = {sid};
  std::vector<JSProto*> boolVictims;
  bool bumped = false;
  while (!wl.empty()) {
    u32 cur = wl.back();
    wl.pop_back();
    Shape& sh = shapes[cur];
    if ((sh.nonBoolMask & bits) == bits)
      continue;
    if (sh.boolSlotWatchedMask & bits) {
      if (auto it = shapeBoolDeps.find(cur); it != shapeBoolDeps.end()) {
        auto& vec = it->second;
        size_t w = 0;
        u64 remMask = 0;
        for (size_t i = 0; i < vec.size(); i++) {
          if (vec[i].first & bits) {
            addDepProto(boolVictims, vec[i].second);
          } else {
            remMask |= vec[i].first;
            vec[w++] = vec[i];
          }
        }
        vec.resize(w);
        sh.boolSlotWatchedMask = remMask;
        if (vec.empty())
          shapeBoolDeps.erase(it);
      } else {
        sh.boolSlotWatchedMask &= ~bits;
      }
      if (shapeBoolDeps.empty())
        anyBoolSlotWatched = false;
    }
    sh.nonBoolMask |= bits;
    bumped = true;
    if (sh.slowSetClone != 0 && sh.slowSetClone != cur)
      wl.push_back(sh.slowSetClone);
    sh.trans.forEachVal([&](u32 nsid) { wl.push_back(nsid); });
  }
  if (bumped) {
    if (__builtin_expect(!boolVictims.empty(), 0)) {
      protoEpoch++;
      protoWatch.invalidate();
      invalidateProtos(boolVictims);
    }
    bumpObjMetaEpoch();
  }
}

u32 JSRuntime::rootShapeForProto(JSObject* pr) {
  if (!pr || pr == objProto)
    return 0;
  ProtoRootCacheEnt& e = protoRootCache[protoRootHash(pr)];
  if (__builtin_expect(e.pr == pr, 1))
    return e.sid;
  auto it = protoRootShapes.find(pr);
  if (it != protoRootShapes.end()) {
    e.pr = pr;
    e.sid = it->second;
    return it->second;
  }
  markProtoChain(pr);
  Shape s;
  s.uniqueProto = pr;
  pushShapeMeta(0);
  const u32 sid = shapes.add(std::move(s), ShapeTable::ROOT);
  protoRootShapes[pr] = sid;
  e.pr = pr;
  e.sid = sid;
  return sid;
}

// After the marking: private names that neither a function nor an object has can be those of another evaluation
[[gnu::noinline, gnu::cold]] void JSRuntime::sweepPrivSets() {
  std::vector<u8> shapeSeen(shapes.size()), used(propNames.size());
  objPool.forEachMarked([&](const JSObject& o) {
    if (o.flags & OBJ_DICT) {
      const JSDict* const d = reinterpret_cast<const JSDict*>(o.slots);
      for (u32 i = 0; d && i < d->cap; i++)
        if (d->tbl[i].pid < JSDict::TOMB)
          used[d->tbl[i].pid] = 1;
    } else if (shapes.has(o.shapeId) && !std::exchange(shapeSeen[o.shapeId], 1)) {
      for (const u32 pid : shapes.at[o.shapeId]->propOrder)
        used[pid] = 1;
    }
  });
  unusedPrivSets.erase(std::remove_if(unusedPrivSets.begin(), unusedPrivSets.end(), [&](const PrivSet::Unused& s) {
                         if (std::any_of(used.begin() + s.base, used.begin() + s.base + s.count, [](u8 u) { return u != 0; }))
                           return false;
                         freePrivSets[s.text].push_back(s.base);
                         return true;
                       }),
                       unusedPrivSets.end());
  privSweepAt = std::max<size_t>(64, unusedPrivSets.size() * 2);
}

// After the marking: lets go of the shapes that no object has, no cache of a function knows and nothing watches
void JSRuntime::sweepShapes() {
  const size_t n = shapes.size();
  VmList<u8> used;
  if (!used.reserve(n))
    return;
  for (size_t i = 0; i < n; i++)
    used.push_back(shapes.from[i].parent == ShapeTable::FIXED);
  const auto use = [&](u32 sid) {
    for (; shapes.has(sid) && !used[sid]; sid = shapes.from[sid].parent)
      used[sid] = 1;
  };
  objPool.forEachMarked([&](const JSObject& o) { use(o.shapeId); });
  for (const auto& p : protos) {
    if (!p)
      continue;
    for (const PropIC& ic : p->propICs)
      for (u8 i = 0; i < ic.count; i++)
        use(ic.entries[i].shapeId), use(ic.entries[i].newShapeId);
    for (const ElemIC& ic : p->elemICs)
      use(ic.elemObjSid);
    for (const u32 sid : p->objLitShapes)
      use(sid);
  }
  for (const auto& e : protoRootShapes)
    use(e.second);
  const auto useKeys = [&](const auto& map) {
    for (const auto& e : map)
      use(e.first);
  };
  useKeys(shapeNumDeps), useKeys(shapeNumExtDeps), useKeys(shapeBoolDeps), useKeys(shapeObjDeps);
  useKeys(objTargetProtoDeps), useKeys(shapeProtoDeps);
  for (auto it = objSlotTargetDeps.begin(); it != objSlotTargetDeps.end();) {
    const bool watched = std::any_of(it->second.begin(), it->second.end(), [&](const auto& d) { return shapeObjDeps.count(d.first) != 0; });
    if (watched)
      use(it->first);
    it = watched ? std::next(it) : objSlotTargetDeps.erase(it);
  }
  for (u32 sid = 0; sid < n; sid++) {
    if (used[sid] || !shapes.has(sid))
      continue;
    const ShapeTable::Origin f = shapes.from[sid];
    if (f.parent < n && used[f.parent]) {
      Shape& up = *shapes.at[f.parent];
      if (f.key == ShapeTable::CLONE)
        up.slowSetClone = up.slowSetClone == sid ? 0 : up.slowSetClone;
      else if (up.trans.find(f.key) == sid)
        up.trans.erase(f.key);
    }
    if (shapes.at[sid]->hoistedWatched || shapes.at[sid]->hoistNumWatchedMask)
      shapeGuardEpoch++;
    shapes.at[sid].reset();
    shapes.live--;
  }
  shapeSweepAt = std::max<size_t>(8192, shapes.live * 2);
}

void JSRuntime::clearDeadProtoRootShape(u32 sid) {
  if (sid >= shapes.size() || shapes[sid].multiProto)
    return;
  std::vector<u32> stk = {sid};
  while (!stk.empty()) {
    u32 cur = stk.back();
    stk.pop_back();
    Shape& s = shapes[cur];
    if (s.multiProto)
      continue;
    s.multiProto = true;
    s.uniqueProto = nullptr;
    if (!shapeProtoDeps.empty())
      shapeProtoDeps.erase(cur);
    if (s.slowSetClone != 0 && s.slowSetClone != cur && !shapes[s.slowSetClone].multiProto)
      stk.push_back(s.slowSetClone);
    s.trans.forEachVal([&](u32 child) {
      if (!shapes[child].multiProto)
        stk.push_back(child);
    });
  }
}

void JSRuntime::markShapeMultiProto(u32 sid) {
  if (sid >= shapes.size() || shapes[sid].multiProto)
    return;
  std::vector<u32> stk = {sid};
  std::vector<JSProto*> victims;
  bool hitHoist = false;
  while (!stk.empty()) {
    u32 cur = stk.back();
    stk.pop_back();
    Shape& s = shapes[cur];
    if (s.multiProto)
      continue;
    s.multiProto = true;
    s.uniqueProto = nullptr;
    if (s.hoistedWatched)
      hitHoist = true;
    if (auto it = shapeProtoDeps.find(cur); it != shapeProtoDeps.end()) {
      for (JSProto* p : it->second)
        addDepProto(victims, p);
      shapeProtoDeps.erase(it);
    }
    if (s.slowSetClone != 0 && s.slowSetClone != cur && !shapes[s.slowSetClone].multiProto)
      stk.push_back(s.slowSetClone);
    s.trans.forEachVal([&](u32 child) {
      if (!shapes[child].multiProto)
        stk.push_back(child);
    });
  }
  if (hitHoist)
    shapeGuardEpoch++;
  if (!victims.empty())
    invalidateProtos(victims);
}

// The object gets the shape that one made with this prototype has, so all that is known about the shape it had stays
// true. Not if others inherit from it, or if it has something that its shape does not tell
bool JSRuntime::moveShapeToProto(JSObject* o, JSObject* pr) {
  constexpr u32 kOwnWay = OBJ_PROTO | OBJ_PROXY | OBJ_CONST_FOLDED | OBJ_EXOTIC_PROTO | OBJ_HOST | OBJ_HOST_KIND | OBJ_ODD;
  const u32 from = o->shapeId;
  if ((o->flags & (kOwnWay | OBJ_DICT)) == OBJ_DICT) {  // no cache takes a table to have a certain prototype
    o->proto = pr;
    wbObj(o);
    bumpObjMetaEpoch();
    return true;
  }
  const std::vector<u32> names = shapes[from].propOrder;
  const bool slowSet = shapes[from].hasSlowSet;
  if ((o->flags & (kOwnWay | OBJ_HAS_ACC)) || shapes[from].hasAcc || names.size() != shapes[from].nslots)
    return false;
  for (u32 i = 0; i < names.size(); i++)
    if (shapes[from].propSlot.find(names[i]) != i)
      return false;
  u32 sid = rootShapeForProto(pr);
  for (u32 i = 0; i < names.size(); i++) {
    sid = transitionShape(sid, names[i]);
    noteShapeWrite(sid, i, o->slots[i], true);
  }
  for (const u32 pid : std::vector<u32>(shapes[from].hidden))
    sid = hiddenShapeFor(sid, pid);
  o->shapeId = slowSet ? slowSetShapeFor(sid) : sid;
  o->proto = pr;
  wbObj(o);
  bumpObjMetaEpochTrans(from);
  return true;
}

u32 JSRuntime::slowSetShapeFor(u32 sid) {
  if (shapes[sid].hasSlowSet)
    return sid;
  if (shapes[sid].slowSetClone != 0)
    return shapes[sid].slowSetClone;
  Shape ns = shapes[sid];
  const u32 nsid = (u32)shapes.size();
  ns.hasSlowSet = true;
  ns.slowSetClone = nsid;
  ns.hoistedWatched = false;
  ns.sawTrans = false;
  ns.numSlotWatchedMask = 0;
  ns.numExtWatched = false;
  ns.boolSlotWatchedMask = 0;
  ns.objSlotWatchedMask = 0;
  ns.monoObjWrites = shapes[sid].monoObjWrites;
  ns.objSlotTargetWatched = false;
  ns.trans.clear();
  pushShapeMeta(ns.nslots, ns.nonNumMask);
  shapes.add(std::move(ns), sid, ShapeTable::CLONE);
  shapes[sid].slowSetClone = nsid;
  return nsid;
}

// What is known about the slots of a shape holds for the one after it
void JSRuntime::inheritShapeFacts(u32 existing, u32 sid) {
  u64 inherited = shapes[sid].nonNumMask;
  if ((shapes[existing].nonNumMask & inherited) != inherited)
    markShapeNonNum(existing, inherited);
  if (!shapes[sid].nonNumExt.empty()) {
    for (u32 wi = 0; wi < (u32)shapes[sid].nonNumExt.size(); wi++) {
      u64 inh = shapes[sid].nonNumExt[wi];
      if (inh && (wi >= shapes[existing].nonNumExt.size() || (shapes[existing].nonNumExt[wi] & inh) != inh))
        markShapeNonNumExt(existing, wi, inh);
    }
  }
  u64 inhBool = shapes[sid].nonBoolMask;
  if ((shapes[existing].nonBoolMask & inhBool) != inhBool)
    markShapeNonBool(existing, inhBool);
  if (shapes[existing].monoObjWrites < shapes[sid].monoObjWrites)
    shapes[existing].monoObjWrites = shapes[sid].monoObjWrites;
  size_t nchk = std::min(shapes[sid].slotObjShape.size(), shapes[existing].slotObjShape.size());
  for (size_t s = 0; s < nchk; s++) {
    u32 ps = shapes[sid].slotObjShape[s], es = shapes[existing].slotObjShape[s];
    if (ps != 0 && ps != es) {
      if (es == 0 && ps != UINT32_MAX && (shapes[existing].objSlotMonoMask & (1ULL << s)))
        shapes[existing].slotObjShape[s] = ps;
      else
        markShapeObjSlotPoly(existing, (u32)s);
    }
  }
}

u32 JSRuntime::transitionShape(u32 sid, u32 pid) {
  u32 existing = shapes[sid].trans.find(pid);
  if (existing != SmallU32Map::EMPTY) {
    inheritShapeFacts(existing, sid);
    if (shapes[existing].monoObjWrites < shapes[sid].monoObjWrites)
      shapes[existing].monoObjWrites = shapes[sid].monoObjWrites;
    else if (shapes[existing].monoObjWrites < 0xffffu && shapes[existing].objSlotMonoMask != 0)
      shapes[existing].monoObjWrites++;
    return existing;
  }
  Shape ns = shapes[sid];
  ns.id = (u32)shapes.size();
  ns.hasToJSON = ns.hasToJSON || (pid == propToJSON);
  if (!ns.hasIdxKey) {
    u32 tmpIdx = 0;
    if (isArrayIndexPid(pid, tmpIdx))
      ns.hasIdxKey = true;
  }
  ns.hoistedWatched = false;
  ns.sawTrans = false;
  ns.numSlotWatchedMask = 0;
  ns.numExtWatched = false;
  ns.boolSlotWatchedMask = 0;
  ns.objSlotWatchedMask = 0;
  ns.plainToPrimEpoch = 0;
  ns.monoObjWrites = shapes[sid].monoObjWrites;
  ns.objSlotTargetWatched = false;
  ns.slowSetClone = ns.hasSlowSet ? ns.id : 0;
  ns.trans.clear();
  u32 newSl = ns.nslots++;
  ns.propSlot.set(pid, newSl);
  ns.propOrder.push_back(pid);
  if (newSl < 64u) {
    if (ns.slotObjShape.size() <= newSl)
      ns.slotObjShape.resize(newSl + 1u, 0u);
    ns.objSlotMonoMask |= (1ULL << newSl);
  }
  shapes[sid].trans.set(pid, ns.id);
  pushShapeMeta(ns.nslots, ns.nonNumMask);
  return shapes.add(std::move(ns), sid, pid);
}

u32 JSRuntime::accessorShapeFor(u32 sid, u32 pid) {
  const u32 key = accessorTransKey(sid, pid);
  if (shapes[sid].hasAcc && key == ShapeTable::ACC_ANY)
    return sid;
  u32 nsid = shapes[sid].trans.find(key);
  if (nsid != SmallU32Map::EMPTY) {
    u64 inherited = shapes[sid].nonNumMask;
    if ((shapes[nsid].nonNumMask & inherited) != inherited)
      markShapeNonNum(nsid, inherited);
    u64 inhBool = shapes[sid].nonBoolMask;
    if ((shapes[nsid].nonBoolMask & inhBool) != inhBool)
      markShapeNonBool(nsid, inhBool);
    return nsid;
  }
  Shape ns = shapes[sid];
  nsid = (u32)shapes.size();
  ns.slowSetClone = nsid;
  ns.hasSlowSet = ns.hasAcc = true;
  ns.hoistedWatched = false;
  ns.sawTrans = false;
  ns.numSlotWatchedMask = 0;
  ns.boolSlotWatchedMask = 0;
  ns.objSlotMonoMask = 0;
  ns.objSlotWatchedMask = 0;
  ns.objSlotTargetWatched = false;
  ns.slotObjShape.clear();
  ns.trans.clear();
  if (ns.propSlot.erase(pid)) {
    ns.propOrder.erase(std::remove(ns.propOrder.begin(), ns.propOrder.end(), pid), ns.propOrder.end());
    ns.hidden.erase(std::remove_if(ns.hidden.begin(), ns.hidden.end(), [&](u32 e) { return (e & ~Shape::KEEP) == pid; }), ns.hidden.end());
  }
  shapes[sid].trans.set(key, nsid);
  pushShapeMeta(ns.nslots, ns.nonNumMask);
  return shapes.add(std::move(ns), sid, key);
}

u32 JSRuntime::hiddenShapeFor(u32 sid, u32 entry) {
  if (shapes[sid].hides(entry))
    return sid;
  const u32 key = ShapeTable::HID | entry;
  if (const u32 existing = shapes[sid].trans.find(key); existing != SmallU32Map::EMPTY) {
    inheritShapeFacts(existing, sid);
    return existing;
  }
  Shape ns = shapes[sid];
  const u32 nsid = (u32)shapes.size();
  ns.hoistedWatched = ns.sawTrans = ns.numExtWatched = ns.objSlotTargetWatched = false;
  ns.numSlotWatchedMask = ns.boolSlotWatchedMask = ns.objSlotWatchedMask = 0;
  ns.plainToPrimEpoch = 0;
  ns.slowSetClone = ns.hasSlowSet ? nsid : 0;
  ns.trans.clear();
  ns.hidden.push_back(entry);
  shapes[sid].trans.set(key, nsid);
  pushShapeMeta(ns.nslots, ns.nonNumMask);
  return shapes.add(std::move(ns), sid, key);
}

// The attributes of an own property. An object whose shape can tell them stays as fast as others
void JSRuntime::setPropMeta(JSObject* o, u32 pid, PropMeta m) {
  propMeta[o][pid] = m;
  if (m.writable && !(o->flags & (OBJ_SLOW_SET | OBJ_ODD))) {
    const Shape& sh = shapes[o->shapeId];
    const u32 entry = m.enumerable && !m.configurable ? pid | Shape::KEEP : pid;
    const bool told = m.enumerable && m.configurable ? true : sh.hides(entry);
    if (!(m.enumerable && sh.hides(pid)) && (told || !shapeTransFull(o->shapeId, ShapeTable::HID | entry))) {
      setObjSlowFlags(o, OBJ_KEPT_META);
      if (!told) {
        noteShapeLeft(o);
        o->shapeId = hiddenShapeFor(o->shapeId, entry);
        bumpObjMetaEpoch();
      }
      return;
    }
  }
  setObjSlowFlags(o, OBJ_HAS_META);
}

void JSRuntime::markProtoValChain(JSVal pv) {
  while (isObjectLike(pv)) {
    if (isTag(pv, TAG_OBJ)) {
      JSObject* p = asPtr<JSObject>(pv);
      if (p->flags & OBJ_PROTO)
        return;
      setObjSlowFlags(p, OBJ_PROTO);
      bumpObjMetaEpochObj(p);
      if (p->flags & OBJ_EXOTIC_PROTO) {
        auto it = exoticProtos.find(p);
        pv = it != exoticProtos.end() ? it->second : JS_NULL;
      } else {
        pv = p->proto ? fromPtr(TAG_OBJ, p->proto) : JS_NULL;
      }
    } else if (isTag(pv, TAG_ARR)) {
      JSArray* a = asPtr<JSArray>(pv);
      listIsProto = true;
      if ((a->flags & ARR_HAS_PROPS) && a->propsObj)
        markProtoChain(a->propsObj);
      pv = arrProtoValFor(a);
    } else if (isTag(pv, TAG_TYPED)) {
      listIsProto = true;
      pv = taProtoValFor(asPtr<JSTypedArray>(pv));
    } else if (isTag(pv, TAG_FUNC)) {
      JSClosure* cl = asPtr<JSClosure>(pv);
      if (cl->props)
        markProtoChain(cl->props);
      pv = getProtoVal(pv);
    } else {
      return;
    }
  }
}

[[gnu::noinline, gnu::cold]] JSObject* JSRuntime::refillObjSlot() {
  ObjSlabPool::syncBump(objBumpStart, objBump);
  objBump = objEnd = objBumpStart = nullptr;
  maybeGC();
  if (objBump < objEnd)
    return objBump++;
  if (objPool.freeList)
    return objPool.popFree();
  if (objPool.takeBumpTail(objBumpStart, objBump, objEnd))
    return objBump++;
  if (objPool.nEmpty()) {
    JSObject* mem = objPool.allocChunk();
    objBump = objBumpStart = mem;
    objEnd = mem + objPool.chunkSize();
    allocSinceGC += objPool.chunkSize();
    return objBump++;
  }
  while (gcHasSweptObjs.load(std::memory_order_acquire)) {
    allocSinceGC += drainSweptObjs(false);
    if (objPool.nEmpty()) {
      JSObject* mem = objPool.allocChunk();
      objBump = objBumpStart = mem;
      objEnd = mem + objPool.chunkSize();
      return objBump++;
    }
    if (objPool.freeList)
      return objPool.popFree();
    if (objPool.takeBumpTail(objBumpStart, objBump, objEnd))
      return objBump++;
  }
  for (u32 tries = 0; tries < 4u && objPool.hasUnswept(); tries++) {
    objPool.selectSparsestUnswept();
    size_t ci = objPool.unsweptChunks.back();
    size_t lv = objPool.chunkLiveCount(ci);
    bool worthFree = (lv * 16 <= ObjSlabPool::CHUNK * 15);
    size_t freed = sweepOneObjChunk(worthFree);
    allocSinceGC += freed;
    if (objPool.nEmpty()) {
      JSObject* mem = objPool.allocChunk();
      objBump = objBumpStart = mem;
      objEnd = mem + objPool.chunkSize();
      return objBump++;
    }
    if (objPool.freeList)
      return objPool.popFree();
    if (objPool.takeBumpTail(objBumpStart, objBump, objEnd))
      return objBump++;
  }
  if (gcSweepRunning.load(std::memory_order_acquire)) {
    ConcSweepJob job{};
    bool got = false;
    {
      std::lock_guard<std::mutex> lk(gcMu);
      for (size_t k = 0; k < 3 && gcSweepCursor + k < gcSweepJobs.size(); k++) {
        if (gcSweepJobs[gcSweepCursor + k].poolKind == 0) {
          if (k != 0)
            std::swap(gcSweepJobs[gcSweepCursor], gcSweepJobs[gcSweepCursor + k]);
          job = gcSweepJobs[gcSweepCursor++];
          got = true;
          break;
        }
      }
    }
    if (got) {
      auto sc = ObjSlabPool::sweepChunkOffline(
          job.ci, static_cast<ObjChunkHdr*>(job.hdr), job.dirty, GC_LIVE,
          [&](JSObject& o, u32 fl) -> bool {
            if (fl & (OBJ_HAS_ACC | OBJ_HAS_META | OBJ_KEPT_META | OBJ_NATIVE | OBJ_DICT | OBJ_EXOTIC_PROTO))
              return false;
            freeObjExtSlots(o);
            o.slots = nullptr;
            return true;
          },
          true, gcSweepSticky, !gcSweepSticky);
      allocSinceGC += objPool.applySweptChunk(
          sc,
          [&](JSObject& o) {
            if (__builtin_expect((o.flags & (OBJ_HAS_ACC | OBJ_HAS_META | OBJ_KEPT_META | OBJ_NATIVE | OBJ_DICT | OBJ_EXT_SLOTS | OBJ_EXOTIC_PROTO)) != 0, 0))
              finalizeSlowObj(o);
          },
          true);
      if (objPool.nEmpty()) {
        JSObject* mem = objPool.allocChunk();
        objBump = objBumpStart = mem;
        objEnd = mem + objPool.chunkSize();
        return objBump++;
      }
      if (objPool.freeList)
        return objPool.popFree();
      if (objPool.takeBumpTail(objBumpStart, objBump, objEnd))
        return objBump++;
    }
  }
  if (JSObject* h = takeFromHoles(objPool, objBumpStart, objBump, objEnd, [&] { return sweepOneObjChunk(true); }))
    return h;
  sweepLazyBackground(2);
  JSObject* mem = objPool.allocChunk();
  if (!mem)
    return cellWithoutChunk(objPool, objBumpStart, objBump, objEnd, true);
  objBump = objBumpStart = mem;
  objEnd = mem + objPool.chunkSize();
  allocSinceGC += objPool.chunkSize();
  return objBump++;
}

JSObject* JSRuntime::newObject(u32 sid, JSObject* proto) {
  JSObject* o = allocObjSlot();
  o->shapeId = sid;
  bumpObjMetaEpoch();
  u32 need = shapes[sid].nslots;
  if (need <= INLINE_SLOTS) {
    o->cap = INLINE_SLOTS;
    o->slots = o->inlineSlots;
    for (u32 i = 0; i < need; i++)
      o->inlineSlots[i] = JS_UNDEF;
    o->flags = GC_LIVE;
  } else {
    u32 acap = 0;
    bool pooled = false;
    o->flags = 0;
    o->slots = allocObjExtSlots(need, acap, pooled);
    o->cap = acap;
    std::fill(o->slots, o->slots + acap, JS_UNDEF);
    o->flags = GC_LIVE | OBJ_EXT_SLOTS | (pooled ? OBJ_POOLED_SLOTS : 0u);
    ObjSlabPool::markSlow(o);
  }
  o->proto = proto ? proto : objProto;
  o->nativeKind = NK_NONE;
  o->nativeData = nullptr;
  return o;
}

void JSRuntime::setProtoOfNew(JSObject* o, JSVal proto) {
  markProtoValChain(proto);
  if (isTag(proto, TAG_OBJ) && !(asPtr<JSObject>(proto)->flags & OBJ_PROXY)) {
    o->proto = asPtr<JSObject>(proto);
  } else {
    o->proto = nullptr;
    setObjSlowFlags(o, OBJ_EXOTIC_PROTO);
    ObjSlabPool::markSlow(o);
    setExoticProto(o, proto);
    bumpProtoEpochAll();
  }
  wbObj(o);
}

[[gnu::noinline, gnu::cold]] JSArray* JSRuntime::refillArrSlot() {
  ArraySlabPool::syncBump(arrBumpStart, arrBump);
  arrBump = arrEnd = arrBumpStart = nullptr;
  maybeGC();
  if (arrBump < arrEnd)
    return arrBump++;
  if (arrPool.freeList)
    return arrPool.popFree();
  if (arrPool.takeBumpTail(arrBumpStart, arrBump, arrEnd))
    return arrBump++;
  if (arrPool.nEmpty()) {
    JSArray* mem = arrPool.allocChunk();
    arrBump = arrBumpStart = mem;
    arrEnd = mem + arrPool.chunkSize();
    allocSinceGC += arrPool.chunkSize();
    return arrBump++;
  }
  while (gcHasSweptArrs.load(std::memory_order_acquire)) {
    allocSinceGC += drainSweptArrs(false);
    if (arrPool.nEmpty()) {
      JSArray* mem = arrPool.allocChunk();
      arrBump = arrBumpStart = mem;
      arrEnd = mem + arrPool.chunkSize();
      return arrBump++;
    }
    if (arrPool.freeList)
      return arrPool.popFree();
    if (arrPool.takeBumpTail(arrBumpStart, arrBump, arrEnd))
      return arrBump++;
  }
  for (u32 tries = 0; tries < 4u && arrPool.hasUnswept(); tries++) {
    arrPool.selectSparsestUnswept();
    size_t ci = arrPool.unsweptChunks.back();
    size_t lv = arrPool.chunkLiveCount(ci);
    bool worthFree = (lv * 16 <= ArraySlabPool::CHUNK * 15);
    size_t freed = sweepOneArrChunk(worthFree);
    allocSinceGC += freed;
    if (arrPool.nEmpty()) {
      JSArray* mem = arrPool.allocChunk();
      arrBump = arrBumpStart = mem;
      arrEnd = mem + arrPool.chunkSize();
      return arrBump++;
    }
    if (arrPool.freeList)
      return arrPool.popFree();
    if (arrPool.takeBumpTail(arrBumpStart, arrBump, arrEnd))
      return arrBump++;
  }
  if (JSArray* h = takeFromHoles(arrPool, arrBumpStart, arrBump, arrEnd, [&] { return sweepOneArrChunk(true); }))
    return h;
  sweepLazyBackground(2);
  JSArray* mem = arrPool.allocChunk();
  if (!mem)
    return cellWithoutChunk(arrPool, arrBumpStart, arrBump, arrEnd, true);
  arrBump = arrBumpStart = mem;
  arrEnd = mem + arrPool.chunkSize();
  allocSinceGC += arrPool.chunkSize();
  return arrBump++;
}

JSArray* JSRuntime::newArray(u32 n, bool hasHeap, bool fill, JSVal fillVal) {
  if (n > kMaxDenseArr)
    throwRangeError("Invalid array length");
  JSArray* a;
  if (n > ARR_INLINE_CAP) {
    noteBytes((size_t)n * sizeof(JSVal));
    GcFrame gf{gcTop, &fillVal, 1};
    gcTop = &gf;
    a = allocArrSlot();
    a->flags = 0;  // in case that there is no memory for the elements
    gcTop = gf.prev;
  } else {
    a = allocArrSlot();
  }
  a->holeCount = 0;
  u32 baseFl = (n > 0 && hasHeap) ? (ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT) : 0u;
  if (n <= ARR_INLINE_CAP) {
    a->data = a->inlineData;
    a->cap = ARR_INLINE_CAP;
    if (fill)
      for (u32 i = 0; i < n; i++)
        a->data[i] = fillVal;
    a->len = n;
    a->flags = GC_LIVE | realmBits() | baseFl;
  } else if (n <= SmallArrDataPool::kMaxCap) {
    u32 acap = 0;
    JSVal* mem = buffer([&] { return arrDataPool.alloc(n, acap); });
    a->data = mem;
    a->cap = acap;
    if (fill)
      std::fill(a->data, a->data + n, fillVal);
    a->len = n;
    a->flags = GC_LIVE | ARR_POOLED_DATA | realmBits() | baseFl;
    ArraySlabPool::markNew(a);
  } else {
    JSVal* mem = mallocBuffer<JSVal>((size_t)n * sizeof(JSVal));
    a->data = mem;
    a->cap = n;
    if (fill)
      std::fill(a->data, a->data + n, fillVal);
    a->len = n;
    a->flags = GC_LIVE | realmBits() | baseFl;
    ArraySlabPool::markNew(a);
  }
  if (__builtin_expect(curRealm >= arrRealms, 0)) {
    a->flags |= ARR_CUSTOM_PROTO;
    ArraySlabPool::markNew(a);
    setExoticProto(a, fromPtr(TAG_OBJ, arrProto));
  }
  return a;
}

// Makes an element a property of propsObj, see arrHasOddElems(). One that exists takes its value along
JSObject* JSRuntime::arrMakeOdd(JSArray* a, u32 idx) {
  JSObject* po = arrNamedProps(a);
  invalidateArrVal(a);
  if (idx >= a->len) {
    arrGrowSparse(a, idx + 1);
  } else if (!isArrHole(a, idx)) {
    const u32 fl = po->flags & (OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT);
    po->flags &= ~fl;
    setObjProp(po, propKeyId(fromNum((double)idx)), arrGetAt(a, idx));
    po->flags |= fl;
    markArrHole(a, idx);
  }
  a->flags |= ARR_SPARSE | ARR_BIG_SPARSE;
  ArraySlabPool::markDirty(a);
  return po;
}

// ECMA-262 CreateDataPropertyOrThrow for an element
void JSRuntime::arrDefineElem(JSArray* a, u32 idx, JSVal v) {
  if (u32 pid; arrOddElem(a, idx, pid)) {
    if (!isPropConfigurable(a->propsObj, pid))
      throwTypeError("Cannot redefine property: " + std::to_string(idx));
    delProp(fromPtr(TAG_OBJ, a->propsObj), pid, false);
  }
  const bool absent = idx >= a->len || isArrHole(a, idx);
  if ((a->flags & ARR_FROZEN) || (absent && (a->flags & (ARR_SEALED | ARR_NONEXT))) ||
      (idx >= a->len && (a->flags & ARR_LEN_NONWRITABLE)))
    throwTypeError("Cannot define property " + std::to_string(idx) + " of array");
  invalidateArrVal(a);
  if (idx == a->len && idx < kMaxDenseArr && !(a->flags & (ARR_SPARSE | ARR_BIG_SPARSE))) {
    arrAppend(a, v);
    return;
  }
  if (idx >= a->len)
    setPropBool(fromPtr(TAG_ARR, a), propLength, fromNum((double)idx + 1.0));
  arrSetAt(a, idx, v);
}

[[gnu::noinline]] void JSRuntime::arrPackI32(JSArray* a) {
  constexpr u32 kDeny = ARR_I32 | ARR_SPARSE | ARR_BIG_SPARSE | ARR_HAS_NON_INT | ARR_HAS_NON_NUM | ARR_HAS_HEAP |
                        ARR_FROZEN | ARR_VAL_CACHED | ARR_RE_MATCH;
  if ((a->flags & kDeny) || a->len > a->cap)
    return;
  u32 len = a->len;
  JSVal* oldData = a->data;
  u32 oldCap = a->cap;
  bool oldPooled = (a->flags & ARR_POOLED_DATA) != 0;
  if (len <= ARR_INLINE_I32_CAP) {
    if (oldData == a->inlineData) {
      int32_t tmp[ARR_INLINE_CAP];
      for (u32 i = 0; i < len; i++)
        tmp[i] = (int32_t)asNum(oldData[i]);
      if (len)
        memcpy(a->inlineData, tmp, (size_t)len * sizeof(int32_t));
    } else {
      int32_t* dst = reinterpret_cast<int32_t*>(a->inlineData);
      for (u32 i = 0; i < len; i++)
        dst[i] = (int32_t)asNum(oldData[i]);
      if (oldPooled)
        arrDataPool.free(oldData, oldCap);
      else
        std::free(oldData);
      a->data = a->inlineData;
      a->flags &= ~ARR_POOLED_DATA;
    }
    a->cap = ARR_INLINE_I32_CAP;
    a->flags |= ARR_I32;
    return;
  }
  if (len <= SmallArrDataPool::kMaxCap * 2) {
    u32 vcap = 0;
    JSVal* raw = arrDataPool.alloc((len + 1) >> 1, vcap);
    if (!raw)
      return;
    int32_t* dst = reinterpret_cast<int32_t*>(raw);
    for (u32 i = 0; i < len; i++)
      dst[i] = (int32_t)asNum(oldData[i]);
    if (oldData != a->inlineData) {
      if (oldPooled)
        arrDataPool.free(oldData, oldCap);
      else
        std::free(oldData);
    }
    a->data = raw;
    a->cap = vcap * 2;
    a->flags |= ARR_POOLED_DATA | ARR_I32;
    ArraySlabPool::markDirty(a);
    return;
  }
  int32_t* dst = (int32_t*)std::malloc((size_t)len * sizeof(int32_t));
  if (!dst)
    return;
  for (u32 i = 0; i < len; i++)
    dst[i] = (int32_t)asNum(oldData[i]);
  if (oldData != a->inlineData) {
    if (oldPooled)
      arrDataPool.free(oldData, oldCap);
    else
      std::free(oldData);
  }
  a->data = reinterpret_cast<JSVal*>(dst);
  a->cap = len;
  a->flags = (a->flags & ~ARR_POOLED_DATA) | ARR_I32;
  ArraySlabPool::markDirty(a);
}

[[gnu::noinline]] void JSRuntime::arrUnpackI32(JSArray* a) {
  if (!(a->flags & ARR_I32))
    return;
  u32 len = a->len;
  const int32_t* src = reinterpret_cast<const int32_t*>(a->data);
  JSVal* oldData = a->data;
  u32 oldCap = a->cap;
  bool oldPooled = (a->flags & ARR_POOLED_DATA) != 0;
  if (len <= ARR_INLINE_CAP) {
    if (oldData == a->inlineData) {
      int32_t tmp[ARR_INLINE_CAP];
      if (len)
        memcpy(tmp, src, (size_t)len * sizeof(int32_t));
      for (u32 i = 0; i < len; i++)
        a->inlineData[i] = fromNum((double)tmp[i]);
    } else {
      for (u32 i = 0; i < len; i++)
        a->inlineData[i] = fromNum((double)src[i]);
      if (oldPooled)
        arrDataPool.free(oldData, oldCap >> 1);
      else
        std::free(oldData);
    }
    a->data = a->inlineData;
    a->cap = ARR_INLINE_CAP;
    a->flags &= ~(ARR_I32 | ARR_POOLED_DATA);
    return;
  }
  if (len <= SmallArrDataPool::kMaxCap) {
    u32 acap = 0;
    JSVal* nd = buffer([&] { return arrDataPool.alloc(len, acap); });
    noteGrown(a, (size_t)acap * sizeof(JSVal));
    for (u32 i = 0; i < len; i++)
      nd[i] = fromNum((double)src[i]);
    if (oldData != a->inlineData) {
      if (oldPooled)
        arrDataPool.free(oldData, oldCap >> 1);
      else
        std::free(oldData);
    }
    a->data = nd;
    a->cap = acap;
    a->flags = (a->flags & ~ARR_I32) | ARR_POOLED_DATA;
    ArraySlabPool::markDirty(a);
    return;
  }
  JSVal* nd = mallocBuffer<JSVal>((size_t)len * sizeof(JSVal));
  noteGrown(a, (size_t)len * sizeof(JSVal));
  for (u32 i = 0; i < len; i++)
    nd[i] = fromNum((double)src[i]);
  if (oldData != a->inlineData) {
    if (oldPooled)
      arrDataPool.free(oldData, oldCap >> 1);
    else
      std::free(oldData);
  }
  a->data = nd;
  a->cap = len;
  a->flags &= ~(ARR_I32 | ARR_POOLED_DATA);
  ArraySlabPool::markDirty(a);
}

void JSRuntime::arrEnsure(JSArray* a, u32 need, bool mayCollect) {
  if (need <= a->cap)
    return;
  if (need > kMaxDenseArr)
    throwRangeError("Invalid array length");
  if (a->flags & ARR_I32) {
    u32 ncap = std::min(kMaxDenseArr, std::max(a->cap ? (a->cap > kMaxDenseArr / 2 ? kMaxDenseArr : a->cap * 2) : 8u, need));
    u32 copyN = std::min(a->len, a->cap);
    if (a->data == a->inlineData || (a->flags & ARR_POOLED_DATA)) {
      bool newPooled = (ncap <= SmallArrDataPool::kMaxCap * 2);
      JSVal* nd = nullptr;
      if (newPooled) {
        u32 vcap = 0;
        nd = buffer([&] {
          if (JSVal* p = arrDataPool.alloc((ncap + 1) >> 1, vcap))
            return p;
          return (JSVal*)nullptr;
        },
                    mayCollect);
        ncap = vcap * 2;
      } else {
        nd = mallocBuffer<JSVal>((size_t)ncap * sizeof(int32_t), mayCollect);
      }
      noteGrown(a, (size_t)ncap * sizeof(int32_t));
      if (copyN)
        memcpy(nd, a->data, (size_t)copyN * sizeof(int32_t));
      if (a->flags & ARR_POOLED_DATA)
        arrDataPool.free(a->data, a->cap >> 1);
      if (newPooled)
        a->flags |= ARR_POOLED_DATA;
      else
        a->flags &= ~ARR_POOLED_DATA;
      a->data = nd;
      ArraySlabPool::markDirty(a);
    } else {
      JSVal* nd = (JSVal*)buffer([&] { return std::realloc(a->data, (size_t)ncap * sizeof(int32_t)); }, mayCollect);
      noteGrown(a, (size_t)ncap * sizeof(int32_t));
      a->data = nd;
    }
    a->cap = ncap;
    return;
  }
  u32 ncap = std::min(kMaxDenseArr, std::max(a->cap ? (a->cap > kMaxDenseArr / 2 ? kMaxDenseArr : a->cap * 2) : 4u, need));
  u32 copyN = std::min(a->len, a->cap);
  if (a->data == a->inlineData || (a->flags & ARR_POOLED_DATA)) {
    bool newPooled = (ncap <= SmallArrDataPool::kMaxCap);
    JSVal* nd = newPooled ? buffer([&] { return arrDataPool.alloc(ncap, ncap); }, mayCollect)
                          : mallocBuffer<JSVal>((size_t)ncap * sizeof(JSVal), mayCollect);
    noteGrown(a, (size_t)ncap * sizeof(JSVal));
    if (copyN)
      memcpy(nd, a->data, copyN * sizeof(JSVal));
    if (a->flags & ARR_POOLED_DATA)
      arrDataPool.free(a->data, a->cap);
    if (newPooled)
      a->flags |= ARR_POOLED_DATA;
    else
      a->flags &= ~ARR_POOLED_DATA;
    a->data = nd;
    ArraySlabPool::markDirty(a);
  } else {
    JSVal* nd = (JSVal*)buffer([&] { return std::realloc(a->data, (size_t)ncap * sizeof(JSVal)); }, mayCollect);
    noteGrown(a, (size_t)ncap * sizeof(JSVal));
    a->data = nd;
  }
  if (a->flags & ARR_SPARSE)
    std::fill(a->data + copyN, a->data + ncap, JS_UNDEF);
  a->cap = ncap;
}

JSObject* JSRuntime::typedNamedProps(JSTypedArray* t) {
  if (!t->namedProps) {
    JSVal root = fromPtr(TAG_TYPED, t);
    GcFrame gf{gcTop, &root, 1};
    gcTop = &gf;
    JSObject* props = newObject(0, nullptr);
    gcTop = gf.prev;
    props->proto = nullptr;
    if (t->flags & GC_MARK)
      dirtyTAs.push_back(t);
    t->namedProps = props;
  }
  return t->namedProps;
}

JSTypedArray* JSRuntime::newTypedArray(u32 k, u32 len) {
  u32 esz = taElemSize(k);
  if ((uint64_t)len > (uint64_t)SIZE_MAX / (uint64_t)esz)
    throwRangeError("Invalid typed array length");
  allocSinceGC++;
  taAllocSinceGC++;
  allocBytes += (size_t)len * esz;
  taAllocBytes += (size_t)len * esz;
  if (allocBytes >= (32u << 20))
    maybeGC();
  JSTypedArray* t = taPool.alloc();
  if (!t)
    throwOutOfMemory();
  noteTypedArray();
  t->kind = k;
  t->len = len;
  t->data = std::calloc(len ? len : 1, esz);
  if (!t->data) {
    t->flags = 0;
    throwRangeError("Invalid typed array length");
  }
  t->backing = nullptr;
  t->flags = GC_LIVE;
  t->bufferObj = nullptr;
  t->byteOffset = 0;
  t->namedProps = nullptr;
  setRealm(t);
  return t;
}

JSTypedArray* JSRuntime::newTypedFromBuffer(u32 k, JSObject* abObj, u32 byteOff, u32 len, bool tracks) {
  allocSinceGC++;
  taAllocSinceGC++;
  JSTypedArray* t = taPool.alloc();
  noteTypedArray();
  t->kind = k;
  t->len = len;
  auto* ab = asNative<JSArrayBuffer, NK_ARRAYBUFFER>(abObj);
  t->data = ab->data + byteOff;
  t->backing = nullptr;
  t->flags = GC_LIVE;
  t->bufferObj = abObj;
  ab->addView(t);
  t->byteOffset = byteOff;
  t->namedProps = nullptr;
  if (ab->resizable) {
    t->flags |= TA_RESIZABLE | (tracks ? TA_TRACKS : 0);
    t->viewOffset = byteOff;
    t->viewLen = len;
    placeView(*t, *ab);
  }
  setRealm(t);
  return t;
}

JSTypedArray* JSRuntime::newTypedView(JSTypedArray* base, u32 off, u32 len) {
  allocSinceGC++;
  taAllocSinceGC++;
  JSTypedArray* t = taPool.alloc();
  noteTypedArray();
  t->kind = base->kind;
  t->len = len;
  t->data = (char*)base->data + (size_t)off * taElemSize(base->kind);
  t->backing = base->backing ? base->backing : base;
  t->flags = GC_LIVE | (base->flags & TA_BUFFER);
  t->bufferObj = base->bufferObj;
  if (t->bufferObj)
    asNative<JSArrayBuffer, NK_ARRAYBUFFER>(t->bufferObj)->addView(t);
  else
    t->backing->flags |= TA_HAS_VIEWS;
  t->byteOffset = base->byteOffset + off * taElemSize(base->kind);
  t->namedProps = nullptr;
  setRealm(t);
  return t;
}

[[gnu::noinline, gnu::cold]] JSString* JSRuntime::refillStrSlot(bool mayCollect) {
  StrSlabPool::syncBump(strBumpStart, strBump);
  strBump = strEnd = strBumpStart = nullptr;
  if (mayCollect)
    maybeGC();
  if (strBump < strEnd)
    return strBump++;
  if (strPool.freeList)
    return strPool.popFree();
  if (strPool.takeBumpTail(strBumpStart, strBump, strEnd))
    return strBump++;
  if (strPool.nEmpty()) {
    JSString* mem = strPool.allocChunk();
    strBump = strBumpStart = mem;
    strEnd = mem + strPool.chunkSize();
    allocSinceGC += strPool.chunkSize();
    return strBump++;
  }
  while (gcHasSweptStrs.load(std::memory_order_acquire)) {
    allocSinceGC += drainSweptStrs(false);
    if (strPool.nEmpty()) {
      JSString* mem = strPool.allocChunk();
      strBump = strBumpStart = mem;
      strEnd = mem + strPool.chunkSize();
      return strBump++;
    }
    if (strPool.freeList)
      return strPool.popFree();
    if (strPool.takeBumpTail(strBumpStart, strBump, strEnd))
      return strBump++;
  }
  for (u32 tries = 0; tries < 4u && strPool.hasUnswept(); tries++) {
    strPool.selectSparsestUnswept();
    size_t ci = strPool.unsweptChunks.back();
    size_t lv = strPool.chunkLiveCount(ci);
    bool worthFree = (lv * 16 <= StrSlabPool::CHUNK * 15);
    size_t freed = sweepOneStrChunk(worthFree);
    allocSinceGC += freed;
    if (strPool.nEmpty()) {
      JSString* mem = strPool.allocChunk();
      strBump = strBumpStart = mem;
      strEnd = mem + strPool.chunkSize();
      return strBump++;
    }
    if (strPool.freeList)
      return strPool.popFree();
    if (strPool.takeBumpTail(strBumpStart, strBump, strEnd))
      return strBump++;
  }
  if (JSString* h = takeFromHoles(strPool, strBumpStart, strBump, strEnd, [&] { return sweepOneStrChunk(true); }))
    return h;
  sweepLazyBackground(2);
  JSString* mem = strPool.allocChunk();
  if (!mem)
    return cellWithoutChunk(strPool, strBumpStart, strBump, strEnd, mayCollect);
  strBump = strBumpStart = mem;
  strEnd = mem + strPool.chunkSize();
  allocSinceGC += strPool.chunkSize();
  return strBump++;
}

// Room for a text and the zero behind it
char* JSRuntime::newStrBuf(u32 len, u32& flags) {
  StrChunk* ch;
  if (len <= MAX_POOL_STR_CAP) {
    ch = buffer([&] { return smallStrPool.alloc(len); });
  } else {
    ch = mallocBuffer<StrChunk>(offsetof(StrChunk, buf) + (size_t)len + 1);
    ch->cap = len;
    ch->initRef(0);
  }
  ch->used = len;
  ch->buf[len] = '\0';
  flags = STR_BUF | (ch->bucket() << STR_BKT_SHIFT);
  return ch->buf;
}

// A part of an ASCII string, which the caller holds. It shares the buffer if that is not much longer than the part, so
// that a text from which one word after the other is cut off is copied a few times only
JSString* JSRuntime::partOf(JSString* s, u32 from, u32 len) {
  if (len == s->len) {
    if (s->flags & STR_BUF_OWNED)  // it may not grow in place any more
      s->flags &= ~STR_BUF_OWNED;
    return s;
  }
  if (len <= SMALL_STR_CAP || !(s->flags & STR_BUF) || strChunk(*s)->cap / 8 > len)
    return newStringRaw(s->data + from, len, false, true);
  JSString* r = allocStrSlot();
  StrChunk* ch = strChunk(*s);
  ch->incRef();
  s->flags = (s->flags & ~STR_BUF_OWNED) | STR_BUF_SHARED;
  r->data = s->data + from;
  r->chunk = ch;
  r->len = len;
  r->hash = 0;
  r->cachedPid = ~0u;
  r->flags = GC_LIVE | STR_BUF | STR_BUF_SHARED | STR_PART | STR_ASCII | (ch->bucket() << STR_BKT_SHIFT);
  StrSlabPool::markNew(r);
  return r;
}

JSString* JSRuntime::newStringRawHash(const char* p, u32 len, u32 h, bool pin) {
  if (len == 0 && emptyStr)
    return emptyStr;
  if (len == 1 && (uint8_t)p[0] < 128 && asciiStrs[(uint8_t)p[0]])
    return asciiStrs[(uint8_t)p[0]];
  JSString* s = allocStrSlot();
  s->flags = 0;
  u32 bufFlag = 0;
  if (len <= STR_INLINE_MAX) {
    static constexpr uint64_t kZero[3] = {0, 0, 0};
    memcpy(s->inlineBuf, kZero, sizeof(kZero));
    s->data = s->inlineBuf;
  } else {
    if (len > kMaxStrLen)
      throwRangeError("Invalid string length");
    allocBytes += len;
    s->data = newStrBuf(len, bufFlag);
  }
  if (len)
    memcpy(s->data, p, len);
  bool isAsc = true;
  if (len <= STR_INLINE_MAX) {
    uint64_t w0, w1, w2;
    memcpy(&w0, s->inlineBuf, 8);
    memcpy(&w1, s->inlineBuf + 8, 8);
    memcpy(&w2, s->inlineBuf + 16, 8);
    isAsc = ((w0 | w1 | w2) & 0x8080808080808080ULL) == 0;
  } else {
    u32 i = 0;
    uint64_t acc = 0;
    for (; i + 8 <= len; i += 8) {
      uint64_t w;
      memcpy(&w, s->data + i, 8);
      acc |= w;
    }
    uint8_t hi = (acc & 0x8080808080808080ULL) != 0 ? 0x80u : 0u;
    for (; i < len; i++)
      hi |= (uint8_t)s->data[i];
    isAsc = (hi & 0x80u) == 0;
  }
  if (const u32 n = isAsc ? len : (u32)utf8::join_halves(s->data, len); n < len) {
    memset(s->data + n, 0, len - n);
    if (n <= STR_INLINE_MAX && len > STR_INLINE_MAX) {
      moveInline(s, n, bufFlag);
      bufFlag = 0;
    }
    len = n;
    h = vmHashBytes(s->data, len);
  }
  s->len = len;
  s->hash = h;
  s->flags = GC_LIVE | STR_HAS_HASH | bufFlag | (pin ? GC_PIN : 0u) | (isAsc ? STR_ASCII : 0u);
  if (pin)
    StrSlabPool::markPinned(s);
  if (pin || len > STR_INLINE_MAX)
    StrSlabPool::markNew(s);
  if (!isAsc)
    hasNonAsciiStr = true;
  s->cachedPid = ~0u;
  return s;
}

// Copies a short text with zeros behind it, returns its bytes combined by `or`. Whole words, because a load of eight
// bytes that were stored in parts waits for the cache
uint64_t JSRuntime::fillInline(char* d, const char* p, u32 len) {
  uint64_t w[3] = {0, 0, 0};
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  auto load = [](const char* q, auto v) {
    memcpy(&v, q, sizeof(v));
    return v;
  };
  if (len > 16) {
    w[0] = load(p, uint64_t{});
    w[1] = load(p + 8, uint64_t{});
    w[2] = load(p + len - 8, uint64_t{}) >> (8 * (24 - len));
  } else if (len > 8) {
    w[0] = load(p, uint64_t{});
    w[1] = load(p + len - 8, uint64_t{}) >> (8 * (16 - len));
  } else if (len >= 4) {
    w[0] = load(p, uint32_t{}) | (uint64_t)load(p + len - 4, uint32_t{}) << (8 * (len - 4));
  } else if (len) {
    w[0] = (uint8_t)p[0] | (uint64_t)(uint8_t)p[len >> 1] << (8 * (len >> 1)) | (uint64_t)(uint8_t)p[len - 1] << (8 * (len - 1));
  }
#else
  if (len)
    memcpy(w, p, len);
#endif
  memcpy(d, w, sizeof(w));
  return w[0] | w[1] | w[2];
}

JSString* JSRuntime::newAsciiText(u32 len, char*& text) {
  JSString* s = allocStrSlot();
  u32 bufFlag = 0;
  if (len <= STR_INLINE_MAX) {
    memset(s->inlineBuf, 0, sizeof(s->inlineBuf));
    s->data = s->inlineBuf;
  } else {
    s->flags = 0;  // in case that there is no memory for the text
    allocBytes += len;
    s->data = newStrBuf(len, bufFlag);
    StrSlabPool::markNew(s);
  }
  text = const_cast<char*>(s->data);
  s->len = len;
  s->hash = 0;
  s->flags = GC_LIVE | bufFlag | STR_ASCII;
  s->cachedPid = ~0u;
  return s;
}

// A pinned string, as the text of a name, never collects: names are looked up where values have no root yet
[[gnu::noinline]] JSString* JSRuntime::newStringRaw(const char* p, u32 len, bool pin, bool knownAscii) {
  if (len == 0 && emptyStr)
    return emptyStr;
  if (len == 1 && (uint8_t)p[0] < 128 && asciiStrs[(uint8_t)p[0]])
    return asciiStrs[(uint8_t)p[0]];
  if (len <= STR_INLINE_MAX) {
    JSString* s = allocStrSlot(!pin);
    static_assert(sizeof(s->inlineBuf) == 24);
    s->data = s->inlineBuf;
    bool isAsc = knownAscii;
    if (isAsc) {
      memset(s->inlineBuf, 0, sizeof(s->inlineBuf));
      memcpy(s->inlineBuf, p, len);
    } else {
      isAsc = !(fillInline(s->inlineBuf, p, len) & 0x8080808080808080ULL);
      if (!isAsc)
        len = joinInline(s, len);
    }
    s->len = len;
    s->hash = 0;
    s->flags = GC_LIVE | (pin ? GC_PIN : 0u) | (isAsc ? STR_ASCII : 0u);
    if (pin) {
      StrSlabPool::markPinned(s);
      StrSlabPool::markNew(s);
    }
    if (!isAsc)
      hasNonAsciiStr = true;
    s->cachedPid = ~0u;
    return s;
  }
  if (len > kMaxStrLen)
    throwRangeError("Invalid string length");
  JSString* s = allocStrSlot(!pin);
  s->flags = 0;
  allocBytes += len;
  u32 bufFlag = 0;
  char* mem = newStrBuf(len, bufFlag);
  memcpy(mem, p, len);
  s->data = mem;
  bool isAsc = knownAscii;
  if (!isAsc) {
    u32 i = 0;
    uint64_t acc = 0;
    for (; i + 8 <= len; i += 8) {
      uint64_t w;
      memcpy(&w, p + i, 8);
      acc |= w;
    }
    uint8_t hi = (acc & 0x8080808080808080ULL) != 0 ? 0x80u : 0u;
    for (; i < len; i++)
      hi |= (uint8_t)p[i];
    isAsc = (hi & 0x80u) == 0;
    if (!isAsc) {
      len = (u32)utf8::join_halves(mem, len);
      mem[len] = '\0';
      if (len <= STR_INLINE_MAX) {
        moveInline(s, len, bufFlag);
        bufFlag = 0;
      }
    }
  }
  s->len = len;
  s->hash = 0;
  s->flags = GC_LIVE | bufFlag | (pin ? GC_PIN : 0u) | (isAsc ? STR_ASCII : 0u);
  if (pin)
    StrSlabPool::markPinned(s);
  StrSlabPool::markNew(s);
  if (!isAsc)
    hasNonAsciiStr = true;
  s->cachedPid = ~0u;
  return s;
}

[[gnu::noinline]] const char* JSRuntime::flattenRope(JSString* s) {
  if (__builtin_expect(!(s->flags & STR_ROPE), 1))
    return s->data ? s->data : "";
  u32 len = s->len;
  bool isAsc = (s->flags & STR_ROPE_ASCII) != 0;
  if (len <= STR_INLINE_MAX) {
    char tmp[STR_INLINE_MAX + 1];
    jsStrCopyRope(s, tmp);
    static constexpr uint64_t kZero[3] = {0, 0, 0};
    memcpy(s->inlineBuf, kZero, sizeof(kZero));
    if (len)
      memcpy(s->inlineBuf, tmp, len);
    s->data = s->inlineBuf;
    s->flags = (s->flags & ~(STR_ROPE | STR_ROPE_ASCII)) | (isAsc ? STR_ASCII : 0u);
    return s->data;
  }
  u32 bufFlag = 0;
  char* dst = newStrBuf(len, bufFlag);
  jsStrCopyRope(s, dst);
  allocBytes += len;
  if (StrSlabPool::isMarkedBit(s))
    oldTextGrowth += len;
  s->data = dst;
  s->flags = (s->flags & ~(STR_ROPE | STR_ROPE_ASCII)) | bufFlag | (isAsc ? STR_ASCII : 0u);
  StrSlabPool::markDirty(s);
  return dst;
}

JSString* JSRuntime::newStringRope(JSString* sa, JSString* sb, JSString* sc, JSVal rootA, JSVal rootB, JSVal rootC) {
  if (sc && sc->len == 0) {
    sc = nullptr;
    rootC = JS_UNDEF;
  }
  if (sb->len == 0) {
    if (!sc)
      return sa;
    sb = sc;
    rootB = rootC;
    sc = nullptr;
    rootC = JS_UNDEF;
  }
  if (sa->len == 0) {
    if (!sc)
      return sb;
    sa = sb;
    rootA = rootB;
    sb = sc;
    rootB = rootC;
    sc = nullptr;
    rootC = JS_UNDEF;
  }
  size_t tot = (size_t)sa->len + (size_t)sb->len + (sc ? (size_t)sc->len : 0u);
  if (tot > kMaxStrLen)
    throwRangeError("Invalid string length");
  bool isAsc = ((sa->flags & (STR_ASCII | STR_ROPE_ASCII)) != 0) &&
               ((sb->flags & (STR_ASCII | STR_ROPE_ASCII)) != 0) &&
               (!sc || (sc->flags & (STR_ASCII | STR_ROPE_ASCII)) != 0);
  // Where halves meet the text gets shorter, jsStrPut() joins them
  const u32 seams = isAsc ? 0 : (u32)halvesMeet(sa, sb) + (sc && halvesMeet(sb, sc));
  tot -= 2 * seams;
  if (__builtin_expect(allocBytes + tableGrowth >= gcByteThreshold, 0)) {  // text of ropes that were joined
    JSVal roots[3] = {rootA, rootB, rootC};
    GcFrame gf{gcTop, roots, 3};
    gcTop = &gf;
    maybeGC();
    gcTop = gf.prev;
  }
  auto allocStrRooted3 = [&]() -> JSString* {
    if (__builtin_expect(strBump < strEnd, 1))
      return strBump++;
    if (strPool.freeList)
      return strPool.popFree();
    JSVal roots[3] = {rootA, rootB, rootC};
    GcFrame gf{gcTop, roots, 3};
    gcTop = &gf;
    JSString* r = refillStrSlot();
    gcTop = gf.prev;
    sa = asPtr<JSString>(roots[0]);
    sb = asPtr<JSString>(roots[1]);
    if (sc)
      sc = asPtr<JSString>(roots[2]);
    return r;
  };
  if (tot <= STR_INLINE_MAX) {
    JSString* s = allocStrRooted3();
    static constexpr uint64_t kZero[3] = {0, 0, 0};
    memcpy(s->inlineBuf, kZero, sizeof(kZero));
    s->data = s->inlineBuf;
    char* dst = s->inlineBuf;
    auto copyPart = [&](const JSString* part) {
      if (part && part->len)
        dst = part->flags & STR_ROPE ? jsStrCopyRope(part, dst, s->inlineBuf) : jsStrPut(s->inlineBuf, dst, part->data, part->len);
    };
    copyPart(sa);
    copyPart(sb);
    copyPart(sc);
    s->len = (u32)tot;
    s->hash = 0;
    s->flags = GC_LIVE | (isAsc ? STR_ASCII : 0u);
    if (!isAsc)
      hasNonAsciiStr = true;
    s->cachedPid = ~0u;
    return s;
  }
  if (!sc && !seams && !(sa->flags & STR_ROPE) && !(sb->flags & STR_ROPE) &&
      ((sa->flags & STR_BUF_TAIL) ? sb->len <= 32u : (sa->len <= 64u && sb->len <= 8u)))
    return newStringConcatRaw(sa, sb->data, sb->len, (sb->flags & STR_ASCII) != 0, rootA, rootB);
  if (!sc && !seams && (sa->flags & STR_BUF_TAIL) && !(sb->flags & STR_ROPE)) {
    StrChunk* ch = reinterpret_cast<StrChunk*>(sa->data - offsetof(StrChunk, buf));
    if (tot <= ch->cap) {
      JSString* r = allocStrRooted3();
      ch = reinterpret_cast<StrChunk*>(sa->data - offsetof(StrChunk, buf));
      sa->flags = (sa->flags & ~(STR_BUF_TAIL | STR_BUF_OWNED)) | STR_BUF_SHARED;
      memcpy(ch->buf + sa->len, sb->data, sb->len);
      ch->used = (u32)tot;
      ch->buf[tot] = '\0';
      ch->incRef();
      r->data = ch->buf;
      r->len = (u32)tot;
      r->hash = 0;
      r->flags = GC_LIVE | STR_BUF | STR_BUF_TAIL | STR_BUF_SHARED | (ch->bucket() << STR_BKT_SHIFT) |
                 (isAsc ? STR_ASCII : 0u);
      StrSlabPool::markNew(r);
      if (!isAsc)
        hasNonAsciiStr = true;
      r->cachedPid = ~0u;
      return r;
    }
  }
  JSString* r = allocStrRooted3();
  r->data = nullptr;
  r->len = (u32)tot;
  r->hash = 0;
  r->flags = GC_LIVE | STR_ROPE | (isAsc ? STR_ROPE_ASCII : 0u);
  r->cachedPid = ~0u;
  r->rope.left = sa;
  r->rope.right = sb;
  r->rope.tail = sc;
  if (!isAsc)
    hasNonAsciiStr = true;
  return r;
}

JSString* JSRuntime::newStringConcatRaw(JSString* sa, const char* bData, u32 bLen, bool bAsc, JSVal rootA, JSVal rootB) {
  if (__builtin_expect(sa->flags & STR_ROPE, 0))
    flattenRope(sa);
  size_t tot = (size_t)sa->len + (size_t)bLen;
  if (tot > kMaxStrLen)
    throwRangeError("Invalid string length");
  auto allocStrRooted = [&]() -> JSString* {
    if (__builtin_expect(strBump < strEnd, 1))
      return strBump++;
    if (strPool.freeList)
      return strPool.popFree();
    JSVal roots[2] = {rootA, rootB};
    GcFrame gf{gcTop, roots, 2};
    gcTop = &gf;
    JSString* r = refillStrSlot();
    gcTop = gf.prev;
    sa = asPtr<JSString>(roots[0]);
    if (isTag(roots[1], TAG_STR))
      bData = asPtr<JSString>(roots[1])->data;
    return r;
  };
  bool isAsc = ((sa->flags & STR_ASCII) != 0) && bAsc;
  if (tot <= STR_INLINE_MAX) {
    if (tot == 0 && emptyStr)
      return emptyStr;
    if (tot == 1 && isAsc) {
      uint8_t c = sa->len ? (uint8_t)sa->data[0] : (uint8_t)bData[0];
      if (c < 128 && asciiStrs[c])
        return asciiStrs[c];
    }
    JSString* s = allocStrRooted();
    static constexpr char kZero[STR_INLINE_MAX + 1] = {};
    memcpy(s->inlineBuf, kZero, sizeof(kZero));
    s->data = s->inlineBuf;
    if (sa->len)
      memcpy(s->inlineBuf, sa->data, sa->len);
    if (bLen)
      memcpy(s->inlineBuf + sa->len, bData, bLen);
    s->inlineBuf[tot] = '\0';
    s->len = (u32)tot;
    s->hash = 0;
    s->flags = GC_LIVE | (isAsc ? STR_ASCII : 0u);
    if (!isAsc)
      hasNonAsciiStr = true;
    s->cachedPid = ~0u;
    return s;
  }
  if (sa->flags & STR_BUF_TAIL) {
    StrChunk* ch = reinterpret_cast<StrChunk*>(sa->data - offsetof(StrChunk, buf));
    if (tot <= ch->cap) {
      JSString* r = allocStrRooted();
      ch = reinterpret_cast<StrChunk*>(sa->data - offsetof(StrChunk, buf));
      sa->flags = (sa->flags & ~(STR_BUF_TAIL | STR_BUF_OWNED)) | STR_BUF_SHARED;
      if (bLen)
        memcpy(ch->buf + sa->len, bData, bLen);
      ch->used = (u32)tot;
      ch->buf[tot] = '\0';
      ch->incRef();
      r->data = ch->buf;
      r->len = (u32)tot;
      r->hash = 0;
      r->flags = GC_LIVE | STR_BUF | STR_BUF_TAIL | STR_BUF_SHARED | (ch->bucket() << STR_BKT_SHIFT) |
                 (isAsc ? STR_ASCII : 0u);
      StrSlabPool::markNew(r);
      if (!isAsc)
        hasNonAsciiStr = true;
      r->cachedPid = ~0u;
      return r;
    }
  }
  if (tot > (1u << 20) || allocBytes + tot >= (24u << 20)) {
    JSVal roots[2] = {rootA, rootB};
    GcFrame gf{gcTop, roots, 2};
    gcTop = &gf;
    maybeGC();
    gcTop = gf.prev;
    sa = asPtr<JSString>(roots[0]);
    if (isTag(roots[1], TAG_STR))
      bData = asPtr<JSString>(roots[1])->data;
  }
  JSString* r = allocStrRooted();
  u32 cap = 0;
  if (sa->flags & STR_BUF) {
    sa->flags &= ~(STR_BUF_TAIL | STR_BUF_OWNED);
    cap = (u32)std::min<size_t>(kMaxStrLen, tot * 2);  // not from the old one, which may have much left
  } else {
    cap = std::min<u32>((u32)kMaxStrLen, std::max<u32>(SMALL_STR_CAP, (u32)tot + ((u32)tot >> 1) + 16u));
  }
  StrChunk* ch = nullptr;
  if (cap <= MAX_POOL_STR_CAP) {
    ch = buffer([&] { return smallStrPool.alloc(cap); });
    cap = ch->cap;
  } else {
    ch = mallocBuffer<StrChunk>(offsetof(StrChunk, buf) + (size_t)cap + 1);
    ch->cap = cap;
    ch->initRef(0);
  }
  ch->used = (u32)tot;
  if (sa->len)
    memcpy(ch->buf, sa->data, sa->len);
  if (bLen)
    memcpy(ch->buf + sa->len, bData, bLen);
  ch->buf[tot] = '\0';
  allocBytes += (u32)tot + (u32)offsetof(StrChunk, buf);
  r->data = ch->buf;
  r->len = (u32)tot;
  r->hash = 0;
  r->flags = GC_LIVE | STR_BUF | STR_BUF_TAIL | (ch->bucket() << STR_BKT_SHIFT) | (isAsc ? STR_ASCII : 0u);
  StrSlabPool::markNew(r);
  if (!isAsc)
    hasNonAsciiStr = true;
  r->cachedPid = ~0u;
  return r;
}

// Short ASCII text of three parts, which may not lie in this string. Without a buffer in between: a load of eight
// bytes that were stored in parts waits for the cache
JSString* JSRuntime::newShortAscii(std::string_view a, std::string_view b, std::string_view c) {
  const size_t len = a.size() + b.size() + c.size();
  JSString* s = allocStrSlot();
  std::memset(s->inlineBuf, 0, sizeof(s->inlineBuf));
  s->data = s->inlineBuf;
  std::memcpy(s->inlineBuf, a.data(), a.size());
  std::memcpy(s->inlineBuf + a.size(), b.data(), b.size());
  std::memcpy(s->inlineBuf + a.size() + b.size(), c.data(), c.size());
  s->len = (u32)len;
  s->hash = 0;
  s->flags = GC_LIVE | STR_ASCII;
  s->cachedPid = ~0u;
  return s;
}

[[gnu::noinline, gnu::cold]] Upval* JSRuntime::refillUvSlot() {
  UpvalSlabPool::syncBump(uvBumpStart, uvBump);
  uvBump = uvEnd = uvBumpStart = nullptr;
  if (uvPool.freeList)
    return uvPool.popFree();
  if (uvPool.takeBumpTail(uvBumpStart, uvBump, uvEnd))
    return uvBump++;
  if (uvPool.nEmpty()) {
    Upval* mem = uvPool.allocChunk();
    uvBump = uvBumpStart = mem;
    uvEnd = mem + uvPool.chunkSize();
    allocSinceGC += uvPool.chunkSize();
    return uvBump++;
  }
  while (uvPool.hasUnswept()) {
    size_t freed = sweepOneUvChunk(true);
    allocSinceGC += freed;
    if (uvPool.nEmpty()) {
      Upval* mem = uvPool.allocChunk();
      uvBump = uvBumpStart = mem;
      uvEnd = mem + uvPool.chunkSize();
      return uvBump++;
    }
    if (uvPool.freeList)
      return uvPool.popFree();
    if (uvPool.takeBumpTail(uvBumpStart, uvBump, uvEnd))
      return uvBump++;
  }
  if (Upval* h = takeFromHoles(uvPool, uvBumpStart, uvBump, uvEnd, [&] { return sweepOneUvChunk(true); }))
    return h;
  Upval* mem = uvPool.allocChunk();
  if (!mem)
    return cellWithoutChunk(uvPool, uvBumpStart, uvBump, uvEnd, false);
  uvBump = uvBumpStart = mem;
  uvEnd = mem + uvPool.chunkSize();
  allocSinceGC += uvPool.chunkSize();
  return uvBump++;
}

[[gnu::noinline]] Upval* JSRuntime::newUpval(JSVal init) {
  Upval* u = nullptr;
  if (__builtin_expect(uvBump < uvEnd, 1))
    u = uvBump++;
  else if (uvPool.freeList)
    u = uvPool.popFree();
  else
    u = refillUvSlot();
  u->val = init;
  u->flags = GC_LIVE;
  return u;
}

[[gnu::noinline, gnu::cold]] JSClosure* JSRuntime::refillClSlot(bool native) {
  ClosureSlabPool::syncBump(clBumpStart, clBump);
  clBump = clEnd = clBumpStart = nullptr;
  if (!native)  // its maker holds cells and other closures for it that are in no list yet
    maybeGC();
  if (clBump < clEnd)
    return clBump++;
  if (clPool.freeList)
    return clPool.popFree();
  if (clPool.takeBumpTail(clBumpStart, clBump, clEnd))
    return clBump++;
  if (clPool.nEmpty()) {
    JSClosure* mem = clPool.allocChunk();
    clBump = clBumpStart = mem;
    clEnd = mem + clPool.chunkSize();
    allocSinceGC += clPool.chunkSize();
    return clBump++;
  }
  while (clPool.hasUnswept()) {
    size_t freed = sweepOneClChunk(true);
    allocSinceGC += freed;
    if (clPool.nEmpty()) {
      JSClosure* mem = clPool.allocChunk();
      clBump = clBumpStart = mem;
      clEnd = mem + clPool.chunkSize();
      return clBump++;
    }
    if (clPool.freeList)
      return clPool.popFree();
    if (clPool.takeBumpTail(clBumpStart, clBump, clEnd))
      return clBump++;
  }
  if (JSClosure* h = takeFromHoles(clPool, clBumpStart, clBump, clEnd, [&] { return sweepOneClChunk(true); }))
    return h;
  JSClosure* mem = clPool.allocChunk();
  if (!mem)
    return cellWithoutChunk(clPool, clBumpStart, clBump, clEnd, true);
  clBump = clBumpStart = mem;
  clEnd = mem + clPool.chunkSize();
  allocSinceGC += clPool.chunkSize();
  return clBump++;
}

[[gnu::noinline]] JSClosure* JSRuntime::newClosure(JSProto* p, JSNativeFn nat, u32 nup) {
  JSClosure* cl = nullptr;
  if (__builtin_expect(clBump < clEnd, 1))
    cl = clBump++;
  else if (clPool.freeList)
    cl = clPool.popFree();
  else
    cl = refillClSlot(!p);
  cl->proto = p;
  cl->native = nat;
  cl->nupvals = nup;
  if (nup == 0) {
    cl->upvals = nullptr;
  } else if (nup <= CL_INLINE_UPVALS) {
    cl->upvals = cl->inlineUpvals;
    for (u32 i = 0; i < nup; i++)
      cl->inlineUpvals[i] = nullptr;
  } else {
    cl->flags = 0;  // in case that there is no memory for them
    cl->upvals = nullptr;
    cl->upvals = allocUpvals(nup);
    ClosureSlabPool::markDirty(cl);
  }
  cl->flags = GC_LIVE;
  cl->props = nullptr;
  cl->superCtor = JS_UNDEF;
  cl->superProto = nullptr;
  cl->homeObj = JS_UNDEF;
  cl->nativeName = nullptr;
  cl->nativeLen = 0;
  cl->realm = !p ? nativeRealm : p->callScope == kAnyScope && (curRealm || hostIsSetUp) ? curRealm : kAnyRealm;
  if (p)
    countClosure(p, cl);
  if (p && p->isCtor && p->callScope == kAnyScope && !hostIsSetUp)
    hostClasses.push_back(cl);
  return cl;
}

bool JSRuntime::recPropOwn(PropIC* ic, u32 sid, u32 slot) {
  if (!ic || ic->mega)
    return false;
  for (u8 i = 0; i < ic->count; i++)
    if (ic->entries[i].kind == PK_OWN && ic->entries[i].shapeId == sid) {
      ic->entries[i].slot = slot;
      return false;
    }
  if (ic->count >= MAX_PIC) {
    ic->mega = true;
    markIcStale(ic);
    return true;
  }
  PropICEntry& e = ic->ensureEntries()[ic->count++];
  e.kind = PK_OWN;
  e.shapeId = sid;
  e.slot = slot;
  e.proto = nullptr;
  markIcStale(ic);
  return true;
}

bool JSRuntime::recPropFuncOwn(PropIC* ic, u32 sid, u32 slot) {
  if (!ic || ic->mega)
    return false;
  for (u8 i = 0; i < ic->count; i++)
    if (ic->entries[i].kind == PK_FUNC_OWN && ic->entries[i].shapeId == sid) {
      ic->entries[i].slot = slot;
      return false;
    }
  if (ic->count >= MAX_PIC) {
    ic->mega = true;
    markIcStale(ic);
    return true;
  }
  PropICEntry& e = ic->ensureEntries()[ic->count++];
  e.kind = PK_FUNC_OWN;
  e.shapeId = sid;
  e.slot = slot;
  e.proto = nullptr;
  markIcStale(ic);
  return true;
}

bool JSRuntime::recPropProto(PropIC* ic, u32 sid, JSObject* proto, JSVal val) {
  if (!ic || ic->mega)
    return false;
  u64 ep = propProtoEp(ic->propId);
  for (u8 i = 0; i < ic->count; i++)
    if (ic->entries[i].kind == PK_PROTO && ic->entries[i].shapeId == sid && ic->entries[i].proto == proto) {
      bool chg = (ic->entries[i].epoch != ep || ic->entries[i].cachedVal != val);
      ic->entries[i].epoch = ep;
      ic->entries[i].cachedVal = val;
      if (chg) {
        if (ic->owner)
          noteRootProto(ic->owner);
        markIcStale(ic);
      }
      return chg;
    }
  if (ic->count >= MAX_PIC) {
    ic->mega = true;
    markIcStale(ic);
    return true;
  }
  PropICEntry& e = ic->ensureEntries()[ic->count++];
  e.kind = PK_PROTO;
  e.shapeId = sid;
  e.proto = proto;
  e.epoch = ep;
  e.cachedVal = val;
  if (ic->owner)
    noteRootProto(ic->owner);
  markIcStale(ic);
  return true;
}

bool JSRuntime::recPropAcc(PropIC* ic, PropKind kind, u32 sid, JSObject* proto, JSVal fn) {
  if (!ic || ic->mega)
    return false;
  if (const JSClosure* c = asPtr<JSClosure>(fn); c->proto && ic->owner && isOtherScope(c, ic->owner->callScope)) {
    ic->mega = true;  // call() sets the global object
    markIcStale(ic);
    return true;
  }
  u64 ep = propProtoEp(ic->propId);
  for (u8 i = 0; i < ic->count; i++)
    if (ic->entries[i].kind == kind && ic->entries[i].shapeId == sid && ic->entries[i].proto == proto) {
      bool chg = (ic->entries[i].epoch != ep || ic->entries[i].cachedVal != fn);
      ic->entries[i].epoch = ep;
      ic->entries[i].cachedVal = fn;
      if (chg) {
        if (ic->owner)
          noteRootProto(ic->owner);
        markIcStale(ic);
      }
      return chg;
    }
  if (ic->count >= MAX_PIC) {
    ic->mega = true;
    markIcStale(ic);
    return true;
  }
  PropICEntry& e = ic->ensureEntries()[ic->count++];
  e.kind = kind;
  e.shapeId = sid;
  e.proto = proto;
  e.epoch = ep;
  e.cachedVal = fn;
  if (ic->owner)
    noteRootProto(ic->owner);
  markIcStale(ic);
  return true;
}

void JSRuntime::recPropTrans(PropIC* ic, u32 fromSid, u32 toSid, u32 slot) {
  if (!ic || ic->mega || shapes[fromSid].hoistedWatched)
    return;
  u64 ep = propProtoEp(ic->propId);
  for (u8 i = 0; i < ic->count; i++)
    if (ic->entries[i].kind == PK_TRANS && ic->entries[i].shapeId == fromSid) {
      ic->entries[i].epoch = ep;
      return;
    }
  if (ic->count >= MAX_PIC) {
    ic->mega = true;
    markIcStale(ic);
    return;
  }
  PropICEntry& e = ic->ensureEntries()[ic->count++];
  e.kind = PK_TRANS;
  e.shapeId = fromSid;
  e.newShapeId = toSid;
  e.slot = slot;
  e.epoch = ep;
  markIcStale(ic);
}

void JSRuntime::recElem(ElemIC* ic, u32 k) {
  if (!ic)
    return;
  if (k == EK_ARR)
    ic->sawArr = true;
  else if (k <= TA_I8)
    ic->taKind = (u8)k;
  if (ic->kind == IC_UNINIT)
    ic->kind = k;
  else if (ic->kind != k) {
    if ((ic->kind == EK_OBJ_STR && k == EK_DICT) || (ic->kind == EK_DICT && k == EK_OBJ_STR) ||
        (ic->kind == EK_OBJ_OR_DICT && (k == EK_OBJ_STR || k == EK_DICT)))
      ic->kind = EK_OBJ_OR_DICT;
    else
      ic->kind = IC_MEGA;
  }
}

bool JSRuntime::recCall(CallIC* ic, JSVal callee) {
  if (!ic || ic->mega || !isTag(callee, TAG_FUNC))
    return false;
  JSClosure* cl = asPtr<JSClosure>(callee);
  if (cl->flags & CL_STACK)
    return false;
  JSProto* p = cl->proto;
  if (p && ic->owner && isOtherScope(cl, ic->owner->callScope)) {
    ic->mega = true;
    ic->icFlags &= (u8)~1u;
    return true;
  }
  bool dedupProto = (p && p->singleClosure == nullptr && !(hasScriptScopes && p->callScope == kAnyScope));
  for (u8 i = 0; i < ic->count; i++) {
    if (ic->targets[i] == callee)
      return false;
    if (dedupProto && isTag(ic->targets[i], TAG_FUNC) && asPtr<JSClosure>(ic->targets[i])->proto == p)
      return false;
  }
  if (ic->count >= MAX_CALL_PIC) {
    ic->mega = true;
    ic->icFlags &= (u8)~1u;
    return true;
  }
  ic->targets[ic->count++] = callee;
  if (ic->owner)
    noteRootProto(ic->owner);
  markIcStale(ic);
  return true;
}

void JSRuntime::defineAccessor(JSObject* o, u32 pid, JSVal fn, bool isSet) {
  if (__builtin_expect((o->flags & OBJ_CONST_FOLDED) && isPropConstFolded(pid), 0))
    noteConstObjMut(o, pid);
  if (pid == propSymHasInstance)
    noteCustomHasInstance();
  if (pid == propSymSpecies)
    customSpecies = true;
  if (pid >= pidHasAccessor.size())
    pidHasAccessor.resize(pid + 1, 0);
  pidHasAccessor[pid] = 1;
  invalidateMegaSetTrans();
  recordOwnKey(o, pid);
  materializeMeta(o, pid);
  if (!objHasOwnAcc(o, pid)) {
    const u32 slot = (o->flags & OBJ_DICT) ? SmallU32Map::EMPTY : shapes[o->shapeId].propSlot.find(pid);
    if (!(o->flags & OBJ_DICT) && (slot != SmallU32Map::EMPTY || !shapes[o->shapeId].hasAcc) &&
        shapeTransFull(o->shapeId, accessorTransKey(o->shapeId, pid))) {
      noteObjShapeGuardMut(o);
      convertToDict(o);
      bumpObjMetaEpoch();
    }
    if (o->flags & OBJ_DICT) {
      asDict(o)->erase(pid);
      setObjSlowFlags(o, OBJ_HAS_ACC);
    } else {
      o->flags |= OBJ_HAS_ACC;
      noteShapeLeft(o);
      o->shapeId = accessorShapeFor(o->shapeId, pid);
      if (slot != SmallU32Map::EMPTY) {
        o->slots[slot] = JS_UNDEF;
        noteShapeWrite(o->shapeId, slot, JS_UNDEF);
      }
      bumpObjMetaEpoch();
    }
    ObjSlabPool::markSlow(o);
  }
  if (o->flags & OBJ_PROTO) {
    bumpProtoEpochProp(pid);
    noteObjShapeGuardMut(o);
    noteProtoPropWrite(o, pid);
  }
  bumpObjMetaEpochObj(o);
  Accessor& acc = accessors[o][pid];
  wbObj(o);
  if (isSet)
    acc.setter = fn;
  else
    acc.getter = fn;
}

JSObject* JSRuntime::errorProtoFor(const char* name) const {
  if (std::string_view(name) == "TypeError")
    return typeErrorProto ? typeErrorProto : errorProto;
  if (std::string_view(name) == "RangeError")
    return rangeErrorProto ? rangeErrorProto : errorProto;
  if (std::string_view(name) == "ReferenceError")
    return refErrorProto ? refErrorProto : errorProto;
  if (std::string_view(name) == "SyntaxError")
    return syntaxErrorProto ? syntaxErrorProto : errorProto;
  if (std::string_view(name) == "URIError")
    return uriErrorProto ? uriErrorProto : errorProto;
  if (std::string_view(name) == "EvalError")
    return evalErrorProto ? evalErrorProto : errorProto;
  if (std::string_view(name) == "AggregateError")
    return aggErrorProto ? aggErrorProto : errorProto;
  if (std::string_view(name) == "SuppressedError")
    return suppressedErrorProto ? suppressedErrorProto : errorProto;
  if (std::string_view(name) == "DOMException")
    return domExceptionProto ? domExceptionProto : errorProto;
  return errorProto ? errorProto : objProto;
}

// An own property that is not enumerable, as the ones of errors
[[gnu::noinline]] void JSRuntime::setHiddenProp(JSObject* o, u32 pid, JSVal v) {
  createDataProp(*this, o, pid, v);
  setObjSlowFlags(o, OBJ_HAS_META);
  ObjSlabPool::markSlow(o);
  propMeta[o][pid] = PropMeta{true, false, true};
}

[[gnu::noinline]] JSVal JSRuntime::newErrorObj(const char* name, std::string_view msg) {
  JSObject* p = errorProtoFor(name);
  JSObject* o = newObject(0, p ? p : objProto);
  o->flags |= OBJ_ERROR;
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{gcTop, &ov, 1};
  gcTop = &gf;
  if (!inNewErr) {
    inNewErr = true;
    ErrFrame ef;
    pushErrFrame(ef);
    if (setjmp(ef.env) == 0) {
      setErrorName(o, name);
      setHiddenProp(o, propMessage, fromPtr(TAG_STR, newString(msg)));
      captureErrorStackTier1(this, o);
      errTop = ef.prev;
    } else {
      errTop = ef.prev;
    }
    inNewErr = false;
  }
  gcTop = gf.prev;
  return ov;
}

[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwWithText(const char* type, std::string& msg) {
  const JSVal e = newErrorObj(type, msg);
  std::string().swap(msg);
  throwVal(e);
}

[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwTypeError(std::string_view msg) { throwVal(newErrorObj("TypeError", msg)); }

[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwRangeError(std::string_view msg) { throwVal(newErrorObj("RangeError", msg)); }

// For lack of cells: an error made now would need one
[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwOutOfMemory(bool collected) {
  memoryLow = true;
  if (!collected)
    gcThreshold = 0;  // the next cell that may collect does
  std::free(std::exchange(errSpare.p, nullptr));
  objPool.useReserve(), arrPool.useReserve(), strPool.useReserve(), clPool.useReserve(), uvPool.useReserve();
  throwVal(memoryError ? fromPtr(TAG_OBJ, memoryError) : JS_UNDEF);
}

[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwRefError(std::string_view msg) { throwVal(newErrorObj("ReferenceError", msg)); }

[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwSyntaxError(std::string_view msg) { throwVal(newErrorObj("SyntaxError", msg)); }

[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwURIError(std::string_view msg) { throwVal(newErrorObj("URIError", msg)); }

void JSRuntime::materializeArgsMeta(JSObject* o) {
  if (!(o->flags & OBJ_ARGS_META))
    return;
  if (o->flags & OBJ_HAS_ACC)
    makeArgsCallee(o);
  o->flags = (o->flags & ~OBJ_ARGS_META) | OBJ_HAS_META;
  if (!(o->flags & OBJ_NATIVE))
    attachNative<JSMappedArgs, NK_ARGS>(o);  // it is known by that from now on
  ensureObjSlowSet(o);
  ObjSlabPool::markSlow(o);
  if (o->flags & OBJ_HAS_ACC)
    markPidRO(propCallee);
  auto& pm = propMeta[o];
  pm[propLength] = PropMeta{true, false, true};
  pm[propCallee] = (o->flags & OBJ_HAS_ACC) ? PropMeta{false, false, false} : PropMeta{true, false, true};
  pm[propSymIterator] = PropMeta{true, false, true};
}

bool JSRuntime::isPropEnumerable(JSObject* o, u32 pid) {
  if (!(o->flags & (OBJ_HAS_META | OBJ_KEPT_META | OBJ_ARGS_META | OBJ_CTOR_META)))
    return pid != propLastIndex || !bareRe(o);
  if ((o->flags & OBJ_CTOR_META) && pid == propConstructor)
    return false;
  if (o->flags & OBJ_ARGS_META)
    return argsDefaultMeta(o, pid).enumerable;
  auto it = propMeta.find(o);
  if (it == propMeta.end())
    return true;
  auto pit = it->second.find(pid);
  return pit == it->second.end() ? true : pit->second.enumerable;
}

// Whether the key is the place of a unit in a String object, which cannot change
[[gnu::noinline]] bool JSRuntime::isBoxedUnit(const JSObject* o, u32 pid) {
  const JSVal v = static_cast<const JSPrimBox*>(o->nativeData)->val;
  if (!isTag(v, TAG_STR) || pid >= propNames.size() || propIsSym[pid])
    return false;
  const std::string_view k = propNames[pid];
  if (k.empty() || k.size() > 10 || (k[0] == '0' && k.size() > 1))
    return false;
  uint64_t i = 0;
  for (char c : k) {
    if (c < '0' || c > '9')
      return false;
    i = i * 10 + (uint64_t)(c - '0');
  }
  return i < strU16Len(asPtr<JSString>(v));
}

bool JSRuntime::isPropWritable(JSObject* o, u32 pid) {
  if (o->flags & OBJ_FROZEN)
    return isHiddenProp(pid);
  if (!(o->flags & (OBJ_HAS_META | OBJ_ARGS_META)))
    return true;
  if (o->flags & OBJ_ARGS_META)
    return argsDefaultMeta(o, pid).writable;
  auto it = propMeta.find(o);
  if (it == propMeta.end())
    return true;
  auto pit = it->second.find(pid);
  return pit == it->second.end() ? true : pit->second.writable;
}

bool JSRuntime::isPropConfigurable(JSObject* o, u32 pid) {
  if (o->flags & (OBJ_FROZEN | OBJ_SEALED))
    return isHiddenProp(pid);
  if (!(o->flags & (OBJ_HAS_META | OBJ_KEPT_META | OBJ_ARGS_META)))
    return pid != propLastIndex || !bareRe(o);
  if (o->flags & OBJ_ARGS_META)
    return argsDefaultMeta(o, pid).configurable;
  auto it = propMeta.find(o);
  if (it == propMeta.end())
    return true;
  auto pit = it->second.find(pid);
  return pit == it->second.end() ? true : pit->second.configurable;
}

// What decides about property `pid` of v, which is no plain object: an accessor, also an inherited one, or a proxy among
// the prototypes. Null and JS_UNDEF if it is a data property or missing
const Accessor* JSRuntime::accessorOf(JSVal v, u32 pid, JSVal& proxy) {
  proxy = JS_UNDEF;
  for (JSVal cur = v; isObjectLike(cur); cur = getProtoVal(cur)) {
    if (isTag(cur, TAG_OBJ) && (asPtr<JSObject>(cur)->flags & OBJ_PROXY)) {
      proxy = cur;
      return nullptr;
    }
    JSObject* p = isTag(cur, TAG_OBJ)                                                   ? asPtr<JSObject>(cur)
                  : isTag(cur, TAG_FUNC)                                                ? asPtr<JSClosure>(cur)->props
                  : isTag(cur, TAG_ARR) && (asPtr<JSArray>(cur)->flags & ARR_HAS_PROPS) ? asPtr<JSArray>(cur)->propsObj
                  : isTag(cur, TAG_TYPED)                                               ? asPtr<JSTypedArray>(cur)->namedProps
                                                                                        : nullptr;
    if (!p)
      continue;
    if ((p->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid))
      if (auto it = findAccessors(p, pid); it != accessors.end())
        if (auto a = it->second.find(pid); a != it->second.end())
          return &a->second;
    if (objHasOwn(p, pid))
      return nullptr;
  }
  return nullptr;
}

// ECMA-262 [[Get]] and [[Set]] of any object with a receiver
[[gnu::noinline, gnu::cold]] JSVal JSRuntime::getWithReceiver(JSVal obj, JSVal key, JSVal receiver) {
  if (isTag(obj, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(obj);
    return o->flags & OBJ_PROXY ? proxyGet(o, key, receiver) : getObjProp(o, propKeyId(key), nullptr, receiver);
  }
  if (obj != receiver && (isSym(key) || !isArrayIndexKey(key))) {
    JSVal proxy;
    if (const Accessor* a = accessorOf(obj, propKeyId(key), proxy))
      return a->getter != JS_UNDEF ? call(a->getter, receiver, nullptr, 0) : JS_UNDEF;
    if (proxy != JS_UNDEF)
      return proxyGet(asPtr<JSObject>(proxy), key, receiver);
  }
  return isSym(key) ? getProp(obj, propKeyId(key)) : getElem(obj, key);
}

[[gnu::noinline, gnu::cold]] bool JSRuntime::setWithReceiver(JSVal obj, JSVal key, JSVal val, JSVal receiver) {
  JSVal roots[4] = {obj, key, val, receiver};
  GcFrame gf{gcTop, roots, 4};
  gcTop = &gf;
  bool ok = true;
  if (isTag(obj, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(obj);
    if (o->flags & OBJ_PROXY) {
      ok = proxySet(o, key, val, receiver);
    } else {
      const u32 pid = propKeyId(key);
      bool simple = !hasAnyAccessor(pid);
      for (const JSObject* p = o; simple && p; p = p->proto)
        simple = !(p->flags & (OBJ_PROXY | OBJ_EXOTIC_PROTO));
      ok = setObjPropBool(o, pid, roots[2], nullptr, simple && isPlainReceiver(obj, receiver, key) ? 0 : roots[3]);
    }
    gcTop = gf.prev;
    return ok;
  }
  // No setter may see which of the two it is
  const bool plain = obj == receiver || (!(!isSym(key) && isArrayIndexKey(key) ? arrProtoHasElem : hasAnyAccessor(propKeyId(key))) &&
                                         isPlainReceiver(obj, receiver, key));
  ok = plain ? setElem(roots[0], roots[1], roots[2]) : ordinarySet(this, roots[0], roots[1], roots[2], roots[3]);
  gcTop = gf.prev;
  return ok;
}

[[gnu::noinline, gnu::cold]] JSVal JSRuntime::proxyGet(JSObject* pObj, JSVal keyVal, JSVal receiver) {
  checkStack();
  auto* pr = requireProxy(pObj, "get");
  if (pr->isSuper)
    return superGet(pr->target, propKeyId(keyVal), pr->handler);
  if (pr->ns)
    return nsGet(*pr->ns, propKeyId(keyVal));
  if (pr->globalOf != ~0u)
    return globalGet(pr->globalOf, propKeyId(keyVal), receiver);
  JSVal roots[6] = {fromPtr(TAG_OBJ, pObj), pr->target, pr->handler, keyVal, receiver, JS_UNDEF};
  GcFrame gf{gcTop, roots, 6};
  gcTop = &gf;
  JSVal trap = isHiddenKey(keyVal) ? JS_UNDEF : getProp(roots[2], propGet);
  if (!isNullish(trap)) {
    if (!isCallable(trap)) {
      gcTop = gf.prev;
      throwTypeError("Proxy 'get' trap is not a function");
    }
    roots[5] = trap;
    JSVal a[3] = {roots[1], roots[3], roots[4]};
    JSVal res = call(roots[5], roots[2], a, 3);
    roots[5] = res;
    JSVal target = roots[1];
    if (isTag(target, TAG_OBJ)) {
      JSObject* to = asPtr<JSObject>(target);
      u32 pid = propKeyId(roots[3]);
      bool hasAcc = objHasOwnAcc(to, pid);
      JSVal tv = JS_UNDEF;
      bool hasData = !hasAcc && objGetOwn(to, pid, tv);
      if ((hasData || hasAcc) && !isPropConfigurable(to, pid)) {
        if (hasData && !isPropWritable(to, pid) && !jsSameValue(res, tv)) {
          gcTop = gf.prev;
          throwTypeError("Proxy 'get' trap result violates non-configurable non-writable invariant");
        }
        if (hasAcc && accessors[to][pid].getter == JS_UNDEF && res != JS_UNDEF) {
          gcTop = gf.prev;
          throwTypeError("Proxy 'get' trap result violates non-configurable accessor invariant");
        }
      }
    }
    gcTop = gf.prev;
    return res;
  }
  JSVal r = getWithReceiver(roots[1], roots[3], roots[4]);
  gcTop = gf.prev;
  return r;
}

[[gnu::noinline, gnu::cold]] bool JSRuntime::proxySet(JSObject* pObj, JSVal keyVal, JSVal val, JSVal receiver) {
  checkStack();
  auto* pr = requireProxy(pObj, "set");
  if (pr->isSuper)
    return superSet(pObj, pr, propKeyId(keyVal), val);
  if (pr->ns)
    return false;
  if (pr->globalOf != ~0u)
    return globalSet(pr->globalOf, propKeyId(keyVal), val, receiver);
  JSVal roots[7] = {fromPtr(TAG_OBJ, pObj), pr->target, pr->handler, keyVal, val, receiver, JS_UNDEF};
  GcFrame gf{gcTop, roots, 7};
  gcTop = &gf;
  JSVal trap = isHiddenKey(keyVal) ? JS_UNDEF : getProp(roots[2], propSet);
  if (!isNullish(trap)) {
    if (!isCallable(trap)) {
      gcTop = gf.prev;
      throwTypeError("Proxy 'set' trap is not a function");
    }
    roots[6] = trap;
    JSVal a[4] = {roots[1], roots[3], roots[4], roots[5]};
    bool ok = isTruthy(call(roots[6], roots[2], a, 4));
    JSVal target = roots[1];
    if (ok && isTag(target, TAG_OBJ)) {
      JSObject* to = asPtr<JSObject>(target);
      u32 pid = propKeyId(roots[3]);
      bool hasAcc = objHasOwnAcc(to, pid);
      JSVal tv = JS_UNDEF;
      bool hasData = !hasAcc && objGetOwn(to, pid, tv);
      if ((hasData || hasAcc) && !isPropConfigurable(to, pid)) {
        if (hasData && !isPropWritable(to, pid) && !jsSameValue(roots[4], tv)) {
          gcTop = gf.prev;
          throwTypeError("Proxy 'set' trap result violates non-configurable non-writable invariant");
        }
        if (hasAcc && accessors[to][pid].setter == JS_UNDEF) {
          gcTop = gf.prev;
          throwTypeError("Proxy 'set' trap result violates non-configurable accessor invariant");
        }
      }
    }
    gcTop = gf.prev;
    return ok;
  }
  const bool ok = setWithReceiver(roots[1], roots[3], roots[4], roots[5]);
  gcTop = gf.prev;
  return ok;
}

[[gnu::noinline, gnu::cold]] bool JSRuntime::proxyHas(JSObject* pObj, JSVal keyVal) {
  checkStack();
  auto* pr = requireProxy(pObj, "has");
  if (pr->ns)
    return nsHas(*pr->ns, propKeyId(keyVal));
  if (pr->globalOf != ~0u)
    return globalHas(pr->globalOf, propKeyId(keyVal));
  JSVal roots[5] = {fromPtr(TAG_OBJ, pObj), pr->target, pr->handler, keyVal, JS_UNDEF};
  GcFrame gf{gcTop, roots, 5};
  gcTop = &gf;
  JSVal trap = isHiddenKey(keyVal) ? JS_UNDEF : getProp(roots[2], propHas);
  if (!isNullish(trap)) {
    if (!isCallable(trap)) {
      gcTop = gf.prev;
      throwTypeError("Proxy 'has' trap is not a function");
    }
    roots[4] = trap;
    JSVal a[2] = {roots[1], roots[3]};
    bool ok = isTruthy(call(roots[4], roots[2], a, 2));
    JSVal target = roots[1];
    if (!ok && isTag(target, TAG_OBJ)) {
      JSObject* to = asPtr<JSObject>(target);
      u32 pid = propKeyId(roots[3]);
      bool hasOwn = objHasOwn(to, pid) || objHasOwnAcc(to, pid);
      if (hasOwn && (!isPropConfigurable(to, pid) || (to->flags & (OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT)))) {
        gcTop = gf.prev;
        throwTypeError("Proxy 'has' trap returned false for non-configurable or non-extensible target property");
      }
    }
    gcTop = gf.prev;
    return ok;
  }
  bool r = evalBin(B_IN, roots[3], roots[1]) == JS_TRUE;
  gcTop = gf.prev;
  return r;
}

[[gnu::noinline, gnu::cold]] bool JSRuntime::proxyDelete(JSObject* pObj, JSVal keyVal) {
  checkStack();
  auto* pr = requireProxy(pObj, "deleteProperty");
  if (pr->isSuper)
    throwRefError("Unsupported reference to 'super'");
  if (pr->ns)
    return !nsHas(*pr->ns, propKeyId(keyVal));
  if (pr->globalOf != ~0u)
    return globalDelete(pr->globalOf, propKeyId(keyVal));
  JSVal roots[5] = {fromPtr(TAG_OBJ, pObj), pr->target, pr->handler, keyVal, JS_UNDEF};
  GcFrame gf{gcTop, roots, 5};
  gcTop = &gf;
  JSVal trap = isHiddenKey(keyVal) ? JS_UNDEF : getProp(roots[2], propDeleteProperty);
  if (!isNullish(trap)) {
    if (!isCallable(trap)) {
      gcTop = gf.prev;
      throwTypeError("Proxy 'deleteProperty' trap is not a function");
    }
    roots[4] = trap;
    JSVal a[2] = {roots[1], roots[3]};
    bool ok = isTruthy(call(roots[4], roots[2], a, 2));
    JSVal target = roots[1];
    if (ok && isTag(target, TAG_OBJ)) {
      JSObject* to = asPtr<JSObject>(target);
      u32 pid = propKeyId(roots[3]);
      bool hasOwn = objHasOwn(to, pid) || objHasOwnAcc(to, pid);
      if (hasOwn && (!isPropConfigurable(to, pid) || (to->flags & (OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT)))) {
        gcTop = gf.prev;
        throwTypeError("Proxy 'deleteProperty' trap returned true for non-configurable or non-extensible target property");
      }
    }
    gcTop = gf.prev;
    return ok;
  }
  bool r = delElem(roots[1], roots[3]) == JS_TRUE;
  gcTop = gf.prev;
  return r;
}

[[gnu::noinline, gnu::cold]] JSVal JSRuntime::proxyApply(JSObject* pObj, JSVal thisVal, const JSVal* args, u32 argc) {
  checkStack();
  auto* pr = requireProxy(pObj, "apply");
  JSVal roots[5] = {fromPtr(TAG_OBJ, pObj), pr->target, pr->handler, thisVal, JS_UNDEF};
  GcFrame gf{gcTop, roots, 5};
  gcTop = &gf;
  GcFrame gfArgs{gcTop, const_cast<JSVal*>(args), args ? argc : 0};
  if (args && argc)
    gcTop = &gfArgs;
  JSVal trap = getProp(roots[2], propApply);
  if (!isNullish(trap)) {
    if (!isCallable(trap)) {
      gcTop = gf.prev;
      throwTypeError("Proxy 'apply' trap is not a function");
    }
    roots[4] = trap;
    JSArray* arr = newArray(argc);
    for (u32 i = 0; i < argc; i++)
      arr->data[i] = args[i];
    JSVal a[3] = {roots[1], roots[3], fromPtr(TAG_ARR, arr)};
    GcFrame gfCall{gcTop, a, 3};
    gcTop = &gfCall;
    JSVal r = call(roots[4], roots[2], a, 3);
    gcTop = gf.prev;
    return r;
  }
  JSVal r = call(roots[1], roots[3], args, argc);
  gcTop = gf.prev;
  return r;
}

[[gnu::noinline, gnu::cold]] JSVal JSRuntime::proxyConstruct(JSObject* pObj, const JSVal* args, u32 argc, JSVal newTarget) {
  checkStack();
  auto* pr = requireProxy(pObj, "construct");
  JSVal roots[5] = {fromPtr(TAG_OBJ, pObj), pr->target, pr->handler, newTarget, JS_UNDEF};
  GcFrame gf{gcTop, roots, 5};
  gcTop = &gf;
  GcFrame gfArgs{gcTop, const_cast<JSVal*>(args), args ? argc : 0};
  if (args && argc)
    gcTop = &gfArgs;
  JSVal trap = getProp(roots[2], propConstruct);
  if (!isNullish(trap)) {
    if (!isCallable(trap)) {
      gcTop = gf.prev;
      throwTypeError("Proxy 'construct' trap is not a function");
    }
    roots[4] = trap;
    JSArray* arr = newArray(argc);
    for (u32 i = 0; i < argc; i++)
      arr->data[i] = args[i];
    JSVal a[3] = {roots[1], fromPtr(TAG_ARR, arr), roots[3]};
    GcFrame gfCall{gcTop, a, 3};
    gcTop = &gfCall;
    JSVal res = call(roots[4], roots[2], a, 3);
    gcTop = gf.prev;
    if (!isObjectLike(res))
      throwTypeError("Proxy 'construct' trap returned non-object");
    return res;
  }
  JSVal r = construct(roots[1], args, argc, roots[3]);
  gcTop = gf.prev;
  return r;
}

void JSRuntime::recMethod(JSVal v, const JSObject* home, PropIC* ic) {
  const u32 pid = ic->propId;
  if (pid == propLength || (pid < propArrIdx.size() && propArrIdx[pid] != UINT32_MAX))
    return;  // they have these themselves
  if (home->flags & OBJ_DICT) {
    if (const JSDict* d = asDict(home); d->lastSlot < d->cap && d->tbl[d->lastSlot].pid == pid)
      ic->dictIdx = d->lastSlot;
    return;
  }
  const u32 slot = shapes[home->shapeId].propSlot.find(pid);
  if (slot >= 65536u || ((home->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)))
    return;
  MegaGetEntry& me = megaGetCache[megaHash(home->shapeId, pid) & MEGA_GET_MASK];
  me.shapeId = home->shapeId;
  me.pid = pid;
  me.slot = (u16)slot;
  me.kind = PK_OWN;
  const u8 kind = isTag(v, TAG_STR) ? PRIM_STR : PRIM_ARR;
  if (!(ic->prims & kind) && !ic->count)
    markIcStale(ic);
  ic->prims |= kind;
}

JSVal JSRuntime::peekProp(JSObject* o, u32 pid) {
  if (__builtin_expect(propIsSym[pid] == 2, 0)) {
    JSVal v = JS_UNDEF;
    return o && objGetOwn(o, pid, v) ? v : JS_UNDEF;
  }
  for (JSObject* p = o; p; p = p->proto) {
    if (p == o->proto)
      markProtoChain(p);
    if ((p->flags & OBJ_PROXY) || ((p->flags & OBJ_NATIVE) && p->nativeKind == NK_HOST_NAMED))
      return JS_UNDEF;
    if ((p->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid))
      if (auto it = findAccessors(p, pid); it != accessors.end() && it->second.count(pid))
        return JS_UNDEF;
    if (JSVal v = JS_UNDEF; objGetOwn(p, pid, v))
      return v;
  }
  return JS_UNDEF;
}

JSVal JSRuntime::getObjProp(JSObject* o, u32 pid, PropIC* ic, JSVal receiver, bool skipMega) {
  if (ic)
    ic->ran = true;
  if (o->flags & OBJ_PROXY) {
    if (JSVal gv; tryGetGlobalFast(o, pid, gv))
      return gv;
    if (ic)
      ic->mega = true;
    if (const auto* pr = asNative<JSProxy, NK_PROXY>(o); pr && pr->ns)
      return nsGet(*pr->ns, pid);
    return proxyGet(o, propKeyToVal(pid), receiver ? receiver : fromPtr(TAG_OBJ, o));
  }
  if (__builtin_expect((o->flags & OBJ_NATIVE) && o->nativeKind == NK_ARGS, 0)) {
    JSVal mv;
    if (getMappedArg(o, pid, mv)) {
      if (ic)
        ic->mega = true;
      return mv;
    }
  }
  if (__builtin_expect((o->flags & OBJ_NATIVE) && o->nativeKind == NK_HOST_NAMED, 0)) {
    if (ic)
      ic->mega = true;
    if (JSVal named = JS_UNDEF; hostNamed(o, pid, &named))
      return named;
  }
  if (__builtin_expect((o->flags & OBJ_NATIVE) && o->nativeKind == NK_PRIM_BOX, 0)) {
    JSVal bv = static_cast<JSPrimBox*>(o->nativeData)->val;
    if (isTag(bv, TAG_STR) && pid < propNames.size() && !propIsSym[pid]) {
      std::string_view sv = propNames[pid];
      if (!sv.empty() && sv[0] >= '0' && sv[0] <= '9') {
        double d = strToNum(sv);
        int64_t ii = (int64_t)d;
        if (ii >= 0 && (double)ii == d && std::to_string(ii) == sv) {
          JSString* s = asPtr<JSString>(bv);
          if (s->flags & STR_ASCII) {
            if ((uint64_t)ii < s->len)
              return fromPtr(TAG_STR, newStringRaw(s->data + ii, 1));
          } else {
            int32_t cu = strU16CharCodeAt(s, ii);
            if (cu >= 0)
              return fromPtr(TAG_STR, newString(utf16UnitToStr(cu)));
          }
        }
      }
    }
  }
  if (ic && !ic->mega && !(o->flags & (OBJ_HAS_ACC | OBJ_ODD)) && receiver == 0) {
    bool isExotic = (o->flags & OBJ_EXOTIC_PROTO) != 0;
    for (u8 i = 0; i < ic->count; i++) {
      PropICEntry& e = ic->entries[i];
      if (e.kind == PK_OWN && e.shapeId == o->shapeId) {
        if (megaGetCache && !(o->flags & OBJ_DICT) && e.slot < 65536u) {
          MegaGetEntry& me = megaGetCache[megaHash(o->shapeId, pid) & MEGA_GET_MASK];
          me.shapeId = o->shapeId;
          me.pid = pid;
          me.slot = (u16)e.slot;
          me.kind = PK_OWN;
        }
        return o->slots[e.slot];
      }
      if (isExotic)
        continue;
      if (e.kind == PK_PROTO && e.shapeId == o->shapeId && e.proto == o->proto && e.epoch == propProtoEp(pid)) {
        if (megaGetCache && !(o->flags & OBJ_DICT)) {
          MegaGetEntry& me = megaGetCache[megaHash(o->shapeId, pid) & MEGA_GET_MASK];
          me.shapeId = o->shapeId;
          me.pid = pid;
          me.proto = o->proto;
          me.epoch = (u32)propProtoEp(pid);
          me.cachedVal = e.cachedVal;
          me.kind = PK_PROTO;
          megaGetHasProto = true;
        }
        return e.cachedVal;
      }
      if (e.kind == PK_GETTER && e.shapeId == o->shapeId && e.proto == o->proto && e.epoch == propProtoEp(pid))
        return call(e.cachedVal, fromPtr(TAG_OBJ, o), nullptr, 0);
    }
  } else if (!skipMega && megaGetCache && !(o->flags & (OBJ_ODD | OBJ_DICT)) &&
             (!(o->flags & OBJ_HAS_ACC) || !hasAnyAccessor(pid)) && receiver == 0) {
    const MegaGetEntry& me = megaGetCache[megaHash(o->shapeId, pid) & MEGA_GET_MASK];
    if (me.shapeId == o->shapeId && me.pid == pid) {
      if (me.kind == PK_OWN)
        return o->slots[me.slot];
      if (!(o->flags & OBJ_EXOTIC_PROTO) && me.proto == o->proto && me.epoch == (u32)propProtoEp(pid))
        return me.kind == PK_GETTER ? call(me.cachedVal, fromPtr(TAG_OBJ, o), nullptr, 0) : me.cachedVal;
    }
  }
  JSVal rec = receiver ? receiver : fromPtr(TAG_OBJ, o);
  if (pid == propLastIndex)
    if (const JSRegExp* re = bareRe(o))
      return fromNum((double)re->lastIndex);
  if ((o->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)) {
    auto ait = findAccessors(o, pid);
    if (ait != accessors.end()) {
      auto pit = ait->second.find(pid);
      if (pit != ait->second.end()) {
        if (ic)
          ic->mega = true;
        return pit->second.getter != JS_UNDEF ? call(pit->second.getter, rec, nullptr, 0) : JS_UNDEF;
      }
    }
  }
  if (o->flags & OBJ_DICT) {
    if (const auto* e = asDict(o)->find(pid)) {
      recDict(ic, o);
      return e->val;
    }
  } else {
    u32 sl = shapes[o->shapeId].propSlot.find(pid);
    if (sl != SmallU32Map::EMPTY) {
      JSVal v = o->slots[sl];
      if (!(o->flags & OBJ_ODD) && receiver == 0) {
        if (!(o->flags & OBJ_HAS_ACC))
          recPropOwn(ic, o->shapeId, sl);
        if (sl < 65536u && (!(o->flags & OBJ_HAS_ACC) || !hasAnyAccessor(pid))) {
          MegaGetEntry& me = megaGetCache[megaHash(o->shapeId, pid) & MEGA_GET_MASK];
          me.shapeId = o->shapeId;
          me.pid = pid;
          me.slot = (u16)sl;
          me.kind = PK_OWN;
        }
      }
      return v;
    }
  }
  JSObject* last = o;
  JSObject* p = o->proto;
  while (p) {
    if (p->flags & OBJ_PROXY) {
      checkStack();
      JSVal r = proxyGet(p, propKeyToVal(pid), rec);
      return r;
    }
    if (__builtin_expect(pid == propLastIndex, 0) && bareRe(p))
      spreadRe(p);  // the value gets into caches
    if ((p->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)) {
      auto ait = findAccessors(p, pid);
      if (ait != accessors.end()) {
        auto pit = ait->second.find(pid);
        if (pit != ait->second.end()) {
          if (receiver == 0 && !(o->flags & (OBJ_DICT | OBJ_HAS_ACC | OBJ_ODD | OBJ_PROXY)) && isTag(pit->second.getter, TAG_FUNC)) {
            markProtoChain(o->proto);
            recPropAcc(ic, PK_GETTER, o->shapeId, o->proto, pit->second.getter);
            MegaGetEntry& me = megaGetCache[megaHash(o->shapeId, pid) & MEGA_GET_MASK];
            me.shapeId = o->shapeId;
            me.pid = pid;
            me.proto = o->proto;
            me.epoch = (u32)propProtoEp(pid);
            me.cachedVal = pit->second.getter;
            me.kind = PK_GETTER;
            megaGetHasProto = true;
          } else if (ic) {
            ic->mega = true;
          }
          return pit->second.getter != JS_UNDEF ? call(pit->second.getter, rec, nullptr, 0) : JS_UNDEF;
        }
      }
    }
    JSVal pv = JS_UNDEF;
    if (objGetOwn(p, pid, pv)) {
      markProtoChain(o->proto);
      if (o->proto && receiver == 0 && !(o->flags & (OBJ_DICT | OBJ_HAS_ACC | OBJ_ODD | OBJ_EXOTIC_PROTO))) {
        recPropProto(ic, o->shapeId, o->proto, pv);
        MegaGetEntry& me = megaGetCache[megaHash(o->shapeId, pid) & MEGA_GET_MASK];
        me.shapeId = o->shapeId;
        me.pid = pid;
        me.proto = o->proto;
        me.epoch = (u32)propProtoEp(pid);
        me.cachedVal = pv;
        me.kind = PK_PROTO;
        megaGetHasProto = true;
      }
      return pv;
    }
    last = p;
    p = p->proto;
  }
  if (__builtin_expect((last->flags & OBJ_EXOTIC_PROTO) != 0, 0)) {
    JSVal epv = findExoticProto(last);
    if (epv != JS_NULL) {
      if (JSVal gv; isTag(epv, TAG_OBJ) && tryGetGlobalFast(asPtr<JSObject>(epv), pid, gv))
        return gv;
      return getProtoValProp(epv, pid, rec);
    }
  }
  markProtoChain(o->proto);
  if (receiver == 0 && !(o->flags & (OBJ_DICT | OBJ_HAS_ACC | OBJ_ODD | OBJ_EXOTIC_PROTO))) {
    if (o->proto)
      recPropProto(ic, o->shapeId, o->proto, JS_UNDEF);
    MegaGetEntry& me = megaGetCache[megaHash(o->shapeId, pid) & MEGA_GET_MASK];
    me.shapeId = o->shapeId;
    me.pid = pid;
    me.proto = o->proto;
    me.epoch = (u32)propProtoEp(pid);
    me.cachedVal = JS_UNDEF;
    me.kind = PK_PROTO;
    megaGetHasProto = true;
  }
  return JS_UNDEF;
}

[[gnu::noinline, gnu::cold]] JSVal JSRuntime::getProtoValProp(JSVal pv, u32 pid, JSVal rec) {
  checkStack();
  while (isObjectLike(pv)) {
    if (isTag(pv, TAG_OBJ))
      return getObjProp(asPtr<JSObject>(pv), pid, nullptr, rec);
    if (isTag(pv, TAG_ARR)) {
      JSArray* a = asPtr<JSArray>(pv);
      if (pid == propLength)
        return fromNum((double)a->len);
      if (pid < propNames.size() && !propIsSym[pid]) {
        const std::string& nm = propNames[pid];
        if (!nm.empty() && nm[0] >= '0' && nm[0] <= '9') {
          double sd = strToNum(nm);
          int64_t si = (int64_t)sd;
          if (si >= 0 && si <= 4294967294LL && (double)si == sd && std::to_string(si) == nm &&
              (uint64_t)si < a->len && !((a->flags & ARR_SPARSE) && isArrHole(a, (u32)si)))
            return arrGetAt(a, (u32)si);
        }
      }
      if (a->flags & ARR_RE_MATCH) {
        if (pid == propIndex)
          return fromNum((double)a->holeCount);
        if (pid == propInput)
          return a->reInput ? fromPtr(TAG_STR, a->reInput) : JS_UNDEF;
        if (pid == propGroups)
          return JS_UNDEF;
      } else if ((a->flags & ARR_HAS_PROPS) && a->propsObj) {
        JSObject* po = a->propsObj;
        if ((po->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)) {
          auto ait = findAccessors(po, pid);
          if (ait != accessors.end()) {
            auto pit = ait->second.find(pid);
            if (pit != ait->second.end())
              return pit->second.getter != JS_UNDEF ? call(pit->second.getter, rec, nullptr, 0) : JS_UNDEF;
          }
        }
        JSVal v = JS_UNDEF;
        if (objGetOwn(po, pid, v))
          return v;
      }
      pv = arrProtoValFor(a);
      continue;
    }
    if (isTag(pv, TAG_TYPED)) {
      JSTypedArray* t = asPtr<JSTypedArray>(pv);
      if (t->namedProps && objHasOwnAny(t->namedProps, pid))
        return getObjProp(t->namedProps, pid, nullptr, rec);
      if (pid < propNames.size() && !propIsSym[pid]) {
        double dn = 0.0;
        if (isCanonicalNumericIndex(propNames[pid], dn)) {
          u32 llen = t->len;
          int64_t i = (int64_t)dn;
          if (!std::isfinite(dn) || dn < 0.0 || dn >= (double)llen || (double)i != dn)
            return JS_UNDEF;
          return getElem(pv, fromNum(dn));
        }
      }
      if (pid == propLength)
        return fromNum((double)t->len);
      if (pid == propByteLength)
        return fromNum((double)t->len * taElemSize(t->kind));
      if (pid == propByteOffset)
        return fromNum((double)t->byteOffset);
      if (pid == propBuffer)
        return fromPtr(TAG_OBJ, getTypedBuffer(t));
      pv = taProtoValFor(t);
      continue;
    }
    if (isTag(pv, TAG_FUNC)) {
      JSClosure* cl = asPtr<JSClosure>(pv);
      if (cl->props) {
        JSObject* po = cl->props;
        if ((po->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)) {
          auto ait = findAccessors(po, pid);
          if (ait != accessors.end()) {
            auto pit = ait->second.find(pid);
            if (pit != ait->second.end())
              return pit->second.getter != JS_UNDEF ? call(pit->second.getter, rec, nullptr, 0) : JS_UNDEF;
          }
        }
        JSVal v = JS_UNDEF;
        if (objGetOwn(po, pid, v))
          return v;
      }
      if (pid == propPrototype && funcHasLazyProto(cl)) {
        if (JSObject* fp = ensureFuncProto(cl))
          return fromPtr(TAG_OBJ, fp);
      }
      if (isFuncBuiltin(cl, pid))
        return funcBuiltin(cl, pid);
      pv = getProtoVal(pv);
      continue;
    }
    break;
  }
  return JS_UNDEF;
}

[[gnu::noinline, gnu::cold]] bool JSRuntime::hasProtoValProp(JSVal pv, u32 pid) {
  while (isObjectLike(pv)) {
    if (isTag(pv, TAG_OBJ)) {
      JSObject* p = asPtr<JSObject>(pv);
      if (p->flags & OBJ_PROXY)
        return proxyHas(p, propKeyToVal(pid));
      if (objHasOwn(p, pid))
        return true;
      if (objHasOwnAcc(p, pid))
        return true;
      if ((p->flags & OBJ_NATIVE) && p->nativeKind == NK_PRIM_BOX) {
        JSVal bv = static_cast<JSPrimBox*>(p->nativeData)->val;
        if (isTag(bv, TAG_STR) && pid < propNames.size() && !propIsSym[pid]) {
          if (pid == propLength)
            return true;
          double d = strToNum(propNames[pid]);
          int64_t ii = (int64_t)d;
          JSString* s = asPtr<JSString>(bv);
          u32 slen = strU16Len(s);
          if (ii >= 0 && (double)ii == d && std::to_string(ii) == propNames[pid] && (uint64_t)ii < slen)
            return true;
        }
      }
      if (p->flags & OBJ_EXOTIC_PROTO) {
        auto it = exoticProtos.find(p);
        pv = (it != exoticProtos.end()) ? it->second : JS_NULL;
      } else {
        pv = p->proto ? fromPtr(TAG_OBJ, p->proto) : JS_NULL;
      }
      continue;
    }
    if (isTag(pv, TAG_ARR)) {
      JSArray* a = asPtr<JSArray>(pv);
      if (pid == propLength)
        return true;
      if (pid < propNames.size() && !propIsSym[pid]) {
        const std::string& nm = propNames[pid];
        if (!nm.empty() && nm[0] >= '0' && nm[0] <= '9') {
          double sd = strToNum(nm);
          int64_t si = (int64_t)sd;
          if (si >= 0 && si <= 4294967294LL && (double)si == sd && std::to_string(si) == nm &&
              (uint64_t)si < a->len && !((a->flags & ARR_SPARSE) && isArrHole(a, (u32)si)))
            return true;
        }
      }
      if (a->flags & ARR_RE_MATCH) {
        if (pid == propIndex || pid == propInput || pid == propGroups)
          return true;
      } else if ((a->flags & ARR_HAS_PROPS) && a->propsObj) {
        if (objHasOwn(a->propsObj, pid) ||
            objHasOwnAcc(a->propsObj, pid))
          return true;
      }
      pv = arrProtoValFor(a);
      continue;
    }
    if (isTag(pv, TAG_TYPED)) {
      JSTypedArray* t = asPtr<JSTypedArray>(pv);
      if (t->namedProps && objHasOwnAny(t->namedProps, pid))
        return true;
      if (pid < propNames.size() && !propIsSym[pid]) {
        double dn = 0.0;
        if (isCanonicalNumericIndex(propNames[pid], dn)) {
          u32 llen = t->len;
          int64_t i = (int64_t)dn;
          return std::isfinite(dn) && dn >= 0.0 && (double)i == dn && (uint64_t)i < llen;
        }
      }
      if (pid == propLength || pid == propByteLength || pid == propByteOffset || pid == propBuffer)
        return true;
      pv = taProtoValFor(t);
      continue;
    }
    if (isTag(pv, TAG_FUNC)) {
      JSClosure* cl = asPtr<JSClosure>(pv);
      if (isFuncBuiltin(cl, pid))
        return true;
      if (pid == propPrototype && funcHasLazyProto(cl))
        return true;
      if (cl->props && (objHasOwn(cl->props, pid) ||
                        objHasOwnAcc(cl->props, pid)))
        return true;
      pv = getProtoVal(pv);
      continue;
    }
    break;
  }
  return false;
}

// Returns: 1 if handled by inherited setter, 0 if blocked by getter-only or non-writable prop, -1 if not found/writable
[[gnu::noinline, gnu::cold]] int JSRuntime::checkExoticProtoSet(JSVal pv, u32 pid, JSVal val, JSVal rec) {
  while (isObjectLike(pv)) {
    if (isTag(pv, TAG_OBJ)) {
      JSObject* p = asPtr<JSObject>(pv);
      if (p->flags & OBJ_PROXY)
        return proxySet(p, propKeyToVal(pid), val, rec) ? 1 : 0;
      if ((p->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)) {
        auto ait = findAccessors(p, pid);
        if (ait != accessors.end()) {
          auto pit = ait->second.find(pid);
          if (pit != ait->second.end()) {
            if (pit->second.setter != JS_UNDEF) {
              call(pit->second.setter, rec, &val, 1);
              return 1;
            }
            return 0;
          }
        }
      }
      if (objHasOwn(p, pid))
        return ((p->flags & (OBJ_HAS_META | OBJ_ARGS_META)) && !isPropWritable(p, pid)) ? 0 : -1;
      if (p->flags & OBJ_EXOTIC_PROTO) {
        auto it = exoticProtos.find(p);
        pv = (it != exoticProtos.end()) ? it->second : JS_NULL;
      } else {
        pv = p->proto ? fromPtr(TAG_OBJ, p->proto) : JS_NULL;
      }
      continue;
    }
    if (isTag(pv, TAG_ARR)) {
      JSArray* a = asPtr<JSArray>(pv);
      if (pid == propLength)
        return (a->flags & (ARR_FROZEN | ARR_LEN_NONWRITABLE)) ? 0 : -1;
      if ((a->flags & ARR_HAS_PROPS) && a->propsObj) {
        JSObject* po = a->propsObj;
        if ((po->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)) {
          auto ait = findAccessors(po, pid);
          if (ait != accessors.end()) {
            auto pit = ait->second.find(pid);
            if (pit != ait->second.end()) {
              if (pit->second.setter != JS_UNDEF) {
                call(pit->second.setter, rec, &val, 1);
                return 1;
              }
              return 0;
            }
          }
        }
        if (objHasOwn(po, pid))
          return ((po->flags & (OBJ_HAS_META | OBJ_ARGS_META)) && !isPropWritable(po, pid)) ? 0 : -1;
      }
      if (u32 i; pid < propNames.size() && !propIsSym[pid] && isArrayIndexKey(propNames[pid], i) && i < a->len && !isArrHole(a, i))
        return (a->flags & ARR_FROZEN) ? 0 : -1;
      pv = arrProtoValFor(a);
      continue;
    }
    if (isTag(pv, TAG_TYPED)) {
      JSTypedArray* t = asPtr<JSTypedArray>(pv);
      if (pid < propNames.size() && !propIsSym[pid]) {
        double dn = 0.0;
        if (isCanonicalNumericIndex(propNames[pid], dn))
          return 0;
      }
      pv = taProtoValFor(t);
      continue;
    }
    if (isTag(pv, TAG_FUNC)) {
      JSClosure* cl = asPtr<JSClosure>(pv);
      if (cl->props) {
        JSObject* po = cl->props;
        if ((po->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)) {
          auto ait = findAccessors(po, pid);
          if (ait != accessors.end()) {
            auto pit = ait->second.find(pid);
            if (pit != ait->second.end()) {
              if (pit->second.setter != JS_UNDEF) {
                call(pit->second.setter, rec, &val, 1);
                return 1;
              }
              return 0;
            }
          }
        }
        if (objHasOwn(po, pid))
          return ((po->flags & (OBJ_HAS_META | OBJ_ARGS_META)) && !isPropWritable(po, pid)) ? 0 : -1;
      }
      pv = getProtoVal(pv);
      continue;
    }
    break;
  }
  return -1;
}

// name or length of a function with these props, which the caller keeps alive: whatever the prototypes have
void JSRuntime::defineFuncProp(JSObject* o, u32 pid, JSVal v) {
  GcFrame gf{gcTop, &v, 1};
  gcTop = &gf;
  constexpr u32 kRestrict = OBJ_HAS_META | OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT | OBJ_EXOTIC_PROTO;
  const u32 savedFlags = o->flags & kRestrict;
  JSObject* savedProto = o->proto;
  o->flags &= ~kRestrict;
  o->proto = nullptr;
  setObjProp(o, pid, v);
  o->proto = savedProto;
  setObjSlowFlags(o, savedFlags | OBJ_HAS_META);
  ObjSlabPool::markSlow(o);
  propMeta[o][pid] = PropMeta{false, false, true};
  markPidRO(pid);
  gcTop = gf.prev;
}

JSObject* JSRuntime::ensureFuncProto(JSClosure* cl) {
  if (!funcHasLazyProto(cl))
    return nullptr;
  if (!cl->props) {
    cl->props = newObject(0, funcProtoFor(cl));
    wbClosure(cl);
  }
  if (objHasOwn(cl->props, propPrototype)) {
    JSVal pv = getObjProp(cl->props, propPrototype);
    return isTag(pv, TAG_OBJ) ? asPtr<JSObject>(pv) : nullptr;
  }
  const JSIntrinsics& in = intrinsics(realmOfFunc(cl));
  JSObject* protoBase = cl->proto->isGen ? (cl->proto->isAsync ? in.asyncGenProto : in.genProto) : in.objProto;
  JSObject* p = newObject(0, protoBase);
  JSVal pvNew = fromPtr(TAG_OBJ, p);
  JSVal clV = fromPtr(TAG_FUNC, cl);
  JSVal roots[2] = {pvNew, clV};
  GcFrame gf{gcTop, roots, 2};
  gcTop = &gf;
  if (!cl->proto->isGen) {
    setObjProp(p, propConstructor, clV);
    p->flags |= OBJ_CTOR_META;
  }
  p->flags |= OBJ_NEW_PROTO;
  JSObject* savedProto = cl->props->proto;
  u32 savedFlags = cl->props->flags & (OBJ_HAS_META | OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT | OBJ_EXOTIC_PROTO);
  cl->props->proto = nullptr;
  cl->props->flags &= ~(OBJ_HAS_META | OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT | OBJ_EXOTIC_PROTO);
  setObjProp(cl->props, propPrototype, pvNew);
  cl->props->proto = savedProto;
  setObjSlowFlags(cl->props, savedFlags | OBJ_HAS_META);
  ObjSlabPool::markSlow(cl->props);
  propMeta[cl->props][propPrototype] = PropMeta{true, false, false};
  gcTop = gf.prev;
  return p;
}

[[gnu::noinline, gnu::cold]] JSObject* JSRuntime::materializeReMatchProps(JSArray* a) {
  if (!(a->flags & ARR_RE_MATCH))
    return (a->flags & ARR_HAS_PROPS) ? a->propsObj : nullptr;
  u32 idx = a->holeCount;
  JSVal inpV = a->reInput ? fromPtr(TAG_STR, a->reInput) : JS_UNDEF;
  JSVal roots[2] = {fromPtr(TAG_ARR, a), inpV};
  GcFrame gf{gcTop, roots, 2};
  gcTop = &gf;
  u32 s1 = transitionShape(0, propIndex);
  u32 s2 = transitionShape(s1, propInput);
  u32 s3 = transitionShape(s2, propGroups);
  shapes[s3].nonNumMask |= 6ULL;
  shapes[s3].nonBoolMask |= 7ULL;
  JSObject* po = newObject(s3, nullptr);
  po->proto = nullptr;
  po->slots[0] = fromNum((double)idx);
  po->slots[1] = roots[1];
  po->slots[2] = JS_UNDEF;
  a->flags = (a->flags & ~ARR_RE_MATCH) | ARR_HAS_PROPS;
  a->holeCount = 0;
  a->propsObj = po;
  ArraySlabPool::markDirty(a);
  wbArr(a);
  gcTop = gf.prev;
  return po;
}

// Looks a data property up and enters it there; false if it is not a plain one
[[gnu::noinline]] bool JSRuntime::arrPropsFind(JSArray* a, u32 pid, JSVal& out) {
  JSObject* const po = a->propsObj;
  if (!megaGetCache || (po->flags & (OBJ_HAS_ACC | OBJ_DICT)) || propIsSym[pid] == 2)
    return false;
  MegaGetEntry me;
  me.shapeId = po->shapeId;
  me.pid = pid;
  if (const u32 sl = shapes[po->shapeId].propSlot.find(pid); sl != SmallU32Map::EMPTY) {
    if (sl >= 65536u)
      return false;
    me.slot = (u16)sl;
    me.kind = PK_OWN;
    out = po->slots[sl];
    megaGetCache[megaHash(po->shapeId, pid) & MEGA_GET_MASK] = me;
    return true;
  }
  const JSVal pv = arrProtoValFor(a);
  if (!isTag(pv, TAG_OBJ))
    return false;
  for (JSObject* p = asPtr<JSObject>(pv); p; p = p->proto) {
    if ((p->flags & (OBJ_PROXY | OBJ_EXOTIC_PROTO)) || ((p->flags & OBJ_NATIVE) && p->nativeKind == NK_HOST_NAMED))
      return false;
    const Accessor* acc = nullptr;
    if ((p->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid))
      if (const auto it = findAccessors(p, pid); it != accessors.end())
        if (const auto at = it->second.find(pid); at != it->second.end())
          acc = &at->second;
    if (acc ? !isTag(acc->getter, TAG_FUNC) : !objGetOwn(p, pid, out)) {
      if (acc)
        return false;
      continue;
    }
    if (acc)
      out = acc->getter;
    markProtoChain(asPtr<JSObject>(pv));
    me.proto = asPtr<JSObject>(pv);
    me.epoch = (u32)propProtoEp(pid);
    me.cachedVal = out;
    me.kind = acc ? PK_GETTER : PK_PROTO;
    megaGetHasProto = true;
    megaGetCache[megaHash(po->shapeId, pid) & MEGA_GET_MASK] = me;
    if (acc)
      out = call(out, fromPtr(TAG_ARR, a), nullptr, 0);
    return true;
  }
  return false;
}

JSVal JSRuntime::getProp(JSVal objVal, u32 pid, PropIC* ic) {
  if (ic)
    ic->ran = true;
  if (isTag(objVal, TAG_OBJ)) {
    if (ic && pid == propLength)
      ic->icFlags |= 8u;
    return getObjProp(asPtr<JSObject>(objVal), pid, ic);
  }
  if (isTag(objVal, TAG_ARR)) {
    JSArray* a = asPtr<JSArray>(objVal);
    if (pid == propLength) {
      if (ic)
        ic->icFlags |= 4u;
      return fromNum((double)a->len);
    }
    if (__builtin_expect(pid < propArrIdx.size() && propArrIdx[pid] != UINT32_MAX, 0)) {
      if (ic)
        ic->mega = true;
      return getElem(objVal, fromNum((double)propArrIdx[pid]));
    }
    if (a->flags & ARR_RE_MATCH) {
      if (pid == propIndex)
        return fromNum((double)a->holeCount);
      if (pid == propInput)
        return a->reInput ? fromPtr(TAG_STR, a->reInput) : JS_UNDEF;
      if (pid == propGroups)
        return JS_UNDEF;
    } else if (a->flags & ARR_HAS_PROPS) {
      if (a->propsObj) {
        JSVal v = JS_UNDEF;
        if (arrPropsHit(a, pid, v) || arrPropsFind(a, pid, v)) {
          if (ic)
            ic->ofArrays = true;
          return v;
        }
        if (objGetOwn(a->propsObj, pid, v))
          return v;
        if ((a->propsObj->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)) {
          auto ait = findAccessors(a->propsObj, pid);
          if (ait != accessors.end() && ait->second.count(pid))
            return getObjProp(a->propsObj, pid, nullptr, objVal);
        }
      }
    }
    JSVal prVal = arrProtoValFor(a);
    if (isTag(prVal, TAG_OBJ))
      return getObjProp(asPtr<JSObject>(prVal), pid, nullptr, objVal);
    return isObjectLike(prVal) ? getProtoValProp(prVal, pid, objVal) : JS_UNDEF;
  }
  if (isTag(objVal, TAG_TYPED)) {
    JSTypedArray* t = asPtr<JSTypedArray>(objVal);
    if (t->namedProps && objHasOwnAny(t->namedProps, pid))
      return getObjProp(t->namedProps, pid, nullptr, objVal);
    if (pid == propLength) {
      if (ic)
        ic->icFlags |= IC_LEN_TA;
      return fromNum((double)t->len);
    }
    if (__builtin_expect(pid < propArrIdx.size() && propArrIdx[pid] != UINT32_MAX, 0)) {
      if (ic)
        ic->mega = true;
      return getElem(objVal, fromNum((double)propArrIdx[pid]));
    }
    if (pid == propByteLength)
      return fromNum((double)t->len * taElemSize(t->kind));
    if (pid == propByteOffset)
      return fromNum((double)t->byteOffset);
    if (pid == propBuffer)
      return fromPtr(TAG_OBJ, getTypedBuffer(t));
    JSVal prVal = taProtoValFor(t);
    if (isTag(prVal, TAG_OBJ))
      return getObjProp(asPtr<JSObject>(prVal), pid, nullptr, objVal);
    return isObjectLike(prVal) ? getProtoValProp(prVal, pid, objVal) : JS_UNDEF;
  }
  if (isTag(objVal, TAG_STR)) {
    JSString* s = asPtr<JSString>(objVal);
    if (pid == propLength) {
      if (ic)
        ic->icFlags |= 8u;
      if (s->flags & STR_ASCII)
        return fromNum((double)s->len);
      return fromNum((double)strU16Len(s));
    }
    if (__builtin_expect(pid < propArrIdx.size() && propArrIdx[pid] != UINT32_MAX, 0)) {
      if (ic)
        ic->mega = true;
      JSVal ch = JS_UNDEF;
      if (strTryIndex(s, fromNum((double)propArrIdx[pid]), ch))
        return ch;
    }
    return strProto ? getObjProp(strProto, pid, nullptr, objVal) : JS_UNDEF;
  }
  if (isNum(objVal))
    return numProto ? getObjProp(numProto, pid, nullptr, objVal) : JS_UNDEF;
  if (objVal == JS_TRUE || objVal == JS_FALSE)
    return boolProto ? getObjProp(boolProto, pid, nullptr, objVal) : JS_UNDEF;
  if (isSym(objVal))
    return symProto ? getObjProp(symProto, pid, nullptr, objVal) : JS_UNDEF;
  if (isBigInt(objVal))
    return bigIntProto ? getObjProp(bigIntProto, pid, nullptr, objVal) : JS_UNDEF;
  if (isTag(objVal, TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(objVal);
    if (cl->props) {
      JSObject* pr = cl->props;
      if (__builtin_expect(!(pr->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_ODD | OBJ_DICT)), 1)) {
        u32 sl = shapes[pr->shapeId].propSlot.find(pid);
        if (sl != SmallU32Map::EMPTY) {
          recPropFuncOwn(ic, pr->shapeId, sl);
          if (megaGetCache && sl < 65536u) {
            MegaGetEntry& me = megaGetCache[megaHash(pr->shapeId, pid) & MEGA_GET_MASK];
            me.shapeId = pr->shapeId;
            me.pid = pid;
            me.slot = (u16)sl;
            me.kind = PK_OWN;
          }
          return pr->slots[sl];
        }
      } else {
        JSVal v = JS_UNDEF;
        if (objGetOwn(pr, pid, v)) {
          if ((pr->flags & (OBJ_DICT | OBJ_PROXY | OBJ_ODD)) == OBJ_DICT)
            recDict(ic, pr);
          return v;
        }
        if ((pr->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)) {
          auto ait = findAccessors(pr, pid);
          if (ait != accessors.end() && ait->second.count(pid))
            return getObjProp(pr, pid, nullptr, objVal);
        }
      }
    }
    if (pid == propPrototype && funcHasLazyProto(cl)) {
      if (JSObject* fp = ensureFuncProto(cl)) {
        if (cl->props && !(cl->props->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_ODD | OBJ_DICT))) {
          u32 sl = shapes[cl->props->shapeId].propSlot.find(pid);
          if (sl != SmallU32Map::EMPTY) {
            recPropFuncOwn(ic, cl->props->shapeId, sl);
            if (megaGetCache && sl < 65536u) {
              MegaGetEntry& me = megaGetCache[megaHash(cl->props->shapeId, pid) & MEGA_GET_MASK];
              me.shapeId = cl->props->shapeId;
              me.pid = pid;
              me.slot = (u16)sl;
              me.kind = PK_OWN;
            }
          }
        }
        return fromPtr(TAG_OBJ, fp);
      }
    }
    if (pid == propName || pid == propLength) {
      if (isFuncBuiltin(cl, pid))
        return funcBuiltin(cl, pid);
      if (isTag(cl->superCtor, TAG_FUNC))
        return getProtoValProp(cl->superCtor, pid, objVal);
    }
    if (cl->props) {
      if (cl->props->flags & OBJ_EXOTIC_PROTO) {
        auto it = exoticProtos.find(cl->props);
        return (it != exoticProtos.end() && isObjectLike(it->second))
                   ? getProtoValProp(it->second, pid, objVal)
                   : JS_UNDEF;
      }
      return cl->props->proto ? getObjProp(cl->props->proto, pid, nullptr, objVal) : JS_UNDEF;
    }
    JSObject* fp = funcProtoFor(cl);
    return fp ? getObjProp(fp, pid, nullptr, objVal) : JS_UNDEF;
  }
  return JS_UNDEF;
}

[[gnu::noinline]] void JSRuntime::growSlots(JSObject* o, u32 slot) {
  if (o->flags & OBJ_PACKED) {
    auto* packed = static_cast<JSPromise*>(o->nativeData);
    *attachRecord<JSPromise, NK_PROMISE>(o) = std::move(*packed);
    packed->~JSPromise();
    o->flags &= ~OBJ_PACKED;
    o->slots = o->inlineSlots;
    o->cap = INLINE_SLOTS;
    std::fill(o->inlineSlots, o->inlineSlots + INLINE_SLOTS, JS_UNDEF);
    if (slot < INLINE_SLOTS)
      return;
  }
  const u32 ncap = std::max(o->cap * 2, slot + 1);
  u32 acap = 0;
  bool pooled = false;
  JSVal* ns = allocObjExtSlots(ncap, acap, pooled);
  memcpy(ns, o->slots, o->cap * sizeof(JSVal));
  std::fill(ns + o->cap, ns + acap, JS_UNDEF);
  freeObjExtSlots(*o);
  o->slots = ns;
  o->cap = acap;
  o->flags = (o->flags & ~OBJ_POOLED_SLOTS) | OBJ_EXT_SLOTS | (pooled ? OBJ_POOLED_SLOTS : 0u);
  ObjSlabPool::markSlow(o);
}

bool JSRuntime::setObjPropBool(JSObject* o, u32 pid, JSVal val, PropIC* ic, JSVal receiver, bool wideShape, bool skipMega) {
  if (ic)
    ic->ran = true;
  const bool isFreeWrite = (o->flags & OBJ_SLOW_SET) == OBJ_CONST_FOLDED && !isPropConstFolded(pid) && shapes[o->shapeId].propSlot.find(pid) != SmallU32Map::EMPTY;
  if (__builtin_expect((!(o->flags & (OBJ_SLOW_SET & ~OBJ_HAS_ACC)) || isFreeWrite) && (!receiver || receiver == fromPtr(TAG_OBJ, o)), 1)) {
    bool accPid = hasAnyAccessor(pid);
    bool objHasAcc = (o->flags & OBJ_HAS_ACC) != 0;
    if (!objHasAcc || !accPid) {
      if (__builtin_expect(pid == propSymHasInstance, 0))
        noteCustomHasInstance();
      u32 mIdx = megaHash(o->shapeId, pid) & MEGA_SET_MASK;
      MegaSetEntry& ms = megaSetCache[mIdx];
      if (!skipMega && ms.shapeId == o->shapeId && ms.pid == pid) {
        if (!ms.isTrans) {
          u32 sl = ms.slot;
          o->slots[sl] = val;
          if (isHeapVal(val)) {
            o->flags |= OBJ_HAS_HEAP;
            wbObj(o);
          }
          if (ms.nonNumOk < 2u && (ms.nonNumOk == 0u || !isNum(val))) {
            noteShapeWrite(o->shapeId, sl, val);
            ms.nonNumOk = shapeWriteMetaState(o->shapeId, sl);
          }
          if (ic && !ic->mega && !objHasAcc)
            recPropOwn(ic, o->shapeId, sl);
          return true;
        }
        if (!objHasAcc && receiver == 0 && !(o->flags & OBJ_ODD) && ms.slot < o->cap && !anyFrozenObj &&
            (!accPid || protoChainNoAcc(o->proto)) && (!hasAnyRO(pid) || protoChainNoRO(o->proto))) {
          u32 oldSid = o->shapeId, nsid = ms.newShapeId, sl = ms.slot;
          o->shapeId = nsid;
          o->slots[sl] = val;
          objMetaEpoch++;
          valArr = nullptr;
          if (__builtin_expect(shapes[oldSid].objSlotTargetWatched, 0))
            invalidateObjSlotTarget(oldSid);
          if (isHeapVal(val)) {
            o->flags |= OBJ_HAS_HEAP;
            wbObj(o);
          }
          if (ms.nonNumOk < 2u && (ms.nonNumOk == 0u || !isNum(val))) {
            noteShapeWrite(nsid, sl, val, true);
            ms.nonNumOk = shapeWriteMetaState(nsid, sl);
          }
          if (ic && !ic->mega && !hasAnyRO(pid) && !accPid)
            recPropTrans(ic, oldSid, nsid, sl);
          return true;
        }
      }
      u32 sl = shapes[o->shapeId].propSlot.find(pid);
      if (sl != SmallU32Map::EMPTY) {
        o->slots[sl] = val;
        if (isHeapVal(val)) {
          o->flags |= OBJ_HAS_HEAP;
          wbObj(o);
        }
        noteShapeWrite(o->shapeId, sl, val);
        if (!objHasAcc)
          recPropOwn(ic, o->shapeId, sl);
        if (sl < 65536u && pid != propSymHasInstance && !shapes[o->shapeId].hasSlowSet) {
          ms.shapeId = o->shapeId;
          ms.pid = pid;
          ms.newShapeId = o->shapeId;
          ms.slot = (u16)sl;
          ms.nonNumOk = shapeWriteMetaState(o->shapeId, sl);
          ms.isTrans = 0;
        }
        return true;
      }
      if (!objHasAcc && ic && !ic->mega && !(o->flags & OBJ_ODD) && receiver == 0) {
        for (u8 i = 0; i < ic->count; i++) {
          const PropICEntry& e = ic->entries[i];
          if (e.kind == PK_SETTER && e.shapeId == o->shapeId && e.proto == o->proto && e.epoch == propProtoEp(pid)) {
            call(e.cachedVal, fromPtr(TAG_OBJ, o), &val, 1);
            return true;
          }
        }
      }
      bool roPid = hasAnyRO(pid);
      if (__builtin_expect(!objHasAcc && !(o->flags & OBJ_ODD) && receiver == 0 && !anyFrozenObj &&
                               (!accPid || protoChainNoAcc(o->proto)) && (!roPid || protoChainNoRO(o->proto)),
                           1)) {
        u32 oldSid = o->shapeId;
        u32 nsid = shapes[oldSid].trans.find(pid);
        if (__builtin_expect(nsid != SmallU32Map::EMPTY, 1)) {
          u32 slot = shapes[oldSid].nslots;
          if (__builtin_expect(slot >= o->cap, 0))
            growSlots(o, slot);
          o->shapeId = nsid;
          o->slots[slot] = val;
          bumpObjMetaEpochTrans(oldSid);
          if (isHeapVal(val)) {
            o->flags |= OBJ_HAS_HEAP;
            wbObj(o);
          }
          noteShapeWrite(nsid, slot, val, true);
          if (!roPid && !accPid)
            recPropTrans(ic, oldSid, nsid, slot);
          if (slot < 65536u && pid != propSymHasInstance && !shapes[oldSid].hasSlowSet && !shapes[oldSid].hoistedWatched && !shapes[oldSid].objSlotTargetWatched) {
            ms.shapeId = oldSid;
            ms.pid = pid;
            ms.newShapeId = nsid;
            ms.slot = (u16)slot;
            ms.nonNumOk = shapeWriteMetaState(nsid, slot);
            setMegaTrans(ms, (roPid || accPid) ? 2u : 1u);
          }
          return true;
        }
        u32 dictThresh = (ic != nullptr || wideShape) ? 512u : DICT_THRESHOLD;
        if (shapes[oldSid].nslots < dictThresh && roomForShape(oldSid)) {
          nsid = transitionShape(oldSid, pid);
          u32 slot = shapes[oldSid].nslots;
          if (slot >= o->cap)
            growSlots(o, slot);
          o->shapeId = nsid;
          o->slots[slot] = val;
          bumpObjMetaEpochTrans(oldSid);
          if (isHeapVal(val)) {
            o->flags |= OBJ_HAS_HEAP;
            wbObj(o);
          }
          noteShapeWrite(nsid, slot, val, true);
          if (!roPid && !accPid)
            recPropTrans(ic, oldSid, nsid, slot);
          if (slot < 65536u && pid != propSymHasInstance && !shapes[oldSid].hasSlowSet && !shapes[oldSid].hoistedWatched && !shapes[oldSid].objSlotTargetWatched) {
            ms.shapeId = oldSid;
            ms.pid = pid;
            ms.newShapeId = nsid;
            ms.slot = (u16)slot;
            ms.nonNumOk = shapeWriteMetaState(nsid, slot);
            setMegaTrans(ms, (roPid || accPid) ? 2u : 1u);
          }
          return true;
        }
      }
    }
  }
  if ((o->flags & OBJ_NATIVE) && o->nativeKind == NK_PRIM_BOX && isBoxedUnit(o, pid))
    return false;
  if (o->flags & OBJ_PROXY) {
    if ((receiver == 0 || receiver == fromPtr(TAG_OBJ, o)) && trySetGlobalFast(o, pid, val))
      return true;
    if (ic)
      ic->mega = true;
    checkStack();
    bool r = proxySet(o, propKeyToVal(pid), val, receiver ? receiver : fromPtr(TAG_OBJ, o));
    return r;
  }
  JSVal rec = receiver ? receiver : fromPtr(TAG_OBJ, o);
  if (JSRegExp* re = __builtin_expect((o->flags & OBJ_ODD) != 0, 0) ? bareRe(o) : nullptr) {
    if (const u32 at = isNum(val) ? (u32)(int64_t)std::clamp(asNum(val), 0.0, 4294967295.0) : 0;
        pid == propLastIndex && rec == fromPtr(TAG_OBJ, o) && val == fromNum((double)at)) {
      re->lastIndex = at;
      return true;
    }
    spreadRe(o);
  }
  JSObject* last = o;
  bool foundOwn = false;
  for (JSObject* p = o; p; p = p->proto) {
    last = p;
    if (p != o && (p->flags & OBJ_PROXY)) {
      if (ic)
        ic->mega = true;
      checkStack();
      bool r = proxySet(p, propKeyToVal(pid), val, rec);
      return r;
    }
    if ((p->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)) {
      auto ait = findAccessors(p, pid);
      if (ait != accessors.end()) {
        auto pit = ait->second.find(pid);
        if (pit != ait->second.end()) {
          if (p != o && (receiver == 0 || receiver == fromPtr(TAG_OBJ, o)) &&
              !(o->flags & (OBJ_SLOW_SET | OBJ_ODD)) && isTag(pit->second.setter, TAG_FUNC)) {
            markProtoChain(o->proto);
            recPropAcc(ic, PK_SETTER, o->shapeId, o->proto, pit->second.setter);
          } else if (ic) {
            ic->mega = true;
          }
          if (pit->second.setter != JS_UNDEF) {
            call(pit->second.setter, rec, &val, 1);
            return true;
          }
          return false;
        }
      }
    }
    if (objHasOwn(p, pid)) {
      if ((p->flags & (OBJ_HAS_META | OBJ_ARGS_META)) && !isPropWritable(p, pid)) {
        if (ic)
          ic->mega = true;
        return false;
      }
      foundOwn = true;
      break;
    }
  }
  if (!foundOwn && __builtin_expect((last->flags & OBJ_EXOTIC_PROTO) != 0, 0)) {
    JSVal epv = findExoticProto(last);
    if (epv != JS_NULL) {
      int r = checkExoticProtoSet(epv, pid, val, rec);
      if (r >= 0) {
        if (ic)
          ic->mega = true;
        return r != 0;
      }
    }
  }
  // ES2015 §9.1.9.1 OrdinarySetWithOwnDescriptor: when Receiver differs from target O,
  // data property creation/update targets Receiver, not O.
  if (receiver && receiver != fromPtr(TAG_OBJ, o)) {
    if (ic)
      ic->mega = true;
    if (!isObjectLike(rec))
      return false;
    if (isTag(rec, TAG_OBJ)) {
      JSObject* ro = asPtr<JSObject>(rec);
      if (ro->flags & OBJ_PROXY) {
        JSVal kv = propKeyToVal(pid);
        JSVal rts[4] = {rec, kv, val, JS_UNDEF};
        GcFrame gf{gcTop, rts, 4};
        gcTop = &gf;
        JSVal ex = proxyGetOwnPropDesc(asPtr<JSObject>(rts[0]), rts[1]);
        rts[3] = ex;
        bool hasEx = (ex != JS_UNDEF && isTag(ex, TAG_OBJ));
        if (hasEx) {
          JSObject* eo = asPtr<JSObject>(rts[3]);
          if (getObjProp(eo, propGet) != JS_UNDEF || getObjProp(eo, propSet) != JS_UNDEF ||
              !isTruthy(getObjProp(eo, propWritable))) {
            gcTop = gf.prev;
            return false;
          }
        }
        JSObject* desc = newObject(0, objProto);
        rts[3] = fromPtr(TAG_OBJ, desc);
        setObjPropBool(desc, internProp("value"), rts[2]);
        if (!hasEx) {
          setObjPropBool(desc, propWritable, JS_TRUE);
          setObjPropBool(desc, propEnumerable, JS_TRUE);
          setObjPropBool(desc, propConfigurable, JS_TRUE);
        }
        bool ok = proxyDefineProperty(asPtr<JSObject>(rts[0]), rts[1], rts[3]);
        gcTop = gf.prev;
        return ok;
      }
      if ((ro->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)) {
        auto ait = findAccessors(ro, pid);
        if (ait != accessors.end() && ait->second.count(pid))
          return false;
      }
      o = ro;
      ic = nullptr;
    } else if (isTag(rec, TAG_FUNC)) {
      JSClosure* cl = asPtr<JSClosure>(rec);
      if (!cl->props) {
        cl->props = newObject(0, funcProtoFor(cl));
        wbClosure(cl);
      }
      JSObject* ro = cl->props;
      if ((ro->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)) {
        auto ait = findAccessors(ro, pid);
        if (ait != accessors.end() && ait->second.count(pid))
          return false;
      }
      o = ro;
      ic = nullptr;
    } else {
      return setOnReceiver(this, propKeyToVal(pid), val, rec);
    }
  }
  if ((o->flags & OBJ_FROZEN) && !isHiddenProp(pid)) {
    if (ic)
      ic->mega = true;
    return false;
  }
  if (__builtin_expect((o->flags & OBJ_NATIVE) && o->nativeKind == NK_ARGS, 0)) {
    int mr = setMappedArg(o, pid, val);
    if (mr >= 0) {
      if (ic)
        ic->mega = true;
      return mr != 0;
    }
  }
  if (__builtin_expect((o->flags & OBJ_NATIVE) && o->nativeKind == NK_HOST_NAMED, 0)) {
    if (ic)
      ic->mega = true;
    if (hostNamed(o, pid, nullptr))  // Web IDL 3.9.2: a name of the host is not writable
      return false;
  }
  if (o->flags & (OBJ_HAS_META | OBJ_ARGS_META)) {
    if (!isPropWritable(o, pid)) {
      if (ic)
        ic->mega = true;
      return false;
    }
  }
  if (__builtin_expect(pid == propSymHasInstance, 0))
    noteCustomHasInstance();
  if (__builtin_expect((o->flags & OBJ_CONST_FOLDED) && isPropConstFolded(pid), 0))
    noteConstObjMut(o, pid);
  if (o->flags & OBJ_PROTO) {
    bumpProtoEpochProp(pid);
    noteObjShapeGuardMut(o);
    noteProtoPropWrite(o, pid);
  }
  if (o->flags & OBJ_DICT) {
    JSDict* d = asDict(o);
    if (isHeapVal(val)) {
      o->flags |= OBJ_HAS_HEAP;
      wbObj(o);
    }
    if (auto* e = d->find(pid)) {
      e->val = val;
      recDict(ic, o);
      return true;
    }
    if ((o->flags & (OBJ_SEALED | OBJ_NONEXT)) && !isHiddenProp(pid)) {
      if (ic)
        ic->mega = true;
      return false;
    }
    d->set(pid, val);
    if (o->flags & OBJ_HAS_ACC)
      recordOwnKey(o, pid);
    return true;
  }
  u32 sl = shapes[o->shapeId].propSlot.find(pid);
  if (sl != SmallU32Map::EMPTY) {
    o->slots[sl] = val;
    if (isHeapVal(val)) {
      o->flags |= OBJ_HAS_HEAP;
      wbObj(o);
    }
    noteShapeWrite(o->shapeId, sl, val);
    if (!(o->flags & OBJ_SLOW_SET))
      recPropOwn(ic, o->shapeId, sl);
    return true;
  }
  if ((o->flags & (OBJ_SEALED | OBJ_NONEXT)) && !isHiddenProp(pid)) {
    if (ic)
      ic->mega = true;
    return false;
  }
  u32 oldSid = o->shapeId;
  u32 dictThresh = ((o->flags & (OBJ_PROTO | OBJ_NEW_PROTO)) || ic != nullptr || wideShape) ? 512u : DICT_THRESHOLD;
  if (shapes[oldSid].nslots >= dictThresh ||
      shapeTransFull(oldSid, pid)) {
    noteObjShapeGuardMut(o);
    convertToDict(o);
    bumpObjMetaEpoch();
    if (o->flags & OBJ_PROTO)
      bumpProtoEpochProp(pid);
    if (isHeapVal(val)) {
      o->flags |= OBJ_HAS_HEAP;
      wbObj(o);
    }
    asDict(o)->set(pid, val);
    if (o->flags & OBJ_HAS_ACC)
      recordOwnKey(o, pid);
    if (ic)
      ic->mega = true;
    return true;
  }
  u32 nsid = transitionShape(oldSid, pid);
  u32 slot = shapes[nsid].propSlot.find(pid);
  if (slot >= o->cap)
    growSlots(o, slot);
  o->shapeId = nsid;
  o->slots[slot] = val;
  if (o->flags & OBJ_HAS_ACC)
    recordOwnKey(o, pid);
  bumpObjMetaEpochTrans(oldSid);
  if (isHeapVal(val)) {
    o->flags |= OBJ_HAS_HEAP;
    wbObj(o);
  }
  noteShapeWrite(nsid, slot, val, true);
  if (!(o->flags & OBJ_SLOW_SET))
    recPropTrans(ic, oldSid, nsid, slot);
  return true;
}

[[gnu::noinline]] void JSRuntime::setObjProp(JSObject* o, u32 pid, JSVal val, PropIC* ic) {
  setObjPropBool(o, pid, val, ic);
}

// The caller holds the array
JSObject* JSRuntime::arrNamedProps(JSArray* a) {
  if (a->flags & ARR_RE_MATCH)
    materializeReMatchProps(a);
  if ((a->flags & ARR_HAS_PROPS) && a->propsObj)
    return a->propsObj;
  arrClearObjMono(a);
  JSObject* po = newObject(0, nullptr);
  po->proto = nullptr;
  a->propsObj = po;
  a->flags |= ARR_HAS_PROPS;
  ArraySlabPool::markDirty(a);
  wbArr(a);
  if (!(a->flags & ARR_HOST_LIST) && arrDenyExt(a->flags))
    setObjSlowFlags(po, a->flags & ARR_FROZEN ? OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT : a->flags & ARR_SEALED ? OBJ_SEALED | OBJ_NONEXT : OBJ_NONEXT);
  return po;
}

// Gives an array a prototype other than the one of its realm. An object is kept with the named properties, others in
// exoticProtos. The caller holds both
void JSRuntime::setArrProto(JSArray* a, JSVal proto) {
  JSObject* const props = isTag(proto, TAG_OBJ) ? arrNamedProps(a) : nullptr;
  arrClearObjMono(a);
  eraseExoticProto(a);
  a->flags |= ARR_CUSTOM_PROTO;
  if (props) {
    props->nativeData = asPtr<JSObject>(proto);
  } else {
    arrForgetProto(a);
    setExoticProto(a, proto);
  }
  ArraySlabPool::markDirty(a);
  wbArrVal(a, proto);
}

bool JSRuntime::setPropBool(JSVal objVal, u32 pid, JSVal val, PropIC* ic) {
  if (ic)
    ic->ran = true;
  if (isTag(objVal, TAG_OBJ))
    return setObjPropBool(asPtr<JSObject>(objVal), pid, val, ic);
  if (isTag(objVal, TAG_TYPED)) {
    JSTypedArray* t = asPtr<JSTypedArray>(objVal);
    if (__builtin_expect(pid < propArrIdx.size() && propArrIdx[pid] != UINT32_MAX, 0)) {
      if (ic)
        ic->mega = true;
      return setElem(objVal, fromNum((double)propArrIdx[pid]), val);
    }
    if ((pid == propLength || pid == propBuffer || pid == propByteLength || pid == propByteOffset) &&
        !(t->namedProps && objHasOwnAny(t->namedProps, pid)))
      return false;
    if (!t->namedProps || !objHasOwnAny(t->namedProps, pid))
      if (const int r = setThroughProto(objVal, pid, val, (t->flags & TA_CUSTOM_PROTO) != 0); r >= 0)
        return r != 0;
    JSObject* props = typedNamedProps(t);
    return setObjPropBool(props, pid, val, nullptr, objHasOwnAcc(props, pid) ? objVal : 0);
  }
  if (isTag(objVal, TAG_ARR)) {
    JSArray* a = asPtr<JSArray>(objVal);
    if (pid != propLength && (pid >= propArrIdx.size() || propArrIdx[pid] == UINT32_MAX)) {
      if (a->flags & ARR_RE_MATCH)
        materializeReMatchProps(a);
      if (!(a->flags & ARR_HAS_PROPS) || !a->propsObj || !objHasOwnAny(a->propsObj, pid))
        if (const int r = setThroughProto(objVal, pid, val, (a->flags & ARR_CUSTOM_PROTO) != 0); r >= 0)
          return r != 0;
    }
    if ((a->flags & ARR_FROZEN) &&
        (!(a->flags & ARR_HOST_LIST) || pid == propLength || (pid < propArrIdx.size() && propArrIdx[pid] != UINT32_MAX)))
      return false;
    if (__builtin_expect(pid < propArrIdx.size() && propArrIdx[pid] != UINT32_MAX, 0)) {
      if (ic)
        ic->mega = true;
      u32 ai = propArrIdx[pid];
      return setElem(objVal, fromNum((double)ai), val);
    }
    if (pid == propLength) {
      if (a->flags & ARR_LEN_NONWRITABLE)
        return false;
      JSVal roots[2] = {objVal, val};
      GcFrame gf{gcTop, roots, 2};
      gcTop = &gf;
      u32 nlen = (u32)asNum(arrayLength(this, val));
      gcTop = gf.prev;
      if (a->flags & (ARR_FROZEN | ARR_LEN_NONWRITABLE))  // since the conversion
        return nlen == a->len;
      bool allGone = true;
      if (nlen > a->len) {
        arrClearObjMono(a);
        if (a->flags & ARR_I32)
          arrUnpackI32(a);
        if (a->flags & ARR_RE_MATCH)
          materializeReMatchProps(a);
        if (!(a->flags & ARR_BIG_SPARSE) && (nlen <= kMaxDenseHoles || nlen <= a->cap)) {
          arrEnsure(a, nlen);
          a->flags |= ARR_SPARSE;
          a->holeCount += nlen - a->len;
          std::fill(a->data + a->len, a->data + nlen, JS_HOLE);
        } else {
          arrGrowSparse(a, nlen);
        }
      } else if (nlen < a->len) {
        const u32 want = nlen;
        if (arrHasOddElems(a))
          nlen = arrDropOddElems(a, nlen);
        if (a->flags & ARR_SEALED)
          for (u32 i = a->len; i > nlen; i--)
            if (!isArrHole(a, i - 1)) {
              nlen = i;
              break;
            }
        allGone = nlen == want;
        if (a->flags & ARR_SPARSE) {
          u32 dEnd = std::min(a->len, a->cap);
          for (u32 i = nlen; i < dEnd; i++) {
            if (a->data[i] == JS_HOLE) {
              a->data[i] = JS_UNDEF;
              if (a->holeCount > 0)
                a->holeCount--;
            }
          }
          if (a->holeCount == 0 && !(a->flags & ARR_BIG_SPARSE))
            a->flags &= ~ARR_SPARSE;
        }
        if (a->flags & ARR_BIG_SPARSE) {
          auto it = arrSparse.find(a);
          if (it != arrSparse.end()) {
            for (auto sit = it->second.begin(); sit != it->second.end();)
              if (sit->first >= nlen)
                sit = it->second.erase(sit);
              else
                ++sit;
            if (it->second.empty())
              arrSparse.erase(it);
          }
        }
      }
      a->len = nlen;
      invalidateArrVal(a);
      return allGone;
    }
    if (a->flags & (ARR_SEALED | ARR_NONEXT)) {
      if (!(a->flags & ARR_HAS_PROPS) || !a->propsObj || !objHasOwn(a->propsObj, pid))
        return false;
    }
    JSObject* po = arrNamedProps(a);
    if ((po->flags & OBJ_HAS_ACC) && hasAnyAccessor(pid)) {
      auto ait = findAccessors(po, pid);
      if (ait != accessors.end() && ait->second.count(pid))
        return setObjPropBool(po, pid, val, nullptr, objVal);
    }
    return setObjPropBool(po, pid, val);
  }
  if (isTag(objVal, TAG_FUNC)) {
    if (pid == propCall)
      anyFuncOwnCall = true;
    if (pid == propApply) {
      anyFuncOwnApply = true;
      bumpProtoEpochProp(propApply);
    }
    JSClosure* cl = asPtr<JSClosure>(objVal);
    if (pid == propPrototype)
      ensureFuncProto(cl);
    if (!cl->props) {
      cl->props = newObject(0, funcProtoFor(cl));
      wbClosure(cl);
    }
    return setObjPropBool(cl->props, pid, val, nullptr, hasAnyAccessor(pid) ? objVal : 0, true);
  }
  return false;
}

[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwPriv(JSVal v, u32 pid, bool set, bool twice) {
  const u32 kind = propSymId[pid];
  const OnFrame<std::string> name(this, propKeyText(pid));
  if (twice)
    throwTypeError(kind == PRIV_FIELD ? "Cannot initialize " + name + " twice on the same object"
                                      : "Cannot initialize private methods of class " + name + " twice on the same object");
  if (kind == PRIV_STATIC_BRAND)
    throwTypeError("Receiver must be class " + name);
  if (isNullish(v))
    throwNullishKey(v, &name, set);
  if (kind == PRIV_BRAND)
    throwTypeError("Receiver must be an instance of class " + name);
  if (kind == PRIV_GETTER || kind == PRIV_SETTER)
    throwTypeError("'" + name + "' was defined without a " + (kind == PRIV_GETTER ? "getter" : "setter"));
  if (kind == PRIV_CONST)
    throwTypeError("Private method '" + name + "' is not writable");
  throwTypeError((set ? "Cannot write private member " : "Cannot read private member ") + name +
                 (set ? " to an object whose class did not declare it" : " from an object whose class did not declare it"));
}

// What the caches of a private name do not know, ECMA-262 PrivateGet
[[gnu::noinline]] JSVal JSRuntime::privGet(JSVal v, PropIC* ic) {
  const u32 pid = ic->propId;
  JSObject* o = privSlots(v);
  JSVal out = JS_UNDEF;
  if (!o || !objGetOwn(o, pid, out))
    throwPriv(v, pid, false);
  if (!(o->flags & (OBJ_PROXY | OBJ_ODD | OBJ_DICT))) {
    const u32 sl = shapes[o->shapeId].propSlot.find(pid);
    if (!(o->flags & OBJ_HAS_ACC) && isTag(v, TAG_OBJ))
      recPropOwn(ic, o->shapeId, sl);
    else if (!(o->flags & OBJ_HAS_ACC) && isTag(v, TAG_FUNC))
      recPropFuncOwn(ic, o->shapeId, sl);
    if (sl < 65536u) {
      MegaGetEntry& me = megaGetCache[megaHash(o->shapeId, pid) & MEGA_GET_MASK];
      me.shapeId = o->shapeId;
      me.pid = pid;
      me.slot = (u16)sl;
      me.kind = PK_OWN;
    }
  }
  return out;
}

// PrivateSet, or PrivateFieldAdd for PRIV_DEFINE. Nothing of it gets into megaSetCache, which does not tell them apart
[[gnu::noinline]] void JSRuntime::privSet(JSVal v, PropIC* ic, JSVal val) {
  const u32 pid = ic->propId;
  const bool has = privHas(v, pid);
  if (has == (ic->priv == PRIV_DEFINE) || !isObjectLike(v))
    throwPriv(v, pid, true, has);
  JSObject* o = privSlots(v);
  if (!has && !isTag(v, TAG_OBJ)) {
    JSVal roots[2] = {v, val};
    GcFrame gf{gcTop, roots, 2};
    gcTop = &gf;
    if (isTag(v, TAG_ARR)) {
      o = arrNamedProps(asPtr<JSArray>(v));
    } else if (isTag(v, TAG_TYPED)) {
      o = typedNamedProps(asPtr<JSTypedArray>(v));
    } else if (!o) {
      JSClosure* cl = asPtr<JSClosure>(v);
      o = cl->props = newObject(0, funcProtoFor(cl));
      wbClosure(cl);
    }
    gcTop = gf.prev;
  }
  if (__builtin_expect((o->flags & OBJ_CONST_FOLDED) && isPropConstFolded(pid), 0))
    noteConstObjMut(o, pid);
  if (o->flags & OBJ_PROTO) {
    noteObjShapeGuardMut(o);
    noteProtoPropWrite(o, pid);
  }
  storeOwn(o, pid, val, isTag(v, TAG_OBJ) ? ic : nullptr);
}

// Writes or makes a data property of the object itself, whatever its prototypes and flags say
void JSRuntime::storeOwn(JSObject* o, u32 pid, JSVal val, PropIC* ic) {
  if (__builtin_expect((o->flags & OBJ_ODD) != 0, 0) && bareRe(o))
    spreadRe(o);
  const u32 oldSid = o->shapeId;
  if (o->flags & (OBJ_SLOW_SET | OBJ_ODD))
    ic = nullptr;
  if (isHeapVal(val)) {
    o->flags |= OBJ_HAS_HEAP;
    wbObj(o);
  }
  const u32 had = o->flags & OBJ_DICT ? SmallU32Map::EMPTY : shapes[oldSid].propSlot.find(pid);
  if (had != SmallU32Map::EMPTY) {
    o->slots[had] = val;
    noteShapeWrite(oldSid, had, val);
    recPropOwn(ic, oldSid, had);
    return;
  }
  if (!(o->flags & OBJ_DICT) && (shapes[oldSid].nslots >= 512u || shapeTransFull(oldSid, pid))) {
    noteObjShapeGuardMut(o);
    convertToDict(o);
    bumpObjMetaEpoch();
    if (ic)
      ic->mega = true;
  }
  if (o->flags & OBJ_DICT) {
    asDict(o)->set(pid, val);
  } else {
    const u32 nsid = transitionShape(oldSid, pid), slot = shapes[nsid].propSlot.find(pid);
    if (slot >= o->cap)
      growSlots(o, slot);
    o->shapeId = nsid;
    o->slots[slot] = val;
    bumpObjMetaEpochTrans(oldSid);
    noteShapeWrite(nsid, slot, val, true);
    recPropTrans(ic, oldSid, nsid, slot);
  }
  if (o->flags & OBJ_HAS_ACC)
    recordOwnKey(o, pid);
}

std::string JSRuntime::propKeyText(u32 pid) const {
  if (pid >= propNames.size())
    return {};
  if (!propIsSym[pid] || propIsSym[pid] == 3)
    return withoutHiddenPrefix(propNames[pid]);
  if (propIsSym[pid] == 2) {  // class.#name, for a brand the class
    const size_t at = propNames[pid].rfind('#');
    return propNames[pid].substr(at == std::string::npos ? 0 : at);
  }
  for (const auto& sy : symbols)
    if (sy.propId == pid)
      return "Symbol(" + sy.desc + ")";
  return "Symbol()";
}

[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwNullishKey(JSVal v, const std::string* key, bool set) {
  std::string msg = std::string(set ? "Cannot set" : "Cannot read") + " properties of " + (v == JS_NULL ? "null" : "undefined");
  if (key)
    msg += (set ? " (setting '" : " (reading '") + *key + "')";
  throwTypeError(std::move(msg));
}

[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwNullishProp(JSVal v, u32 pid, bool set) {
  const OnFrame<std::string> key(this, propKeyText(pid));
  throwNullishKey(v, &key, set);
}

// The key of an object is not computed, that would run code
[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwNullishElem(JSVal v, JSVal key, bool set) {
  const OnFrame<std::string> text(this, isObjectLike(key) ? std::string() : toString(key));
  throwNullishKey(v, isObjectLike(key) ? nullptr : &text, set);
}

[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwNotIterable(JSVal v) {
  std::string what = isNullish(v) ? toString(v) : std::string(strView(asPtr<JSString>(evalTypeof(v))));
  if (isTag(v, TAG_STR))
    what += " \"" + toString(v) + "\"";
  else if (!isNullish(v) && !isObjectLike(v))
    what += " " + toString(v);
  throwTypeError(what + " is not iterable (cannot read property Symbol(Symbol.iterator))");
}

[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwIterResult(JSVal v) {
  throwTypeError("Iterator result " + toString(v) + " is not an object");
}

[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwTdz(u32 name) {
  if (name && propNames[name - 1] == "<this>")
    throwRefError("Must call super constructor in derived class before accessing 'this' or returning from derived constructor");
  throwRefError(name ? "Cannot access '" + propNames[name - 1] + "' before initialization" : "Cannot access variable before initialization");
}

bool JSRuntime::isCanonicalNumericIndex(std::string_view sv, double& outD) {
  if (sv == "-0") {
    outD = -1;  // no index of any element either
    return true;
  }
  if (sv.empty())
    return false;
  char c0 = sv[0];
  if (!((c0 >= '0' && c0 <= '9') || c0 == '-' || c0 == 'N' || c0 == 'I'))
    return false;
  double d = strToNum(sv);
  if (std::isnan(d)) {
    if (sv == "NaN") {
      outD = d;
      return true;
    }
    return false;
  }
  if (std::isinf(d)) {
    if ((d > 0 && sv == "Infinity") || (d < 0 && sv == "-Infinity")) {
      outD = d;
      return true;
    }
    return false;
  }
  if (d == 0.0) {
    if (sv == "0") {
      outD = 0.0;
      return true;
    }
    return false;
  }
  if (toString(fromNum(d)) == sv) {
    outD = d;
    return true;
  }
  return false;
}

bool JSRuntime::strTryIndex(JSString* s, JSVal idxVal, JSVal& out) {
  int64_t i = -1;
  if (isNum(idxVal)) {
    double d = asNum(idxVal);
    if (!std::isfinite(d) || d < 0.0)
      return false;
    i = (int64_t)d;
    if ((double)i != d)
      return false;
  } else if (isTag(idxVal, TAG_STR)) {
    std::string_view sv = strView(asPtr<JSString>(idxVal));
    if (sv.empty() || sv[0] < '0' || sv[0] > '9')
      return false;
    double d = strToNum(sv);
    i = (int64_t)d;
    if (i < 0 || (double)i != d || std::to_string(i) != sv)
      return false;
  } else {
    return false;
  }
  if (s->flags & STR_ASCII) {
    if ((uint64_t)i >= s->len)
      return false;
    out = fromPtr(TAG_STR, asciiStrs[(uint8_t)s->data[i]]);
    return true;
  }
  int32_t cu = strU16CharCodeAt(s, i);
  if (cu < 0)
    return false;
  out = fromPtr(TAG_STR, (u32)cu < 256u ? asciiStrs[(u32)cu] : newString(utf16UnitToStr(cu)));
  return true;
}

JSVal JSRuntime::delProp(JSVal objVal, u32 pid, bool strict) {
  auto finish = [&](bool ok) -> JSVal {
    if (!ok && strict)
      throwTypeError("Cannot delete property '" + (pid < propNames.size() ? propNames[pid] : std::string()) + "'");
    return ok ? JS_TRUE : JS_FALSE;
  };
  if (isNullish(objVal))
    throwTypeError("Cannot convert undefined or null to object");
  if (isTag(objVal, TAG_STR)) {
    if (pid == propLength)
      return finish(false);
    if (pid < propNames.size() && !propIsSym[pid]) {
      double d = strToNum(propNames[pid]);
      int64_t idx = (int64_t)d;
      JSString* s = asPtr<JSString>(objVal);
      u32 slen = strU16Len(s);
      if (idx >= 0 && (double)idx == d && std::to_string(idx) == propNames[pid] && (uint64_t)idx < slen)
        return finish(false);
    }
    return JS_TRUE;
  }
  if (isTag(objVal, TAG_ARR)) {
    JSArray* a = asPtr<JSArray>(objVal);
    const bool host = a->flags & ARR_HOST_LIST;
    if (pid == propLength && !host)
      return finish(false);
    if (a->flags & ARR_RE_MATCH)
      materializeReMatchProps(a);
    if (a->flags & (host ? ARR_SEALED : ARR_FROZEN | ARR_SEALED)) {
      u32 i;
      return finish(!(isArrayIndexPid(pid, i) && i < a->len && !isArrHole(a, i)) && !((a->flags & ARR_HAS_PROPS) && a->propsObj && objHasOwnAny(a->propsObj, pid)));
    }
    if (a->flags & ARR_HAS_PROPS) {
      if (a->propsObj)
        return delProp(fromPtr(TAG_OBJ, a->propsObj), pid, strict);
    }
    return JS_TRUE;
  }
  if (isTag(objVal, TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(objVal);
    if (pid == propPrototype && funcHasLazyProto(cl))
      return finish(false);
    if (isFuncBuiltin(cl, pid))
      ownFuncProps(cl);
    if (cl->props)
      return delProp(fromPtr(TAG_OBJ, cl->props), pid, strict);
    return JS_TRUE;
  }
  if (isTag(objVal, TAG_TYPED)) {
    auto* props = asPtr<JSTypedArray>(objVal)->namedProps;
    return props ? delProp(fromPtr(TAG_OBJ, props), pid, strict) : JS_TRUE;
  }
  if (!isTag(objVal, TAG_OBJ))
    return JS_TRUE;
  JSObject* o = asPtr<JSObject>(objVal);
  if (o->flags & OBJ_PROXY)
    return finish(proxyDelete(o, propKeyToVal(pid)));
  if (pid == propLastIndex && bareRe(o))
    return finish(false);
  if ((o->flags & OBJ_NATIVE) && o->nativeKind == NK_PRIM_BOX) {
    JSVal bv = static_cast<JSPrimBox*>(o->nativeData)->val;
    if (isTag(bv, TAG_STR)) {
      if (pid == propLength)
        return finish(false);
      if (pid < propNames.size() && !propIsSym[pid]) {
        double d = strToNum(propNames[pid]);
        int64_t idx = (int64_t)d;
        JSString* s = asPtr<JSString>(bv);
        u32 slen = strU16Len(s);
        if (idx >= 0 && (double)idx == d && std::to_string(idx) == propNames[pid] && (uint64_t)idx < slen)
          return finish(false);
      }
    }
  }
  if ((o->flags & OBJ_NATIVE) && o->nativeKind == NK_ARGS) {
    int mi = mappedArgIdx(o, pid);
    if (mi >= 0) {
      if (!isPropConfigurable(o, pid))
        return finish(false);
      static_cast<JSMappedArgs*>(o->nativeData)->cells[(size_t)mi] = nullptr;
    }
  }
  if (objHasOwnAcc(o, pid)) {
    if (!isPropConfigurable(o, pid))
      return finish(false);
    accessors[o].erase(pid);
    eraseOwnKey(o, pid);
    if (pid == propSymHasInstance)
      noteCustomHasInstance();
    if (pid == propSymSpecies)
      customSpecies = true;
    if (o->flags & (OBJ_HAS_META | OBJ_KEPT_META)) {
      if (auto it = propMeta.find(o); it != propMeta.end())
        it->second.erase(pid);
    }
    if (o->flags & OBJ_PROTO)
      bumpProtoEpochProp(pid);
    return JS_TRUE;
  }
  if (!objHasOwn(o, pid))
    return JS_TRUE;
  if (!isPropConfigurable(o, pid))
    return finish(false);
  if (pid == propConstructor)
    o->flags &= ~OBJ_CTOR_META;
  if (__builtin_expect((o->flags & OBJ_CONST_FOLDED) && isPropConstFolded(pid), 0))
    noteConstObjMut(o, pid);
  if (o->flags & OBJ_PROTO) {
    bumpProtoEpochProp(pid);
    noteObjShapeGuardMut(o);
    noteProtoPropWrite(o, pid);
  }
  if (pid == propSymHasInstance)
    noteCustomHasInstance();
  if (o->flags & OBJ_DICT) {
    asDict(o)->erase(pid);
    eraseOwnKey(o, pid);
    if (o->flags & (OBJ_HAS_META | OBJ_KEPT_META)) {
      if (auto it = propMeta.find(o); it != propMeta.end())
        it->second.erase(pid);
    }
    return JS_TRUE;
  }
  if (!(o->flags & (OBJ_PROTO | OBJ_NEW_PROTO)) && shapes[o->shapeId].nslots > 8) {
    convertToDict(o);
    asDict(o)->erase(pid);
    eraseOwnKey(o, pid);
    if (o->flags & (OBJ_HAS_META | OBJ_KEPT_META)) {
      if (auto it = propMeta.find(o); it != propMeta.end())
        it->second.erase(pid);
    }
    return JS_TRUE;
  }
  eraseOwnKey(o, pid);
  std::vector<std::pair<u32, JSVal>> keep;
  for (u32 p : shapes[o->shapeId].propOrder)
    if (p != pid)
      keep.push_back({p, o->slots[shapes[o->shapeId].propSlot.find(p)]});
  u32 sid = (o->flags & OBJ_SLOW_SET) ? slowSetShapeFor(0) : 0;
  for (auto& kv : keep)
    sid = transitionShape(sid, kv.first);
  for (const u32 p : std::vector<u32>(shapes[o->shapeId].hidden))
    if ((p & ~Shape::KEEP) != pid)
      sid = hiddenShapeFor(sid, p);
  if (o->flags & OBJ_HAS_ACC)
    sid = accessorShapeFor(sid, pid);
  noteShapeLeft(o);
  o->shapeId = sid;
  bumpObjMetaEpoch();
  if (keep.size() <= INLINE_SLOTS && o->slots != o->inlineSlots) {
    freeObjExtSlots(*o);
    o->slots = o->inlineSlots;
    o->cap = INLINE_SLOTS;
    o->flags &= ~(OBJ_EXT_SLOTS | OBJ_POOLED_SLOTS);
  }
  for (size_t i = 0; i < keep.size(); i++) {
    o->slots[i] = keep[i].second;
    noteShapeWrite(sid, (u32)i, keep[i].second);
  }
  for (u32 i = (u32)keep.size(); i < o->cap; i++)
    o->slots[i] = JS_UNDEF;
  if (o->flags & (OBJ_HAS_META | OBJ_KEPT_META)) {
    if (auto it = propMeta.find(o); it != propMeta.end())
      it->second.erase(pid);
  }
  return JS_TRUE;
}

// The key of an array element: a number for an index, any other key as a string or symbol
[[gnu::noinline]] JSVal JSRuntime::elemKey(JSVal k, JSVal obj, JSVal val) {
  if (isNum(k) || isSym(k))
    return k;
  if (!isTag(k, TAG_STR)) {
    JSVal roots[3] = {k, obj, val};
    GcFrame gf{gcTop, roots, 3};
    gcTop = &gf;
    k = fromPtr(TAG_STR, newString(toString(k)));
    gcTop = gf.prev;
  }
  const std::string_view sv = strView(asPtr<JSString>(k));
  if (sv.empty() || sv.size() > 10 || (sv[0] == '0' && sv.size() > 1))
    return k;
  uint64_t i = 0;
  for (char c : sv) {
    if (c < '0' || c > '9')
      return k;
    i = i * 10 + (uint64_t)(c - '0');
  }
  return i <= 4294967294ull ? fromNum((double)i) : k;
}

JSVal JSRuntime::getElem(JSVal objVal, JSVal idxVal, ElemIC* ic) {
  if (isTag(objVal, TAG_TYPED)) {
    JSTypedArray* t = asPtr<JSTypedArray>(objVal);
    double dn = 0.0;
    if (isNum(idxVal)) {
      dn = asNum(idxVal);
    } else if (isSym(idxVal)) {
      return getProp(objVal, propKeyId(idxVal));
    } else {
      std::string ks = toString(idxVal);
      if (!isCanonicalNumericIndex(ks, dn))
        return getProp(objVal, internProp(ks));
    }
    recElem(ic, t->kind);
    if (dn >= (double)t->len && (t->flags & TA_RESIZABLE))
      syncHostLengths();
    u32 llen = t->len;
    if (!std::isfinite(dn) || dn < 0.0 || dn >= (double)llen)
      return JS_UNDEF;
    int64_t i = (int64_t)dn;
    if ((double)i != dn || i < 0 || (uint64_t)i >= llen)
      return JS_UNDEF;
    switch (t->kind) {
    case TA_F64: return fromNum(((double*)t->data)[i]);
    case TA_I32: return fromNum((double)((int32_t*)t->data)[i]);
    case TA_U8:
    case TA_U8C: return fromNum((double)((uint8_t*)t->data)[i]);
    case TA_F32: return fromNum((double)((float*)t->data)[i]);
    case TA_U32: return fromNum((double)((uint32_t*)t->data)[i]);
    case TA_I16: return fromNum((double)((int16_t*)t->data)[i]);
    case TA_U16: return fromNum((double)((uint16_t*)t->data)[i]);
    case TA_F16: return fromNum(vmF16ToF64(((uint16_t*)t->data)[i]));
    case TA_I64: return newBigInt(VmBigInt::fromI64(((int64_t*)t->data)[i]));
    case TA_U64: return newBigInt(VmBigInt::fromU64(((uint64_t*)t->data)[i]));
    default: return fromNum((double)((int8_t*)t->data)[i]);
    }
  }
  if (isTag(objVal, TAG_ARR)) {
    JSArray* a = asPtr<JSArray>(objVal);
    if (!isNum(idxVal)) {
      idxVal = elemKey(idxVal, objVal);
      if (!isNum(idxVal))
        return getProp(objVal, propKeyId(idxVal));
    }
    recElem(ic, EK_ARR);
    recElemArrObj(ic, a);
    if (ic) {
      if (a->flags & ARR_SPARSE)
        ic->sawSparse = true;
      if (a->flags & ARR_HAS_NON_INT)
        ic->sawNonInt = true;
      if (a->flags & ARR_HAS_NON_NUM)
        ic->sawNonNum = true;
      if (a->flags & ARR_I32)
        ic->sawI32 = true;
    }
    double d = asNum(idxVal);
    int64_t i = (int64_t)d;
    if (i >= 0 && i <= 4294967294LL && (double)i == d) {
      if (u32 pid; arrOddElem(a, (u32)i, pid))
        return getObjProp(a->propsObj, pid, nullptr, objVal);
      if ((uint64_t)i < a->len) {
        if ((a->flags & ARR_SPARSE) && isArrHole(a, (u32)i)) {
          if (!arrProtoHasElem && !(a->flags & ARR_CUSTOM_PROTO))
            return JS_UNDEF;
          JSVal ap = arrProtoValFor(a);
          return isObjectLike(ap) ? getProtoValProp(ap, internProp(std::to_string(i)), objVal) : JS_UNDEF;
        }
        return arrGetAt(a, (u32)i);
      }
      if (ic)
        ic->sawOob = true;
      if (!arrProtoHasElem && !(a->flags & ARR_CUSTOM_PROTO))
        return JS_UNDEF;
      JSVal ap = arrProtoValFor(a);
      return isObjectLike(ap) ? getProtoValProp(ap, propKeyId(idxVal), objVal) : JS_UNDEF;
    }
    if (ic)
      ic->sawOob = true;
    return getProp(objVal, propKeyId(idxVal));
  }
  if (ic)
    ic->sawOther = true;
  if (isTag(objVal, TAG_STR)) {
    if (ic)
      ic->sawNonNum = true;
    if (isSym(idxVal))
      return getProp(objVal, propKeyId(idxVal));
    JSString* s = asPtr<JSString>(objVal);
    JSVal ch = JS_UNDEF;
    if (strTryIndex(s, idxVal, ch)) {
      if (isNum(idxVal))
        recElem(ic, EK_STR);
      return ch;
    }
    if (!isNum(idxVal) && !isTag(idxVal, TAG_STR)) {
      JSVal ks = fromPtr(TAG_STR, newString(toString(idxVal)));
      if (strTryIndex(s, ks, ch))
        return ch;
      return getProp(objVal, propKeyId(ks));
    }
    return getProp(objVal, propKeyId(idxVal));
  }
  if (isTag(objVal, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(objVal);
    if (o->flags & OBJ_PROXY) {
      if (JSVal gv; isTag(idxVal, TAG_STR) && tryGetGlobalFast(o, propKeyId(idxVal), gv))
        return gv;
      return proxyGet(o, isSym(idxVal) ? idxVal : fromPtr(TAG_STR, newString(toString(idxVal))), objVal);
    }
    if (isTag(idxVal, TAG_STR) || isNum(idxVal)) {
      if (o->flags & OBJ_DICT)
        recElem(ic, EK_DICT);
      else if (!(o->flags & (OBJ_HAS_ACC | OBJ_ODD)))
        recElem(ic, EK_OBJ_STR);
    }
    return getObjProp(o, propKeyId(idxVal));
  }
  return getProp(objVal, propKeyId(idxVal));
}

bool JSRuntime::setElem(JSVal objVal, JSVal idxVal, JSVal val, ElemIC* ic, bool strict) {
  auto failStrict = [&]() {
    if (strict)
      throwTypeError("Cannot assign to read only property");
    return false;
  };
  if (isNullish(objVal))
    throwNullishElem(objVal, idxVal, true);
  if (isTag(objVal, TAG_TYPED)) {
    JSTypedArray* t = asPtr<JSTypedArray>(objVal);
    double dn = 0.0;
    if (isNum(idxVal)) {
      dn = asNum(idxVal);
    } else if (isSym(idxVal)) {
      return setProp(objVal, propKeyId(idxVal), val, nullptr, strict);
    } else {
      std::string ks = toString(idxVal);
      if (!isCanonicalNumericIndex(ks, dn))
        return setProp(objVal, internProp(ks), val, nullptr, strict);
    }
    recElem(ic, t->kind);
    // The value is converted first: that can run code, and it can throw for an index outside too
    if (!isNum(val)) {
      JSVal roots[2] = {objVal, val};
      GcFrame gf{gcTop, roots, 2};
      gcTop = &gf;
      if (t->kind == TA_I64 || t->kind == TA_U64)
        val = toBigIntValue(val);
      else
        val = fromNum(toNumberVal(val));
      gcTop = gf.prev;
    } else if (t->kind == TA_I64 || t->kind == TA_U64) {
      toBigIntValue(val);
    }
    if (dn >= (double)t->len && (t->flags & TA_RESIZABLE))
      syncHostLengths();
    u32 llen = t->len;
    if (!(dn >= 0.0 && dn < (double)llen) || dn != (double)(int64_t)dn) {
      if (ic)
        ic->sawOob = true;
      return true;
    }
    const int64_t i = (int64_t)dn;
    switch (t->kind) {
    case TA_F64: ((double*)t->data)[i] = toNumber(val); break;
    case TA_I32: ((int32_t*)t->data)[i] = toInt32(val); break;
    case TA_U8: ((uint8_t*)t->data)[i] = (uint8_t)(toInt32(val) & 0xff); break;
    case TA_U8C: ((uint8_t*)t->data)[i] = f64ToU8Clamp(toNumber(val)); break;
    case TA_F32: ((float*)t->data)[i] = (float)toNumber(val); break;
    case TA_U32: ((uint32_t*)t->data)[i] = (uint32_t)toInt32(val); break;
    case TA_I16: ((int16_t*)t->data)[i] = (int16_t)toInt32(val); break;
    case TA_U16: ((uint16_t*)t->data)[i] = (uint16_t)toInt32(val); break;
    case TA_F16: ((uint16_t*)t->data)[i] = vmF64ToF16(toNumber(val)); break;
    case TA_I64:
    case TA_U64: ((int64_t*)t->data)[i] = bigFromVal(val).toI64(); break;
    default: ((int8_t*)t->data)[i] = (int8_t)toInt32(val); break;
    }
  } else if (isTag(objVal, TAG_ARR)) {
    JSArray* a = asPtr<JSArray>(objVal);
    if (!isNum(idxVal)) {
      idxVal = elemKey(idxVal, objVal, val);
      if (!isNum(idxVal))
        return setProp(objVal, propKeyId(idxVal), val, nullptr, strict);
    }
    if (a->flags & ARR_FROZEN) {
      const double d = asNum(idxVal);
      if ((a->flags & ARR_HOST_LIST) && !(d >= 0 && d <= 4294967294.0 && (double)(u32)d == d))
        return setProp(objVal, propKeyId(idxVal), val, nullptr, strict);
      return failStrict();
    }
    recElem(ic, EK_ARR);
    if (ic) {
      if (a->flags & ARR_SPARSE)
        ic->sawSparse = true;
      if (a->flags & ARR_HAS_NON_INT)
        ic->sawNonInt = true;
      if (a->flags & ARR_HAS_NON_NUM)
        ic->sawNonNum = true;
      if (a->flags & ARR_I32)
        ic->sawI32 = true;
      else if (a->len)
        ic->sawBoxed = true;
    }
    double dn = asNum(idxVal);
    int64_t i = (int64_t)dn;
    if (i < 0 || i > 4294967294LL || (double)i != dn)
      return setProp(objVal, propKeyId(idxVal), val, nullptr, strict);
    u32 ui = (u32)i;
    if (u32 pid; arrOddElem(a, ui, pid)) {
      JSObject* po = a->propsObj;
      return setObjPropBool(po, pid, val, nullptr, objHasOwnAcc(po, pid) ? objVal : 0) || failStrict();
    }
    if (__builtin_expect((arrProtoHasElem || (a->flags & ARR_CUSTOM_PROTO)) &&
                             (ui >= a->len || ((a->flags & ARR_SPARSE) && isArrHole(a, ui))),
                         0)) {
      u32 pid = internProp(std::to_string(ui));
      JSVal ap = arrProtoValFor(a);
      while (isTag(ap, TAG_OBJ)) {
        JSObject* po = asPtr<JSObject>(ap);
        if (po->flags & OBJ_HAS_ACC) {
          auto ait = findAccessors(po, pid);
          if (ait != accessors.end()) {
            auto pit = ait->second.find(pid);
            if (pit != ait->second.end()) {
              if (pit->second.setter == JS_UNDEF)
                return failStrict();
              call(pit->second.setter, objVal, &val, 1);
              return true;
            }
          }
        }
        if (objHasOwn(po, pid)) {
          if ((po->flags & (OBJ_HAS_META | OBJ_ARGS_META)) && !isPropWritable(po, pid))
            return failStrict();
          break;
        }
        ap = po->proto ? fromPtr(TAG_OBJ, po->proto) : JS_NULL;
      }
    }
    if ((a->flags & (ARR_SEALED | ARR_NONEXT)) && ui < a->len && isArrHole(a, ui))
      return failStrict();
    if (a->flags & ARR_I32) {
      if (isInt32Val(val) && ui <= a->len) {
        if (ui == a->len) {
          if (a->flags & (ARR_SEALED | ARR_NONEXT | ARR_LEN_NONWRITABLE))
            return failStrict();
          if (ui >= a->cap)
            arrEnsure(a, ui + 1);
          a->len = ui + 1;
        }
        reinterpret_cast<int32_t*>(a->data)[ui] = (int32_t)asNum(val);
        invalidateArrVal(a);
        if (ic)
          ic->sawI32 = true;
        return true;
      }
      arrUnpackI32(a);
    }
    if (ui == 0 && a->len == 0 && a->data == a->inlineData && isInt32Val(val) &&
        !(a->flags & (ARR_I32 | ARR_SPARSE | ARR_BIG_SPARSE | ARR_HAS_NON_INT | ARR_HAS_NON_NUM | ARR_HAS_HEAP |
                      ARR_FROZEN | ARR_SEALED | ARR_NONEXT | ARR_LEN_NONWRITABLE | ARR_VAL_CACHED | ARR_RE_MATCH))) {
      a->cap = ARR_INLINE_I32_CAP;
      a->flags |= ARR_I32;
      a->len = 1;
      reinterpret_cast<int32_t*>(a->data)[0] = (int32_t)asNum(val);
      invalidateArrVal(a);
      if (ic)
        ic->sawI32 = true;
      return true;
    }
    bool keepObjMono = (a->flags & ARR_OBJ_MONO) && ui <= a->len && isTag(val, TAG_OBJ) &&
                       !(asPtr<JSObject>(val)->flags & OBJ_DICT) && asPtr<JSObject>(val)->shapeId == a->holeCount;
    if (ui >= a->len) {
      if (a->flags & (ARR_SEALED | ARR_NONEXT | ARR_LEN_NONWRITABLE))
        return failStrict();
      if (ui < kMaxDenseArr && !(a->flags & ARR_BIG_SPARSE) && (ui <= a->cap || ui - a->len <= 131072)) {
        arrEnsure(a, ui + 1);
        if (ui > a->len) {
          arrClearObjMono(a);
          if (a->flags & ARR_RE_MATCH)
            materializeReMatchProps(a);
          a->flags |= ARR_SPARSE;
          a->holeCount += ui - a->len;
          std::fill(a->data + a->len, a->data + ui, JS_HOLE);
        }
        a->len = ui + 1;
        a->data[ui] = val;
      } else {
        arrClearObjMono(a);
        if ((a->flags & ARR_BIG_SPARSE) && a->len >= a->cap)
          a->len = ui + 1;
        else
          arrGrowSparse(a, ui + 1);
        arrSetAt(a, ui, val);
      }
    } else {
      arrSetAt(a, ui, val);
    }
    if (keepObjMono) {
      if (__builtin_expect((a->flags & ARR_VAL_CACHED) != 0, 0)) {
        a->flags &= ~ARR_VAL_CACHED;
        if (valArr == a)
          valArr = nullptr;
      }
    } else {
      invalidateArrVal(a);
    }
    a->flags |= arrValFlags(val);
    wbArrVal(a, val);
  } else if (isTag(objVal, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(objVal);
    if (o->flags & OBJ_PROXY) {
      if (!proxySet(o, isSym(idxVal) ? idxVal : fromPtr(TAG_STR, newString(toString(idxVal))), val, objVal))
        return failStrict();
      return true;
    }
    if ((o->flags & OBJ_DICT) && (isTag(idxVal, TAG_STR) || isNum(idxVal))) {
      recElem(ic, EK_DICT);
      if (!o->proto && !(o->flags & (OBJ_HAS_ACC | OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT | OBJ_HAS_META |
                                     OBJ_PROTO | OBJ_EXOTIC_PROTO | OBJ_ARGS_META | OBJ_CONST_FOLDED))) {
        u32 pid = propKeyId(idxVal);
        if (auto* e = asDict(o)->find(pid)) {
          e->val = val;
        } else {
          bumpObjMetaEpoch();
          asDict(o)->set(pid, val);
        }
        if (isHeapVal(val)) {
          o->flags |= OBJ_HAS_HEAP;
          wbObj(o);
        }
        return true;
      }
    }
    return setObjPropBool(o, propKeyId(idxVal), val) || failStrict();
  } else if (isTag(objVal, TAG_FUNC)) {
    return setProp(objVal, propKeyId(idxVal), val, nullptr, strict);
  } else {
    return failStrict();
  }
  return true;
}

JSVal JSRuntime::boxPrimitive(JSVal v) {
  JSObject* proto = isNum(v) ? numProto : isTag(v, TAG_STR)             ? strProto
                                      : (v == JS_TRUE || v == JS_FALSE) ? boolProto
                                      : isSym(v)                        ? symProto
                                      : isBigInt(v)                     ? bigIntProto
                                                                        : objProto;
  JSObject* o = newObject(0, proto);
  attachNative<JSPrimBox, NK_PRIM_BOX>(o, JSPrimBox{v});
  if (isTag(v, TAG_STR)) {
    storeOwn(o, propLength, fromNum((double)strU16Len(asPtr<JSString>(v))), nullptr);
    setObjSlowFlags(o, OBJ_HAS_META);
    ObjSlabPool::markSlow(o);
    propMeta[o][propLength] = PropMeta{false, false, false};
  }
  return fromPtr(TAG_OBJ, o);
}

JSVal JSRuntime::delElem(JSVal objVal, JSVal idxVal, bool strict) {
  if (isNullish(objVal))
    throwTypeError("Cannot convert undefined or null to object");
  if (isTag(objVal, TAG_ARR)) {
    JSArray* a = asPtr<JSArray>(objVal);
    idxVal = elemKey(idxVal, objVal);
    const bool free = (a->flags & ARR_HOST_LIST) && (!isNum(idxVal) || asNum(idxVal) < 0 || asNum(idxVal) >= a->len);
    double d = isNum(idxVal) ? asNum(idxVal) : -1.0;
    int64_t i = (int64_t)d;
    const bool isIdx = d >= 0.0 && d <= 4294967294.0 && (double)i == d;
    if ((a->flags & (ARR_FROZEN | ARR_SEALED)) && !free) {
      u32 pid = isIdx ? 0 : propKeyId(idxVal);
      const bool absent = isIdx ? (i >= a->len || isArrHole(a, (u32)i)) && !arrOddElem(a, (u32)i, pid)
                                : pid != propLength && !(a->flags & ARR_RE_MATCH) && !((a->flags & ARR_HAS_PROPS) && a->propsObj && objHasOwnAny(a->propsObj, pid));
      if (!absent && strict)
        throwTypeError("Cannot delete property of frozen or sealed array");
      return absent ? JS_TRUE : JS_FALSE;
    }
    if (isIdx) {
      if (a->flags & ARR_HAS_PROPS) {
        if (a->propsObj) {
          u32 pid = internProp(std::to_string(i));
          if (!isPropConfigurable(a->propsObj, pid)) {
            if (strict)
              throwTypeError("Cannot delete non-configurable property");
            return JS_FALSE;
          }
          delProp(fromPtr(TAG_OBJ, a->propsObj), pid, false);
        }
      }
      if ((uint64_t)i < a->cap && (uint64_t)i < a->len) {
        markArrHole(a, (u32)i);
        invalidateArrVal(a);
      } else if ((uint64_t)i < a->len && (a->flags & ARR_BIG_SPARSE)) {
        auto it = arrSparse.find(a);
        if (it != arrSparse.end())
          it->second.erase((u32)i);
        invalidateArrVal(a);
      }
      return JS_TRUE;
    }
    return delProp(objVal, propKeyId(idxVal), strict);
  }
  if (isTag(objVal, TAG_STR))
    return delProp(objVal, propKeyId(idxVal), strict);
  if (isTag(objVal, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(objVal);
    if (o->flags & OBJ_PROXY) {
      bool ok = proxyDelete(o, isSym(idxVal) ? idxVal : fromPtr(TAG_STR, newString(toString(idxVal))));
      if (!ok && strict)
        throwTypeError("Cannot delete property");
      return ok ? JS_TRUE : JS_FALSE;
    }
    return delProp(objVal, propKeyId(idxVal), strict);
  }
  if (isTag(objVal, TAG_FUNC))
    return delProp(objVal, propKeyId(idxVal), strict);
  if (isTag(objVal, TAG_TYPED)) {
    if (!isSym(idxVal)) {
      JSTypedArray* t = asPtr<JSTypedArray>(objVal);
      double dn = 0.0;
      if (isNum(idxVal) || isCanonicalNumericIndex(toString(idxVal), dn)) {
        if (isNum(idxVal))
          dn = asNum(idxVal);
        int64_t i = (int64_t)dn;
        if (std::isfinite(dn) && dn >= 0.0 && (double)i == dn && (uint64_t)i < t->len) {
          if (strict)
            throwTypeError("Cannot delete indexed property of TypedArray");
          return JS_FALSE;
        }
        return JS_TRUE;
      }
    }
    return delProp(objVal, propKeyId(idxVal), strict);
  }
  return JS_TRUE;
}

JSVal JSRuntime::toPrimitive(JSVal v, const char* hint) {
  if (!isObjectLike(v))
    return v;
  JSObject* o = isTag(v, TAG_OBJ) ? asPtr<JSObject>(v) : nullptr;
  if (o && valObjToStr != JS_UNDEF && isPlainDefaultToPrim(o))
    return valObjToStr;
  JSVal fn = getProp(v, propSymToPrimitive);
  if (isTag(fn, TAG_FUNC) && asPtr<JSClosure>(fn)->native == natDateToPrimitive)
    return ordinaryToPrimitive(v, std::string_view(hint) != "number");
  if (!isNullish(fn)) {
    if (!isCallableTarget(fn))
      throwTypeError("Symbol.toPrimitive is not a function");
    JSVal h = fromPtr(TAG_STR, newString(hint));
    JSVal r = call(fn, v, &h, 1);
    if (isObjectLike(r))
      throwTypeError("Cannot convert object to primitive value");
    return r;
  }
  return ordinaryToPrimitive(v, std::string_view(hint) == "string");
}

JSVal JSRuntime::ordinaryToPrimitive(JSVal v, bool strFirst) {
  const u32 order[2] = {strFirst ? propToString : propValueOf, strFirst ? propValueOf : propToString};
  for (int k = 0; k < 2; k++) {
    JSVal m = getProp(v, order[k]);
    if (isTag(m, TAG_FUNC) && asPtr<JSClosure>(m)->native == natDateGetTime)
      return natDateGetTime(this, v, nullptr, 0);
    if (isCallableTarget(m)) {
      JSVal r = call(m, v, nullptr, 0);
      if (!isObjectLike(r))
        return r;
    }
  }
  throwTypeError("Cannot convert object to primitive value");
}

u32 JSRuntime::jsNumToBuf(double d, char out[48]) {
  if (std::isnan(d)) {
    memcpy(out, "NaN", 3);
    return 3;
  }
  if (std::isinf(d)) {
    if (d < 0) {
      memcpy(out, "-Infinity", 9);
      return 9;
    }
    memcpy(out, "Infinity", 8);
    return 8;
  }
  if (d == 0.0) {
    out[0] = '0';
    return 1;
  }
  if (d >= -9007199254740992.0 && d <= 9007199254740992.0) {
    int64_t iv = (int64_t)d;
    if ((double)iv == d) {
      auto [e, ec] = std::to_chars(out, out + 32, iv);
      if (ec == std::errc{})
        return (u32)(e - out);
    }
  }
  char* w = out;
  if (d < 0.0) {
    *w++ = '-';
    d = -d;
  }
  char buf[64];
  auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), d, std::chars_format::scientific);
  if (ec != std::errc{}) {
    int n = snprintf(w, 40, "%.17g", d);
    return (u32)((w - out) + (n > 0 ? n : 0));
  }
  char digs[32];
  int k = 0, exp = 0;
  const char* p = buf;
  while (p < end && *p != 'e' && *p != 'E') {
    if (*p != '.')
      digs[k++] = *p;
    p++;
  }
  if (p < end && (*p == 'e' || *p == 'E')) {
    p++;
    bool negE = (*p == '-');
    if (*p == '+' || *p == '-')
      p++;
    while (p < end)
      exp = exp * 10 + (*p++ - '0');
    if (negE)
      exp = -exp;
  }
  int n = exp + 1;
  if (k <= n && n <= 21) {
    memcpy(w, digs, (size_t)k);
    w += k;
    memset(w, '0', (size_t)(n - k));
    w += (n - k);
  } else if (0 < n && n <= 21) {
    memcpy(w, digs, (size_t)n);
    w += n;
    *w++ = '.';
    memcpy(w, digs + n, (size_t)(k - n));
    w += (k - n);
  } else if (-6 < n && n <= 0) {
    *w++ = '0';
    *w++ = '.';
    memset(w, '0', (size_t)(-n));
    w += (-n);
    memcpy(w, digs, (size_t)k);
    w += k;
  } else {
    *w++ = digs[0];
    if (k > 1) {
      *w++ = '.';
      memcpy(w, digs + 1, (size_t)(k - 1));
      w += (k - 1);
    }
    *w++ = 'e';
    *w++ = exp >= 0 ? '+' : '-';
    auto [ee, eec] = std::to_chars(w, out + 48, exp >= 0 ? exp : -exp);
    if (eec == std::errc{})
      w = ee;
  }
  return (u32)(w - out);
}

std::string JSRuntime::toString(JSVal v) {
  if (isNum(v))
    return jsNumToStr(asNum(v));
  if (isTag(v, TAG_STR))
    return std::string(strView(asPtr<JSString>(v)));
  if (v == JS_UNDEF)
    return "undefined";
  if (v == JS_NULL)
    return "null";
  if (v == JS_TRUE)
    return "true";
  if (v == JS_FALSE)
    return "false";
  if (isBigInt(v))
    return bigFromVal(v).toStr(10);
  if (isSym(v)) {
    const JSSymbol& s = symbols[asSym(v)];
    return "Symbol(" + (s.hasDesc ? s.desc : std::string()) + ")";
  }
  if (isTag(v, TAG_ARR) && joinsAsBuiltin(v)) {
    checkStack();
    JSArray* a = asPtr<JSArray>(v);
    for (JSArray* act : joinActive)
      if (act == a)
        return "";
    if (a->len > 16777216u)
      throwRangeError("Invalid string length");
    joinActive.push_back(a);
    std::string out;
    for (u32 i = 0; i < a->len; i++) {
      if (i)
        out.push_back(',');
      JSVal ev = arrRead(a, i);
      if (!isNullish(ev))
        out += toText(ev);
      if (out.size() > 67108864u) {
        joinActive.pop_back();
        throwRangeError("Invalid string length");
      }
    }
    joinActive.pop_back();
    return out;
  }
  if (isTag(v, TAG_TYPED) && (asPtr<JSTypedArray>(v)->flags & TA_BUFFER)) {
    JSTypedArray* t = asPtr<JSTypedArray>(v);
    return std::string((const char*)t->data, t->len);
  }
  if (isObjectLike(v)) {
    checkStack();
    const JSVal prim = toPrimitive(v, "string");
    if (isSym(prim))
      throwTypeError("Cannot convert a Symbol value to a string");
    return toString(prim);
  }
  return "";
}

bool JSRuntime::isInstanceOf(JSVal lhs, JSVal rhs) {
  if (!isObjectLike(rhs))
    throwTypeError("Right-hand side of 'instanceof' is not an object");
  bool fastFn = isTag(rhs, TAG_FUNC) && !customHasInstance &&
                (!asPtr<JSClosure>(rhs)->props ||
                 (!(asPtr<JSClosure>(rhs)->props->flags & (OBJ_PROXY | OBJ_EXOTIC_PROTO)) &&
                  asPtr<JSClosure>(rhs)->props->proto == funcProtoFor(asPtr<JSClosure>(rhs))));
  bool sawDefaultHasInstance = fastFn;
  if (!fastFn) {
    JSVal hi = getProp(rhs, propSymHasInstance);
    if (!isNullish(hi)) {
      if (hi == fnHasInstance) {
        sawDefaultHasInstance = true;
      } else {
        if (!isCallableTarget(hi))
          throwTypeError("Symbol.hasInstance is not a function");
        return isTruthy(call(hi, rhs, &lhs, 1));
      }
    }
  }
  bool rhsCallable = isCallableTarget(rhs) || isFnProto(rhs);
  if (!rhsCallable) {
    if (sawDefaultHasInstance)
      return false;
    throwTypeError("Right-hand side of 'instanceof' is not callable");
  }
  JSVal cp = JS_UNDEF;
  if (isTag(rhs, TAG_FUNC)) {
    JSClosure* ctor = asPtr<JSClosure>(rhs);
    if (ctor->native == natBoundFn && ctor->nupvals >= 1) {
      checkStack();
      return isInstanceOf(lhs, ctor->upvals[0]->val);
    }
    if (!isObjectLike(lhs))
      return false;
    if (__builtin_expect(ctor->native != nullptr, 0)) {
      if (ctor == arrayCtor && isTag(lhs, TAG_ARR) && (asPtr<JSArray>(lhs)->flags & (ARR_CUSTOM_PROTO | ARR_REALM_MASK)) == realmBits() && curRealm < arrRealms)
        return true;
      if (ctor == fnCtor && isTag(lhs, TAG_FUNC) && !asPtr<JSClosure>(lhs)->props && realmOfFunc(asPtr<JSClosure>(lhs)) == curRealm)
        return true;
      if (ctor == objectCtor && isTag(lhs, TAG_OBJ) &&
          !(asPtr<JSObject>(lhs)->flags & (OBJ_PROXY | OBJ_EXOTIC_PROTO)) &&
          asPtr<JSObject>(lhs)->proto == objProto)
        return true;
    }
    if (funcHasLazyProto(ctor)) {
      bool hasOwnProto = ctor->props &&
                         (objHasOwn(ctor->props, propPrototype) ||
                          ((ctor->props->flags & OBJ_HAS_ACC) && hasAnyAccessor(propPrototype) &&
                           accessors.count(ctor->props) && accessors[ctor->props].count(propPrototype)));
      if (!hasOwnProto && !(isTag(lhs, TAG_OBJ) && (asPtr<JSObject>(lhs)->flags & OBJ_PROXY)))
        return false;
    }
    cp = getProp(rhs, propPrototype);
    if (!isObjectLike(cp))
      throwTypeError("Function has non-object prototype in instanceof check");
  } else {
    if (!isObjectLike(lhs))
      return false;
    cp = getProp(rhs, propPrototype);
    if (!isObjectLike(cp))
      throwTypeError("Function has non-object prototype in instanceof check");
  }
  JSVal cur = lhs;
  for (u32 proxies = 0;;) {
    JSVal pv = nextProto(cur, proxies);
    if (!isObjectLike(pv))
      return false;
    if (pv == cp)
      return true;
    cur = pv;
  }
  return false;
}

JSVal JSRuntime::evalBigIntBin(u32 sub, JSVal a, JSVal b) {
  VmBigInt x = bigFromVal(a), y = bigFromVal(b);
  if (sub == B_ADD)
    return newBigInt(VmBigInt::add(x, y));
  if (sub == B_SUB)
    return newBigInt(VmBigInt::sub(x, y));
  if (sub == B_MUL) {
    if ((uint64_t)(x.d.size() + y.d.size()) * 32ULL > (1ULL << 20))
      throwRangeError("Maximum BigInt size exceeded");
    return newBigInt(VmBigInt::mul(x, y));
  }
  if (sub == B_DIV || sub == B_MOD) {
    VmBigInt q, r;
    if (!VmBigInt::divMod(x, y, q, r))
      throwRangeError("Division by zero");
    return newBigInt(sub == B_DIV ? q : r);
  }
  if (sub == B_POW) {
    if (y.neg)
      throwRangeError("Exponent must be positive");
    uint64_t exp = 0;
    if (!y.d.empty())
      exp = y.d[0] | (y.d.size() > 1 ? ((uint64_t)y.d[1] << 32) : 0ULL);
    if (!x.isZero() && !(x.d.size() == 1 && x.d[0] == 1) && (y.d.size() > 1 || exp > (1ULL << 20) || (uint64_t)x.d.size() * 32ULL * exp > (1ULL << 20)))
      throwRangeError("Maximum BigInt size exceeded");
    return newBigInt(VmBigInt::pow(x, exp));
  }
  if (sub == B_AND)
    return newBigInt(VmBigInt::bitAnd(x, y));
  if (sub == B_OR)
    return newBigInt(VmBigInt::bitOr(x, y));
  if (sub == B_XOR)
    return newBigInt(VmBigInt::bitXor(x, y));
  if (sub == B_SHL || sub == B_SHR) {
    uint64_t sh = 0;
    if (!y.d.empty())
      sh = y.d[0] | (y.d.size() > 1 ? ((uint64_t)y.d[1] << 32) : 0ULL);
    bool left = (sub == B_SHL) ^ y.neg;
    if (left && !x.isZero() && (y.d.size() > 1 || sh > (1ULL << 20) || (uint64_t)x.d.size() * 32ULL + sh > (1ULL << 20)))
      throwRangeError("Maximum BigInt size exceeded");
    return newBigInt(left ? VmBigInt::shl(x, sh) : VmBigInt::shr(x, sh));
  }
  if (sub == B_USHR)
    throwTypeError("BigInts have no unsigned right shift, use >> instead");
  int c = VmBigInt::cmp(x, y);
  bool r = sub == B_LT ? c < 0 : sub == B_LE ? c <= 0
                             : sub == B_GT   ? c > 0
                                             : c >= 0;
  return r ? JS_TRUE : JS_FALSE;
}

JSVal JSRuntime::evalUn(u32 sub, JSVal v) {
  if (sub == U_NOT)
    return isTruthy(v) ? JS_FALSE : JS_TRUE;
  if (sub == U_TYPEOF)
    return evalTypeof(v);
  if (sub == U_VOID)
    return JS_UNDEF;
  if (sub == U_TONUMERIC) {
    if (isNum(v) || isBigInt(v))
      return v;
    if (isObjectLike(v))
      v = toPrimitive(v, "number");
    if (isBigInt(v))
      return v;
    return fromNum(toNumberVal(v));
  }
  if (sub == U_NEG || sub == U_BNOT) {
    if (isObjectLike(v))
      v = toPrimitive(v, "number");
    if (isBigInt(v))
      return sub == U_NEG ? newBigInt(VmBigInt::negate(bigFromVal(v)))
                          : newBigInt(VmBigInt::bitNot(bigFromVal(v)));
    return sub == U_NEG ? fromNum(-toNumberVal(v))
                        : fromNum((double)(~toInt32(fromNum(toNumberVal(v)))));
  }
  if (isBigInt(v))
    throwTypeError("Cannot convert a BigInt value to a number");
  return fromNum(toNumberVal(v));
}

JSVal JSRuntime::evalBin(u32 sub, JSVal a, JSVal b) {
  if (isNum(a) && isNum(b) && sub <= B_GE)
    return evalBinNum(sub, a, b);
  if (sub == B_ADD) {
    if (isObjectLike(a))
      a = toPrimitive(a, "default");
    if (isObjectLike(b))
      b = toPrimitive(b, "default");
    if (isTag(a, TAG_STR) && isTag(b, TAG_STR)) {
      JSString *sa = asPtr<JSString>(a), *sb = asPtr<JSString>(b);
      if (sa->len == 0)
        return b;
      if (sb->len == 0)
        return a;
      return fromPtr(TAG_STR, newStringRope(sa, sb, nullptr, a, b, JS_UNDEF));
    }
    if (isTag(a, TAG_STR) && isNum(b)) {
      char nbuf[48];
      u32 nlen = jsNumToBuf(asNum(b), nbuf);
      return fromPtr(TAG_STR, newStringConcatRaw(asPtr<JSString>(a), nbuf, nlen, true, a, b));
    }
    if (isTag(a, TAG_STR) || isTag(b, TAG_STR)) {
      std::string sa = toText(a), sb = toText(b);
      if (sa.size() + sb.size() > kMaxStrLen)
        throwRangeError("Invalid string length");
      if (sa.size() + sb.size() > (1u << 20))
        maybeGC();
      sa += sb;
      return fromPtr(TAG_STR, newString(sa));
    }
  }
  if (sub == B_SEQ || sub == B_SNE) {
    bool eq = (isNum(a) && isNum(b))                     ? (asNum(a) == asNum(b))
              : (isTag(a, TAG_STR) && isTag(b, TAG_STR)) ? jsStrEqual(asPtr<JSString>(a), asPtr<JSString>(b))
              : (isBigInt(a) && isBigInt(b))             ? (VmBigInt::cmp(bigFromVal(a), bigFromVal(b)) == 0)
                                                         : (a == b);
    return (eq ^ (sub == B_SNE)) ? JS_TRUE : JS_FALSE;
  }
  if (sub == B_EQ || sub == B_NE) {
    bool eq = false;
    if ((a == JS_NULL && b == JS_UNDEF) || (a == JS_UNDEF && b == JS_NULL)) {
      eq = true;
    } else if (a == JS_TRUE || a == JS_FALSE) {
      return evalBin(sub, fromNum(a == JS_TRUE ? 1.0 : 0.0), b);
    } else if (b == JS_TRUE || b == JS_FALSE) {
      return evalBin(sub, a, fromNum(b == JS_TRUE ? 1.0 : 0.0));
    } else if (isObjectLike(a) && !isObjectLike(b) && !isNullish(b)) {
      JSVal pa = toPrimitive(a, "default");
      if (pa != a)
        return evalBin(sub, pa, b);
    } else if (isObjectLike(b) && !isObjectLike(a) && !isNullish(a)) {
      JSVal pb = toPrimitive(b, "default");
      if (pb != b)
        return evalBin(sub, a, pb);
    } else if (isBigInt(a) && isBigInt(b)) {
      eq = (VmBigInt::cmp(bigFromVal(a), bigFromVal(b)) == 0);
    } else if (isBigInt(a) && isNum(b)) {
      double d = asNum(b);
      eq = !std::isnan(d) && VmBigInt::cmpDouble(bigFromVal(a), d) == 0;
    } else if (isNum(a) && isBigInt(b)) {
      double d = asNum(a);
      eq = !std::isnan(d) && VmBigInt::cmpDouble(bigFromVal(b), d) == 0;
    } else if (isBigInt(a) && isTag(b, TAG_STR)) {
      bool ok = false;
      VmBigInt pb = strToBigInt(strView(asPtr<JSString>(b)), &ok);
      eq = ok && VmBigInt::cmp(bigFromVal(a), pb) == 0;
    } else if (isTag(a, TAG_STR) && isBigInt(b)) {
      bool ok = false;
      VmBigInt pa = strToBigInt(strView(asPtr<JSString>(a)), &ok);
      eq = ok && VmBigInt::cmp(pa, bigFromVal(b)) == 0;
    } else if ((isNum(a) && isTag(b, TAG_STR)) || (isTag(a, TAG_STR) && isNum(b))) {
      eq = (toNumberVal(a) == toNumberVal(b));
    } else {
      eq = (evalBin(B_SEQ, a, b) == JS_TRUE);
    }
    return (eq ^ (sub == B_NE)) ? JS_TRUE : JS_FALSE;
  }
  if (sub == B_INSTANCEOF)
    return isInstanceOf(a, b) ? JS_TRUE : JS_FALSE;
  if (sub == B_KINDOF)
    return isKindOf(a, b) ? JS_TRUE : JS_FALSE;
  if (sub == B_FORIN)
    return forInHas(b, a) ? JS_TRUE : JS_FALSE;
  if (sub == B_IN) {
    if (!isObjectLike(b))
      throwTypeError("Cannot use 'in' operator to search for '" + toString(a) + "' in " + toString(b));
    auto hasInObjChain = [&](JSObject* start, u32 pid) -> bool {
      JSObject* last = nullptr;
      for (JSObject* p = start; p; p = p->proto) {
        last = p;
        if (p->flags & OBJ_PROXY)
          return proxyHas(p, propKeyToVal(pid));
        if (objHasOwn(p, pid))
          return true;
        if (objHasOwnAcc(p, pid))
          return true;
        if ((p->flags & OBJ_NATIVE) && p->nativeKind == NK_HOST_NAMED && hostNamed(p, pid, nullptr))
          return true;
        if ((p->flags & OBJ_NATIVE) && p->nativeKind == NK_PRIM_BOX) {
          JSVal bv = static_cast<JSPrimBox*>(p->nativeData)->val;
          if (isTag(bv, TAG_STR) && pid < propNames.size() && !propIsSym[pid]) {
            if (pid == propLength)
              return true;
            double d = strToNum(propNames[pid]);
            int64_t ii = (int64_t)d;
            JSString* s = asPtr<JSString>(bv);
            u32 slen = strU16Len(s);
            if (ii >= 0 && (double)ii == d && std::to_string(ii) == propNames[pid] && (uint64_t)ii < slen)
              return true;
          }
        }
      }
      if (last && (last->flags & OBJ_EXOTIC_PROTO)) {
        auto it = exoticProtos.find(last);
        if (it != exoticProtos.end())
          return hasProtoValProp(it->second, pid);
      }
      return false;
    };
    if (isTag(b, TAG_OBJ)) {
      JSObject* o = asPtr<JSObject>(b);
      if (o->flags & OBJ_PROXY)
        return proxyHas(o, isSym(a) ? a : fromPtr(TAG_STR, newString(toString(a)))) ? JS_TRUE : JS_FALSE;
      u32 pid = propKeyId(a);
      if (__builtin_expect(!(o->flags & (OBJ_HAS_ACC | OBJ_ODD | OBJ_DICT | OBJ_EXOTIC_PROTO)), 1)) {
        u32 sl = shapes[o->shapeId].propSlot.find(pid);
        if (sl != SmallU32Map::EMPTY) {
          if (megaGetCache && sl < 65536u) {
            MegaGetEntry& me = megaGetCache[megaHash(o->shapeId, pid) & MEGA_GET_MASK];
            me.shapeId = o->shapeId;
            me.pid = pid;
            me.slot = (u16)sl;
            me.kind = PK_OWN;
          }
          return JS_TRUE;
        }
        return o->proto ? (hasInObjChain(o->proto, pid) ? JS_TRUE : JS_FALSE) : JS_FALSE;
      }
      return hasInObjChain(o, pid) ? JS_TRUE : JS_FALSE;
    }
    if (isTag(b, TAG_FUNC)) {
      JSClosure* cl = asPtr<JSClosure>(b);
      u32 pid = propKeyId(a);
      if (isFuncBuiltin(cl, pid))
        return JS_TRUE;
      if (pid == propPrototype && funcHasLazyProto(cl))
        return JS_TRUE;
      return hasInObjChain(cl->props ? cl->props : funcProtoFor(cl), pid) ? JS_TRUE : JS_FALSE;
    }
    if (isTag(b, TAG_ARR)) {
      JSArray* arr = asPtr<JSArray>(b);
      // No strings for the elements, loops ask for every hole
      if (isNum(a) && asNum(a) >= 0.0 && asNum(a) < arr->len && (double)(u32)asNum(a) == asNum(a)) {
        if (!isArrHole(arr, (u32)asNum(a)))
          return JS_TRUE;
        if (!arrProtoHasElem && !(arr->flags & ARR_CUSTOM_PROTO) && !arrHasOddElems(arr))
          return JS_FALSE;
      }
      if (!isSym(a)) {
        std::string ks = isTag(a, TAG_STR) ? std::string(strView(asPtr<JSString>(a))) : toString(a);
        if (ks == "length")
          return JS_TRUE;
        double d = strToNum(ks);
        int64_t i = (int64_t)d;
        if (i >= 0 && (double)i == d && std::to_string(i) == ks && (uint64_t)i < arr->len && !isArrHole(arr, (u32)i))
          return JS_TRUE;
      }
      u32 pid = propKeyId(a);
      if (arr->flags & ARR_RE_MATCH) {
        if (pid == propIndex || pid == propInput || pid == propGroups)
          return JS_TRUE;
      } else if (arr->flags & ARR_HAS_PROPS) {
        if (arr->propsObj && hasInObjChain(arr->propsObj, pid))
          return JS_TRUE;
      }
      return hasProtoValProp(arrProtoValFor(arr), pid) ? JS_TRUE : JS_FALSE;
    }
    if (isTag(b, TAG_TYPED)) {
      JSTypedArray* t = asPtr<JSTypedArray>(b);
      if (!isSym(a)) {
        std::string ks = toString(a);
        double dn = 0.0;
        if (isCanonicalNumericIndex(ks, dn)) {
          int64_t i = (int64_t)dn;
          u32 llen = t->len;
          return (std::isfinite(dn) && dn >= 0.0 && (double)i == dn && (uint64_t)i < llen) ? JS_TRUE : JS_FALSE;
        }
        if (ks == "length" || ks == "byteLength" || ks == "byteOffset" || ks == "buffer")
          return JS_TRUE;
      }
      u32 pid = propKeyId(a);
      return ((t->namedProps && objHasOwnAny(t->namedProps, pid)) ||
              hasProtoValProp(taProtoValFor(t), pid))
                 ? JS_TRUE
                 : JS_FALSE;
    }
    return JS_FALSE;
  }
  if (sub <= B_USHR) {
    a = toNumeric(a);
    b = toNumeric(b);
    if (isNum(a) && isNum(b))
      return evalBinNum(sub, a, b);
    if (!isBigInt(a) || !isBigInt(b))
      throwTypeError("Cannot mix BigInt and other types, use explicit conversions");
    return evalBigIntBin(sub, a, b);
  }
  if (isTag(a, TAG_OBJ) && isTag(b, TAG_OBJ) && valObjToStr != JS_UNDEF &&
      isPlainDefaultToPrim(asPtr<JSObject>(a)) && isPlainDefaultToPrim(asPtr<JSObject>(b)))
    return (sub == B_LE || sub == B_GE) ? JS_TRUE : JS_FALSE;
  if (isObjectLike(a))
    a = toPrimitive(a, "number");
  if (isObjectLike(b))
    b = toPrimitive(b, "number");
  const auto ordered = [&](int c) {
    return (sub == B_LT ? c < 0 : sub == B_LE ? c <= 0 : sub == B_GT ? c > 0 : c >= 0) ? JS_TRUE : JS_FALSE;
  };
  if (isTag(a, TAG_STR) && isTag(b, TAG_STR))
    return ordered(jsStrOrder(asPtr<JSString>(a), asPtr<JSString>(b)));
  if (isBigInt(a) ? isTag(b, TAG_STR) : isBigInt(b) && isTag(a, TAG_STR)) {
    bool ok = false;
    const VmBigInt t = strToBigInt(strView(asPtr<JSString>(isBigInt(a) ? b : a)), &ok);
    if (!ok)
      return JS_FALSE;
    return ordered(isBigInt(a) ? VmBigInt::cmp(bigFromVal(a), t) : VmBigInt::cmp(t, bigFromVal(b)));
  }
  a = toNumeric(a);
  b = toNumeric(b);
  if (isNum(a) && isNum(b))
    return evalBinNum(sub, a, b);
  if (isBigInt(a) && isBigInt(b))
    return ordered(VmBigInt::cmp(bigFromVal(a), bigFromVal(b)));
  const double d = asNum(isBigInt(a) ? b : a);
  if (std::isnan(d))
    return JS_FALSE;
  return ordered(isBigInt(a) ? VmBigInt::cmpDouble(bigFromVal(a), d) : -VmBigInt::cmpDouble(bigFromVal(b), d));
}

JSVal JSRuntime::evalTypeof(JSVal v) {
  if (isNum(v))
    return valTypeNum;
  if (v == JS_UNDEF)
    return valTypeUndef;
  if (v == JS_TRUE || v == JS_FALSE)
    return valTypeBool;
  if (isTag(v, TAG_STR))
    return valTypeStr;
  if (isTag(v, TAG_FUNC) || isFnProto(v))
    return valTypeFunc;
  if (isSym(v))
    return valTypeSym;
  if (isBigInt(v))
    return valTypeBigint;
  if (auto* pr = asNativeVal<JSProxy, NK_PROXY>(v))
    return pr->isCallable ? valTypeFunc : valTypeObj;
  return valTypeObj;
}

void JSRuntime::closeIterator(JSVal iter, bool suppressThrow) {
  if (!isObjectLike(iter))
    return;
  JSVal root = iter;
  GcFrame gf{gcTop, &root, 1};
  gcTop = &gf;
  if (suppressThrow) {
    JSVal savedThrown = thrownVal;
    JSVal r2[2] = {root, savedThrown};
    GcFrame gf2{gcTop, r2, 2};
    gcTop = &gf2;
    ErrFrame ef;
    pushErrFrame(ef);
    if (setjmp(ef.env) == 0) {
      JSVal retFn = getProp(r2[0], propReturn);
      if (isCallable(retFn))
        call(retFn, r2[0], nullptr, 0);
      errTop = ef.prev;
    } else {
      errTop = ef.prev;
    }
    thrownVal = r2[1];
    gcTop = gf.prev;
    return;
  }
  JSVal retFn = getProp(root, propReturn);
  if (!isNullish(retFn)) {
    if (!isCallable(retFn)) {
      gcTop = gf.prev;
      throwTypeError("Iterator return is not a function");
    }
    JSVal res = call(retFn, root, nullptr, 0);
    if (!isObjectLike(res)) {
      gcTop = gf.prev;
      throwIterResult(res);
    }
  }
  gcTop = gf.prev;
}

// Of a throw statement: throwVal() is for natives, which also pass on errors
[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwStmt(JSVal v) {
  placedVal = JS_TDZ;
  throwVal(v);
}

[[noreturn, gnu::noinline, gnu::cold]] void JSRuntime::throwVal(JSVal v) {
  if (v != placedVal) {
    throwPlace = {};
    if (const auto f = framesNow(1); !f.empty()) {
      throwPlace.proto = f[0].proto;
      throwPlace.off = f[0].off;
    }
  }
  thrownVal = placedVal = v;
  pendingNewTarget = JS_UNDEF;
  pendingNewTargetCl = nullptr;
  if (errTop) {
    // Those that the error leaves; the others are outside of the try that catches it in the same generator or compiled function
    const size_t tries = errTop->gen ? errTop->gen->tries() : errTop->jit ? errTop->jit->tryDepth(errTop->jitRegion) : 0;
    const auto leaves = [&] { return !openIters.empty() && openIters.back().errFrame == errTop && openIters.back().tryDepth >= tries; };
    if (v != JS_RET_SENTINEL && leaves()) {
      JSVal savedV = v;
      GcFrame gf{gcTop, &savedV, 1};
      gcTop = &gf;
      while (leaves()) {
        const OpenIter oi = openIters.back();
        openIters.pop_back();
        if (oi.helper)
          static_cast<JSIterHelper*>(asPtr<JSObject>(oi.iter)->nativeData)->state = JSIterHelper::Done;
        else if (!oi.stepping)
          closeIterator(oi.iter, true);
      }
      thrownVal = savedV;
      gcTop = gf.prev;
    }
    while (activeSyncGen) {
      bool stillLive = false;
      for (ErrFrame* e = errTop->prev; e; e = e->prev)
        if (e == activeSyncGen->savedErr) {
          stillLive = true;
          break;
        }
      if (stillLive)
        break;
      activeSyncGen->state = JSGenObj::GEN_COMPLETED;
      activeSyncGen = activeSyncGen->prevActive;
    }
    gcTop = errTop->savedGcTop;
    jitOuter = errTop->savedJitOuter;
    interpLoops = static_cast<InterpLoop*>(errTop->savedLoops);
    curNativeCl = errTop->savedNativeCl;
    vtop = errTop->savedVTop;
    if (callStack.size() > errTop->savedCallDepth)
      callStack.resize(errTop->savedCallDepth);
    callDepth = errTop->savedRecDepth;
    compileReferrer = errTop->savedCompileReferrer;
    compileScope = errTop->savedCompileScope;
    curScope = errTop->savedCurScope;
    enterRealm(realmOfScope(curScope));
    scopeTop = static_cast<ScopeSwitch*>(errTop->savedScopeTop);
    if (joinActive.size() > errTop->savedJoinDepth)
      joinActive.resize(errTop->savedJoinDepth);
    if (jsonVisited.size() > errTop->savedJsonDepth)
      jsonVisited.resize(errTop->savedJsonDepth);
    jsonStringifyDepth = errTop->savedJsonStringifyDepth;
    if (activeGenObjs.size() > errTop->savedGenDepth)
      activeGenObjs.resize(errTop->savedGenDepth);
#ifdef RIVR_JS_WASM
    rivr_wasm::restoreFrames(errTop->savedWasmTrap, errTop->savedWasmExn);
    wasmSetCallDepth(wasmState, errTop->savedWasmCallDepth);
#endif
    while (unwindTop != errTop->savedUnwind)
      unwindTop->destroy(unwindTop->obj);
    thrownFrom = vmFrameBottom();
    longjmp(errTop->env, 1);
  }
  if (inUncaughtPrint) {
    fprintf(stderr, "Uncaught exception\n");
    shutdownAsyncJit();
    shutdownGcWorkers();
    exit(1);
  }
  inUncaughtPrint = true;
  callDepth = 0;
  ErrFrame ef;
  pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    std::string s = toString(v);
    errTop = ef.prev;
    fprintf(stderr, "Uncaught %s\n", s.c_str());
  } else {
    errTop = ef.prev;
    fprintf(stderr, "Uncaught [exception]\n");
  }
  inUncaughtPrint = false;
  shutdownAsyncJit();
  shutdownGcWorkers();
  exit(1);
}
