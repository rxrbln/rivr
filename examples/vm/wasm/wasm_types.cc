// The types of WebAssembly modules, shared by all of them
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "wasm.h"

#include <map>

namespace rivr_wasm {

namespace {

// Groups of types by what defines them. They are never dropped: references and compiled code of any module name them.
struct Registry {
  static constexpr uint32_t kChunkBits = 10, kChunk = 1u << kChunkBits;

  std::mutex lock;
  std::map<std::vector<uint32_t>, std::vector<const Rtt*>> groups;
  uint32_t count = 0;
  // Read without the lock: a chunk stays where it is, and an id is only known once its type is there
  std::unique_ptr<std::atomic<const Rtt**>[]> chunks{new std::atomic<const Rtt**>[kMaxTypes >> kChunkBits]()};

  void add(const Rtt* rtt) {
    std::atomic<const Rtt**>& chunk = chunks[rtt->id >> kChunkBits];
    if (!chunk.load(std::memory_order_relaxed))
      chunk.store(new const Rtt*[kChunk](), std::memory_order_release);
    chunk.load(std::memory_order_relaxed)[rtt->id & (kChunk - 1)] = rtt;
  }
};

Registry& gRegistry = *new Registry;  // outlives the threads that compile

bool fieldMatches(const Rtt::Field& sub, const Rtt::Field& super) {
  if (sub.mut_ != super.mut_)
    return false;
  return sub.mut_ ? sub.type == super.type : isSubtype(sub.type, super.type);
}

bool matchesSuper(const Rtt& sub, const Rtt& super) {
  if (sub.kind == Rtt::Func) {
    const FuncType &a = sub.func, &b = super.func;
    return std::equal(b.params.begin(), b.params.end(), a.params.begin(), a.params.end(), isSubtype) &&
           std::equal(a.results.begin(), a.results.end(), b.results.begin(), b.results.end(), isSubtype);
  }
  return sub.fields.size() >= super.fields.size() &&
         std::equal(super.fields.begin(), super.fields.end(), sub.fields.begin(),
                    [](const Rtt::Field& b, const Rtt::Field& a) { return fieldMatches(a, b); });
}

// A structure begins like its supertype, as its fields are in the same order
void layOut(Rtt& rtt) {
  for (size_t i = 0; i < std::max<size_t>(rtt.supers.size(), Rtt::kMinChain); i++)
    rtt.chainStore.push_back(i < rtt.supers.size() ? rtt.supers[i] : nullptr);
  rtt.chain = rtt.chainStore.data();
  rtt.depth = (uint32_t)rtt.supers.size();
  for (Rtt::Field& field : rtt.fields)
    rtt.hasRefs |= isRefType(field.type) && topOf(field.type) != ValType::ExnRef;
  if (rtt.kind == Rtt::Array)
    rtt.size = sizeOfField(rtt.fields[0].type);
  if (rtt.kind != Rtt::Struct)
    return;
  rtt.size = 16;  // the GcObject
  for (Rtt::Field& field : rtt.fields) {
    const uint32_t size = sizeOfField(field.type);
    field.offset = (rtt.size + size - 1) & ~(size - 1);
    rtt.size = field.offset + size;
  }
}

}  // namespace

const Rtt* rttOf(uint32_t id) {
  return gRegistry.chunks[id >> Registry::kChunkBits].load(std::memory_order_acquire)[id & (Registry::kChunk - 1)];
}

bool isSubtype(ValType sub, ValType super) {
  if (sub == super)
    return true;
  if (!isRefType(sub) || topOf(sub) != topOf(super) || (isNullable(sub) && !isNullable(super)))
    return false;
  const RefKind a = refKind(sub), b = refKind(super);
  if (b == RefKind::Top || a == RefKind::Bottom)
    return true;
  if (a != RefKind::Type)
    return a == b || (b == RefKind::Eq && a != RefKind::Top);
  const Rtt* rtt = rttOf(refId(sub));
  switch (b) {
  case RefKind::Type: return rtt->isA(rttOf(refId(super)));
  case RefKind::Eq: return true;
  case RefKind::Struct: return rtt->kind == Rtt::Struct;
  case RefKind::Array: return rtt->kind == Rtt::Array;
  default: return false;
  }
}

const char* addTypeGroup(const std::vector<TypeDef>& group, std::vector<const Rtt*>& rtts) {
  static constexpr size_t kMaxDepth = 63;  // what other engines allow
  const size_t first = rtts.size();
  if (group.size() > kMaxTypes - first)
    return "too many types";
  auto kindOf = [&](size_t idx) { return idx < first ? rtts[idx]->kind : group[idx - first].kind; };

  // What defines the group: a reference to a type outside of it is its id, one inside its place
  std::vector<uint32_t> key{(uint32_t)group.size()};
  auto addRef = [&](size_t idx) {
    key.push_back(idx < first);
    key.push_back(idx < first ? rtts[idx]->id : (uint32_t)(idx - first));
  };
  auto addType = [&](ValType t) {
    const bool isLocal = isRefType(t) && refKind(t) == RefKind::Type;
    if (isLocal && refId(t) >= first + group.size())
      return false;
    key.push_back(isLocal ? kRefNonNull * !isNullable(t) : (uint32_t)t);
    if (isLocal)
      addRef(refId(t));
    return true;
  };
  for (size_t i = 0; i < group.size(); i++) {
    const TypeDef& def = group[i];
    key.push_back((uint32_t)def.kind << 1 | def.isFinal);
    key.push_back(def.super >= 0);
    if (def.super >= 0) {
      const size_t super = (size_t)def.super;
      if (super >= first + i || kindOf(super) != def.kind ||
          (super < first ? rtts[super]->isFinal : group[super - first].isFinal))
        return "invalid supertype";
      addRef(super);
    }
    for (const std::vector<ValType>* types : {&def.func.params, &def.func.results}) {
      key.push_back((uint32_t)types->size());
      for (ValType t : *types)
        if (!addType(t))
          return "type index out of range";
    }
    key.push_back((uint32_t)def.fields.size());
    for (const Rtt::Field& field : def.fields) {
      key.push_back(field.mut_);
      if (!addType(field.type))
        return "type index out of range";
    }
  }

  {
    Registry& reg = gRegistry;
    const std::lock_guard<std::mutex> hold(reg.lock);
    std::vector<const Rtt*>& known = reg.groups[key];
    if (known.empty() && !group.empty()) {
      if (group.size() > kMaxTypes - reg.count) {
        reg.groups.erase(key);
        return "too many types";
      }
      std::vector<Rtt*> made;
      for (const TypeDef& def : group) {
        Rtt* rtt = new Rtt;
        rtt->id = reg.count++;
        rtt->kind = def.kind;
        rtt->isFinal = def.isFinal;
        made.push_back(rtt);
        known.push_back(rtt);
        reg.add(rtt);
      }
      auto outer = [&](size_t idx) { return idx < first ? rtts[idx] : known[idx - first]; };
      auto global = [&](ValType t) {
        return isRefType(t) && refKind(t) == RefKind::Type ? refTo(outer(refId(t)), isNullable(t)) : t;
      };
      for (size_t i = 0; i < group.size(); i++) {
        Rtt& rtt = *made[i];
        if (group[i].super >= 0)
          rtt.supers = outer((size_t)group[i].super)->supers;
        rtt.supers.push_back(&rtt);
        for (ValType t : group[i].func.params)
          rtt.func.params.push_back(global(t));
        for (ValType t : group[i].func.results)
          rtt.func.results.push_back(global(t));
        for (const Rtt::Field& field : group[i].fields)
          rtt.fields.push_back({global(field.type), field.mut_, 0});
        layOut(rtt);
      }
    }
    rtts.insert(rtts.end(), known.begin(), known.end());
  }
  for (size_t i = first; i < rtts.size(); i++) {
    const std::vector<const Rtt*>& supers = rtts[i]->supers;
    if (supers.size() > kMaxDepth + 1)
      return "too many supertypes";
    if (supers.size() > 1 && !matchesSuper(*rtts[i], *supers[supers.size() - 2]))
      return "type does not match its supertype";
  }
  return nullptr;
}

const Rtt* plainFuncType(FuncType func) {
  std::vector<TypeDef> group(1);
  group[0].func = std::move(func);
  std::vector<const Rtt*> rtts;
  addTypeGroup(group, rtts);
  return rtts.at(0);
}

}  // namespace rivr_wasm
