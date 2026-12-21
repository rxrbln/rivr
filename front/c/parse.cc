// rivr - C parser: C11 declarations, statements and expressions as the typed
// syntax tree of the core language (section numbers are those of ISO C11)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "c.h"
#include "codegen/target.h"
#include "comp/fold.h"
#include "comp/ir.h"
#include <errno.h>

namespace {

#define C_KEYWORDS(X)                                                                                               \
  X(auto) X(break) X(case) X(char) X(const) X(continue) X(default) X(do) X(double) X(else) X(enum) X(extern) \
  X(float) X(for) X(goto) X(if) X(inline) X(int) X(long) X(register) X(restrict) X(return) X(short) X(signed) \
  X(sizeof) X(static) X(struct) X(switch) X(typedef) X(union) X(unsigned) X(void) X(volatile) X(while) \
  X(_Alignas) X(_Alignof) X(_Bool) X(_Noreturn) X(_Static_assert) X(_Thread_local) X(_Atomic) X(_Complex) \
  X(_Generic) X(__attribute__) X(__asm__) X(__extension__) X(__typeof__) X(__builtin_offsetof) X(__builtin_va_list) \
  X(__builtin_va_start) X(__builtin_va_end) X(__builtin_va_arg) X(__builtin_va_copy) X(_Float16) X(__real__) X(__imag__)

#define CXX_KEYWORDS(X)                                                                                          \
  X(bool)                                                                                                        \
  X(true)                                                                                                        \
  X(false)                                                                                                       \
  X(nullptr)                                                                                                     \
  X(class)                                                                                                       \
  X(public)                                                                                                      \
  X(private)                                                                                                     \
  X(protected)                                                                                                   \
  X(this)                                                                                                        \
  X(virtual)                                                                                                     \
  X(namespace)                                                                                                   \
  X(using)                                                                                                       \
  X(new)                                                                                                         \
  X(delete)                                                                                                      \
  X(operator)                                                                                                    \
  X(template)                                                                                                    \
  X(typename)                                                                                                    \
  X(explicit)                                                                                                    \
  X(mutable)                                                                                                     \
  X(friend)                                                                                                      \
  X(static_cast)                                                                                                 \
      X(reinterpret_cast) X(const_cast) X(dynamic_cast) X(typeid) X(try) X(catch) X(throw)                       \
          X(static_assert) X(constexpr) X(consteval) X(constinit) X(decltype)                                    \
              X(__decltype) X(noexcept) X(alignof) X(alignas) X(thread_local) X(char8_t) X(char16_t) X(char32_t) \
                  X(wchar_t) X(concept) X(requires)

enum Kw : u8 {
  K_NONE,
#define X(k) K_##k,
  C_KEYWORDS(X)
      K_CXX_FIRST,
  CXX_KEYWORDS(X)
#undef X
};
struct KwName {
  const char* s;
  u8 k;
};
const KwName kwNames[] = {
#define X(k) {#k, K_##k},
    C_KEYWORDS(X)
        CXX_KEYWORDS(X)
#undef X
    // other spellings in headers
    {"__const", K_const},
    {"__inline", K_inline},
    {"__inline__", K_inline},
    {"__restrict", K_restrict},
    {"__restrict__", K_restrict},
    {"__signed__", K_signed},
    {"__volatile__", K_volatile},
    {"__volatile", K_volatile},
    {"__attribute", K___attribute__},
    {"__asm", K___asm__},
    {"asm", K___asm__},
    {"typeof", K___typeof__},
    {"__typeof", K___typeof__},
    {"__alignof__", K__Alignof},
    {"__alignof", K__Alignof},
    {"__thread", K__Thread_local},
    {"__complex__", K__Complex}};

struct BuiltinName {
  const char* s;
  u8 bi;
  u8 bits;  // of the operand, 0 for long
  bool fp;
  bool same;  // the result has the operand's type, else int
};
const BuiltinName builtinNames[] = {
    {"__builtin_clz", BI_CLZ, 32, false, false}, {"__builtin_clzl", BI_CLZ, 0, false, false}, {"__builtin_clzll", BI_CLZ, 64, false, false}, {"__builtin_ctz", BI_CTZ, 32, false, false}, {"__builtin_ctzl", BI_CTZ, 0, false, false}, {"__builtin_ctzll", BI_CTZ, 64, false, false}, {"__builtin_popcount", BI_POPCOUNT, 32, false, false}, {"__builtin_popcountl", BI_POPCOUNT, 0, false, false}, {"__builtin_popcountll", BI_POPCOUNT, 64, false, false}, {"__builtin_bswap16", BI_BSWAP, 16, false, true}, {"__builtin_bswap32", BI_BSWAP, 32, false, true}, {"__builtin_bswap64", BI_BSWAP, 64, false, true}, {"__builtin_sqrt", BI_SQRT, 64, true, true}, {"__builtin_sqrtf", BI_SQRT, 32, true, true}, {"__builtin_sqrtl", BI_SQRT, 64, true, true}, {"__builtin_fabs", BI_ABS, 64, true, true}, {"__builtin_fabsf", BI_ABS, 32, true, true}, {"__builtin_fabsl", BI_ABS, 64, true, true}};

struct CStruct;
struct Ent;
struct CxxScope;
struct CxxFunc;
struct CxxClassTmpl;
struct CxxFuncTmpl;
struct CxxAliasTmpl;
struct CxxVarTmpl;

struct CxxVarTmpl;

struct CxxTmplParam {
  Sym name = 0;
  bool isType = true;
  bool isPack = false;
  bool isTmplTmpl = false;
  Sym depTyParam = 0;  // non-type param whose type is an earlier type param (e.g. template <typename T, T V>)
  Type* valTy = nullptr;
  CxxScope* valEnumScope = nullptr;
  CxxVarTmpl* conceptTmpl = nullptr;
  u32 conceptArgsStart = 0;
  u8 valRank = 0;
  u32 defStart = 0;
  u32 defEnd = 0;
  u32 depTypeStart = 0;
  Loc loc;
};

struct CxxTmplArg {
  bool isType = true;
  bool isPack = false;
  bool isTmplTmpl = false;
  Type* ty = nullptr;
  Ent* tmplEnt = nullptr;
  CxxScope* enumScope = nullptr;
  bool cnst = false;
  bool ptrConst = false;
  bool isRef = false;
  bool isRvalRef = false;
  u8 rank = 0;
  i64 val = 0;
  Type* valTy = nullptr;
  Vec<CxxTmplArg>* packElems = nullptr;
};

struct CxxAliasTmpl {
  Sym name = 0;
  CxxScope* scope = nullptr;
  Vec<CxxTmplParam> params;
  u32 rhsTok = 0;
  u32 reqTok = 0;
  Loc loc;
};

struct CxxVarSpec {
  Vec<CxxTmplParam> params;
  u32 specArgsStart = 0;
  u32 specArgsEnd = 0;
  u32 initTok = 0;
  Loc loc;
};

struct CxxVarTmpl {
  Sym name = 0;
  CxxScope* scope = nullptr;
  Vec<CxxTmplParam> params;
  u32 typeTok = 0;
  u32 initTok = 0;
  Loc loc;
  Vec<CxxVarSpec*> specs;
  Vec<Pair<Sym, Ent*>> instances;
};

struct CxxOutOfLineMember {
  Vec<CxxTmplParam> params;
  CxxScope* scope = nullptr;
  u32 startTok = 0;
  u32 endTok = 0;
  u32 specArgsStart = 0;
  bool isPartialSpec = false;
  Loc loc;
};

struct CxxClassSpec {
  Vec<CxxTmplParam> params;
  u32 specArgsStart = 0;  // '<' token of specialization args
  u32 specArgsEnd = 0;    // token right after closing '>'
  u32 reqTok = 0;         // C++20 requires-clause expression start, 0 if none
  u32 bodyTok = 0;        // ':' or '{'
  u32 endTok = 0;
  bool isClass = false;
  bool isFinal = false;
  bool isEmptyClass = false;
  u8 what = K_class;
  Loc loc;
};

struct CxxClassTmpl {
  Sym name = 0;
  CxxScope* scope = nullptr;
  Vec<CxxTmplParam> params;
  u32 defTok = 0;  // ':' or '{'
  u32 endTok = 0;
  bool isClass = false;
  bool isFinal = false;
  bool isEmptyClass = false;
  bool hasBody = false;
  u8 what = K_class;
  Loc loc;
  Vec<CxxClassSpec*> specs;
  Vec<CxxOutOfLineMember*> outMembers;
  Vec<Pair<Sym, CStruct*>> instances;
  Vec<CxxFuncTmpl*> guides;
};

struct CxxFuncTmpl {
  Sym name = 0;
  CxxScope* scope = nullptr;
  CStruct* owner = nullptr;
  CStruct* friendClass = nullptr;
  u8 access = 0;
  bool isGenericLambda = false;
  bool isAbbrevTmpl = false;
  u8 lamExplTParams = 0;
  bool isConvOp = false;
  bool isStatic = false;
  bool lamMutable = false;
  Type* lamRetTy = nullptr;
  bool lamRetRef = false;
  bool lamRetConst = false;
  Vec<CxxTmplParam> params;
  u32 declTok = 0;
  u32 reqTok = 0;          // C++20 requires-clause expression start, 0 if none
  u32 paramStartTok = 0;   // token right after '('
  u32 paramEndTok = 0;     // matching ')'
  u32 declParamStart = 0;  // saved forward-decl param list for default args
  u32 declParamEnd = 0;
  u32 endTok = 0;
  Loc loc;
  Vec<Pair<Sym, CxxFunc*>> instances;
};

template <class V>
struct SymMap {
  struct Slot {
    u32 key;  // Sym + 1 (0 = empty)
    V val;
  };
  Vec<Slot> tab;
  u32 count = 0;
  V find(Sym s) const {
    if (!tab.n)
      return nullptr;
    u32 mask = tab.n - 1, k = s + 1;
    for (u32 i = (s * 2654435761u) & mask;; i = (i + 1) & mask) {
      if (!tab[i].key)
        return nullptr;
      if (tab[i].key == k)
        return tab[i].val;
    }
  }
  void set(Sym s, V v) {
    if (count * 4 >= tab.n * 3) {
      u32 ncap = tab.n ? tab.n * 2 : 8;
      Vec<Slot> nt;
      nt.resize(ncap);
      u32 mask = ncap - 1;
      for (const Slot& sl : tab) {
        if (!sl.key)
          continue;
        u32 i = ((sl.key - 1) * 2654435761u) & mask;
        while (nt[i].key)
          i = (i + 1) & mask;
        nt[i] = sl;
      }
      tab = std::move(nt);
    }
    u32 mask = tab.n - 1, k = s + 1;
    for (u32 i = (s * 2654435761u) & mask;; i = (i + 1) & mask) {
      if (!tab[i].key) {
        tab[i] = {k, v};
        count++;
        return;
      }
      if (tab[i].key == k) {
        tab[i].val = v;
        return;
      }
    }
  }
};

struct CxxScope {
  Sym name = 0;
  bool isClass = false;
  bool isScopedEnum = false;
  bool isAnon = false;
  bool isInline = false;
  CxxScope* parent = nullptr;
  CStruct* cls = nullptr;
  SymMap<Ent*> entries;
  SymMap<Ent*> tags;
  SymMap<CxxScope*> subNs;
  Vec<CxxScope*> usedNs;
  Ent* findEnt(Sym s) const { return entries.find(s); }
  Ent* findTag(Sym s) const { return tags.find(s); }
  CxxScope* findSubNs(Sym s) const { return subNs.find(s); }
  void setEnt(Sym s, Ent* e) { entries.set(s, e); }
  void setTag(Sym s, Ent* e) { tags.set(s, e); }
  void setSubNs(Sym s, CxxScope* ns) { subNs.set(s, ns); }
};

struct CxxParam {
  Sym name = 0;
  Sym packName = 0;    // non-zero if expanded from a function parameter pack
  Type* ty = nullptr;  // logical type (for T&, this is T, not ptr(T))
  bool isRef = false;
  bool isRvalRef = false;
  bool isConst = false;
  bool ptrConst = false;
  u8 rank = 0;
  u32 defStart = 0;
  u32 defEnd = 0;
  CxxScope* enumScope = nullptr;
  Loc loc;
};

struct CxxFunc {
  Func* fn = nullptr;
  Sym name = 0;
  Sym mangled = 0;
  CxxScope* scope = nullptr;
  CStruct* owner = nullptr;
  CStruct* friendClass = nullptr;
  u8 member = MK_NONE;  // MK_NONE, MK_METHOD, MK_STATIC, MK_CTOR, MK_DTOR
  u8 access = 0;        // 0=public, 1=protected, 2=private
  bool isVirtual = false;
  bool isPure = false;
  bool isConstMethod = false;
  bool isVolatileMethod = false;
  bool hasTrailingRet = false;
  u8 refQual = 0;
  bool isConstexpr = false;
  bool isExplicit = false;
  bool isExternC = false;
  bool isVariadic = false;
  bool retRef = false;
  bool retRvalRef = false;
  bool retConst = false;
  bool retPtrConst = false;
  bool defined = false;
  bool isImplicit = false;
  bool isCopyCtor = false;
  bool isDeleted = false;
  bool isDefaulted = false;
  bool isConvOp = false;
  bool autoRet = false;
  u8 hooks = 0;  // 1 = constructor, 2 = destructor attribute
  bool isTmplInst = false;
  u32 tmplSpecScore = 0;
  Sym tmplArgsMangled = 0;
  u32 vslot = 0;
  u8 retRank = 0;
  CxxScope* retEnumScope = nullptr;
  Type* retTy = nullptr;  // logical return type (for T&, this is T)
  Vec<CxxParam> params;
  Vec<Sym> emptyPacks;  // parameter pack names expanded with 0 arguments
  Vec<Pair<Sym, CxxTmplArg>> tmplBindings;
  u32 initListTok = 0;  // ctor initializer list start (':' token), 0 if none
  u32 bodyTok = 0;      // deferred inline body '{' token, 0 if none
  u32 reqTok = 0;       // trailing requires clause token, 0 if none
  Loc loc;
};

// a struct's members as written; StructDecl's fields hold what is stored,
// bit-fields as the bytes they share
struct Member_ {
  Sym name = 0;  // 0: an anonymous struct or union
  Loc loc;
  Type* ty = nullptr;
  u64 off = 0;
  i32 field = -1;  // in StructDecl::fields, -1 for a bit-field
  u32 bit = 0;     // its first bit from the start of the struct, in memory order
  u32 bits = 0;
  u32 align = 0;  // explicit member alignment (_Alignas / __attribute__((aligned)))
  u8 rank = 0;
  bool isBit = false;
  bool packed = false;
  bool isRef = false;
  bool isRvalRef = false;
  bool isConst = false;
  bool ptrConst = false;
  bool isMutable = false;
  bool isEmptyBase = false;
  u8 access = 0;
  CxxScope* enumScope = nullptr;
  u32 defInitTok = 0;  // C++11 in-class default member initializer ('=' or '{'), 0 if none
};
struct CStruct : StructDecl {
  struct BaseSub {
    CStruct* base = nullptr;
    u8 access = 0;
    bool isVirtual = false;
    u64 off = 0;
  };
  Vec<Member_> members;
  CxxScope* scope = nullptr;
  CStruct* cxxBase = nullptr;
  u8 baseAccess = 0;
  Vec<BaseSub> cxxBases;
  Vec<CxxFunc*> methods;
  Vec<CxxFunc*> ctors;
  Vec<CxxFuncTmpl*> ctorTmpls;
  Vec<CxxFunc*> convOps;
  Vec<CxxFuncTmpl*> convOpTmpls;
  CxxFunc* dtorFn = nullptr;
  CxxFunc* defCtor = nullptr;
  CxxFunc* copyCtor = nullptr;
  CxxFunc* moveCtor = nullptr;
  CxxFunc* copyAssign = nullptr;
  CxxFunc* moveAssign = nullptr;
  struct SecVtable {
    static constexpr bool relocatable = true;
    CStruct* base = nullptr;
    u64 off = 0;
    Vec<CxxFunc*> vslots;
    Var* vtable = nullptr;
  };
  CStruct* vptrBase = nullptr;
  Vec<CxxFunc*> vslots;
  Var* cxxVtable = nullptr;
  u64 vptrOff = 0;
  Vec<SecVtable> secVtables;
  u32 localId = 0;
  CStruct* lamOuterClass = nullptr;
  u64 lamThisOff = 0;
  bool lamHasThis = false;
  bool lamOuterThisConst = false;
  bool isLambda = false;
  bool isClass = false;
  bool isFinal = false;
  bool isEmptyClass = false;
  bool isPolymorphic = false;
  bool isAbstract = false;
  bool hasUserCtor = false;
  bool hasVptr = false;
  bool ownsVptr = false;
  bool isTmplSpec = false;
  bool instantiating = false;
  Type* complexElem = nullptr;
  Sym tmplArgsMangled = 0;
  CxxClassTmpl* tmpl = nullptr;
  Vec<CxxTmplArg> tmplArgs;
  Vec<Pair<Sym, CxxTmplArg>> tmplBindings;
  Ent* selfEnt = nullptr;
  u32 deferredBodyTok = 0;
  CStruct* deferredOwner = nullptr;
  CxxScope* deferredNs = nullptr;
  bool deferredPacked = false;
};

struct Ent {
  enum K : u8 { Var_,
                Func_,
                Typedef,
                Enum,
                Tag,
                Overload,
                ClassTmpl,
                AliasTmpl,
                VarTmpl,
                Pack,
                ValPack } k = Var_;
  Type* ty = nullptr;
  Ent* tmplEnt = nullptr;
  bool cnst = false;
  bool isRef = false;
  bool isRvalRef = false;
  bool ptrConst = false;
  bool isTmplParam = false;
  u8 tag = 0;
  u8 hooks = 0;  // 1 = constructor, 2 = destructor
  u8 rank = 0;
  i64 val = 0;
  Var* var = nullptr;
  Func* fn = nullptr;
  Vec<CxxFunc*>* overloads = nullptr;
  Vec<CxxFuncTmpl*>* ftmpls = nullptr;
  CxxClassTmpl* ctmpl = nullptr;
  CxxAliasTmpl* atmpl = nullptr;
  CxxVarTmpl* vtmpl = nullptr;
  Vec<CxxTmplArg>* packElems = nullptr;
  Vec<Ent*>* valPack = nullptr;
  CxxScope* enumScope = nullptr;
  Sym enumName = 0;
  u32 depth = 0;
  u32 fnBaseDepth = 0;
  Loc loc;
};

// an object or function of external linkage, shared by the files
struct Extern {
  Sym name = 0;
  Var* var = nullptr;
  Func* fn = nullptr;
  bool defined = false, tentative = false, used = false;
  Expr* init = nullptr;
  Loc useLoc;
};

struct Param_ {
  Sym name;
  Type* ty;
  Loc loc;
  u8 rank = 0;
  bool isRef = false;
  bool isRvalRef = false;
  bool isConst = false;
  bool ptrConst = false;
  u32 defStart = 0;
  u32 defEnd = 0;
  Sym packName = 0;
  CxxScope* enumScope = nullptr;
};
struct Declor {
  Sym name = 0;
  Loc loc;
  Type* ty = nullptr;
  Ent* tmplEnt = nullptr;
  bool cnst = false;
  bool isRef = false;
  bool isRvalRef = false;
  bool ptrConst = false;
  bool isConstMethod = false;
  bool isVolatileMethod = false;
  bool hasTrailingRet = false;
  u8 refQual = 0;
  bool isPure = false;
  bool isDtor = false;
  bool isOp = false;
  u8 retRank = 0;
  CxxScope* retEnumScope = nullptr;
  CxxScope* qualScope = nullptr;  // for out-of-line Cls::method or ns::func
  Vec<Param_> params;
  Vec<Sym> emptyPacks;
  u32 reqTok = 0;
};
struct Spec {
  Type* ty = nullptr;
  bool cnst = false, inl = false, alwaysInline = false, noinline = false, ctor = false, dtor = false, packed = false, isConst = false, isPure = false,
       tls = false, isVirtual = false, isExplicit = false, isMutable = false, isFriend = false, isConstexpr = false,
       isRef = false, isRvalRef = false, isAuto = false, ptrConst = false;
  u32 align = 0;  // _Alignas / __attribute__((aligned))
  Sym section = 0;
  CxxScope* enumScope = nullptr;
  CxxClassTmpl* ctadTmpl = nullptr;
  u8 store = K_NONE, rank = 0;
};

struct CParser {
  const Target& T;
  Module& m;
  Arena& A;
  bool object, allowUndef;
  bool cxx = false;
  Vec<CTok> toks;
  u32 at = 0;
  Vec<u8> kw, bname;
  Vec<Extern*> externs;   // by name
  Vec<Ent*> names, tags;  // the visible declaration of each name
  struct Undo {
    Sym s;
    bool tag;
    Ent* old;
  };
  Vec<Undo> undo;
  u32 depth = 0;
  u32 fnBaseDepth = 0;
  CxxScope* globalNs = nullptr;
  CxxScope* curNs = nullptr;
  CStruct* curClass = nullptr;
  CxxFunc* curCxxFn = nullptr;
  Var* thisVar = nullptr;
  bool thisConst = false;
  u32 externCDepth = 0;
  u32 anonNsCount = 0;
  bool pendingGt = false;
  bool inTmplArg = false;
  Vec<Pair<u32, CxxScope*>> blockUsedNs;  // (depth, ns) for block-scope 'using namespace'
  Vec<Pair<CxxClassTmpl*, CStruct*>> sfinaeInsts;
  void rollbackSfinaeInsts(u32 mark) {
    while (sfinaeInsts.n > mark) {
      auto p = sfinaeInsts.back();
      sfinaeInsts.pop();
      if (p.second->state != 2) {
        p.second->instantiating = false;
        for (u32 i = p.first->instances.n; i-- > 0;)
          if (p.first->instances[i].second == p.second) {
            p.first->instances[i] = p.first->instances.back();
            p.first->instances.pop();
            break;
          }
      }
    }
  }
  Vec<Pair<CxxVarTmpl*, Sym>> activeVarTmpls;
  const Vec<CxxTmplArg>* abbrevAutoArgs = nullptr;
  u32 abbrevAutoIdx = 0;
  Type *tchar, *tlong, *tulong, *tdots, *tnoproto, *tldouble, *tvalist, *tvaTag = nullptr;
  Vec<Pair<Type*, Type*>> fnTypes;  // a function's type (void of elem) by its pointer's
  struct FnRetRefEntry {
    Type* base;
    Type* fn;
    u8 flags;  // 1:isRef, 2:isRvalRef, 4:cnst, 8:ptrConst
  };
  Vec<FnRetRefEntry> fnRetRefs;
  Vec<Pair<Expr*, Sym>> exprEnums;
  void setExprEnum(Expr* e, Sym s) {
    if (!s)
      return;
    for (auto& p : exprEnums)
      if (p.first == e) {
        p.second = s;
        return;
      }
    exprEnums.push(makePair(e, s));
  }
  Sym getExprEnum(Expr* e) const {
    for (const auto& p : exprEnums)
      if (p.first == e)
        return p.second;
    return 0;
  }
  Vec<Pair<Expr*, Ent*>> exprTmplSets;
  void setExprTmplSet(Expr* e, Ent* ent) {
    exprTmplSets.push(makePair(e, ent));
  }
  Ent* getExprTmplSet(Expr* e) const {
    for (const auto& p : exprTmplSets)
      if (p.first == e)
        return p.second;
    return nullptr;
  }
  u32 statics = 0;
  Type* srcLocImplTy = nullptr;
  Loc srcLocSite{};
  bool inExternCDecl = false;
  Vec<Var*> cxxGlobalInitVars;

  // the function being read
  Func* fn = nullptr;
  struct Sw {
    Type* ty;
    struct Item {
      Expr *lo, *hi;  // null for default
      Stmt* label;
    };
    Vec<Item> items;
    Vec<Stmt*> breaks;
  };
  Vec<Sw*> ctl;  // the enclosing loops (null) and switches
  struct LabelRef {
    Sym name;
    Stmt* label;
    bool defined;
    Loc loc;
  };
  Vec<LabelRef> labels;
  bool jumps = false;
  Vec<Stmt*> hoisted;
  SymSet symSet;
  struct BitRef {
    Expr* unit;
    u32 shift, bits;
    bool byByte = false;
    bool vol = false;
  };
  Vec<BitRef> bitRefs;
  Type* bitUnion[4] = {};
  struct VlaInfo {
    Type* ty;
    Expr* lenExpr;
    Var* lenVar;
  };
  Vec<VlaInfo> vlaTypes;
  VlaInfo* vlaOf(Type* t) {
    if (!t || t->kind != Type::Array || t->len)
      return nullptr;
    for (VlaInfo& v : vlaTypes)
      if (v.ty == t)
        return &v;
    return nullptr;
  }
  bool isVla(Type* t) { return vlaOf(t) != nullptr; }
  Type* vlaArray(Type* elem, Expr* lenExpr) {
    Type* t = types.A.make<Type>();
    t->kind = Type::Array;
    t->elem = elem;
    t->len = 0;
    vlaTypes.push(VlaInfo{t, lenExpr, nullptr});
    return t;
  }
  Expr* vlaPtr(Expr* e) { return e->k == EK::Cast && isVla(e->ty) ? e->a : e; }
  Expr* mkVlaExpr(Expr* ptr, Type* vlaTy, const Loc& l) {
    Expr* x = mk(EK::Cast, vlaTy, l);
    x->a = ptr;
    return x;
  }
  void materializeVla(Type* t, Vec<Stmt*>& out, const Loc& l) {
    if (!t)
      return;
    if (t->kind == Type::Ptr) {
      materializeVla(t->elem, out, l);
      return;
    }
    if (VlaInfo* vi = vlaOf(t)) {
      if (!vi->lenVar) {
        Var* lv = newVar(strtab.internf("__vla_len_%u", statics++), tuintptr(), l);
        out.push(let(lv, convert(vi->lenExpr, tuintptr(), "array size"), l));
        vi->lenVar = lv;
      }
      materializeVla(t->elem, out, l);
    }
  }
  Expr* vlaSize(Type* t, const Loc& l) {
    if (VlaInfo* vi = vlaOf(t)) {
      Expr* len = vi->lenVar ? nameOf(vi->lenVar, l) : convert(vi->lenExpr, tuintptr(), "array size");
      Expr* es = vlaSize(t->elem, l);
      return mkBin(T_STAR, len, es, tuintptr(), l);
    }
    return num(t->size(), tuintptr(), l);
  }
  u32 parseDepth = 0;
  Vec<CxxFunc*> cxxPendingBodies;
  Vec<Stmt*> cxxGlobalInits;
  struct MemberPtrInfo {
    Type* ty;
    CStruct* cls;
    Type* elem;
  };
  Vec<MemberPtrInfo> memberPtrs;
  Vec<Pair<Expr*, Expr*>> pmfBound;
  Expr* getPmfThis(Expr* e) const {
    for (u32 i = pmfBound.n; i-- > 0;)
      if (pmfBound[i].first == e)
        return pmfBound[i].second;
    return nullptr;
  }
  Type* memberPtrType(CStruct* cls, Type* elem) {
    elem = elem->plain();
    for (const MemberPtrInfo& m : memberPtrs)
      if (m.cls == cls && m.elem == elem)
        return m.ty;
    Type* mt = types.A.make<Type>();
    mt->kind = Type::Int;
    mt->bits = types.ptrBytes * 8;
    mt->sign = false;
    memberPtrs.push(MemberPtrInfo{mt, cls, elem});
    return mt;
  }
  const MemberPtrInfo* findMemberPtr(Type* t) const {
    t = t->plain();
    for (const MemberPtrInfo& m : memberPtrs)
      if (m.ty == t)
        return &m;
    return nullptr;
  }
  struct Depth {
    CParser& p;
    Depth(CParser& x, const Loc& l) : p(x) {
      if (++p.parseDepth > 512)
        cError(l, "nesting too deep");
    }
    ~Depth() { p.parseDepth--; }
  };

  CParser(const Target& t, Module& mod, bool obj, bool undef)
      : T(t), m(mod), A(mod.A), object(obj), allowUndef(undef) {
    for (const KwName& k : kwNames)
      setAt(kw, strtab.intern(k.s), k.k);
    for (u32 k = 0; k < countof(builtinNames); k++)
      setAt(bname, strtab.intern(builtinNames[k].s), (u8)(k + 1));
    tchar = cUnsignedChar(T) ? types.tu8 : types.ti8;
    bool l64 = types.ptrBytes == 8 && !T.pe;
    tlong = l64 ? types.ti64 : types.ti32;
    tulong = l64 ? types.tu64 : types.tu32;
    tdots = types.A.make<Type>();
    tnoproto = types.A.make<Type>();
    tldouble = types.A.make<Type>();
    tldouble->kind = Type::Float;
    tldouble->bits = 128;
    if (T.cc == CC_SYSV_X64 || T.cc == CC_AAPCS64) {
      CStruct* vs = A.make<CStruct>();
      vs->name = strtab.intern("__rivr_va_tag");
      vs->size = T.cc == CC_AAPCS64 ? 32 : 24;
      vs->align = 8;
      vs->state = 2;
      Vec<Field> fs;
      auto addF = [&](const char* nm, Type* fty, u64 off) {
        Field f;
        f.name = strtab.intern(nm);
        f.ty = fty;
        f.off = off;
        fs.push(f);
        Member_ mb;
        mb.name = f.name;
        mb.ty = fty;
        mb.off = off;
        mb.field = (i32)fs.n - 1;
        vs->members.push(mb);
      };
      if (T.cc == CC_SYSV_X64) {
        addF("gp_offset", types.tu32, 0);
        addF("fp_offset", types.tu32, 4);
        addF("overflow_arg_area", types.ptr(types.tu8), 8);
        addF("reg_save_area", types.ptr(types.tu8), 16);
      } else {
        addF("__stack", types.ptr(types.tu8), 0);
        addF("__gr_top", types.ptr(types.tu8), 8);
        addF("__vr_top", types.ptr(types.tu8), 16);
        addF("__gr_offs", types.ti32, 24);
        addF("__vr_offs", types.ti32, 28);
      }
      vs->fields = A.slice(fs);
      tvaTag = types.A.make<Type>();
      tvaTag->kind = Type::Struct;
      tvaTag->sd = vs;
      vs->ty = tvaTag;
      tvalist = T.cc == CC_AAPCS64 ? tvaTag : types.array(tvaTag, 1);
    } else {
      tvalist = types.ptr(types.tvoid);
    }
    // rivr's exported functions and globals are visible to C
    for (Func* f : m.funcs)
      if (f->pub && f->checked && f->ty) {
        Extern* x = ext(f->name);
        x->fn = f;
        x->defined = true;
      }
    for (Stmt* s : m.globals)
      if (s->var && s->var->pub) {
        Extern* x = ext(s->var->name);
        x->var = s->var;
        x->defined = true;
      }
    globalNs = A.make<CxxScope>();
    curNs = globalNs;
  }
  static void setAt(Vec<u8>& v, Sym s, u8 x) {
    if (v.n <= s)
      v.resize(s + 1);
    v[s] = x;
  }
  Extern* ext(Sym s) {
    if (externs.n <= s)
      externs.resize(s + 1);
    if (!externs[s]) {
      externs[s] = A.make<Extern>();
      externs[s]->name = s;
    }
    return externs[s];
  }

  // --- tokens ---
  const CTok& peek(u32 n = 0) const {
    static const CTok end;
    return at + n < toks.n ? toks[at + n] : end;
  }
  u16 k(u32 n = 0) const { return peek(n).k; }
  u8 key(u32 n = 0) const {
    const CTok& t = peek(n);
    if (t.k != T_IDENT || t.s >= kw.n)
      return K_NONE;
    u8 r = kw[t.s];
    if (!cxx && r >= K_CXX_FIRST)
      return K_NONE;
    if (cxx && r == K_restrict && std::string_view(S(t.s)) == "restrict")
      return K_NONE;
    return r;
  }
  bool isCtxKey(const char* s, u32 n = 0) const {
    return cxx && k(n) == T_IDENT && !key(n) && std::string_view(S(peek(n).s)) == s;
  }
  Loc loc() const { return at < toks.n ? toks[at].loc : toks.n ? toks[toks.n - 1].loc
                                                               : Loc(); }
  bool accept(u16 t) {
    if (k() != t)
      return false;
    at++;
    return true;
  }
  bool acceptKey(u8 w) {
    if (key() != w)
      return false;
    at++;
    return true;
  }
  void expect(u16 t) {
    if (!accept(t))
      cError(loc(), "expected %s, found '%s'", tokName((Tok)t), at < toks.n ? S(peek().s) : "end of file");
  }
  Sym ident(const char* what) {
    if (k() != T_IDENT || key())
      cError(loc(), "expected %s, found '%s'", what, at < toks.n ? S(peek().s) : "end of file");
    return toks[at++].s;
  }
  void skipBalanced(u16 open, u16 close, const char* msg) {
    Loc l = loc();
    u32 nest = 0;
    do {
      if (at >= toks.n)
        cError(l, "%s", msg);
      nest += k() == open;
      nest -= k() == close;
      at++;
    } while (nest);
  }
  void skipParens() { skipBalanced(T_LPAREN, T_RPAREN, "unbalanced '('"); }
  void skipBraces() { skipBalanced(T_LBRACE, T_RBRACE, "unbalanced '{'"); }

  // --- scopes ---
  static Ent* get(const Vec<Ent*>& v, Sym s) { return s < v.n ? v[s] : nullptr; }
  Ent* bind(Sym s, Ent::K kind, Type* ty, const Loc& l) {
    Ent* e = A.make<Ent>();
    e->k = kind;
    e->ty = ty;
    e->depth = depth;
    e->loc = l;
    Vec<Ent*>& v = kind == Ent::Tag ? tags : names;
    if (v.n <= s)
      v.resize(s + 1);
    if (kind != Ent::Tag && v[s] && v[s]->depth == depth && !(kind == v[s]->k && (kind == Ent::Func_ || kind == Ent::Var_ || (kind == Ent::Typedef && ty == v[s]->ty))))
      cError(l, "redefinition of '%s'", S(s));
    undo.push(Undo{s, kind == Ent::Tag, v[s]});
    v[s] = e;
    return e;
  }
  u32 enter() {
    depth++;
    return undo.n;
  }
  void leave(u32 mark) {
    while (undo.n > mark) {
      Undo& u = undo.back();
      (u.tag ? tags : names)[u.s] = u.old;
      undo.pop();
    }
    while (blockUsedNs.n && blockUsedNs.back().first == depth)
      blockUsedNs.pop();
    depth--;
  }

  // --- C++ scopes & qualified lookup ---
  static bool isSynthMember(Sym s) { return !s || S(s)[0] == '.'; }
  static bool baseOffset(const CStruct* derived, const CStruct* base, u64& off) {
    if (!derived || !base)
      return false;
    if (derived == base) {
      off = 0;
      return true;
    }
    for (const CStruct::BaseSub& b : derived->cxxBases) {
      u64 sub = 0;
      if (baseOffset(b.base, base, sub)) {
        off = b.off + sub;
        return true;
      }
    }
    return false;
  }
  static i32 baseDepth(const CStruct* derived, const CStruct* base) {
    if (derived == base)
      return 0;
    i32 best = -1;
    for (const CStruct::BaseSub& bs : derived->cxxBases) {
      i32 d = baseDepth(bs.base, base);
      if (d >= 0 && (best < 0 || d + 1 < best))
        best = d + 1;
    }
    return best;
  }
  static bool isBaseOf(const CStruct* base, const CStruct* derived) {
    u64 off = 0;
    return baseOffset(derived, base, off);
  }
  Expr* cxxPtrAdjust(Expr* ptr, Type* targetPtrTy, i64 delta, const Loc& l, bool nullSafe = false) {
    if (!delta)
      return retype(ptr, targetPtrTy);
    Type* pu8 = types.ptr(types.tu8);
    if (!nullSafe) {
      Expr* p = advance(retype(ptr, pu8), num((u64)(delta < 0 ? -delta : delta), tintptr(), l), delta < 0, l);
      return retype(p, targetPtrTy);
    }
    // Preserve null pointers when adjusting a nullable pointer
    Var* pv = newVar(strtab.internf("__padj_%u", statics++), ptr->ty->plain(), l);
    Vec<Stmt*> ss;
    ss.push(let(pv, ptr, l));
    Expr* cond = isTrue(nameOf(pv, l));
    Expr* adj = retype(advance(retype(nameOf(pv, l), pu8), num((u64)(delta < 0 ? -delta : delta), tintptr(), l), delta < 0, l), targetPtrTy);
    Expr* nul = mk(EK::Null, targetPtrTy, l);
    Stmt* s = mkS(SK::If, l);
    s->e = cond;
    s->then_ = exprStmt(adj);
    s->else_ = exprStmt(nul);
    s->ty = s->then_->ty = s->else_->ty = targetPtrTy;
    s->then_->tail = s->else_->tail = true;
    Expr* te = mk(EK::If, targetPtrTy, l);
    te->st = s;
    return seq(ss, te);
  }
  void cxxParseBaseList(CStruct* d) {
    do {
      u8 ba = d->isClass ? 2 : 0;
      bool isVirt = acceptKey(K_virtual);
      if (acceptKey(K_public))
        ba = 0;
      else if (acceptKey(K_protected))
        ba = 1;
      else if (acceptKey(K_private))
        ba = 2;
      if (acceptKey(K_virtual))
        isVirt = true;
      Loc bl = loc();
      Type* baseTy = nullptr;
      if (k() == T_IDENT && !key() && k(1) == T_ELLIPSIS) {
        Ent* pe = cxxLookupName(peek().s);
        if (pe && pe->k == Ent::Pack && pe->packElems) {
          at += 2;
          for (const CxxTmplArg& pa : *pe->packElems) {
            if (!pa.isType || !pa.ty || pa.ty->plain()->kind != Type::Struct)
              cError(bl, "expected a base class name");
            CStruct* base = (CStruct*)pa.ty->plain()->sd;
            if (base->tmpl && !complete(base->ty) && !base->instantiating)
              instantiateClassTmpl(base->tmpl, base->tmplArgs, bl, false);
            needComplete(base->ty, bl);
            if (base->isFinal)
              cError(bl, "cannot inherit from final class '%s'", S(base->name));
            CStruct::BaseSub bs;
            bs.base = base;
            bs.access = ba;
            bs.isVirtual = isVirt;
            d->cxxBases.push(bs);
            if (!d->cxxBase) {
              d->cxxBase = base;
              d->baseAccess = ba;
            }
          }
          if (!accept(T_COMMA))
            break;
          continue;
        }
      }
      if (acceptKey(K_decltype) || acceptKey(K___decltype)) {
        expect(T_LPAREN);
        unevalDepth++;
        Expr* te = expr();
        baseTy = te->ty->plain();
        unevalDepth--;
        expect(T_RPAREN);
      } else {
        u32 after = 0;
        Ent* be = cxxLookupTypeAt(0, &after);
        if (be && be->ty)
          baseTy = be->ty->plain();
        at += after;
      }
      if (!baseTy || baseTy->kind != Type::Struct)
        cError(bl, "expected a base class name");
      CStruct* base = (CStruct*)baseTy->sd;
      if (base->tmpl && !complete(base->ty) && !base->instantiating)
        instantiateClassTmpl(base->tmpl, base->tmplArgs, bl, false);
      needComplete(base->ty, bl);
      if (base->isFinal)
        cError(bl, "cannot inherit from final class '%s'", S(base->name));
      CStruct::BaseSub bs;
      bs.base = base;
      bs.access = ba;
      bs.isVirtual = isVirt;
      d->cxxBases.push(bs);
      if (!d->cxxBase) {
        d->cxxBase = base;
        d->baseAccess = ba;
      }
    } while (accept(T_COMMA));
  }
  static bool isInAnonNs(const CxxScope* sc) {
    for (; sc; sc = sc->parent)
      if (sc->isAnon)
        return true;
    return false;
  }
  CxxScope* getOrMakeNs(CxxScope* parent, Sym name, bool isAnon = false) {
    if (!isAnon)
      if (CxxScope* ex = parent->findSubNs(name))
        return ex;
    CxxScope* ns = A.make<CxxScope>();
    ns->name = name;
    ns->isAnon = isAnon;
    ns->parent = parent;
    parent->setSubNs(name, ns);
    return ns;
  }
  void cxxRecordScope(Sym s, Ent* e, bool isTag) {
    if (!cxx)
      return;
    if (fn && (!curClass || (curCxxFn && curClass == curCxxFn->owner)))
      return;
    CxxScope* sc = curClass ? curClass->scope : curNs;
    if (!sc)
      return;
    if (isTag)
      sc->setTag(s, e);
    else
      sc->setEnt(s, e);
  }
  Ent* cxxLookupInScope(CxxScope* sc, Sym s, bool isTag, Vec<CxxScope*>& visited) const {
    if (!sc)
      return nullptr;
    for (CxxScope* v : visited)
      if (v == sc)
        return nullptr;
    visited.push(sc);
    Ent* e = isTag ? sc->findTag(s) : sc->findEnt(s);
    if (e)
      return e;
    if (sc->isClass && sc->cls)
      for (const CStruct::BaseSub& bs : sc->cls->cxxBases)
        if (bs.base->scope)
          if (Ent* b = cxxLookupInScope(bs.base->scope, s, isTag, visited))
            return b;
    for (CxxScope* u : sc->usedNs)
      if (Ent* r = cxxLookupInScope(u, s, isTag, visited))
        return r;
    return nullptr;
  }
  Ent* cxxLookupInScope(CxxScope* sc, Sym s, bool isTag) const {
    if (!sc)
      return nullptr;
    if (Ent* e = isTag ? sc->findTag(s) : sc->findEnt(s))
      return e;
    if (!sc->usedNs.n && (!sc->isClass || !sc->cls || !sc->cls->cxxBases.n))
      return nullptr;
    Vec<CxxScope*> vis;
    return cxxLookupInScope(sc, s, isTag, vis);
  }
  CxxScope* cxxLookupScopeLocal(CxxScope* sc, Sym s) const {
    if (CxxScope* sub = sc->findSubNs(s))
      return sub;
    if (Ent* t = sc->findTag(s)) {
      if (t->ty && t->ty->kind == Type::Struct && ((CStruct*)t->ty->sd)->scope)
        return ((CStruct*)t->ty->sd)->scope;
      if (t->tag == K_enum && t->enumScope)
        return t->enumScope;
    }
    if (Ent* td = sc->findEnt(s)) {
      if (td->k == Ent::Typedef && td->ty && td->ty->kind == Type::Struct && ((CStruct*)td->ty->sd)->scope)
        return ((CStruct*)td->ty->sd)->scope;
      if (td->k == Ent::Typedef && td->enumScope)
        return td->enumScope;
    }
    return nullptr;
  }
  CxxScope* cxxLookupScopeIn(CxxScope* sc, Sym s, Vec<CxxScope*>& visited) const {
    if (!sc)
      return nullptr;
    for (CxxScope* v : visited)
      if (v == sc)
        return nullptr;
    visited.push(sc);
    if (CxxScope* r = cxxLookupScopeLocal(sc, s))
      return r;
    if (sc->isClass && sc->cls)
      for (const CStruct::BaseSub& bs : sc->cls->cxxBases)
        if (bs.base->scope)
          if (CxxScope* b = cxxLookupScopeIn(bs.base->scope, s, visited))
            return b;
    for (CxxScope* u : sc->usedNs)
      if (CxxScope* r = cxxLookupScopeIn(u, s, visited))
        return r;
    return nullptr;
  }
  CxxScope* cxxLookupScopeIn(CxxScope* sc, Sym s) const {
    if (!sc)
      return nullptr;
    if (CxxScope* r = cxxLookupScopeLocal(sc, s))
      return r;
    if (!sc->usedNs.n && (!sc->isClass || !sc->cls || !sc->cls->cxxBases.n))
      return nullptr;
    Vec<CxxScope*> vis;
    return cxxLookupScopeIn(sc, s, vis);
  }
  struct TokPos {
    u32 at;
    bool pendingGt;
    bool inTmplArg;
  };
  TokPos savePos() const { return {at, pendingGt, inTmplArg}; }
  void restorePos(TokPos p) {
    at = p.at;
    pendingGt = p.pendingGt;
    inTmplArg = p.inTmplArg;
  }
  struct SavedFnState {
    CParser& p;
    TokPos pos;
    Func* fn;
    CxxFunc* curCxxFn;
    CStruct* curClass;
    Var* thisVar;
    bool thisConst;
    CxxScope* curNs;
    bool jumps;
    u32 fnBaseDepth;
    u32 unevalDepth;
    Vec<Sw*> ctl;
    Vec<LabelRef> labels;
    Vec<Stmt*> hoisted;
    Vec<BitRef> bitRefs;
    Vec<VlaInfo> vlaTypes;
    bool restoreTokPos;
    SavedFnState(CParser& p_, bool resetPos = true, bool clearState = true)
        : p(p_),
          pos(p_.savePos()),
          fn(p_.fn),
          curCxxFn(p_.curCxxFn),
          curClass(p_.curClass),
          thisVar(p_.thisVar),
          thisConst(p_.thisConst),
          curNs(p_.curNs),
          jumps(p_.jumps),
          fnBaseDepth(p_.fnBaseDepth),
          unevalDepth(p_.unevalDepth),
          ctl(std::move(p_.ctl)),
          labels(std::move(p_.labels)),
          hoisted(std::move(p_.hoisted)),
          bitRefs(std::move(p_.bitRefs)),
          vlaTypes(std::move(p_.vlaTypes)),
          restoreTokPos(resetPos) {
      p.ctl.clear();
      p.labels.clear();
      p.hoisted.clear();
      p.bitRefs.clear();
      p.vlaTypes.clear();
      if (clearState) {
        p.fn = nullptr;
        p.curCxxFn = nullptr;
        p.curClass = nullptr;
        p.thisVar = nullptr;
        p.thisConst = false;
        p.jumps = false;
        p.unevalDepth = 0;
      }
      if (resetPos) {
        p.inTmplArg = false;
        p.pendingGt = false;
      }
    }
    ~SavedFnState() {
      p.fn = fn;
      p.curCxxFn = curCxxFn;
      p.curClass = curClass;
      p.thisVar = thisVar;
      p.thisConst = thisConst;
      p.curNs = curNs;
      p.jumps = jumps;
      p.fnBaseDepth = fnBaseDepth;
      p.unevalDepth = unevalDepth;
      p.ctl = std::move(ctl);
      p.labels = std::move(labels);
      p.hoisted = std::move(hoisted);
      p.bitRefs = std::move(bitRefs);
      p.vlaTypes = std::move(vlaTypes);
      if (restoreTokPos)
        p.restorePos(pos);
    }
  };
  bool atTemplateGt() const { return pendingGt || k() == T_GT || k() == T_SHR; }
  void consumeTemplateGt() {
    if (pendingGt) {
      pendingGt = false;
    } else if (k() == T_GT) {
      at++;
    } else if (k() == T_SHR) {
      at++;
      pendingGt = true;
    } else {
      cError(loc(), "expected '>' to close template argument list");
    }
  }
  u32 skipAngleBrackets(u32 i) const {
    if (i >= toks.n || toks[i].k != T_LT)
      return i;
    i++;
    u32 d = 1, paren = 0;
    while (i < toks.n && d > 0) {
      u16 tk = toks[i].k;
      if (tk == T_LPAREN || tk == T_LBRACK)
        paren++;
      else if ((tk == T_RPAREN || tk == T_RBRACK) && paren > 0)
        paren--;
      else if (paren == 0) {
        if (tk == T_LT)
          d++;
        else if (tk == T_GT)
          d--;
        else if (tk == T_SHR) {
          if (d >= 2)
            d -= 2;
          else
            d = 0;
        }
      }
      i++;
    }
    return i;
  }
  CxxScope* cxxLookupScope(Sym s) const {
    if (Ent* td = get(names, s))
      if (td->isTmplParam && td->k == Ent::Typedef && td->ty && td->ty->plain()->kind == Type::Struct &&
          ((CStruct*)td->ty->plain()->sd)->scope)
        return ((CStruct*)td->ty->plain()->sd)->scope;
    for (CxxScope* csc = curClass ? curClass->scope : nullptr; csc && csc->isClass; csc = csc->parent)
      if (CxxScope* r = cxxLookupScopeIn(csc, s))
        return r;
    for (u32 i = blockUsedNs.n; i-- > 0;)
      if (CxxScope* r = cxxLookupScopeIn(blockUsedNs[i].second, s))
        return r;
    for (CxxScope* sc = curNs; sc; sc = sc->parent)
      if (CxxScope* r = cxxLookupScopeIn(sc, s))
        return r;
    if (Ent* t = get(tags, s)) {
      if (t->ty && t->ty->kind == Type::Struct && ((CStruct*)t->ty->sd)->scope)
        return ((CStruct*)t->ty->sd)->scope;
      if (t->tag == K_enum && t->enumScope)
        return t->enumScope;
    }
    if (Ent* td = get(names, s)) {
      if (td->k == Ent::Typedef && td->ty && td->ty->kind == Type::Struct && ((CStruct*)td->ty->sd)->scope)
        return ((CStruct*)td->ty->sd)->scope;
      if (td->k == Ent::Typedef && td->enumScope)
        return td->enumScope;
    }
    return nullptr;
  }
  Ent* cxxLookupName(Sym s) const {
    if (!cxx)
      return get(names, s);
    Ent* loc = get(names, s);
    if (loc && (loc->isTmplParam || loc->k == Ent::Pack || loc->k == Ent::ValPack ||
                (fn && loc->depth >= fnBaseDepth) || (!fn && loc->k == Ent::Enum && loc->depth > 0)))
      return loc;
    for (CxxScope* csc = curClass ? curClass->scope : nullptr; csc && csc->isClass; csc = csc->parent)
      if (Ent* m = cxxLookupInScope(csc, s, false))
        return m;
    for (u32 i = blockUsedNs.n; i-- > 0;)
      if (Ent* r = cxxLookupInScope(blockUsedNs[i].second, s, false))
        return r;
    for (CxxScope* sc = curNs; sc; sc = sc->parent)
      if (Ent* r = cxxLookupInScope(sc, s, false))
        return r;
    return loc;
  }
  Ent* cxxLookupTag(Sym s) const {
    if (!cxx)
      return get(tags, s);
    Ent* loc = get(tags, s);
    if (loc && (loc->depth > 1 || loc->isTmplParam))
      return loc;
    for (CxxScope* csc = curClass ? curClass->scope : nullptr; csc && csc->isClass; csc = csc->parent)
      if (Ent* m = cxxLookupInScope(csc, s, true))
        return m;
    for (u32 i = blockUsedNs.n; i-- > 0;)
      if (Ent* r = cxxLookupInScope(blockUsedNs[i].second, s, true))
        return r;
    for (CxxScope* sc = curNs; sc; sc = sc->parent)
      if (Ent* r = cxxLookupInScope(sc, s, true))
        return r;
    return loc;
  }
  static CxxClassTmpl* entAsClassTmpl(Ent* e) {
    if (!e)
      return nullptr;
    if (e->k == Ent::ClassTmpl)
      return e->ctmpl;
    // C++ [temp.local]/1: injected-class-name of a class template acts as a template name before '<'
    if ((e->k == Ent::Typedef || e->k == Ent::Tag) && e->ty && e->ty->plain()->kind == Type::Struct)
      return ((CStruct*)e->ty->plain()->sd)->tmpl;
    if (e->k == Ent::Overload) {
      if (e->overloads && e->overloads->n && (*e->overloads)[0]->owner &&
          (*e->overloads)[0]->owner->name == (*e->overloads)[0]->name)
        return (*e->overloads)[0]->owner->tmpl;
      if (e->ftmpls && e->ftmpls->n && (*e->ftmpls)[0]->owner &&
          (*e->ftmpls)[0]->owner->name == (*e->ftmpls)[0]->name)
        return (*e->ftmpls)[0]->owner->tmpl;
    }
    return nullptr;
  }
  CxxClassTmpl* cxxLookupClassTmpl(CxxScope* sc, Sym s) const {
    Ent* e = sc ? cxxLookupInScope(sc, s, false) : cxxLookupName(s);
    return entAsClassTmpl(e);
  }
  // Peek a qualified scope prefix starting at offset n: [::] (ident [<args>] ::)*
  // Returns true if a scope prefix was found, setting outScope and next offset.
  bool peekScopePrefix(u32 n, CxxScope*& outScope, u32& nextOff) {
    if (!cxx)
      return false;
    TokPos saved = savePos();
    at += n;
    pendingGt = false;
    u32 baseAt = at;
    CxxScope* sc = nullptr;
    if (k() == C_DCOLON) {
      sc = globalNs;
      at++;
    } else if ((key() == K_decltype || key() == K___decltype) && k(1) == T_LPAREN) {
      u32 p = 1, scan = at + 2;
      while (scan < toks.n && p > 0) {
        if (toks[scan].k == T_LPAREN)
          p++;
        else if (toks[scan].k == T_RPAREN)
          p--;
        scan++;
      }
      if (scan < toks.n && toks[scan].k == C_DCOLON) {
        Spec dsp;
        specifiers(dsp);
        Type* dt = dsp.ty ? dsp.ty->plain() : nullptr;
        if (dt && dt->kind == Type::Struct && dt->sd) {
          needComplete(dt, loc());
          sc = ((CStruct*)dt->sd)->scope;
        } else if (dsp.enumScope) {
          sc = dsp.enumScope;
        }
        if (sc && k() == C_DCOLON) {
          at++;
        } else {
          restorePos(saved);
          return false;
        }
      }
    }
    for (;;) {
      u32 segStart = at;
      if (sc && key() == K_template)
        at++;
      if (k() != T_IDENT || key()) {
        at = segStart;
        break;
      }
      Sym seg = peek().s;
      if (k(1) == C_DCOLON) {
        CxxScope* next = sc ? cxxLookupScopeIn(sc, seg) : cxxLookupScope(seg);
        if (!next) {
          restorePos(saved);
          return false;
        }
        if (next->isClass && next->cls && next->cls->deferredBodyTok && !next->cls->instantiating)
          needComplete(next->cls->ty, toks[segStart].loc);
        else if (next->isClass && next->cls && next->cls->tmpl && next->cls->state != 2 && !next->cls->instantiating)
          instantiateClassTmpl(next->cls->tmpl, next->cls->tmplArgs, toks[segStart].loc, false);
        sc = next;
        at += 2;
        continue;
      }
      if (k(1) == T_LT) {
        Ent* te = sc ? cxxLookupInScope(sc, seg, false) : cxxLookupName(seg);
        CxxClassTmpl* ct = entAsClassTmpl(te);
        CxxAliasTmpl* at_ = (te && te->k == Ent::AliasTmpl) ? te->atmpl : nullptr;
        if (!ct && !at_) {
          Ent* tt = sc ? cxxLookupInScope(sc, seg, true) : cxxLookupTag(seg);
          ct = entAsClassTmpl(tt);
        }
        if (!ct && !at_) {
          at = segStart;
          break;
        }
        u32 afterAng = skipAngleBrackets(at + 1);
        if (afterAng >= toks.n || toks[afterAng].k != C_DCOLON) {
          at = segStart;
          break;
        }
        Loc tl = loc();
        at++;  // at '<'
        Vec<CxxTmplArg> targs;
        parseTemplateArgs(targs, ct ? &ct->params : &at_->params);
        if (pendingGt || k() != C_DCOLON) {
          at = segStart;
          pendingGt = false;
          break;
        }
        if (ct) {
          CStruct* inst = instantiateClassTmpl(ct, targs, tl);
          sc = inst->scope;
        } else {
          Ent* inst = instantiateAliasTmpl(at_, targs, tl);
          if (!inst || !inst->ty || inst->ty->plain()->kind != Type::Struct) {
            restorePos(saved);
            return false;
          }
          sc = ((CStruct*)inst->ty->plain()->sd)->scope;
        }
        at++;  // consume '::'
        continue;
      }
      at = segStart;
      break;
    }
    u32 consumed = at - baseAt;
    restorePos(saved);
    if (!sc)
      return false;
    if (sc->isClass && sc->cls && sc->cls->state != 2 && sc->cls->tmpl && sc->cls->tmpl->hasBody &&
        !sc->cls->instantiating) {
      Vec<CxxTmplArg> ta;
      for (const CxxTmplArg& a : sc->cls->tmplArgs)
        ta.push(a);
      instantiateClassTmpl(sc->cls->tmpl, ta, sc->cls->loc);
    }
    outScope = sc;
    nextOff = n + consumed;
    return true;
  }
  Ent* cxxLookupTypeAt(u32 n, u32* afterOff = nullptr, bool* outSplitGt = nullptr) {
    if (!cxx)
      return nullptr;
    CxxScope* sc = nullptr;
    u32 i = n;
    if (key(i) == K_typename)
      i++;
    if (peekScopePrefix(i, sc, i)) {
      if (key(i) == K_template)
        i++;
      if (k(i) != T_IDENT || key(i))
        return nullptr;
      Sym s = peek(i).s;
      Ent* e = cxxLookupInScope(sc, s, false);
      if (e && e->k == Ent::AliasTmpl && k(i + 1) == T_LT) {
        TokPos saved = savePos();
        at += i + 1;
        pendingGt = false;
        u32 startAt = at;
        Vec<CxxTmplArg> targs;
        parseTemplateArgs(targs, &e->atmpl->params);
        Ent* inst = instantiateAliasTmpl(e->atmpl, targs, toks[startAt - 1].loc);
        u32 consumed = at - startAt;
        bool split = pendingGt;
        restorePos(saved);
        if (afterOff)
          *afterOff = i + 1 + consumed;
        if (outSplitGt)
          *outSplitGt = split;
        return inst;
      }
      if (CxxClassTmpl* ct = (k(i + 1) == T_LT ? entAsClassTmpl(e) : nullptr)) {
        TokPos saved = savePos();
        at += i + 1;
        pendingGt = false;
        u32 startAt = at;
        Vec<CxxTmplArg> targs;
        parseTemplateArgs(targs, &ct->params);
        bool fwdOnly = pendingGt || k() == T_COMMA || k() == T_GT || k() == T_SHR ||
                       k() == T_STAR || k() == T_AMP || k() == T_ANDAND ||
                       (curClass && curClass->instantiating && (k() == T_SEMI || (k() == T_IDENT && !key())));
        CStruct* inst = instantiateClassTmpl(ct, targs, toks[startAt - 1].loc, fwdOnly);
        u32 consumed = at - startAt;
        bool split = pendingGt;
        restorePos(saved);
        if (afterOff)
          *afterOff = i + 1 + consumed;
        if (outSplitGt)
          *outSplitGt = split;
        return inst->selfEnt;
      }
      if (e && e->k == Ent::Typedef) {
        if (afterOff)
          *afterOff = i + 1;
        return e;
      }
      if (e && e->k == Ent::ClassTmpl && k(i + 1) == T_IDENT && !key(i + 1)) {
        if (afterOff)
          *afterOff = i + 1;
        return e;
      }
      Ent* t = cxxLookupInScope(sc, s, true);
      if (t) {
        if (afterOff)
          *afterOff = i + 1;
        return t;
      }
      return nullptr;
    }
    if (k(i) != T_IDENT || key(i))
      return nullptr;
    Sym s = peek(i).s;
    if (fn && fnBaseDepth && !inTmplArg && k(i + 1) != T_LT) {
      CStruct* fnCls = curCxxFn ? (curCxxFn->owner ? curCxxFn->owner : curCxxFn->friendClass) : nullptr;
      CxxScope* fnNs = curCxxFn ? curCxxFn->scope : nullptr;
      while (fnNs && fnNs->isClass)
        fnNs = fnNs->parent;
      if (curClass == fnCls && (!fnNs || curNs == fnNs)) {
        if (Ent* lv = get(names, s); lv && lv->depth >= fnBaseDepth &&
                                     (lv->k == Ent::Var_ || lv->k == Ent::Enum || lv->k == Ent::Func_ || lv->k == Ent::Overload))
          return nullptr;
      }
      if (Ent* lt = get(tags, s))
        if (lt->depth > 1) {
          if (afterOff)
            *afterOff = i + 1;
          return lt;
        }
    }
    if (curClass && k(i + 1) != T_LT) {
      for (CxxScope* sc2 = curClass->scope; sc2 && sc2->isClass; sc2 = sc2->parent) {
        if (sc2->cls && sc2->cls->name == s && sc2->cls->selfEnt) {
          if (afterOff)
            *afterOff = i + 1;
          return sc2->cls->selfEnt;
        }
        if (Ent* de = sc2->findEnt(s)) {
          if (de->k == Ent::Typedef) {
            if (afterOff)
              *afterOff = i + 1;
            return de;
          }
          break;
        }
        if (Ent* ct = cxxLookupInScope(sc2, s, true)) {
          if (afterOff)
            *afterOff = i + 1;
          return ct;
        }
        if (Ent* ce = cxxLookupInScope(sc2, s, false)) {
          if (ce->k == Ent::Typedef) {
            if (afterOff)
              *afterOff = i + 1;
            return ce;
          }
          break;
        }
      }
    }
    if (k(i + 1) != T_LT) {
      for (CxxScope* sc2 = curNs; sc2 && sc2 != globalNs; sc2 = sc2->parent) {
        if (Ent* ct = cxxLookupInScope(sc2, s, true)) {
          if (afterOff)
            *afterOff = i + 1;
          return ct;
        }
        if (Ent* ce = cxxLookupInScope(sc2, s, false)) {
          if (ce->k == Ent::Typedef) {
            if (afterOff)
              *afterOff = i + 1;
            return ce;
          }
          break;
        }
      }
    }
    Ent* e = cxxLookupName(s);
    if (e) {
      if (e->k == Ent::AliasTmpl && k(i + 1) == T_LT) {
        TokPos saved = savePos();
        at += i + 1;
        pendingGt = false;
        u32 startAt = at;
        Vec<CxxTmplArg> targs;
        parseTemplateArgs(targs, &e->atmpl->params);
        Ent* inst = instantiateAliasTmpl(e->atmpl, targs, toks[startAt - 1].loc);
        u32 consumed = at - startAt;
        bool split = pendingGt;
        restorePos(saved);
        if (afterOff)
          *afterOff = i + 1 + consumed;
        if (outSplitGt)
          *outSplitGt = split;
        return inst;
      }
      if (CxxClassTmpl* ct = (k(i + 1) == T_LT ? entAsClassTmpl(e) : nullptr)) {
        TokPos saved = savePos();
        at += i + 1;
        pendingGt = false;
        u32 startAt = at;
        Vec<CxxTmplArg> targs;
        parseTemplateArgs(targs, &ct->params);
        bool fwdOnly = pendingGt || k() == T_COMMA || k() == T_GT || k() == T_SHR ||
                       k() == T_STAR || k() == T_AMP || k() == T_ANDAND ||
                       (curClass && curClass->instantiating && (k() == T_SEMI || (k() == T_IDENT && !key())));
        CStruct* inst = instantiateClassTmpl(ct, targs, toks[startAt - 1].loc, fwdOnly);
        u32 consumed = at - startAt;
        bool split = pendingGt;
        restorePos(saved);
        if (afterOff)
          *afterOff = i + 1 + consumed;
        if (outSplitGt)
          *outSplitGt = split;
        return inst->selfEnt;
      }
      if (e->k == Ent::Typedef) {
        if (afterOff)
          *afterOff = i + 1;
        return e;
      }
      if (e->k == Ent::ClassTmpl && k(i + 1) == T_IDENT && !key(i + 1) &&
          (k(i + 2) == T_ASSIGN || k(i + 2) == T_LBRACE || k(i + 2) == T_LPAREN)) {
        if (afterOff)
          *afterOff = i + 1;
        return e;
      }
      if (e->k != Ent::ClassTmpl)
        return nullptr;  // value name shadows tag name
    }
    Ent* t = cxxLookupTag(s);
    if (t) {
      if (afterOff)
        *afterOff = i + 1;
      return t;
    }
    return nullptr;
  }

  // --- types ---
  static bool isFnType(Type* t) { return t->kind == Type::Void && t->elem; }
  Type* fnTypeOf(Type* f) {
    for (auto& p : fnTypes)
      if (p.first == f)
        return p.second;
    Type* t = types.A.make<Type>();
    t->elem = f;
    fnTypes.push(makePair(f, t));
    return t;
  }
  Type* fnWithRetRef(Type* base, u8 flags) {
    if (!flags)
      return base;
    for (const auto& e : fnRetRefs)
      if (e.base == base && e.flags == flags)
        return e.fn;
    Type* t = types.A.make<Type>();
    t->kind = base->kind;
    t->elem = base->elem;
    for (Type* p : base->params)
      t->params.push(p);
    fnRetRefs.push(FnRetRefEntry{base, t, flags});
    return t;
  }
  u8 getFnRetRef(Type* f) const {
    for (const auto& e : fnRetRefs)
      if (e.fn == f)
        return e.flags;
    return 0;
  }
  // a pointer to a function is the core language's function value
  static Type* ptrTo(Type* t) { return isFnType(t) ? t->elem : types.ptr(t); }
  static bool isPtr(Type* t) { return t->kind == Type::Ptr || t->kind == Type::Fn; }
  static bool isInt(Type* t) { return t->kind == Type::Int || t->kind == Type::Bool; }
  static bool isScalar(Type* t) { return isInt(t) || t->isFloat() || isPtr(t); }
  bool variadic(Type* f) const { return f->params.n && f->params.back() == tdots; }
  bool noproto(Type* f) const { return f->params.n && f->params.back() == tnoproto; }
  bool complete(Type* t) {
    if (t->kind == Type::Array)
      return (t->len || isVla(t)) && complete(t->elem);
    return t->kind == Type::Struct ? t->sd->state == 2 : t->kind != Type::Void;
  }
  const char* tn(Type* t) { return typeName(t); }
  void needComplete(Type* t, const Loc& l) {
    if (cxx && t->plain()->kind == Type::Struct && t->plain()->sd->state != 2) {
      CStruct* cs = (CStruct*)t->plain()->sd;
      if (cs->deferredBodyTok && !cs->instantiating) {
        TokPos sv = savePos();
        CStruct* savedCls = curClass;
        CxxScope* savedNs = curNs;
        CxxFunc* savedFn = curCxxFn;
        Func* savedF = fn;
        curCxxFn = nullptr;
        fn = nullptr;
        curClass = cs->deferredOwner;
        curNs = cs->deferredNs;
        u32 mark = enter();
        Vec<CStruct*> owners;
        for (CStruct* ow = cs->deferredOwner; ow; ow = ow->deferredOwner)
          owners.push(ow);
        for (i32 oi = (i32)owners.n - 1; oi >= 0; oi--)
          for (const auto& b : owners[(u32)oi]->tmplBindings)
            cxxBindTmplArg(b.first, b.second, owners[(u32)oi]->loc);
        at = cs->deferredBodyTok;
        pendingGt = false;
        inTmplArg = false;
        cs->deferredBodyTok = 0;
        cs->instantiating = true;
        if (accept(T_COLON))
          cxxParseBaseList(cs);
        cxxClassBody(cs, cs->deferredPacked);
        cs->instantiating = false;
        leave(mark);
        fn = savedF;
        curCxxFn = savedFn;
        curClass = savedCls;
        curNs = savedNs;
        restorePos(sv);
      } else if (cs->tmpl && (cs->tmpl->hasBody || cs->tmpl->specs.n) && !cs->instantiating) {
        Vec<CxxTmplArg> ta;
        for (const CxxTmplArg& a : cs->tmplArgs)
          ta.push(a);
        instantiateClassTmpl(cs->tmpl, ta, l);
      }
    }
    if (!complete(t))
      cError(l, "the type %s is incomplete here", isFnType(t) ? "of a function" : tn(t));
  }
  u32 unevalDepth = 0;
  void noLongDouble(Type* t, const Loc& l) {
    if (!unevalDepth && !cxx && t->plain() == tldouble)
      cError(l, "long double is not supported yet");
  }

  bool isType(u32 n = 0) {
    switch (key(n)) {
    case K_NONE: break;
    case K_auto:
    case K_char:
    case K_const:
    case K_double:
    case K_enum:
    case K_extern:
    case K_float:
    case K_inline:
    case K_int:
    case K_long:
    case K_register:
    case K_restrict:
    case K_short:
    case K_signed:
    case K_static:
    case K_struct:
    case K_typedef:
    case K_union:
    case K_unsigned:
    case K_void:
    case K_volatile:
    case K__Alignas:
    case K__Bool:
    case K__Noreturn:
    case K__Thread_local:
    case K__Atomic:
    case K__Complex:
    case K___attribute__:
    case K___extension__:
    case K___typeof__:
    case K___builtin_va_list:
    case K__Float16:
    case K_bool:
    case K_class:
    case K_virtual:
    case K_explicit:
    case K_mutable:
    case K_friend:
    case K_typename:
    case K_constexpr:
    case K_consteval:
    case K_constinit:
    case K_decltype:
    case K___decltype:
    case K_alignas:
    case K_thread_local:
    case K_char8_t:
    case K_char16_t:
    case K_char32_t:
    case K_wchar_t: return true;
    default: return false;
    }
    if (cxx) {
      if (cxxLookupTypeAt(n) != nullptr)
        return true;
      if (k(n) == T_IDENT && !key(n)) {
        Ent* e = cxxLookupName(peek(n).s);
        if (e && e->k == Ent::Pack)
          return true;
      }
      if (abbrevAutoArgs && abbrevAutoIdx < abbrevAutoArgs->n) {
        CxxScope* csc = nullptr;
        u32 noff = 0;
        u32 off = n;
        if (peekScopePrefix(off, csc, noff))
          off += noff;
        if (k(off) == T_IDENT && !key(off)) {
          Ent* ce = csc ? cxxLookupInScope(csc, peek(off).s, false) : cxxLookupName(peek(off).s);
          if (ce && ce->k == Ent::VarTmpl && ce->vtmpl && ce->vtmpl->typeTok == 0) {
            u32 after = at + off + 1;
            if (after < toks.n && toks[after].k == T_LT)
              after = skipAngleBrackets(after);
            if (after < toks.n && toks[after].k == T_IDENT && toks[after].s < kw.n && kw[toks[after].s] == K_auto)
              return true;
          }
        }
      }
      return false;
    }
    if (k(n) != T_IDENT)
      return false;
    Ent* e = get(names, peek(n).s);
    return e && e->k == Ent::Typedef;
  }

  // attributes that only advise are skipped; layout/linkage ones are parsed
  // or rejected when unsupported
  void attributes(Spec* sp = nullptr) {
    while (key() == K___attribute__ || (cxx && k() == T_LBRACK && k(1) == T_LBRACK)) {
      if (cxx && k() == T_LBRACK && k(1) == T_LBRACK) {
        at += 2;
        u32 d = 2;
        while (d && k() != T_EOF) {
          if (k() == T_LBRACK)
            d++;
          else if (k() == T_RBRACK)
            d--;
          else if (sp && k() == T_IDENT && std::string_view(S(toks[at].s)) == "noinline")
            sp->noinline = true;
          at++;
        }
        continue;
      }
      at++;
      if (!accept(T_LPAREN))
        continue;
      if (!accept(T_LPAREN)) {
        // malformed single paren: skip to matching ')'
        u32 d = 1;
        while (d && k() != T_EOF) {
          d += k() == T_LPAREN;
          d -= k() == T_RPAREN;
          at++;
        }
        continue;
      }
      while (k() != T_RPAREN && k() != T_EOF) {
        if (accept(T_COMMA))
          continue;
        if (k() != T_IDENT) {
          if (k() == T_LPAREN)
            skipParens();
          else
            at++;
          continue;
        }
        Loc al = loc();
        std::string_view s = S(toks[at++].s);
        if (s.size() > 4 && s.substr(0, 2) == "__" && s.substr(s.size() - 2) == "__")
          s = s.substr(2, s.size() - 4);
        if (s == "constructor") {
          if (k() == T_LPAREN)
            skipParens();
          if (sp)
            sp->ctor = true;
        } else if (s == "destructor") {
          if (k() == T_LPAREN)
            skipParens();
          if (sp)
            sp->dtor = true;
        } else if (s == "always_inline") {
          if (sp)
            sp->alwaysInline = true;
        } else if (s == "noinline") {
          if (sp)
            sp->noinline = true;
        } else if (s == "const") {
          if (sp)
            sp->isConst = true;
        } else if (s == "pure") {
          if (sp)
            sp->isPure = true;
        } else if (s == "packed") {
          if (sp)
            sp->packed = true;
        } else if (s == "aligned") {
          u32 n = 16;  // default max fundamental alignment
          if (accept(T_LPAREN)) {
            i64 v = constInt("an alignment");
            expect(T_RPAREN);
            if (v <= 0 || (v & (v - 1)) || v > (1ll << 28))
              cError(al, "not a valid alignment");
            n = (u32)v;
          }
          if (sp && n > sp->align)
            sp->align = n;
        } else if (s == "section") {
          if (accept(T_LPAREN)) {
            if (k() != T_STR)
              cError(loc(), "expected a section name string");
            Sym sec = string()->sym;
            expect(T_RPAREN);
            if (sp)
              sp->section = sec;
          }
        } else {
          for (const char* bad : {"weak", "alias", "vector_size", "mode", "cleanup", "ms_abi", "regparm", "fastcall", "stdcall"})
            if (s == bad)
              cError(al, "the attribute '%s' is not supported yet", bad);
          if (k() == T_LPAREN)
            skipParens();
        }
      }
      accept(T_RPAREN);
      accept(T_RPAREN);
    }
  }

  void specifiers(Spec& sp) {
    u32 nlong = 0, nshort = 0, nchar = 0, nint = 0, sign = 0, uns = 0, flt = 0, dbl = 0, boolean = 0, vd = 0;
    bool vol = false, atom = false, cplx = false, outerConst = false, refConst = false;
    Type* ty = nullptr;
    Loc l = loc();
    for (;; at++) {
      if (pendingGt)
        break;
      attributes(&sp);
      switch (key()) {
      case K_auto:
        if (cxx) {
          if (abbrevAutoArgs && abbrevAutoIdx < abbrevAutoArgs->n) {
            const CxxTmplArg& aa = (*abbrevAutoArgs)[abbrevAutoIdx++];
            ty = aa.ty;
            sp.rank = aa.rank;
            sp.ptrConst = aa.ptrConst;
            continue;
          }
          sp.isAuto = true;
          ty = types.tvoid;
          continue;
        }
        // fall through
      case K_typedef:
      case K_extern:
      case K_static:
      case K_register:
        if (sp.store)
          cError(loc(), "more than one storage class");
        sp.store = key();
        continue;
      case K_inline: sp.inl = true; continue;
      case K_constexpr:
      case K_consteval:
        sp.isConstexpr = true;
        sp.inl = true;
        continue;
      case K_constinit: continue;
      case K_const: outerConst = true; continue;
      case K_volatile: vol = true; continue;
      case K_virtual: sp.isVirtual = true; continue;
      case K_explicit:
        sp.isExplicit = true;
        if (cxx && k(1) == T_LPAREN) {
          at++;
          at++;  // consume '('
          i64 ev = 1;
          Expr* ee = expr();
          evalInt(ee, ev);
          sp.isExplicit = ev != 0;
          if (k() != T_RPAREN)
            expect(T_RPAREN);
        }
        continue;
      case K_mutable: sp.isMutable = true; continue;
      case K_friend: sp.isFriend = true; continue;
      case K_typename: continue;
      case K_restrict:
      case K__Noreturn:
      case K___extension__: continue;
      case K_long: nlong++; continue;
      case K_short: nshort++; continue;
      case K_char: nchar++; continue;
      case K_int: nint++; continue;
      case K_signed: sign++; continue;
      case K_unsigned: uns++; continue;
      case K_float: flt++; continue;
      case K_double: dbl++; continue;
      case K__Bool:
      case K_bool: boolean++; continue;
      case K_void: vd++; continue;
      case K___builtin_va_list: ty = tvalist; continue;
      case K__Float16: ty = types.tf16; continue;
      case K_char8_t:
        ty = types.tu8;
        sp.rank = 4;
        continue;
      case K_char16_t:
        ty = types.tu16;
        sp.rank = 4;
        continue;
      case K_char32_t:
        ty = types.tu32;
        sp.rank = 4;
        continue;
      case K_wchar_t:
        ty = T.pe ? types.tu16 : types.ti32;
        sp.rank = 5;
        continue;
      case K__Alignas:
      case K_alignas: {
        Loc al = loc();
        at++;
        expect(T_LPAREN);
        i64 n = isType() ? (i64)typeName_()->align() : constInt("an alignment");
        if (n < 0 || (n & (n - 1)) || n > 4096)
          cError(al, "not an alignment");
        if (k() != T_RPAREN)
          expect(T_RPAREN);
        if ((u32)n > sp.align)
          sp.align = (u32)n;
        continue;
      }
      case K__Atomic:
        if (k(1) == T_LPAREN) {
          at += 2;
          ty = typeName_();
          expect(T_RPAREN);
          at--;
        }
        atom = true;
        continue;
      case K__Thread_local:
      case K_thread_local: {
        if (sp.tls)
          cError(loc(), "duplicate '_Thread_local'");
        std::string_view tn_ = T.name;
        bool hasTls = !T.pe && !T.macho && (tn_ == "x86-64" || tn_ == "arm64" || tn_ == "rv64");
        if (!hasTls)
          cError(loc(), "'_Thread_local' is not supported on target '%s'", T.name);
        sp.tls = true;
        continue;
      }
      case K__Complex: cplx = true; continue;
      case K_struct:
      case K_class:
      case K_union:
        ty = structType();
        at--;
        continue;
      case K_enum:
        ty = enumType();
        at--;
        continue;
      case K___typeof__:
      case K_decltype:
      case K___decltype: {
        bool isDecltype = key() == K_decltype || key() == K___decltype;
        at++;
        expect(T_LPAREN);
        if (isDecltype && acceptKey(K_auto)) {
          sp.isAuto = true;
          ty = types.tvoid;
        } else if (!isDecltype && isType()) {
          ty = typeName_(&sp.rank);
        } else {
          bool isBareId = k() == T_IDENT && k(1) == T_RPAREN;
          unevalDepth++;
          Expr* te = expr();
          ty = te->ty;
          sp.rank = te->cRank;
          if (isDecltype) {
            if (te->cPtrConst)
              sp.ptrConst = true;
            if (te->cXval && te->k != EK::Block) {
              sp.isRef = true;
              sp.isRvalRef = true;
              if (te->cConst)
                refConst = true;
            } else if (te->k == EK::Deref || (!isBareId && isLval(te) && te->k != EK::Field)) {
              sp.isRef = true;
              if (te->cConst)
                refConst = true;
            } else if (te->cConst) {
              sp.cnst = true;
            }
          }
          unevalDepth--;
        }
        if (k() != T_RPAREN)
          expect(T_RPAREN);
        continue;
      }
      default: break;
      }
      if (!ty && !(nlong | nshort | nchar | nint | sign | uns | flt | dbl | boolean | vd)) {
        if (cxx && k() == T_IDENT && std::string_view(S(peek().s)) == "__underlying_type" && k(1) == T_LPAREN) {
          at += 2;
          u8 urk = 0;
          ty = typeName_(&urk);
          sp.rank = urk;
          expect(T_RPAREN);
          at--;
          continue;
        }
        if (cxx && abbrevAutoArgs && abbrevAutoIdx < abbrevAutoArgs->n) {
          TokPos sv = savePos();
          CxxScope* csc = nullptr;
          u32 noff = 0;
          if (peekScopePrefix(0, csc, noff))
            at += noff;
          if (k() == T_IDENT && !key()) {
            Ent* ce = csc ? cxxLookupInScope(csc, peek().s, false) : cxxLookupName(peek().s);
            if (ce && ce->k == Ent::VarTmpl && ce->vtmpl && ce->vtmpl->typeTok == 0) {
              at++;
              if (k() == T_LT)
                at = skipAngleBrackets(at);
              if (key() == K_auto) {
                const CxxTmplArg& aa = (*abbrevAutoArgs)[abbrevAutoIdx++];
                ty = aa.ty;
                sp.rank = aa.rank;
                sp.ptrConst = aa.ptrConst;
                continue;
              }
            }
          }
          restorePos(sv);
        }
        if (cxx) {
          u32 after = 0;
          bool splitGt = false;
          if (Ent* e = cxxLookupTypeAt(0, &after, &splitGt)) {
            if (e->k == Ent::ClassTmpl) {
              sp.isAuto = true;
              sp.ctadTmpl = e->ctmpl;
              ty = types.tvoid;
              at += after - 1;
              continue;
            }
            ty = e->ty;
            if (e->enumScope)
              sp.enumScope = e->enumScope;
            if (e->k == Ent::Typedef) {
              sp.ptrConst |= e->ptrConst;
              sp.rank = e->rank;
              if (e->isRef) {
                sp.isRef = true;
                sp.isRvalRef = e->isRvalRef;
                refConst = e->cnst;
              } else {
                sp.cnst |= e->cnst;
              }
            }
            at += after - 1;
            if (splitGt)
              pendingGt = true;
            continue;
          }
        } else if (k() == T_IDENT && !key()) {
          Ent* e = get(names, peek().s);
          if (e && e->k == Ent::Typedef) {
            ty = e->ty;
            sp.cnst |= e->cnst;
            sp.rank = e->rank;
            continue;
          }
        }
      }
      break;
    }
    if (sp.tls && sp.store && sp.store != K_static && sp.store != K_extern)
      cError(l, "'_Thread_local' can only be combined with 'static' or 'extern'");
    u32 basic = nlong + nshort + nchar + nint + sign + uns + flt + dbl + boolean + vd;
    if (cplx && !ty && !basic)
      dbl = 1, basic = 1;
    if (ty ? basic : !basic)
      cError(l, ty ? "conflicting types" : "expected a type, found '%s'", at < toks.n ? S(peek().s) : "end of file");
    if (!ty) {
      bool ok = sign + uns <= 1 && nint <= 1 && nlong <= 2 && nshort + nchar + flt + dbl + boolean + vd <= 1;
      if (flt || boolean || vd)
        ok &= basic == 1;
      if (dbl)
        ok &= basic == 1 + nlong && nlong <= 1;
      if (nchar)
        ok &= basic == 1 + sign + uns;
      if (nshort)
        ok &= !nlong;
      if (!ok)
        cError(l, "not a combination of type specifiers");
      ty = vd           ? types.tvoid
           : boolean    ? types.tbool
           : flt        ? types.tf32
           : dbl        ? (nlong ? tldouble : types.tf64)
           : nchar      ? (uns ? types.tu8 : sign ? types.ti8
                                                  : tchar)
           : nshort     ? (uns ? types.tu16 : types.ti16)
           : nlong == 2 ? (uns ? types.tu64 : types.ti64)
           : nlong      ? (uns ? tulong : tlong)
                        : (uns ? types.tu32 : types.ti32);
      if (nlong == 1 && !dbl)
        sp.rank = 1;
      else if (nlong == 2)
        sp.rank = 2;
      else if (nchar && !sign && !uns)
        sp.rank = 3;
    }
    if (cplx)
      ty = complexType(ty, l);
    if (sp.isRef)
      sp.cnst = refConst;
    else if (outerConst)
      sp.cnst = true;
    sp.ty = atom ? atomicType(ty, l) : (vol && !sp.isRef) ? types.volat(ty)
                                                          : ty;
    if (cxx && isFnType(sp.ty) && !sp.isRef)
      sp.cnst = false;
  }

  Type* enumType() {
    at++;
    attributes();
    bool scoped = cxx && (acceptKey(K_class) || acceptKey(K_struct));
    Loc l = loc();
    Sym tag = k() == T_IDENT && !key() ? toks[at++].s : 0;
    Type* under = nullptr;
    if (cxx && accept(T_COLON))
      under = typeName_();
    if (!accept(T_LBRACE)) {
      Ent* e = tag ? (cxx ? cxxLookupTag(tag) : get(tags, tag)) : nullptr;
      if (!e && cxx && tag && under) {
        e = bind(tag, Ent::Tag, under, l);
        e->tag = K_enum;
        CxxScope* esc = A.make<CxxScope>();
        esc->name = tag;
        esc->isScopedEnum = scoped;
        esc->parent = curClass ? curClass->scope : curNs;
        e->enumScope = esc;
        cxxRecordScope(tag, e, true);
        return under;
      }
      if (!e || e->tag != K_enum)
        cError(l, "unknown enum '%s'", S(tag));
      return e->ty;
    }
    CxxScope* esc = nullptr;
    if (cxx && tag) {
      Ent* prev = curClass ? curClass->scope->findTag(tag) : (fn ? get(tags, tag) : curNs->findTag(tag));
      if (prev && prev->tag == K_enum && prev->enumScope)
        esc = prev->enumScope;
      else {
        esc = A.make<CxxScope>();
        esc->name = tag;
        esc->isScopedEnum = scoped;
        esc->parent = curClass ? curClass->scope : curNs;
      }
    }
    // 6.7.2.2: the constants are int, the type is one that holds them
    i64 v = 0;
    bool neg = false;
    Vec<Ent*> es;
    u32 scopedMark = scoped ? enter() : 0;
    while (k() != T_RBRACE) {
      Loc nl = loc();
      Sym s = ident("an enumeration constant");
      attributes();
      if (accept(T_ASSIGN))
        v = constInt("an enumeration constant's value");
      if (!under && (v < INT32_MIN || v > (i64)UINT32_MAX))
        cError(nl, "the value of '%s' does not fit an int", S(s));
      neg |= v < 0;
      Type* ety = under ? under : (v > INT32_MAX ? types.tu32 : types.ti32);
      Ent* e = nullptr;
      if (scoped) {
        e = A.make<Ent>();
        e->k = Ent::Enum;
        e->ty = ety;
        e->val = v++;
        e->enumScope = esc;
        e->depth = depth;
        e->loc = nl;
        if (esc)
          esc->setEnt(s, e);
        if (names.n <= s)
          names.resize(s + 1);
        undo.push(Undo{s, false, names[s]});
        names[s] = e;
      } else {
        if (cxx && !fn && (curClass || curNs != globalNs)) {
          e = A.make<Ent>();
          e->k = Ent::Enum;
          e->ty = ety;
          e->val = v++;
          e->enumScope = esc;
          e->depth = depth;
          e->loc = nl;
          cxxRecordScope(s, e, false);
        } else {
          e = bind(s, Ent::Enum, ety, nl);
          e->val = v++;
          e->enumScope = esc;
          cxxRecordScope(s, e, false);
        }
        if (esc)
          esc->setEnt(s, e);
      }
      es.push(e);
      if (!accept(T_COMMA))
        break;
    }
    if (scoped)
      leave(scopedMark);
    expect(T_RBRACE);
    attributes();
    Type* t = under ? under : (neg ? types.ti32 : types.tu32);
    if (cxx)
      for (Ent* ee : es)
        ee->ty = t;
    if (tag) {
      Ent* e = nullptr;
      if (cxx && !fn && (curClass || curNs != globalNs)) {
        e = A.make<Ent>();
        e->k = Ent::Tag;
        e->ty = t;
        e->tag = K_enum;
        e->enumScope = esc;
        e->depth = depth;
        e->loc = l;
        cxxRecordScope(tag, e, true);
      } else {
        e = bind(tag, Ent::Tag, t, l);
        e->tag = K_enum;
        e->enumScope = esc;
        cxxRecordScope(tag, e, true);
      }
    }
    return t;
  }

  Type* structType() {
    Depth _d(*this, loc());
    u8 what = key();
    at++;
    Spec ssp;
    for (;;) {
      attributes(&ssp);
      if (cxx && (key() == K_alignas || key() == K__Alignas)) {
        Loc al = loc();
        at++;
        expect(T_LPAREN);
        i64 n = isType() ? (i64)typeName_()->align() : constInt("an alignment");
        if (n < 0 || (n & (n - 1)) || n > 4096)
          cError(al, "not an alignment");
        expect(T_RPAREN);
        if ((u32)n > ssp.align)
          ssp.align = (u32)n;
        continue;
      }
      break;
    }
    Loc l = loc();
    if (cxx) {
      CxxScope* qsc = nullptr;
      u32 nextOff = 0;
      if (peekScopePrefix(0, qsc, nextOff)) {
        at += nextOff;
        Sym qtag = ident("a tag name");
        bool qFinal = false;
        if (isCtxKey("final")) {
          qFinal = true;
          at++;
        }
        bool qdef = k() == T_LBRACE || k() == T_COLON;
        Type* qt = nullptr;
        if (Ent* te = cxxLookupInScope(qsc, qtag, true)) {
          qt = te->ty;
        } else if (!qdef) {
          if (Ent* ee = cxxLookupInScope(qsc, qtag, false); ee && ee->k == Ent::Typedef)
            return ee->ty;
        }
        if (!qt) {
          CStruct* fwd = A.make<CStruct>();
          fwd->name = qtag;
          fwd->isUnion = what == K_union;
          fwd->isClass = what == K_class;
          fwd->ty = types.A.make<Type>();
          fwd->ty->kind = Type::Struct;
          fwd->ty->sd = fwd;
          CxxScope* csc = A.make<CxxScope>();
          csc->name = qtag;
          csc->parent = qsc;
          csc->isClass = true;
          csc->cls = fwd;
          fwd->scope = csc;
          Ent* te = A.make<Ent>();
          te->k = Ent::Tag;
          te->tag = what;
          te->ty = fwd->ty;
          te->loc = l;
          qsc->setTag(qtag, te);
          fwd->selfEnt = te;
          qt = fwd->ty;
        }
        if (qdef) {
          if (qt->sd->state)
            cError(l, "redefinition of '%s'", S(qtag));
          CStruct* savedCls = curClass;
          CxxScope* savedNs = curNs;
          if (qsc->isClass)
            curClass = qsc->cls;
          else
            curNs = qsc;
          CStruct* d = (CStruct*)qt->sd;
          d->isClass = what == K_class;
          d->isFinal = qFinal;
          if (accept(T_COLON))
            cxxParseBaseList(d);
          cxxClassBody(d, ssp.packed);
          curClass = savedCls;
          curNs = savedNs;
        }
        return qt;
      }
    }
    Sym tag = k() == T_IDENT && !key() ? toks[at++].s : 0;
    bool isFinal = false;
    if (cxx && isCtxKey("final")) {
      isFinal = true;
      at++;
    }
    bool def = k() == T_LBRACE || (cxx && k() == T_COLON);
    Ent* e = tag ? (cxx ? (fn ? get(tags, tag) : curClass ? curClass->scope->findTag(tag)
                                                          : curNs->findTag(tag))
                        : get(tags, tag))
                 : nullptr;
    if (!e && cxx && tag && !def && k() != T_SEMI)
      e = cxxLookupTag(tag);
    // a definition, or 'struct S;', declares the tag in this scope
    if ((!cxx || fn) && e && e->depth != depth && (def || k() == T_SEMI))
      e = nullptr;
    auto sameTagKind = [&](u8 a, u8 b) { return a == b || (cxx && (a == K_struct || a == K_class) && (b == K_struct || b == K_class)); };
    if (e && !sameTagKind(e->tag, what))
      cError(l, "'%s' is another kind of tag", S(tag));
    if (!tag && !def)
      cError(l, "expected a tag or '{'");
    Type* t;
    if (e) {
      t = e->ty;
      if (cxx && def)
        ((CStruct*)t->sd)->isClass = what == K_class;
    } else {
      CStruct* d = A.make<CStruct>();
      d->name = tag ? tag : strtab.intern("anonymous");
      d->loc = l;
      d->isUnion = what == K_union;
      d->isClass = what == K_class;
      t = types.A.make<Type>();
      t->kind = Type::Struct;
      t->sd = d;
      d->ty = t;
      if (cxx) {
        if (fn)
          d->localId = ++statics;
        d->scope = A.make<CxxScope>();
        d->scope->name = d->name;
        d->scope->isClass = true;
        d->scope->cls = d;
        d->scope->parent = curClass ? curClass->scope : curNs;
      }
      if (tag) {
        Ent* te = bind(tag, Ent::Tag, t, l);
        te->tag = what;
        if (cxx && d->scope)
          d->scope->setTag(tag, te);
        cxxRecordScope(tag, te, true);
      }
    }
    if (def) {
      if (t->sd->state)
        cError(l, "redefinition of '%s'", S(tag));
      CStruct* d = (CStruct*)t->sd;
      if (cxx && fn && !d->localId)
        d->localId = ++statics;
      d->isFinal = isFinal;
      if (cxx && !fn && tag && curClass && (curClass->tmpl || curClass->deferredOwner)) {
        d->deferredBodyTok = at;
        d->deferredOwner = curClass;
        d->deferredNs = curNs;
        d->deferredPacked = ssp.packed;
        if (accept(T_COLON)) {
          u32 ang = 0, par = 0;
          while (at < toks.n && (ang || par || k() != T_LBRACE)) {
            if (k() == T_LT)
              ang++;
            else if (k() == T_GT && ang)
              ang--;
            else if (k() == T_SHR && ang)
              ang = ang >= 2 ? ang - 2 : 0;
            else if (k() == T_LPAREN)
              par++;
            else if (k() == T_RPAREN && par)
              par--;
            at++;
          }
        }
        if (k() == T_LBRACE)
          skipBraces();
        return t;
      }
      if (cxx && accept(T_COLON))
        cxxParseBaseList(d);
      if (cxx)
        cxxClassBody(d, ssp.packed);
      else
        members(d, ssp.packed);
      bool wasPacked = ssp.packed;
      attributes(&ssp);
      if (ssp.packed && !wasPacked)
        layoutStruct(d, true);
      u32 keep = 0;
      for (u32 i = 0; i < d->members.n; i++)
        if (d->members[i].name || !d->members[i].isBit)
          d->members[keep++] = d->members[i];
      d->members.n = keep;
      if (ssp.align > d->align) {
        d->align = ssp.align;
        u64 sz = alignUp(d->size, d->align);
        if (sz > MAX_OBJ_SIZE)
          cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
        d->size = sz;
      }
    }
    return t;
  }

  static constexpr u64 MAX_OBJ_SIZE = 1ull << 30;
  static constexpr u64 MAX_OBJ_BITS = MAX_OBJ_SIZE * 8;

  void layoutStruct(CStruct* d, bool structPacked) {
    u64 bit = 0, size = 0, packed = 0;
    Vec<Field> fs;
    d->align = 1;
    for (Member_& x : d->members) {
      Type* t = x.ty;
      bool pk = structPacked || x.packed;
      u32 al = pk ? 1u : t->align();
      if (x.align > al)
        al = x.align;
      if (d->isUnion)
        bit = 0;
      if (x.isEmptyBase) {
        x.off = 0;
        x.field = -1;
        d->align = d->align > al ? d->align : al;
        continue;
      }
      if (x.isBit && !x.bits) {
        if (!d->isUnion) {
          bit = alignUp(bit, t->size() * 8);
          if (bit > MAX_OBJ_BITS)
            cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
        }
        if ((bit + 7) / 8 > size)
          size = (bit + 7) / 8;
        continue;
      }
      if (x.bits) {
        u64 unit = t->size() * 8;
        if (!pk && bit / unit != (bit + x.bits - 1) / unit)
          bit = alignUp(bit, unit);
        if (bit > MAX_OBJ_BITS || x.bits > MAX_OBJ_BITS - bit)
          cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
        x.bit = (u32)bit;
        if (d->isUnion) {
          Field f;
          f.ty = unitType(t);
          x.field = (i32)fs.n;
          fs.push(f);
        }
        u64 lo = d->isUnion ? (bit + x.bits + 7) / 8 : bit / 8 > packed ? bit / 8
                                                                        : packed;
        bit += x.bits;
        for (u64 b = lo; b < (bit + 7) / 8; b++) {
          Field f;
          f.name = strtab.intern("");
          f.ty = types.tu8;
          f.off = b;
          fs.push(f);
        }
        if ((bit + 7) / 8 > packed)
          packed = (bit + 7) / 8;
      } else {
        u64 byteOff = alignUp(alignUp(bit, 8) / 8, al);
        u64 msz = t->size();
        if (byteOff > MAX_OBJ_SIZE || msz > MAX_OBJ_SIZE - byteOff)
          cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
        bit = byteOff * 8;
        x.off = byteOff;
        x.field = (i32)fs.n;
        Field f;
        f.name = x.name;
        f.ty = t;
        f.off = x.off;
        fs.push(f);
        bit += msz * 8;
        if (!d->isUnion)
          packed = bit / 8;
      }
      if (x.name || !x.bits)
        d->align = d->align > al ? d->align : al;
      if ((bit + 7) / 8 > size)
        size = (bit + 7) / 8;
    }
    d->fields = A.slice(fs);
    u64 finalSize = alignUp(size, d->align);
    if (finalSize > MAX_OBJ_SIZE)
      cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
    d->size = finalSize;
  }

  // 6.7.2.1; bit-fields as the System V ABIs place them: in the next bits,
  // unless they would cross a boundary of their type
  static Type* unitType(Type* t) {
    u64 n = t->size();
    return n == 1 ? types.tu8 : n == 2 ? types.tu16
                            : n == 4   ? types.tu32
                                       : types.tu64;
  }
  void members(CStruct* d, bool structPacked) {
    d->state = 1;
    expect(T_LBRACE);
    while (!accept(T_RBRACE)) {
      if (key() == K__Static_assert) {
        staticAssert();
        continue;
      }
      if (accept(T_SEMI))
        continue;
      Spec sp;
      specifiers(sp);
      if (sp.store || sp.tls)
        cError(loc(), "a member has no storage class");
      if (accept(T_SEMI)) {
        if (sp.ty->kind == Type::Struct && std::string_view(S(sp.ty->sd->name)) == "anonymous") {
          Member_ x;
          x.ty = sp.ty;
          x.align = sp.align;
          x.packed = sp.packed;
          d->members.push(x);
        }
        continue;
      }
      do {
        Declor dc;
        if (k() != T_COLON)
          declarator(sp.ty, sp.cnst, dc);
        else
          dc.ty = sp.ty, dc.loc = loc();
        Member_ x;
        x.name = dc.name;
        x.loc = dc.loc;
        x.ty = dc.ty;
        x.rank = dc.ty == sp.ty ? sp.rank : 0;
        if (accept(T_COLON)) {
          if (x.ty->atom)
            cError(dc.loc, "'_Atomic' bit-field is not allowed");
          i64 w = constInt("a bit-field's width");
          if (!isInt(x.ty) || w < 0 || w > (x.ty->kind == Type::Bool ? 1 : (i64)x.ty->bits) || (!w && x.name))
            cError(dc.loc, "not a valid bit-field");
          x.isBit = true;
          x.bits = (u32)w;
          if (!w) {
            d->members.push(x);
            continue;
          }
        } else if (x.ty->kind == Type::Array && !x.ty->len && k() == T_SEMI && k(1) == T_RBRACE) {
          needComplete(x.ty->elem, dc.loc);  // a flexible array member
        } else {
          needComplete(x.ty, dc.loc);
        }
        Spec msp = sp;
        attributes(&msp);
        x.align = msp.align;
        x.packed = msp.packed;
        if (cxx && (k() == T_ASSIGN || k() == T_LBRACE)) {
          x.defInitTok = at;
          if (k() == T_LBRACE) {
            skipBraces();
          } else {
            at++;
            u32 nest = 0;
            while (at < toks.n && (nest || (k() != T_COMMA && k() != T_SEMI))) {
              if (!nest && k() == T_LT && at > 0 && toks[at - 1].k == T_IDENT) {
                u32 endGt = skipAngleBrackets(at);
                if (endGt > at && endGt < toks.n &&
                    (toks[endGt].k == T_LPAREN || toks[endGt].k == T_LBRACE || toks[endGt].k == C_DCOLON)) {
                  at = endGt;
                  continue;
                }
              }
              if (k() == T_LPAREN || k() == T_LBRACK || k() == T_LBRACE)
                nest++;
              else if (k() == T_RPAREN || k() == T_RBRACK || k() == T_RBRACE)
                nest--;
              at++;
            }
          }
        }
        d->members.push(x);
      } while (accept(T_COMMA));
      expect(T_SEMI);
    }
    symSet.checkDups(d->members, [](const Member_& m) { cError(m.loc, "duplicate member '%s'", S(m.name)); });
    layoutStruct(d, structPacked);
    d->state = 2;
  }

  Sym parseOperatorName() {
    Loc l = loc();
    at++;  // consume 'operator'
    if (acceptKey(K_new)) {
      if (accept(T_LBRACK)) {
        expect(T_RBRACK);
        return strtab.intern("operator new[]");
      }
      return strtab.intern("operator new");
    }
    if (acceptKey(K_delete)) {
      if (accept(T_LBRACK)) {
        expect(T_RBRACK);
        return strtab.intern("operator delete[]");
      }
      return strtab.intern("operator delete");
    }
    u16 tk = k();
    at++;
    switch (tk) {
    case T_PLUS: return strtab.intern("operator+");
    case T_MINUS: return strtab.intern("operator-");
    case T_STAR: return strtab.intern("operator*");
    case T_SLASH: return strtab.intern("operator/");
    case T_PERCENT: return strtab.intern("operator%");
    case T_EQ: return strtab.intern("operator==");
    case T_NE: return strtab.intern("operator!=");
    case T_LT: return strtab.intern("operator<");
    case T_LE: return strtab.intern("operator<=");
    case T_GT: return strtab.intern("operator>");
    case T_GE: return strtab.intern("operator>=");
    case C_SPACESHIP: return strtab.intern("operator<=>");
    case T_ASSIGN: return strtab.intern("operator=");
    case T_PLUSEQ: return strtab.intern("operator+=");
    case T_MINUSEQ: return strtab.intern("operator-=");
    case T_STAREQ: return strtab.intern("operator*=");
    case T_SLASHEQ: return strtab.intern("operator/=");
    case T_PERCENTEQ: return strtab.intern("operator%=");
    case T_AMPEQ: return strtab.intern("operator&=");
    case T_PIPEEQ: return strtab.intern("operator|=");
    case T_CARETEQ: return strtab.intern("operator^=");
    case T_SHLEQ: return strtab.intern("operator<<=");
    case T_SHREQ: return strtab.intern("operator>>=");
    case T_ANDAND: return strtab.intern("operator&&");
    case T_OROR: return strtab.intern("operator||");
    case T_COMMA: return strtab.intern("operator,");
    case C_INC: return strtab.intern("operator++");
    case C_DEC: return strtab.intern("operator--");
    case T_BANG: return strtab.intern("operator!");
    case T_TILDE: return strtab.intern("operator~");
    case C_ARROW: return strtab.intern("operator->");
    case T_SHL: return strtab.intern("operator<<");
    case T_SHR: return strtab.intern("operator>>");
    case T_AMP: return strtab.intern("operator&");
    case T_PIPE: return strtab.intern("operator|");
    case T_CARET: return strtab.intern("operator^");
    case T_LBRACK: expect(T_RBRACK); return strtab.intern("operator[]");
    case T_LPAREN: expect(T_RPAREN); return strtab.intern("operator()");
    case T_STR: {
      StrBuf nm;
      nm.put("operator\"\"");
      if (k() == T_IDENT)
        nm.put(S(toks[at++].s));
      return nm.intern();
    }
    default: cError(l, "unsupported operator overload");
    }
  }

  Type* typeName_(u8* rankOut = nullptr, bool* isRefOut = nullptr, bool* isConstOut = nullptr,
                  bool* isRvalRefOut = nullptr, bool* ptrConstOut = nullptr, CxxScope** enumScopeOut = nullptr,
                  bool ptrRank = true, bool* isAutoOut = nullptr) {
    Spec sp;
    specifiers(sp);
    if (sp.store || sp.tls)
      cError(loc(), "a type name has no storage class");
    Declor d;
    declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef, false);
    if (d.name)
      cError(d.loc, "unexpected name '%s'", S(d.name));
    if (rankOut)
      *rankOut = (d.ty == sp.ty ||
                  (ptrRank && (d.ty->plain()->kind == Type::Ptr || d.ty->plain()->kind == Type::Array) &&
                   d.ty->plain()->elem->plain() == sp.ty->plain()))
                     ? sp.rank
                     : 0;
    if (isRefOut)
      *isRefOut = d.isRef;
    if (isConstOut)
      *isConstOut = d.cnst;
    if (isRvalRefOut)
      *isRvalRefOut = d.isRvalRef;
    if (ptrConstOut)
      *ptrConstOut = d.ptrConst || (d.ty == sp.ty && sp.ptrConst);
    if (enumScopeOut)
      *enumScopeOut = d.ty == sp.ty ? sp.enumScope : nullptr;
    if (isAutoOut)
      *isAutoOut = sp.isAuto;
    return d.ty;
  }

  // 6.7.6; a nested declarator is read again once the type around it is known
  void declarator(Type* t, bool cnst, Declor& d, bool initRef = false, bool initRvalRef = false,
                  bool allowName = true) {
    Depth _d(*this, loc());
    if (pendingGt) {
      d.loc = loc();
      d.ty = t;
      d.cnst = cnst;
      d.isRef = initRef;
      d.isRvalRef = initRvalRef;
      return;
    }
    bool ptrConst = false;
    bool isRef = initRef;
    bool isRvalRef = initRvalRef;
    for (;;) {
      attributes();
      if (cxx) {
        CxxScope* qsc = nullptr;
        u32 nextOff = 0;
        if (peekScopePrefix(0, qsc, nextOff) && qsc->isClass && qsc->cls && k(nextOff) == T_STAR) {
          at += nextOff + 1;
          t = memberPtrType(qsc->cls, t);
          cnst = false;
          isRef = false;
          isRvalRef = false;
          for (;; at++)
            if (key() == K_const)
              cnst = true;
            else if (key() == K_volatile)
              t = types.volat(t);
            else if (key() != K_restrict)
              break;
          continue;
        }
        if (k() == T_IDENT && !key() && k(1) == C_DCOLON && k(2) == T_STAR) {
          Ent* ce = cxxLookupName(toks[at].s);
          CStruct* cls = (ce && ce->k == Ent::Typedef && ce->ty->plain()->kind == Type::Struct)
                             ? (CStruct*)ce->ty->plain()->sd
                             : nullptr;
          at += 3;
          t = memberPtrType(cls, t);
          cnst = false;
          isRef = false;
          isRvalRef = false;
          for (;; at++)
            if (key() == K_const)
              cnst = true;
            else if (key() == K_volatile)
              t = types.volat(t);
            else if (key() != K_restrict)
              break;
          continue;
        }
      }
      if (accept(T_STAR)) {
        ptrConst = cnst;
        t = ptrTo(t);
        cnst = false;
        isRef = false;
        isRvalRef = false;
        for (;; at++)
          if (key() == K_const)
            cnst = true;
          else if (key() == K__Atomic)
            t = atomicType(t, loc());
          else if (key() == K_volatile)
            t = types.volat(t);
          else if (key() != K_restrict)
            break;
        continue;
      }
      if (cxx && accept(T_ANDAND)) {
        if (!isRef) {
          isRef = true;
          isRvalRef = true;
        }
        continue;
      }
      if (cxx && accept(T_AMP)) {
        isRef = true;
        isRvalRef = false;
        continue;
      }
      break;
    }
    bool isMemPtrParen = false;
    if (cxx && k() == T_LPAREN) {
      CxxScope* qsc = nullptr;
      u32 nextOff = 0;
      if ((peekScopePrefix(1, qsc, nextOff) && k(1 + nextOff) == T_STAR) ||
          (k(1) == T_IDENT && !key(1) && k(2) == C_DCOLON && k(3) == T_STAR))
        isMemPtrParen = true;
    }
    if (k() == T_LPAREN &&
        (isMemPtrParen ||
         (k(1) != T_RPAREN && !isType(1) &&
          !(cxx && (k(1) == T_IDENT && !key(1) && k(2) != T_RPAREN && k(2) != T_LBRACK && k(2) != T_LPAREN))))) {
      u32 in = at;
      skipParens();
      Vec<Param_> ps;
      t = suffix(t, &ps, cnst, false, isRef, &d, isRvalRef, ptrConst);
      u32 end = at;
      at = in + 1;
      declarator(t, cnst, d);
      expect(T_RPAREN);
      at = end;
      if (!d.params.n && ps.n)
        d.params = std::move(ps);
      return;
    }
    d.loc = loc();
    if (cxx) {
      CxxScope* qsc = nullptr;
      u32 nextOff = 0;
      if (peekScopePrefix(0, qsc, nextOff)) {
        at += nextOff;
        d.qualScope = qsc;
      }
      if (key() == K_operator) {
        d.name = parseOperatorName();
        d.isOp = true;
        attributes();
      } else if (k() == T_TILDE && k(1) == T_IDENT && !key(1)) {
        at++;
        d.name = toks[at++].s;
        d.isDtor = true;
      } else if (k() == T_IDENT && !key() && (allowName || (!isCtxKey("override") && !isCtxKey("final")))) {
        d.name = toks[at++].s;
        attributes();
      }
    } else if (k() == T_IDENT && !key()) {
      d.name = toks[at++].s;
    }
    d.params.clear();
    d.isRef = isRef;
    d.isRvalRef = isRvalRef;
    d.ptrConst = ptrConst;
    CStruct* savedCls = curClass;
    if (d.qualScope && d.qualScope->isClass && d.qualScope->cls)
      curClass = d.qualScope->cls;
    d.ty = suffix(t, &d.params, cnst, false, isRef, &d, isRvalRef, ptrConst);
    curClass = savedCls;
    d.cnst |= cnst;
  }
  Type* suffix(Type* t, Vec<Param_>* params, bool cnst, bool param = false, bool retRef = false, Declor* decl = nullptr,
               bool retRvalRef = false, bool retPtrConst = false) {
    Loc l = loc();
    Depth _d(*this, l);
    if (accept(T_LBRACK)) {
      while (key() == K_static || key() == K_const || key() == K_restrict || key() == K_volatile ||
             key() == K__Atomic)
        at++;
      u64 n = 0;
      Expr* vlaLen = nullptr;
      if (param) {
        // a parameter is a pointer, its length is not used
        for (u32 nest = 0; at < toks.n && (nest || k() != T_RBRACK); at++) {
          nest += k() == T_LBRACK;
          nest -= k() == T_RBRACK;
        }
      } else if (k() != T_RBRACK) {
        Expr* e = fold(assignment());
        if (e->k != EK::Int) {
          if (!fn)
            cError(l, "variably modified type at file scope");
          vlaLen = e;
        } else {
          if ((i64)e->ival < 0 && e->ty->sign)
            cError(l, "an array's length has to be positive");
          n = e->ival;
        }
      }
      expect(T_RBRACK);
      t = suffix(t, nullptr, cnst);
      if (isFnType(t))
        cError(l, "an array of functions");
      needComplete(t, l);
      if (vlaLen || isVla(t))
        return vlaArray(t, vlaLen ? vlaLen : num(n, tuintptr(), l));
      u64 es = t->size();
      if (n > MAX_OBJ_SIZE || (es && n > MAX_OBJ_SIZE / es))
        cError(l, "array too large");
      return types.array(t, n);
    }
    if (k() == T_LPAREN) {
      // In C++, 'T x(expr)' is direct-initialization, not a function declarator.
      if (cxx && !param && (fn || !curClass || decl->qualScope) && decl && decl->name && !decl->isOp && k(1) != T_RPAREN && k(1) != T_ELLIPSIS &&
          !(k(1) == T_LBRACK && k(2) == T_LBRACK) && key(1) != K___attribute__ && !isType(1))
        return t;
      at++;
      Vec<Param_> ps;
      Vec<Type*> ts;
      u32 mark = enter();
      CStruct* savedParamCls = curClass;
      if (cxx && decl && decl->qualScope && decl->qualScope->isClass && decl->qualScope->cls)
        curClass = decl->qualScope->cls;
      if (k() == T_RPAREN) {
        if (!cxx)
          ts.push(tnoproto);
      } else if (key() == K_void && k(1) == T_RPAREN) {
        at++;
      } else {
        bool sawDef = false;
        do {
          if (accept(T_ELLIPSIS)) {
            ts.push(tdots);
            break;
          }
          // C++11 parameter pack expansion: [const] Pack [*|&|&&] ... [name]
          if (cxx) {
            u32 pSave = at;
            bool pConst = false;
            while (key() == K_const || key() == K_volatile || key() == K_typename) {
              if (key() == K_const)
                pConst = true;
              at++;
            }
            Ent* pkEnt = (k() == T_IDENT && !key()) ? cxxLookupName(peek().s) : nullptr;
            if (pkEnt && pkEnt->k == Ent::Pack) {
              at++;
              u32 ptrs = 0;
              bool pRef = false, pRval = false;
              for (;;) {
                if (accept(T_STAR)) {
                  ptrs++;
                  pRef = false;
                  pRval = false;
                } else if (accept(T_ANDAND)) {
                  if (!pRef) {
                    pRef = true;
                    pRval = true;
                  }
                } else if (accept(T_AMP)) {
                  pRef = true;
                  pRval = false;
                } else if (key() == K_const) {
                  pConst = true;
                  at++;
                } else {
                  break;
                }
              }
              if (accept(T_ELLIPSIS)) {
                Sym pName = (k() == T_IDENT && !key()) ? toks[at++].s : 0;
                u32 nElem = pkEnt->packElems ? pkEnt->packElems->n : 0;
                if (nElem == 0 && pName && decl)
                  decl->emptyPacks.push(pName);
                for (u32 pi = 0; pi < nElem; pi++) {
                  const CxxTmplArg& ea = (*pkEnt->packElems)[pi];
                  Type* et = ea.ty;
                  bool eRef = ea.isRef, eRval = ea.isRvalRef, eCnst = ea.cnst || pConst;
                  for (u32 j = 0; j < ptrs; j++) {
                    et = ptrTo(et);
                    eRef = false;
                    eRval = false;
                  }
                  if (pRef) {
                    if (pRval) {
                      if (!eRef) {
                        eRef = true;
                        eRval = true;
                      }
                    } else {
                      eRef = true;
                      eRval = false;
                    }
                  }
                  if (!eRef)
                    et = et->kind == Type::Array ? types.ptr(et->elem) : isFnType(et) ? et->elem
                                                                                      : et;
                  Sym elemName = pName ? strtab.internf("%s__%u", S(pName), pi) : 0;
                  ps.push(Param_{elemName, et, l, ea.rank, eRef, eRval, eCnst, false, 0, 0, pName});
                  ts.push(eRef ? types.ptr(et->plain()) : et->plain());
                }
                continue;
              }
            }
            at = pSave;
          }
          attributes();
          if (!isType())
            cError(loc(), "expected a parameter's type, found '%s'", S(peek().s));
          Spec sp;
          specifiers(sp);
          if (sp.tls)
            cError(loc(), "'_Thread_local' is not allowed on a parameter");
          Declor d;
          paramDeclarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
          d.ptrConst |= sp.ptrConst;
          Type* p = d.ty;
          if (!d.isRef)
            p = p->kind == Type::Array ? types.ptr(p->elem) : isFnType(p) ? p->elem
                                                                          : p;
          if (p->kind == Type::Void)
            cError(d.loc, "a parameter of type void");
          attributes();
          u32 defStart = 0, defEnd = 0;
          if (cxx && accept(T_ASSIGN)) {
            sawDef = true;
            defStart = at;
            u32 nest = 0;
            while (at < toks.n && (nest || (k() != T_COMMA && k() != T_RPAREN))) {
              if (k() == T_LPAREN || k() == T_LBRACK || k() == T_LBRACE)
                nest++;
              else if (k() == T_RPAREN || k() == T_RBRACK || k() == T_RBRACE)
                nest--;
              at++;
            }
            defEnd = at;
          } else if (sawDef) {
            cError(d.loc, "missing default argument on parameter");
          }
          ps.push(Param_{d.name, p, d.loc,
                         (p == sp.ty || (p->plain()->kind == Type::Ptr && p->plain()->elem->plain() == sp.ty->plain()))
                             ? sp.rank
                             : (u8)0,
                         d.isRef, d.isRvalRef, d.cnst,
                         d.ptrConst || (p == sp.ty && sp.ptrConst), defStart, defEnd, 0,
                         p == sp.ty ? sp.enumScope : nullptr});
          ts.push(d.isRef ? types.ptr(p->plain()) : p->plain());
        } while (accept(T_COMMA));
      }
      expect(T_RPAREN);
      if (cxx && decl) {
        while (key() == K_const || key() == K_volatile || key() == K_noexcept || key() == K_throw ||
               key() == K_requires || k() == T_AMP || k() == T_ANDAND || isCtxKey("override") || isCtxKey("final")) {
          if (key() == K_const)
            decl->isConstMethod = true;
          else if (key() == K_volatile)
            decl->isVolatileMethod = true;
          else if (k() == T_AMP)
            decl->refQual = 1;
          else if (k() == T_ANDAND)
            decl->refQual = 2;
          else if (key() == K_noexcept || key() == K_throw) {
            at++;
            if (k() == T_LPAREN)
              skipParens();
            continue;
          } else if (key() == K_requires) {
            decl->reqTok = at + 1;
            cxxSkipRequiresClause();
            continue;
          }
          at++;
        }
        if (k() == T_ASSIGN && k(1) == C_NUM && std::string_view(S(peek(1).s)) == "0") {
          decl->isPure = true;
          at += 2;
        }
        // C++11 trailing return type: auto f(...) -> Ret (parameter names are in scope)
        if (accept(C_ARROW)) {
          if (decl)
            decl->hasTrailingRet = true;
          CStruct* savedArrowCls = curClass;
          if (decl && decl->qualScope && decl->qualScope->isClass && decl->qualScope->cls)
            curClass = decl->qualScope->cls;
          for (const Param_& pm : ps) {
            if (!pm.name)
              continue;
            Ent* pe = bind(pm.name, Ent::Var_, pm.ty, pm.loc);
            Var* pv = A.make<Var>();
            pv->name = pm.name;
            pv->ty = pm.isRef ? types.ptr(pm.ty->plain()) : pm.ty->plain();
            pv->loc = pm.loc;
            pe->var = pv;
            pe->cnst = pm.isConst;
            pe->ptrConst = pm.ptrConst;
            pe->isRef = pm.isRef;
            pe->isRvalRef = pm.isRvalRef;
            pe->rank = pm.rank;
            pe->isTmplParam = true;
          }
          bool rRef = false, rCnst = false, rRval = false, rPtrCnst = false;
          u8 rRank = 0;
          CxxScope* rEsc = nullptr;
          t = typeName_(&rRank, &rRef, &rCnst, &rRval, &rPtrCnst, &rEsc, true);
          retRef = rRef;
          retRvalRef = rRval;
          retPtrConst = rPtrCnst;
          decl->isRef = rRef;
          decl->isRvalRef = rRval;
          decl->cnst = rCnst;
          decl->ptrConst = rPtrCnst;
          decl->retRank = rRank;
          decl->retEnumScope = rEsc;
          cnst = rCnst;
          curClass = savedArrowCls;
          while (isCtxKey("override") || isCtxKey("final"))
            at++;
          if (k() == T_ASSIGN && k(1) == C_NUM && std::string_view(S(peek(1).s)) == "0") {
            decl->isPure = true;
            at += 2;
          }
        }
      }
      curClass = savedParamCls;
      leave(mark);
      if (params)
        *params = std::move(ps);
      t = suffix(t, nullptr, cnst);
      if (!retRef && (isFnType(t) || t->kind == Type::Array))
        cError(l, "a function cannot give a function or an array");
      Type* retAst = retRef ? types.ptr(t->plain()) : t->plain();
      ts.push(retAst);
      for (Type* x : ts)
        if (x == types.tf16)
          cError(l, "_Float16 parameters and results are not supported yet");
      ts.pop();
      Type* fnPtr = types.fn(retAst, ts);
      if (cxx && retRef)
        fnPtr = fnWithRetRef(fnPtr, (u8)(1 | (retRvalRef ? 2 : 0) | (cnst ? 4 : 0) | (retPtrConst ? 8 : 0)));
      return fnTypeOf(fnPtr);
    }
    return t;
  }
  // T name[n]: the outermost length of a parameter may be anything
  void paramDeclarator(Type* t, bool cnst, Declor& d, bool initRef = false, bool initRvalRef = false) {
    u32 i = at;
    while (k() == T_STAR || key() == K_const || key() == K_volatile || key() == K_restrict || key() == K__Atomic)
      at++;
    bool arr = k() == T_LBRACK || (k() == T_IDENT && !key() && k(1) == T_LBRACK);
    at = i;
    if (!arr) {
      declarator(t, cnst, d, initRef, initRvalRef);
      return;
    }
    for (;;)
      if (accept(T_STAR)) {
        t = ptrTo(t);
        cnst = false;
      } else if (key() == K_const) {
        cnst = true;
        at++;
      } else if (key() == K__Atomic) {
        t = atomicType(t, loc());
        at++;
      } else if (key() == K_volatile) {
        t = types.volat(t);
        at++;
      } else if (key() == K_restrict) {
        at++;
      } else {
        break;
      }
    d.loc = loc();
    if (k() == T_IDENT)
      d.name = toks[at++].s;
    d.ty = suffix(t, nullptr, cnst, true);
  }

  // --- tree nodes ---
  Expr* mk(EK kind, Type* t, const Loc& l) {
    Expr* e = A.make<Expr>();
    e->k = kind;
    e->ty = t;
    e->loc = l;
    return e;
  }
  Stmt* mkS(SK kind, const Loc& l) {
    Stmt* s = A.make<Stmt>();
    s->k = kind;
    s->loc = l;
    return s;
  }
  static u64 wrap(u64 v, Type* t) {
    u32 b = t->kind == Type::Bool ? 8 : isPtr(t) ? types.ptrBytes * 8
                                                 : t->bits;
    return b >= 64 ? v : (u64)extConst((i64)v, b, t->sign);
  }
  Expr* num(u64 v, Type* t, const Loc& l) {
    Expr* e = mk(EK::Int, t, l);
    e->ival = wrap(v, t);
    return e;
  }
  Expr* fnum(double v, Type* t, const Loc& l) {
    Expr* e = mk(EK::Float, t, l);
    e->ival = (u64)encodeFloat(floatTy(t->bits), v);
    return e;
  }
  static double fval(Expr* e) { return decodeFloat(floatTy(e->ty->bits), (i64)e->ival); }
  Expr* zero(Type* t, const Loc& l) {
    t = t->plain();
    if (t->kind == Type::Array)
      return mk(EK::ArrayLit, t, l);
    if (t->kind == Type::Struct) {
      Expr* e = mk(EK::StructLit, t, l);
      Vec<Expr*> none;
      none.resize(t->sd->fields.n);
      e->args = A.slice(none);
      return e;
    }
    return t->isFloat() ? fnum(0, t, l) : num(0, t, l);
  }
  Expr* nameOf(Var* v, const Loc& l) {
    Expr* e = mk(EK::Name, v->ty, l);
    e->var = v;
    return e;
  }
  Var* newVar(Sym name, Type* t, const Loc& l) {
    if (!fn && !cxx)
      cError(l, "not a constant expression");
    Var* v = A.make<Var>();
    v->name = name;
    v->ty = t;
    v->loc = l;
    v->mut = true;
    v->mem = t->kind == Type::Array || t->kind == Type::Struct || t->vol;
    if (fn) {
      v->id = fn->vars.n;
      fn->vars.push(v);
    } else if (cxx) {
      v->id = cxxGlobalInitVars.n;
      cxxGlobalInitVars.push(v);
    }
    return v;
  }
  Stmt* let(Var* v, Expr* e, const Loc& l) {
    Stmt* s = mkS(SK::Let, l);
    s->var = v;
    s->e = e;
    s->tail = !e;  // no value yet
    return s;
  }
  Stmt* exprStmt(Expr* e) {
    Stmt* s = mkS(SK::Expr, e->loc);
    s->e = e;
    return s;
  }
  // the statements, then the value of v
  Expr* seq(Vec<Stmt*>& ss, Expr* v) {
    Stmt* b = mkS(SK::Block, v->loc);
    Stmt* t = exprStmt(v);
    if (v->ty->kind != Type::Void) {
      t->tail = b->tail = true;
      t->ty = b->ty = v->ty->plain();
    }
    ss.push(t);
    b->body = A.slice(ss);
    Expr* e = mk(EK::Block, v->ty->plain(), v->loc);
    e->st = b;
    e->cRank = v->cRank;
    e->cConst = v->cConst;
    e->cPtrConst = v->cPtrConst;
    e->cXval = v->cXval;
    if (Sym es = getExprEnum(v))
      setExprEnum(e, es);
    return e;
  }

  // --- conversions (6.3) ---
  static bool isBits(Expr* e) { return e->k == EK::Field && e->op == T_COLON; }
  static bool isFnName(Expr* e) { return e->k == EK::Name && e->fn; }
  bool isLval(Expr* e) {
    if (e->cXval)
      return false;
    if (isVla(e->ty))
      return true;
    switch (e->k) {
    case EK::Name: return !e->fn;
    case EK::Deref:
    case EK::Index: return true;
    case EK::Str: return e->ty->kind == Type::Array;
    case EK::Field: return isBits(e) || e->a->ty->kind == Type::Ptr || isLval(e->a);
    case EK::Block:
      return cxx && e->st && e->st->body.n && e->st->body[e->st->body.n - 1]->tail &&
             e->st->body[e->st->body.n - 1]->e && isLval(e->st->body[e->st->body.n - 1]->e);
    default: return false;
    }
  }
  static void taken(Expr* e) {
    for (;; e = e->a) {
      if (e->k == EK::Name && !e->fn && !e->var->global)
        e->var->mem = true;
      if (!(e->k == EK::Field || e->k == EK::Index) || isPtr(e->a->ty))
        return;
    }
  }
  Expr* addrOf(Expr* e, Type* t) {
    if (isVla(e->ty))
      return retype(vlaPtr(e), t);
    if (e->k == EK::Str) {
      Expr* s = mk(EK::Str, t, e->loc);
      s->sym = e->sym;
      return s;
    }
    if (e->k == EK::Deref)
      return retype(e->a, t);
    if (e->k == EK::Block && e->st && e->st->body.n && e->st->body[e->st->body.n - 1]->tail &&
        e->st->body[e->st->body.n - 1]->e) {
      Vec<Stmt*> ss;
      for (u32 i = 0; i + 1 < e->st->body.n; i++)
        ss.push(e->st->body[i]);
      return seq(ss, addrOf(e->st->body[e->st->body.n - 1]->e, t));
    }
    taken(e);
    Expr* x = mk(EK::AddrOf, t, e->loc);
    x->a = e;
    return x;
  }
  Expr* retype(Expr* e, Type* t) {
    if (e->ty == t)
      return e;
    Expr* c = mk(EK::Cast, t, e->loc);
    c->a = e;
    return c;
  }
  Expr* deref(Expr* p, const Loc& l) {
    if (isVla(p->ty->elem))
      return mkVlaExpr(cast(p, types.ptr(types.tu8)), p->ty->elem, l);
    Expr* e = mk(EK::Deref, p->ty->elem, l);
    e->a = p;
    if (Sym es = getExprEnum(p))
      setExprEnum(e, es);
    return e;
  }
  // the value of an operand: arrays and functions as pointers, bit-fields
  // extracted
  Expr* rv(Expr* e) {
    if (e->k == EK::Index && e->a && e->a->k == EK::Str && e->b && e->b->k == EK::Int) {
      i64 idx = (i64)e->b->ival;
      std::string_view sv = strtab.str(e->a->sym);
      if (idx >= 0 && (u64)idx <= sv.size()) {
        u8 ch = (u64)idx < sv.size() ? (u8)sv[(size_t)idx] : 0;
        return num((u64)(e->ty->plain()->sign ? (i64)(i8)ch : (i64)ch), e->ty->plain(), e->loc);
      }
    }
    if (cxx && e->k == EK::Name && e->var && e->var->value &&
        (e->var->value->k == EK::Int || e->var->value->k == EK::Float)) {
      if (e->var->value->k == EK::Float)
        return e->var->value;
      return num(e->var->value->ival, e->ty->plain(), e->loc);
    }
    if (isVla(e->ty))
      return retype(vlaPtr(e), types.ptr(e->ty->elem));
    if (isFnType(e->ty))
      return e->k == EK::Deref ? retype(e->a, e->ty->elem) : addrOf(e, e->ty->elem);
    if (e->ty->kind == Type::Array) {
      Expr* r = addrOf(e, types.ptr(e->ty->elem));
      r->cRank = e->cRank;
      r->cPtrConst = e->cConst || e->k == EK::Str;
      return r;
    }
    if (e->ty->atom && isLval(e))
      return atomLoad(addrOf(e, types.ptr(e->ty)), e->ty->plain(), e->loc);
    if (isBits(e)) {
      const BitRef& r = bitRefs[(u32)e->ival];
      Sym bitEnum = getExprEnum(e);
      if (r.byByte) {
        Vec<Stmt*> ss;
        Expr* base = r.unit;
        if (base->ty->kind == Type::Ptr) {
          if (base->k != EK::Name) {
            Var* p = newVar(0, base->ty->plain(), base->loc);
            ss.push(let(p, base, base->loc));
            base = nameOf(p, base->loc);
          }
        } else {
          base = once(base, ss);
        }
        u32 n = r.bits > 32 ? 64 : 32;
        Type* ut = n == 64 ? types.tu64 : types.tu32;
        Type* bt = r.vol ? types.volat(types.tu8) : types.tu8;
        u64 b0 = r.shift / 8, b1 = (r.shift + r.bits - 1) / 8;
        Expr* acc = nullptr;
        for (u64 b = b0; b <= b1; b++) {
          u32 lo = b == b0 ? r.shift % 8 : 0;
          u32 hi = b == b1 ? (r.shift + r.bits - 1) % 8 : 7;
          u32 cnt = hi - lo + 1;
          Expr* bv = cast(field(field(base, bitUnitUnion(1), b, e->loc), bt, 0, e->loc), ut);
          if (T.bigEndian) {
            u32 bsh = 7 - hi;
            if (bsh)
              bv = shift(T_SHR, bv, bsh);
            if (cnt < 8 - bsh)
              bv = mkBin(T_AMP, bv, num((1ull << cnt) - 1, ut, e->loc), ut, e->loc);
            u32 vpos = (r.shift + r.bits) - (u32)(b * 8 + hi + 1);
            if (vpos)
              bv = shift(T_SHL, bv, vpos);
          } else {
            if (lo)
              bv = shift(T_SHR, bv, lo);
            if (cnt < 8 - lo)
              bv = mkBin(T_AMP, bv, num((1ull << cnt) - 1, ut, e->loc), ut, e->loc);
            u32 vpos = (u32)(b * 8 + lo) - r.shift;
            if (vpos)
              bv = shift(T_SHL, bv, vpos);
          }
          acc = acc ? mkBin(T_PIPE, acc, bv, ut, e->loc) : bv;
        }
        if (e->ty->sign && r.bits < n) {
          acc = shift(T_SHL, acc, n - r.bits);
          acc = shift(T_SHR, cast(acc, n == 64 ? types.ti64 : types.ti32), n - r.bits);
        }
        Expr* res = cast(acc, e->ty->plain());
        Expr* out = ss.n ? seq(ss, res) : res;
        if (bitEnum)
          setExprEnum(out, bitEnum);
        return out;
      }
      u32 n = r.unit->ty->bits > 32 ? 64 : 32;
      Type* ut = n == 64 ? types.tu64 : types.tu32;
      Expr* x = cast(r.unit, ut);
      if (!e->ty->sign && r.shift == 0) {
        if (r.bits < r.unit->ty->bits)
          x = mkBin(T_AMP, x, num((1ull << r.bits) - 1, ut, e->loc), ut, e->loc);
        Expr* out = cast(x, e->ty->plain());
        if (bitEnum)
          setExprEnum(out, bitEnum);
        return out;
      }
      x = shift(T_SHL, x, n - r.shift - r.bits);
      x = shift(T_SHR, cast(x, e->ty->sign ? (n == 64 ? types.ti64 : types.ti32) : ut), n - r.bits);
      Expr* out = cast(x, e->ty->plain());
      if (bitEnum)
        setExprEnum(out, bitEnum);
      return out;
    }
    if (e->ty->plain() == tldouble)
      noLongDouble(e->ty, e->loc);
    return e;
  }
  Expr* shift(Tok op, Expr* a, u32 by) {
    if (!by)
      return a;
    Expr* e = mk(EK::Binary, a->ty, a->loc);
    e->op = op;
    e->a = a;
    e->b = num(by, a->ty, a->loc);
    return e;
  }
  Expr* isTrue(Expr* e) {
    e = rv(e);
    if (e->ty->kind == Type::Bool)
      return e;
    if (cxx && e->ty->plain()->kind == Type::Struct) {
      if (Expr* c = cxxTryConvOp(e, types.tbool, true, e->loc))
        return c;
    }
    if (e->k == EK::Cast && e->a->ty->kind == Type::Bool && e->ty->isInt())
      return e->a;
    if (!isScalar(e->ty))
      cError(e->loc, "%s is no condition", tn(e->ty));
    if (e->k == EK::Int || e->k == EK::Float)
      return num(e->k == EK::Int ? e->ival != 0 : fval(e) != 0, types.tbool, e->loc);
    Expr* c = mk(EK::Binary, types.tbool, e->loc);
    c->op = T_NE;
    c->a = e;
    c->b = isPtr(e->ty) ? mk(EK::Null, e->ty, e->loc) : zero(e->ty, e->loc);
    return c;
  }
  Expr* intToFloatConst(Expr* e, Type* t) {
    // one rounding to the float type (through double would round twice); long double constants are doubles
    i64 r;
    foldUnary(Op::IToF, floatTy(t->bits > 64 ? 64 : t->bits), IT_I64, (i64)e->ival, 0, e->ty->plain()->sign, 64, r);
    Expr* x = mk(EK::Float, t, e->loc);
    x->ival = (u64)r;
    return x;
  }
  // a value to type t, explicitly or with the checks done
  Expr* cast(Expr* e, Type* t) {
    t = t->plain();
    Type* f = e->ty->plain();
    if (f == t)
      return e;
    if (e->k == EK::Float && t->isFloat())
      return fnum(fval(e), t, e->loc);
    if (e->k == EK::Int && t->isFloat())
      return intToFloatConst(e, t);
    if (e->k == EK::Float && t->isInt()) {
      double dv = fval(e);
      return num(t->sign ? (u64)(i64)dv : (u64)dv, t, e->loc);
    }
    noLongDouble(t, e->loc);
    if (t->kind == Type::Void)
      return retypeVoid(e);
    if (Type* te = complexElemOf(t))
      return makeComplex(e, t, te, e->loc);
    if (Type* fe = complexElemOf(f)) {
      if (t->kind == Type::Bool)
        return mkBin(T_OROR, isTrue(field(e, fe, 0, e->loc)), isTrue(field(e, fe, fe->size(), e->loc)), types.tbool, e->loc);
      if (t->isNum())
        return cast(field(e, fe, 0, e->loc), t);
    }
    if (cxx && t->kind == Type::Struct && f->kind == Type::Struct) {
      u64 off = 0;
      if (baseOffset((CStruct*)f->sd, (CStruct*)t->sd, off)) {
        if (isLval(e))
          return deref(cxxPtrAdjust(addrOf(e, types.ptr(f)), types.ptr(t), (i64)off, e->loc), e->loc);
        Vec<Stmt*> pre;
        Var* tmp = newVar(strtab.internf("__sl_%u", statics++), f, e->loc);
        tmp->mem = true;
        pre.push(let(tmp, e, e->loc));
        return seq(pre, deref(cxxPtrAdjust(addrOf(nameOf(tmp, e->loc), types.ptr(f)), types.ptr(t), (i64)off, e->loc), e->loc));
      }
    }
    if (cxx && f->kind == Type::Struct) {
      if (Expr* c = cxxTryConvOp(e, t, true, e->loc))
        return c;
    }
    if (cxx && t->kind == Type::Struct) {
      if (Expr* c = cxxTryConvCtor(e, (CStruct*)t->sd, true, e->loc))
        return c;
    }
    if (!isScalar(f) || !isScalar(t) || (f->isFloat() && isPtr(t)) || (isPtr(f) && t->isFloat()))
      cError(e->loc, "cannot convert %s to %s", tn(f), tn(t));
    if (t->kind == Type::Bool)
      return isTrue(e);
    if (e->k == EK::Int && !isPtr(t)) {
      if (!t->isFloat())
        return num(e->ival, t, e->loc);
      return intToFloatConst(e, t);
    }
    if (e->k == EK::Float) {
      double v = fval(e);
      if (t->isFloat())
        return fnum(v, t, e->loc);
      if (t->isInt() && v >= -9223372036854775808.0 && v < 18446744073709551616.0)
        return num(v < 0 ? (u64)(i64)v : (u64)v, t, e->loc);
    }
    // _Bool and floats through int
    if (f->kind == Type::Bool && t->isFloat())
      e = retype(e, types.ti32);
    if (isPtr(t) && isInt(f) && f->size() < types.ptrBytes)
      e = cast(e, f->sign ? tintptr() : tuintptr());
    return retype(e, t);
  }
  Type* tintptr() { return types.ptrBytes == 8 ? types.ti64 : types.ti32; }
  Type* tuintptr() { return types.ptrBytes == 8 ? types.tu64 : types.tu32; }
  Expr* retypeVoid(Expr* e) {
    if (e->ty->kind == Type::Void)
      return e;
    Vec<Stmt*> ss;
    Stmt* b = mkS(SK::Block, e->loc);
    ss.push(exprStmt(e));
    b->body = A.slice(ss);
    Expr* x = mk(EK::Block, types.tvoid, e->loc);
    x->st = b;
    return x;
  }
  static bool isNullConst(Expr* e) { return e->k == EK::Null || (e->k == EK::Int && isInt(e->ty) && !e->ival) || (e->k == EK::Cast && e->ty->kind == Type::Ptr && e->ty->elem->kind == Type::Void && e->a->k == EK::Int && !e->a->ival); }
  // as by assignment (6.5.16.1)
  Expr* convert(Expr* e, Type* t, const char* what) {
    if (cxx && t->plain()->kind == Type::Struct && e->ty->plain()->kind == Type::Array)
      if (Expr* c = cxxTryConvCtor(e, (CStruct*)t->plain()->sd, false, e->loc))
        return c;
    e = rv(e);
    t = t->plain();
    Type* f = e->ty->plain();
    if (f == t)
      return e;
    if (e->k == EK::Float && t->isFloat())
      return fnum(fval(e), t, e->loc);
    if (e->k == EK::Int && t->isFloat())
      return intToFloatConst(e, t);
    if (e->k == EK::Float && t->isInt()) {
      double dv = fval(e);
      return num(t->sign ? (u64)(i64)dv : (u64)dv, t, e->loc);
    }
    if (Type* te = complexElemOf(t))
      return makeComplex(e, t, te, e->loc);
    if (Type* fe = complexElemOf(f)) {
      if (t->kind == Type::Bool)
        return mkBin(T_OROR, isTrue(field(e, fe, 0, e->loc)), isTrue(field(e, fe, fe->size(), e->loc)), types.tbool, e->loc);
      if (t->isNum())
        return cast(field(e, fe, 0, e->loc), t);
    }
    if (cxx && t->kind == Type::Ptr && f->kind == Type::Ptr &&
        t->elem->plain()->kind == Type::Struct && f->elem->plain()->kind == Type::Struct) {
      u64 off = 0;
      if (baseOffset((CStruct*)f->elem->plain()->sd, (CStruct*)t->elem->plain()->sd, off))
        return cxxPtrAdjust(e, t, (i64)off, e->loc, true);
    }
    if (cxx && t->kind == Type::Struct && f->kind == Type::Struct) {
      u64 off = 0;
      if (baseOffset((CStruct*)f->sd, (CStruct*)t->sd, off)) {
        if (isLval(e))
          return deref(cxxPtrAdjust(addrOf(e, types.ptr(f)), types.ptr(t), (i64)off, e->loc), e->loc);
        Vec<Stmt*> pre;
        Var* tmp = newVar(strtab.internf("__sl_%u", statics++), f, e->loc);
        tmp->mem = true;
        pre.push(let(tmp, e, e->loc));
        return seq(pre, deref(cxxPtrAdjust(addrOf(nameOf(tmp, e->loc), types.ptr(f)), types.ptr(t), (i64)off, e->loc), e->loc));
      }
    }
    if (cxx && f->kind == Type::Struct) {
      if (Expr* c = cxxTryConvOp(e, t, false, e->loc))
        return c;
    }
    if (cxx && t->kind == Type::Struct) {
      if (Expr* c = cxxTryConvCtor(e, (CStruct*)t->sd, false, e->loc))
        return c;
    }
    if (t->kind == Type::Struct || f->kind == Type::Struct || f->kind == Type::Void || t->kind == Type::Void)
      cError(e->loc, "%s: expected %s, found %s", what, tn(t), tn(f));
    if (cxx && findMemberPtr(t) && f->kind == Type::Fn)
      return cast(e, t);
    if ((isPtr(t) && !isPtr(f) && !isNullConst(e)) || (isPtr(f) && !isPtr(t) && t->kind != Type::Bool))
      cError(e->loc, "%s: %s from %s needs a cast", what, tn(t), tn(f));
    return cast(e, t);
  }
  // 6.3.1.1: types narrower than int become int
  Expr* promote(Expr* e) {
    bool bits = isBits(e);
    u32 w = bits ? bitRefs[(u32)e->ival].bits : 0;
    e = rv(e);
    if (bits && w < 32)
      return cast(e, types.ti32);
    if (e->ty->kind == Type::Bool || (e->ty->isInt() && e->ty->bits < 32))
      return cast(e, types.ti32);
    return e;
  }
  // 6.3.1.8
  static Type* common(Type* a, Type* b) {
    a = a->plain();
    b = b->plain();
    if (a->isFloat() || b->isFloat())
      return !b->isFloat() || (a->isFloat() && a->bits >= b->bits) ? a : b;
    if (a->bits != b->bits)
      return a->bits > b->bits ? a : b;
    return a->sign ? b : a;
  }

  // --- constants (6.6) ---
  struct Address {
    Func* fn = nullptr;
    Var* var = nullptr;
    Sym sym = 0;
    bool str = false;
    i64 off = 0;
    bool any() const { return fn || var || str; }
  };
  static bool lvAddress(Expr* e, Address& a) {
    switch (e->k) {
    case EK::Name:
      if (e->fn || !e->var->global || e->var->tls)
        return false;
      a.var = e->var;
      return true;
    case EK::Deref: return address(e->a, a);
    case EK::Field:
      if (isBits(e) || !(isPtr(e->a->ty) ? address(e->a, a) : lvAddress(e->a, a)))
        return false;
      a.off += (i64)e->ival;
      return true;
    case EK::Index: {
      i64 i;
      if (!(isPtr(e->a->ty) ? address(e->a, a) : lvAddress(e->a, a)) || !evalInt(e->b, i))
        return false;
      a.off += i * (i64)e->ty->size();
      return true;
    }
    default: return false;
    }
  }
  static bool address(Expr* e, Address& a) {
    switch (e->k) {
    case EK::Str:
      a.str = true;
      a.sym = e->sym;
      return true;
    case EK::Name:
      a.fn = e->fn;
      return e->fn != nullptr;
    case EK::Null: return true;
    case EK::Int: a.off += (i64)e->ival; return true;
    case EK::AddrOf: return lvAddress(e->a, a);
    case EK::Cast: return e->ty->size() == types.ptrBytes && !e->ty->isFloat() && !e->a->ty->isFloat() && address(e->a, a);
    default: return false;
    }
  }
  struct ConstEnv {
    Vec<Pair<Var*, i64>> vars;
    u32 steps = 0;
    u32 depth = 0;
    bool find(Var* v, i64& out) const {
      for (u32 i = vars.n; i-- > 0;)
        if (vars[i].first == v) {
          out = vars[i].second;
          return true;
        }
      return false;
    }
    void set(Var* v, i64 val) {
      for (u32 i = vars.n; i-- > 0;)
        if (vars[i].first == v) {
          vars[i].second = val;
          return;
        }
      vars.push(makePair(v, val));
    }
  };
  enum class EvalFlow : u8 { Next,
                             Return,
                             Break,
                             Continue,
                             Fail };
  static EvalFlow evalConstStmt(Stmt* s, ConstEnv& env, i64& retVal, bool& hasRet) {
    if (!s || ++env.steps > 10000)
      return EvalFlow::Fail;
    switch (s->k) {
    case SK::Block: {
      u32 mark = env.vars.n;
      for (Stmt* sub : s->body) {
        EvalFlow fl = evalConstStmt(sub, env, retVal, hasRet);
        if (fl != EvalFlow::Next) {
          env.vars.n = mark;
          return fl;
        }
      }
      env.vars.n = mark;
      return EvalFlow::Next;
    }
    case SK::Let: {
      i64 v = 0;
      if (s->e) {
        if (!evalConstExpr(s->e, env, v)) {
          if (s->e->ty && s->e->ty->plain()->kind == Type::Struct && s->e->ty->plain()->sd->fields.n == 0)
            v = 0;
          else
            return EvalFlow::Fail;
        }
      }
      if (s->var)
        env.vars.push(makePair(s->var, v));
      return EvalFlow::Next;
    }
    case SK::Expr: {
      i64 v = 0;
      if (s->e) {
        if ((s->e->k == EK::Call || s->e->k == EK::Block) && s->e->ty && s->e->ty->plain()->kind == Type::Void) {
          evalConstExpr(s->e, env, v);
        } else if (s->e->ty && s->e->ty->plain()->kind != Type::Void) {
          if (!evalConstExpr(s->e, env, v)) {
            if (!(s->e->ty->plain()->kind == Type::Struct && s->e->ty->plain()->sd->fields.n == 0))
              return EvalFlow::Fail;
          }
        }
      }
      return EvalFlow::Next;
    }
    case SK::Assign: {
      i64 rv_ = 0;
      if (!evalConstExpr(s->e, env, rv_)) {
        if (s->e && s->e->ty && s->e->ty->plain()->kind == Type::Struct && s->e->ty->plain()->sd->fields.n == 0)
          rv_ = 0;
        else
          return EvalFlow::Fail;
      }
      Expr* dst = s->lhs;
      while (dst && dst->k == EK::Field)
        dst = dst->a;
      if (dst && dst->k == EK::Deref) {
        i64 ptrVal = 0;
        if (evalConstExpr(dst->a, env, ptrVal) && ptrVal) {
          env.set((Var*)(uintptr_t)ptrVal, rv_);
          return EvalFlow::Next;
        }
        return EvalFlow::Fail;
      }
      if (dst && dst->k == EK::Name && dst->var) {
        Var* target = dst->var;
        i64 ptrVal = 0;
        if (s->lhs != dst && target->ty->plain()->kind == Type::Ptr && env.find(target, ptrVal) && ptrVal)
          target = (Var*)(uintptr_t)ptrVal;
        env.set(target, rv_);
        return EvalFlow::Next;
      }
      return EvalFlow::Fail;
    }
    case SK::If: {
      i64 c = 0;
      if (!evalConstExpr(s->e, env, c))
        return EvalFlow::Fail;
      if (s->tail)
        c = !c;  // C++23 if [!] consteval: invert runtime condition for constexpr eval
      return c ? evalConstStmt(s->then_, env, retVal, hasRet)
               : (s->else_ ? evalConstStmt(s->else_, env, retVal, hasRet) : EvalFlow::Next);
    }
    case SK::While: {
      for (;;) {
        if (++env.steps > 10000)
          return EvalFlow::Fail;
        if (!s->tail && s->e) {
          i64 c = 0;
          if (!evalConstExpr(s->e, env, c))
            return EvalFlow::Fail;
          if (!c)
            break;
        }
        EvalFlow fl = evalConstStmt(s->then_, env, retVal, hasRet);
        if (fl == EvalFlow::Return || fl == EvalFlow::Fail)
          return fl;
        if (fl == EvalFlow::Break)
          break;
        if (s->else_) {
          EvalFlow sfl = evalConstStmt(s->else_, env, retVal, hasRet);
          if (sfl == EvalFlow::Fail)
            return sfl;
        }
        if (s->tail && s->e) {
          i64 c = 0;
          if (!evalConstExpr(s->e, env, c))
            return EvalFlow::Fail;
          if (!c)
            break;
        }
      }
      return EvalFlow::Next;
    }
    case SK::Break: return EvalFlow::Break;
    case SK::Continue: return EvalFlow::Continue;
    case SK::Return: {
      if (s->e) {
        if (!evalConstExpr(s->e, env, retVal)) {
          if (s->e->ty && s->e->ty->plain()->kind == Type::Struct && s->e->ty->plain()->sd->fields.n == 0)
            retVal = 0;
          else
            return EvalFlow::Fail;
        }
        hasRet = true;
      }
      return EvalFlow::Return;
    }
    default: return EvalFlow::Fail;
    }
  }
  static bool evalConstExpr(Expr* e, ConstEnv& env, i64& v) {
    if (!e || ++env.steps > 10000)
      return false;
    switch (e->k) {
    case EK::Int:
    case EK::Bool: v = (i64)e->ival; return true;
    case EK::Null: v = 0; return true;
    case EK::Index: {
      Expr* base = e->a;
      while (base && (base->k == EK::AddrOf || base->k == EK::Cast))
        base = base->a;
      if (base && base->k == EK::Str) {
        i64 idx = 0;
        if (evalConstExpr(e->b, env, idx) && idx >= 0) {
          std::string_view sv = strtab.str(base->sym);
          if ((u64)idx <= sv.size()) {
            u8 ch = (u64)idx < sv.size() ? (u8)sv[(size_t)idx] : 0;
            v = (e->ty && e->ty->plain()->sign) ? (i64)(i8)ch : (i64)ch;
            return true;
          }
        }
      }
      return false;
    }
    case EK::Name:
      if (e->var && env.find(e->var, v))
        return true;
      if (e->var && e->var->value && e->var->value->k == EK::Int) {
        v = (i64)e->var->value->ival;
        return true;
      }
      return false;
    case EK::AddrOf: {
      if (e->a && e->a->k == EK::Name && e->a->var) {
        v = (i64)(uintptr_t)e->a->var;
        return true;
      }
      if (e->a && (e->a->k == EK::Call || e->a->k == EK::Block || e->a->k == EK::StructLit)) {
        i64 rv_ = 0;
        if (evalConstExpr(e->a, env, rv_)) {
          Var* synth = (Var*)e->a;
          env.vars.push(makePair(synth, rv_));
          v = (i64)(uintptr_t)synth;
          return true;
        }
      }
      Address a;
      if (lvAddress(e->a, a) && !a.any()) {
        v = a.off;
        return true;
      }
      return false;
    }
    case EK::Deref: {
      i64 p = 0;
      if (evalConstExpr(e->a, env, p) && p)
        return env.find((Var*)(uintptr_t)p, v);
      return false;
    }
    case EK::Field: {
      if (e->a && e->a->ty && e->a->ty->plain()->kind == Type::Ptr) {
        i64 p = 0;
        if (evalConstExpr(e->a, env, p) && p)
          return env.find((Var*)(uintptr_t)p, v);
        return false;
      }
      return evalConstExpr(e->a, env, v);
    }
    case EK::StructLit: {
      if (!e->args.n) {
        v = 0;
        return true;
      }
      if (e->args.n == 1)
        return e->args[0] ? evalConstExpr(e->args[0], env, v) : (v = 0, true);
      return false;
    }
    case EK::Cast:
      if (e->a->ty->isFloat() || e->ty->isFloat() || !evalConstExpr(e->a, env, v))
        return false;
      v = (i64)wrap((u64)v, e->ty);
      return true;
    case EK::Unary: {
      i64 a = 0;
      if (!evalConstExpr(e->a, env, a))
        return false;
      if (e->op == T_MINUS)
        v = (i64)wrap((u64)-a, e->ty);
      else if (e->op == T_TILDE)
        v = (i64)wrap(~(u64)a, e->ty);
      else if (e->op == T_BANG)
        v = a == 0 ? 1 : 0;
      else
        return false;
      return true;
    }
    case EK::Binary: {
      i64 a = 0, b = 0;
      if (!evalConstExpr(e->a, env, a))
        return false;
      if (e->op == T_ANDAND) {
        if (!a) {
          v = 0;
          return true;
        }
        if (!evalConstExpr(e->b, env, b))
          return false;
        v = b != 0 ? 1 : 0;
        return true;
      }
      if (e->op == T_OROR) {
        if (a) {
          v = 1;
          return true;
        }
        if (!evalConstExpr(e->b, env, b))
          return false;
        v = b != 0 ? 1 : 0;
        return true;
      }
      if (!evalConstExpr(e->b, env, b))
        return false;
      bool uns = e->a->ty && !e->a->ty->plain()->sign;
      u64 ua = (u64)a, ub = (u64)b;
      switch (e->op) {
      case T_PLUS: v = (i64)wrap(ua + ub, e->ty); return true;
      case T_MINUS: v = (i64)wrap(ua - ub, e->ty); return true;
      case T_STAR: v = (i64)wrap(ua * ub, e->ty); return true;
      case T_SLASH:
        if (!b || (!uns && a == INT64_MIN && b == -1))
          return false;
        v = uns ? (i64)wrap(ua / ub, e->ty) : (i64)wrap((u64)(a / b), e->ty);
        return true;
      case T_PERCENT:
        if (!b || (!uns && a == INT64_MIN && b == -1))
          return false;
        v = uns ? (i64)wrap(ua % ub, e->ty) : (i64)wrap((u64)(a % b), e->ty);
        return true;
      case T_AMP: v = (i64)wrap(ua & ub, e->ty); return true;
      case T_PIPE: v = (i64)wrap(ua | ub, e->ty); return true;
      case T_CARET: v = (i64)wrap(ua ^ ub, e->ty); return true;
      case T_SHL: v = (i64)wrap(ua << (ub & 63), e->ty); return true;
      case T_SHR: v = uns ? (i64)wrap(ua >> (ub & 63), e->ty) : (i64)wrap((u64)(a >> (ub & 63)), e->ty); return true;
      case T_EQ: v = a == b; return true;
      case T_NE: v = a != b; return true;
      case T_LT: v = uns ? (ua < ub) : (a < b); return true;
      case T_LE: v = uns ? (ua <= ub) : (a <= b); return true;
      case T_GT: v = uns ? (ua > ub) : (a > b); return true;
      case T_GE: v = uns ? (ua >= ub) : (a >= b); return true;
      default: return false;
      }
    }
    case EK::If: {
      if (!e->st || e->st->k != SK::If)
        return false;
      i64 c = 0;
      if (!evalConstExpr(e->st->e, env, c))
        return false;
      Stmt* br = c ? e->st->then_ : e->st->else_;
      if (!br || br->k != SK::Expr || !br->e)
        return false;
      return evalConstExpr(br->e, env, v);
    }
    case EK::Block: {
      if (!e->st || e->st->k != SK::Block || !e->st->body.n)
        return false;
      u32 n = e->st->body.n;
      for (u32 i = 0; i + 1 < n; i++) {
        i64 dummy = 0;
        bool hasRet = false;
        if (evalConstStmt(e->st->body[i], env, dummy, hasRet) == EvalFlow::Fail)
          return false;
      }
      Stmt* last = e->st->body[n - 1];
      return last->k == SK::Expr && last->e && evalConstExpr(last->e, env, v);
    }
    case EK::Call: {
      Func* fn_ = e->fn ? e->fn : (e->a && e->a->k == EK::Name ? e->a->fn : nullptr);
      if (e->builtin || !fn_ || !fn_->body || env.depth >= 64)
        return false;
      if (fn_->params.n != e->args.n)
        return false;
      Vec<i64> avals;
      for (u32 i = 0; i < e->args.n; i++) {
        i64 av = 0;
        Type* pt = fn_->params[i].var->ty->plain();
        if (!evalConstExpr(e->args[i], env, av)) {
          if ((pt->kind == Type::Struct && pt->sd->fields.n == 0) ||
              (i == 0 && pt->kind == Type::Ptr && pt->elem && pt->elem->plain()->kind == Type::Struct &&
               pt->elem->plain()->sd->fields.n == 0 && e->args[0]->k != EK::Call))
            av = 0;
          else
            return false;
        }
        avals.push(av);
      }
      u32 mark = env.vars.n;
      for (u32 i = 0; i < fn_->params.n; i++)
        env.vars.push(makePair(fn_->params[i].var, avals[i]));
      env.depth++;
      i64 rv_ = 0;
      bool hasRet = false;
      EvalFlow fl = evalConstStmt(fn_->body, env, rv_, hasRet);
      env.depth--;
      env.vars.n = mark;
      if (fl == EvalFlow::Return && hasRet) {
        v = rv_;
        return true;
      }
      if (fl == EvalFlow::Next || (fl == EvalFlow::Return && !hasRet)) {
        v = 0;
        return fn_->ty->elem->plain()->kind == Type::Void;
      }
      return false;
    }
    default: return false;
    }
  }
  static bool evalInt(Expr* e, i64& v) {
    switch (e->k) {
    case EK::Int:
    case EK::Bool: v = (i64)e->ival; return true;
    case EK::Null: v = 0; return true;
    case EK::Index: {
      Expr* base = e->a;
      while (base && (base->k == EK::AddrOf || base->k == EK::Cast))
        base = base->a;
      if (base && base->k == EK::Str) {
        i64 idx = 0;
        if (evalInt(e->b, idx) && idx >= 0) {
          std::string_view sv = strtab.str(base->sym);
          if ((u64)idx <= sv.size()) {
            u8 ch = (u64)idx < sv.size() ? (u8)sv[(size_t)idx] : 0;
            v = (e->ty && e->ty->plain()->sign) ? (i64)(i8)ch : (i64)ch;
            return true;
          }
        }
      }
      return false;
    }
    case EK::Name:
      if (e->var && e->var->value && e->var->value->k == EK::Int) {
        v = (i64)e->var->value->ival;
        return true;
      }
      return false;
    case EK::AddrOf: {
      Address a;
      if (!lvAddress(e->a, a) || a.any())
        return false;
      v = a.off;
      return true;
    }
    case EK::Cast:
      if (e->a->ty->isFloat() || e->ty->isFloat() || !evalInt(e->a, v))
        return false;
      v = (i64)wrap((u64)v, e->ty);
      return true;
    case EK::Call:
    case EK::Block: {
      ConstEnv env;
      return evalConstExpr(e, env, v);
    }
    default: return false;
    }
  }
  // an integer constant expression as its literal; the operators fold theirs
  Expr* fold(Expr* e) {
    e = rv(e);
    i64 v;
    return isInt(e->ty) && e->k != EK::Int && evalInt(e, v) ? num((u64)v, e->ty->plain(), e->loc) : e;
  }
  i64 constInt(const char* what) {
    Loc l = loc();
    Expr* e = fold(conditional());
    if (cxx && e->k != EK::Int && isInt(e->ty)) {
      i64 cv = 0;
      if (cxxEvalConstExpr(e, cv))
        return cv;
    }
    if (e->k != EK::Int || !isInt(e->ty))
      cError(l, "%s has to be an integer constant", what);
    return (i64)e->ival;
  }
  bool isStaticConstExpr(Expr* e) {
    if (!e)
      return true;
    if (e->k == EK::ArrayLit || e->k == EK::StructLit) {
      for (Expr* x : e->args)
        if (x && !isStaticConstExpr(x))
          return false;
      return true;
    }
    e = fold(e);
    if (e->k == EK::Int || e->k == EK::Float)
      return true;
    Address a;
    return e->ty->size() == types.ptrBytes && !e->ty->isFloat() && address(e, a);
  }
  // an initializer of static storage as literals and addresses
  Expr* tryConstant(Expr* raw) {
    u32 savedUneval = unevalDepth;
    jmp_buf jb;
    jmp_buf* prevJmp = cSfinaeJmp;
    cSfinaeJmp = &jb;
    Expr* iv = nullptr;
    if (setjmp(jb) == 0)
      iv = constant(raw);
    cSfinaeJmp = prevJmp;
    unevalDepth = savedUneval;
    return iv;
  }
  Expr* constant(Expr* e) {
    if (cxx && e->k == EK::Name && e->var && e->var->value)
      return constant(e->var->value);
    if (e->k == EK::ArrayLit || e->k == EK::StructLit) {
      for (Expr*& x : e->args)
        if (x)
          x = constant(x);
      return e;
    }
    e = fold(e);
    if (e->k == EK::Int || e->k == EK::Float)
      return e;
    Address a;
    if (e->ty->size() != types.ptrBytes || e->ty->isFloat() || !address(e, a))
      cError(e->loc, "the initializer of a static object has to be constant");
    if (!a.any())
      return num((u64)a.off, e->ty->plain(), e->loc);
    Expr* x = mk(EK::Addr, e->ty, e->loc);
    x->fn = a.fn;
    if (!a.fn)
      x->var = a.var;
    x->sym = a.sym;
    x->ival = (u64)a.off;
    return x;
  }

  // --- operators (6.5) ---
  Expr* binary(Tok op, Expr* a, Expr* b, const Loc& l) {
    if (cxx) {
      if (Expr* ov = cxxTryBinaryOp((u16)op, a, b, l))
        return ov;
      bool aSt = a->ty->plain()->kind == Type::Struct, bSt = b->ty->plain()->kind == Type::Struct;
      if (aSt != bSt) {
        if (aSt) {
          if (Expr* cv = cxxTryConvOp(a, b->ty->plain(), false, l))
            a = cv;
        } else {
          if (Expr* cv = cxxTryConvOp(b, a->ty->plain(), false, l))
            b = cv;
        }
      }
    }
    if (complexElemOf(a->ty) || complexElemOf(b->ty))
      return complexBinary(op, a, b, l);
    if (cxx && (u16)op == C_SPACESHIP) {
      a = promote(a);
      b = promote(b);
      bool fp = a->ty->isFloat() || b->ty->isFloat();
      CxxScope* stdSc = cxxLookupScopeIn(globalNs, strtab.intern("std"));
      Sym ordSym = strtab.intern(fp ? "partial_ordering" : "strong_ordering");
      Ent* ordE = stdSc ? cxxLookupInScope(stdSc, ordSym, true) : nullptr;
      if (!ordE && stdSc)
        ordE = cxxLookupInScope(stdSc, ordSym, false);
      if (!ordE || !ordE->ty || ordE->ty->plain()->kind != Type::Struct)
        cError(l, "'<=>' requires <compare>");
      CStruct* ordS = (CStruct*)ordE->ty->plain()->sd;
      Vec<Stmt*> ss;
      Var* va = newVar(0, a->ty->plain(), l);
      Var* vb = newVar(0, b->ty->plain(), l);
      ss.push(let(va, a, l));
      ss.push(let(vb, b, l));
      Var* res = newVar(0, ordS->ty, l);
      res->mem = true;
      ss.push(let(res, zero(ordS->ty, l), l));
      Type* fty = ordS->fields.n ? ordS->fields[0].ty : types.ti8;
      Var* tmpV = newVar(0, fty, l);
      ss.push(let(tmpV, num(fp ? 2 : 0, fty, l), l));
      Expr* lt = binary(T_LT, nameOf(va, l), nameOf(vb, l), l);
      Expr* gt = binary(T_GT, nameOf(va, l), nameOf(vb, l), l);
      Stmt* ifGt = mkS(SK::If, l);
      ifGt->e = gt;
      ifGt->then_ = store(nameOf(tmpV, l), num(1, fty, l));
      if (fp) {
        Stmt* ifEq = mkS(SK::If, l);
        ifEq->e = binary(T_EQ, nameOf(va, l), nameOf(vb, l), l);
        ifEq->then_ = store(nameOf(tmpV, l), num(0, fty, l));
        ifGt->else_ = ifEq;
      }
      Stmt* ifLt = mkS(SK::If, l);
      ifLt->e = lt;
      ifLt->then_ = store(nameOf(tmpV, l), num((u64)(i64)-1, fty, l));
      ifLt->else_ = ifGt;
      ss.push(ifLt);
      if (ordS->fields.n)
        ss.push(store(field(nameOf(res, l), fty, ordS->fields[0].off, l), nameOf(tmpV, l)));
      Expr* sr = seq(ss, nameOf(res, l));
      sr->cXval = true;
      return sr;
    }
    Type* boolRes = cxx ? types.tbool : types.ti32;
    if (op == T_ANDAND || op == T_OROR) {
      a = isTrue(a);
      bool dead = a->k == EK::Int && (op == T_ANDAND ? !a->ival : a->ival != 0);
      if (dead)
        unevalDepth++;
      b = isTrue(b);
      if (dead)
        unevalDepth--;
      if (a->k == EK::Int)
        return cast((a->ival != 0) == (op == T_ANDAND) ? b : a, boolRes);
      return cast(mkBin(op, a, b, types.tbool, l), boolRes);
    }
    a = promote(a);
    b = promote(b);
    bool rel = op == T_EQ || op == T_NE || op == T_LT || op == T_LE || op == T_GT || op == T_GE;
    if (isPtr(a->ty) || isPtr(b->ty)) {
      if (rel) {
        if (!isPtr(a->ty) || isNullConst(a))
          a = convert(a, b->ty, "comparison");
        else if (!isPtr(b->ty) || isNullConst(b))
          b = convert(b, a->ty, "comparison");
        i64 x, y;
        if (evalInt(a, x) && evalInt(b, y))
          return foldRel(op, x, y, true, l);
        return cast(mkBin(op, a, b, types.tbool, l), boolRes);
      }
      if (op == T_PLUS && isInt(a->ty))
        std::swap(a, b);
      if ((op == T_PLUS || op == T_MINUS) && isPtr(a->ty) && b->ty->isInt())
        return advance(a, b, op == T_MINUS, l);
      if (op == T_MINUS && isPtr(a->ty) && isPtr(b->ty)) {
        bool av = a->ty->kind == Type::Ptr && isVla(a->ty->elem);
        bool bv = b->ty->kind == Type::Ptr && isVla(b->ty->elem);
        if (av || bv) {
          auto vlaCompat = [&](auto& self, Type* x, Type* y) -> bool {
            x = x->plain();
            y = y->plain();
            if (x == y)
              return true;
            if ((isVla(x) || x->kind == Type::Array) && (isVla(y) || y->kind == Type::Array)) {
              if (!isVla(x) && !isVla(y) && x->len != y->len)
                return false;
              return self(self, x->elem, y->elem);
            }
            return x->kind == y->kind && x->size() == y->size() && x->sd == y->sd;
          };
          if (a->ty->kind != Type::Ptr || b->ty->kind != Type::Ptr || !vlaCompat(vlaCompat, a->ty->elem, b->ty->elem))
            cError(l, "the pointers point to different types");
          Type* t = tintptr();
          Expr* d = mkBin(T_MINUS, cast(a, t), cast(b, t), t, l);
          Type* vt = av ? a->ty->elem : b->ty->elem;
          Expr* q = mkBin(T_SLASH, d, cast(vlaSize(vt, l), t), t, l);
          q->exact = true;
          return q;
        }
        u64 es = stride(a->ty, l);
        if (es != stride(b->ty, l))
          cError(l, "the pointers point to different types");
        Type* t = tintptr();
        Expr* d = mkBin(T_MINUS, cast(a, t), cast(b, t), t, l);
        if (es <= 1)
          return d;
        Expr* q = mkBin(T_SLASH, d, num(es, t, l), t, l);
        q->exact = true;
        return q;
      }
      cError(l, "invalid operands %s and %s", tn(a->ty), tn(b->ty));
    }
    if (!a->ty->isNum() || !b->ty->isNum())
      cError(l, "invalid operands %s and %s", tn(a->ty), tn(b->ty));
    bool sh = op == T_SHL || op == T_SHR;
    Type* t = sh ? a->ty->plain() : common(a->ty, b->ty);
    if (t->isFloat() || (sh && b->ty->isFloat())) {
      if (sh || op == T_PERCENT || op == T_AMP || op == T_PIPE || op == T_CARET)
        cError(l, "invalid operands %s and %s", tn(a->ty), tn(b->ty));
    }
    a = cast(a, t);
    b = cast(b, t);
    if (rel) {
      if (a->k == EK::Int && b->k == EK::Int)
        return foldRel(op, (i64)a->ival, (i64)b->ival, !t->sign, l);
      if (a->k == EK::Float && b->k == EK::Float) {
        double x = fval(a), y = fval(b);
        bool r = op == T_EQ ? x == y : op == T_NE ? x != y
                                   : op == T_LT   ? x < y
                                   : op == T_LE   ? x <= y
                                   : op == T_GT   ? x > y
                                                  : x >= y;
        return num(r, boolRes, l);
      }
      return cast(mkBin(op, a, b, types.tbool, l), boolRes);
    }
    if (a->k == EK::Float && b->k == EK::Float) {
      double x = fval(a), y = fval(b);
      if (op == T_PLUS)
        return fnum(x + y, t, l);
      if (op == T_MINUS)
        return fnum(x - y, t, l);
      if (op == T_STAR)
        return fnum(x * y, t, l);
      if (op == T_SLASH && y != 0.0)
        return fnum(x / y, t, l);
    }
    if (a->k == EK::Float && b->k == EK::Float) {
      double x = fval(a), y = fval(b);
      return fnum(op == T_PLUS ? x + y : op == T_MINUS ? x - y
                                     : op == T_STAR    ? x * y
                                                       : x / y,
                  t, l);
    }
    u64 r;
    if (a->k == EK::Int && b->k == EK::Int && foldInt(op, a->ival, b->ival, t, r))
      return num(r, t, l);
    return mkBin(op, a, b, t, l);
  }
  Expr* mkBin(Tok op, Expr* a, Expr* b, Type* t, const Loc& l) {
    Expr* e = mk(EK::Binary, t, l);
    e->op = op;
    e->a = a;
    e->b = b;
    return e;
  }
  Expr* foldRel(Tok op, i64 x, i64 y, bool u, const Loc& l) {
    u64 r = 0;
    foldTokInt(op, (u64)x, (u64)y, 64, !u, r);
    return num(r, cxx ? types.tbool : types.ti32, l);
  }
  // not where the behaviour is undefined
  static bool foldInt(Tok op, u64 x, u64 y, Type* t, u64& r) {
    if ((op == T_SLASH || op == T_PERCENT) && (!y || (t->sign && (i64)y == -1 && (i64)x == INT64_MIN)))
      return false;
    if ((op == T_SHL || op == T_SHR) && y >= t->bits)
      return false;
    return foldTokInt(op, x, y, t->bits, t->sign, r);
  }
  // the size of what a pointer points to; void and functions count bytes
  u64 stride(Type* p, const Loc& l) {
    if (p->kind == Type::Fn || p->elem->kind == Type::Void)
      return 1;
    needComplete(p->elem, l);
    return p->elem->size();
  }
  Expr* advance(Expr* p, Expr* i, bool neg, const Loc& l) {
    Type* t = p->ty->plain();
    if (t->kind == Type::Ptr && isVla(t->elem)) {
      Expr* idx = cast(i, tintptr());
      if (neg)
        idx = unary(T_MINUS, idx, l);
      Expr* off = mkBin(T_STAR, idx, cast(vlaSize(t->elem, l), tintptr()), tintptr(), l);
      Expr* bp = cast(p, types.ptr(types.tu8));
      return retype(addrOf(index(bp, off, l), types.ptr(types.tu8)), t);
    }
    stride(t, l);
    if (neg)
      i = unary(T_MINUS, cast(i, tintptr()), l);
    bool bytes = t->kind == Type::Fn || t->elem->kind == Type::Void;
    if (bytes)
      p = cast(p, types.ptr(types.tu8));
    Expr* r = retype(addrOf(index(p, i, l), p->ty->plain()), t);
    r->cRank = p->cRank;
    r->cPtrConst = p->cPtrConst;
    if (Sym es = getExprEnum(p))
      setExprEnum(r, es);
    return r;
  }
  Expr* index(Expr* a, Expr* i, const Loc& l) {
    Expr* e = mk(EK::Index, a->ty->elem, l);
    e->a = a;
    e->b = i;
    if (a->cRank)
      e->cRank = a->cRank;
    else if (a->k == EK::Str && a->ty->elem->plain() == tchar)
      e->cRank = 3;
    if (Sym es = getExprEnum(a))
      setExprEnum(e, es);
    if (a->ty->kind == Type::Array ? a->cConst : a->cPtrConst)
      e->cConst = true;
    return e;
  }
  Expr* unary(Tok op, Expr* e, const Loc& l) {
    if (cxx) {
      const char* on = op == T_MINUS ? "operator-" : op == T_BANG ? "operator!"
                                                 : op == T_TILDE  ? "operator~"
                                                                  : nullptr;
      if (on)
        if (Expr* ov = cxxTryUnaryOp(on, e, false, l))
          return ov;
    }
    if (Type* ce = complexElemOf(e->ty)) {
      if (op == T_BANG)
        return cast(mkBin(T_EQ, isTrue(e), num(0, types.tbool, l), types.tbool, l), cxx ? types.tbool : types.ti32);
      Vec<Stmt*> ss;
      Var* tv = newVar(0, e->ty->plain(), l);
      tv->mem = true;
      ss.push(let(tv, rv(e), l));
      Expr* re = field(nameOf(tv, l), ce, 0, l);
      Expr* im = field(nameOf(tv, l), ce, ce->size(), l);
      if (op == T_MINUS) {
        re = unary(T_MINUS, re, l);
        im = unary(T_MINUS, im, l);
      } else if (op == T_TILDE) {
        im = unary(T_MINUS, im, l);
      } else {
        cError(l, "invalid operand %s", tn(e->ty));
      }
      Var* rv_ = newVar(0, e->ty->plain(), l);
      rv_->mem = true;
      ss.push(let(rv_, nullptr, l));
      ss.push(store(field(nameOf(rv_, l), ce, 0, l), re));
      ss.push(store(field(nameOf(rv_, l), ce, ce->size(), l), im));
      return seq(ss, nameOf(rv_, l));
    }
    e = op == T_BANG ? isTrue(e) : promote(e);
    if (op != T_BANG && (!e->ty->isNum() || (op == T_TILDE && e->ty->isFloat())))
      cError(l, "invalid operand %s", tn(e->ty));
    Type* t = op == T_BANG ? types.tbool : e->ty->plain();
    Type* boolRes = cxx ? types.tbool : types.ti32;
    if (e->k == EK::Float)
      return fnum(-fval(e), t, l);
    if (e->k == EK::Int) {
      u64 v = e->ival;
      return num(op == T_MINUS ? 0 - v : op == T_TILDE ? ~v
                                                       : !v,
                 op == T_BANG ? boolRes : t, l);
    }
    Expr* x = mk(EK::Unary, t, l);
    x->op = op;
    x->a = e;
    return op == T_BANG ? cast(x, boolRes) : x;
  }

  // an lvalue that can be read and written without evaluating it twice
  Expr* once(Expr* e, Vec<Stmt*>& ss) {
    if (isBits(e)) {
      BitRef r = bitRefs[(u32)e->ival];
      if (r.byByte && r.unit->ty->kind == Type::Ptr) {
        if (r.unit->k != EK::Name) {
          Var* p = newVar(0, r.unit->ty->plain(), r.unit->loc);
          ss.push(let(p, r.unit, r.unit->loc));
          r.unit = nameOf(p, r.unit->loc);
        }
      } else {
        r.unit = once(r.unit, ss);
      }
      return bitRef(r, e);
    }
    if (e->k == EK::Name)
      return e;
    if (e->k == EK::Field && e->a->ty->kind != Type::Ptr) {
      Expr* b = once(e->a, ss);
      if (b == e->a)
        return e;
      Expr* f = mk(EK::Field, e->ty, e->loc);
      f->ival = e->ival;
      f->sym = e->sym;
      f->a = b;
      f->cRank = e->cRank;
      f->cConst = e->cConst;
      f->cPtrConst = e->cPtrConst;
      if (Sym es = getExprEnum(e))
        setExprEnum(f, es);
      return f;
    }
    Var* p = newVar(0, ptrTo(e->ty), e->loc);
    ss.push(let(p, addrOf(e, p->ty), e->loc));
    Expr* d = deref(nameOf(p, e->loc), e->loc);
    d->cRank = e->cRank;
    d->cConst = e->cConst;
    d->cPtrConst = e->cPtrConst;
    if (Sym es = getExprEnum(e))
      setExprEnum(d, es);
    return d;
  }
  Expr* bitRef(const BitRef& r, Expr* like) {
    Expr* f = mk(EK::Field, like->ty, like->loc);
    f->op = T_COLON;
    f->ival = bitRefs.n;
    f->a = like->a;
    bitRefs.push(r);
    return f;
  }
  // l = v, v converted to l's type
  Stmt* store(Expr* l, Expr* v) {
    Stmt* s = mkS(SK::Assign, l->loc);
    if (!isBits(l)) {
      s->lhs = l;
      s->e = v;
      return s;
    }
    const BitRef r = bitRefs[(u32)l->ival];
    if (r.byByte) {
      Vec<Stmt*> ss;
      Expr* base = r.unit;
      if (base->ty->kind == Type::Ptr) {
        if (base->k != EK::Name) {
          Var* p = newVar(0, base->ty->plain(), base->loc);
          ss.push(let(p, base, base->loc));
          base = nameOf(p, base->loc);
        }
      } else {
        base = once(base, ss);
      }
      u32 n = r.bits > 32 ? 64 : 32;
      Type* ut = n == 64 ? types.tu64 : types.tu32;
      Type* bt = r.vol ? types.volat(types.tu8) : types.tu8;
      Var* vv = newVar(0, ut, l->loc);
      ss.push(let(vv, cast(v, ut), l->loc));
      u64 b0 = r.shift / 8, b1 = (r.shift + r.bits - 1) / 8;
      for (u64 b = b0; b <= b1; b++) {
        u32 lo = b == b0 ? r.shift % 8 : 0;
        u32 hi = b == b1 ? (r.shift + r.bits - 1) % 8 : 7;
        u32 cnt = hi - lo + 1;
        u32 bsh = T.bigEndian ? 7 - hi : lo;
        u32 vpos = T.bigEndian ? (r.shift + r.bits) - (u32)(b * 8 + hi + 1) : (u32)(b * 8 + lo) - r.shift;
        u8 bmask = (u8)(((1u << cnt) - 1) << bsh);
        Expr* piece = shift(T_SHR, nameOf(vv, l->loc), vpos);
        if (bsh)
          piece = shift(T_SHL, piece, bsh);
        Expr* dst = field(field(base, bitUnitUnion(1), b, l->loc), bt, 0, l->loc);
        Stmt* st = mkS(SK::Assign, l->loc);
        st->lhs = dst;
        if (bmask == 0xff) {
          st->e = cast(piece, types.tu8);
        } else {
          Expr* keep = mkBin(T_AMP, dst, num((u8)~bmask, types.tu8, l->loc), types.tu8, l->loc);
          Expr* put = mkBin(T_AMP, cast(piece, types.tu8), num(bmask, types.tu8, l->loc), types.tu8, l->loc);
          st->e = mkBin(T_PIPE, keep, put, types.tu8, l->loc);
        }
        ss.push(st);
      }
      Stmt* blk = mkS(SK::Block, l->loc);
      blk->body = A.slice(ss);
      return blk;
    }
    Type* u = r.unit->ty->plain();
    u64 mask = (r.bits < 64 ? 1ull << r.bits : 0) - 1;
    Vec<Stmt*> ss;
    Expr* unit = once(r.unit, ss);
    Expr* keep = mkBin(T_AMP, unit, num(~(mask << r.shift), u, l->loc), u, l->loc);
    Expr* put = mkBin(T_AMP, cast(v, u), num(mask, u, l->loc), u, l->loc);
    put = shift(T_SHL, put, r.shift);
    s->lhs = unit;
    s->e = mkBin(T_PIPE, keep, put, u, l->loc);
    if (!ss.n)
      return s;
    ss.push(s);
    Stmt* b = mkS(SK::Block, l->loc);
    b->body = A.slice(ss);
    return b;
  }
  void modifiable(Expr* l) {
    if (!isLval(l) || l->ty->kind == Type::Array)
      cError(l->loc, "not a modifiable lvalue");
    needComplete(l->ty, l->loc);
    Expr* r = l;
    while ((r->k == EK::Field || r->k == EK::Index) && r->a && !isPtr(r->a->ty))
      r = r->a;
    if (r->k == EK::Name && r->var && !r->var->mut)
      cError(l->loc, "assignment to read-only variable");
  }
  // C11 _Atomic objects (6.2.6.1, 7.17.7): scalars of 1, 2, 4 or 8 bytes whose
  // loads, stores and compound assignments are sequentially consistent
  Vec<Type*> complexKeys, complexVals;
  static Type* complexElemOf(Type* t) {
    if (!t)
      return nullptr;
    t = t->plain();
    return t->kind == Type::Struct && t->sd ? ((CStruct*)t->sd)->complexElem : nullptr;
  }
  Type* complexType(Type* elem, const Loc& l) {
    elem = elem->plain();
    for (u32 i = 0; i < complexKeys.n; i++)
      if (complexKeys[i] == elem)
        return complexVals[i];
    CStruct* cs = A.make<CStruct>();
    cs->name = strtab.internf("__complex_%u", complexKeys.n);
    cs->loc = l;
    cs->complexElem = elem;
    Type* ct = types.A.make<Type>();
    ct->kind = Type::Struct;
    ct->sd = cs;
    cs->ty = ct;
    u64 esz = elem->size(), eal = elem->align();
    Vec<Field> fs;
    Field f0, f1;
    f0.name = strtab.intern("__re");
    f0.ty = elem;
    f0.off = 0;
    f1.name = strtab.intern("__im");
    f1.ty = elem;
    f1.off = esz;
    fs.push(f0);
    fs.push(f1);
    cs->fields = A.slice(fs);
    Member_ m0, m1;
    m0.name = f0.name;
    m0.loc = l;
    m0.ty = elem;
    m0.off = 0;
    m0.field = 0;
    m1.name = f1.name;
    m1.loc = l;
    m1.ty = elem;
    m1.off = esz;
    m1.field = 1;
    cs->members.push(m0);
    cs->members.push(m1);
    cs->size = esz * 2;
    cs->align = eal;
    cs->state = 2;
    complexKeys.push(elem);
    complexVals.push(ct);
    return ct;
  }
  Expr* makeComplex(Expr* e, Type* ct, Type* te, const Loc& l) {
    e = rv(e);
    if (e->ty->plain() == ct)
      return e;
    Vec<Stmt*> ss;
    Expr *re = nullptr, *im = nullptr;
    if (Type* fe = complexElemOf(e->ty)) {
      Var* tv = newVar(0, e->ty->plain(), l);
      tv->mem = true;
      ss.push(let(tv, e, l));
      re = cast(field(nameOf(tv, l), fe, 0, l), te);
      im = cast(field(nameOf(tv, l), fe, fe->size(), l), te);
    } else {
      re = cast(e, te);
      im = te->isFloat() ? fnum(0.0, te, l) : num(0, te, l);
    }
    Var* rv_ = newVar(0, ct, l);
    rv_->mem = true;
    ss.push(let(rv_, nullptr, l));
    ss.push(store(field(nameOf(rv_, l), te, 0, l), re));
    ss.push(store(field(nameOf(rv_, l), te, te->size(), l), im));
    return seq(ss, nameOf(rv_, l));
  }
  Expr* complexBinary(Tok op, Expr* a, Expr* b, const Loc& l) {
    Type* ae = complexElemOf(a->ty);
    Type* be = complexElemOf(b->ty);
    Type* ce = ae && be ? common(ae, be) : ae ? common(ae, b->ty->plain())
                                              : common(a->ty->plain(), be);
    Type* ct = complexType(ce, l);
    Vec<Stmt*> ss;
    Var* va = newVar(0, ct, l);
    va->mem = true;
    ss.push(let(va, makeComplex(a, ct, ce, l), l));
    Var* vb = newVar(0, ct, l);
    vb->mem = true;
    ss.push(let(vb, makeComplex(b, ct, ce, l), l));
    Expr* ar = field(nameOf(va, l), ce, 0, l);
    Expr* ai = field(nameOf(va, l), ce, ce->size(), l);
    Expr* br = field(nameOf(vb, l), ce, 0, l);
    Expr* bi = field(nameOf(vb, l), ce, ce->size(), l);
    if (op == T_EQ || op == T_NE) {
      Expr* cr = binary(op, ar, br, l);
      Expr* ci = binary(op, ai, bi, l);
      Expr* res = mkBin(op == T_EQ ? T_ANDAND : T_OROR, isTrue(cr), isTrue(ci), types.tbool, l);
      return seq(ss, cast(res, cxx ? types.tbool : types.ti32));
    }
    Expr *rr = nullptr, *ri = nullptr;
    if (op == T_PLUS || op == T_MINUS) {
      rr = binary(op, ar, br, l);
      ri = binary(op, ai, bi, l);
    } else if (op == T_STAR) {
      rr = binary(T_MINUS, binary(T_STAR, ar, br, l), binary(T_STAR, ai, bi, l), l);
      ri = binary(T_PLUS, binary(T_STAR, ar, bi, l), binary(T_STAR, ai, br, l), l);
    } else if (op == T_SLASH) {
      Var* d = newVar(0, ce, l);
      ss.push(let(d, binary(T_PLUS, binary(T_STAR, br, br, l), binary(T_STAR, bi, bi, l), l), l));
      rr = binary(T_SLASH, binary(T_PLUS, binary(T_STAR, ar, br, l), binary(T_STAR, ai, bi, l), l), nameOf(d, l), l);
      ri = binary(T_SLASH, binary(T_MINUS, binary(T_STAR, ai, br, l), binary(T_STAR, ar, bi, l), l), nameOf(d, l), l);
    } else {
      cError(l, "invalid complex operator");
    }
    Var* rv_ = newVar(0, ct, l);
    rv_->mem = true;
    ss.push(let(rv_, nullptr, l));
    ss.push(store(field(nameOf(rv_, l), ce, 0, l), rr));
    ss.push(store(field(nameOf(rv_, l), ce, ce->size(), l), ri));
    return seq(ss, nameOf(rv_, l));
  }
  Type* atomicType(Type* t, const Loc& l) {
    Type* p = t->plain();
    u64 s = p->isNum() || p->kind == Type::Bool || p->kind == Type::Ptr ? p->size() : 0;
    if (!s || s > 8 || (s & (s - 1)))
      cError(l, "'_Atomic' %s is not supported yet", tn(t));
    return types.volat(t, true);
  }
  // the object's bits as an unsigned integer and back
  Type* atomRep(Type* t) {
    u64 s = t->size();
    return s == 1 ? types.tu8 : s == 2 ? types.tu16
                            : s == 4   ? types.tu32
                                       : types.tu64;
  }
  Expr* atomBits(Expr* v, Type* to) {
    if (!v->ty->isFloat() && !to->isFloat())
      return cast(v, to);
    Vec<Expr*> aa;
    aa.push(v);
    Expr* b = mk(EK::Call, to, v->loc);
    b->builtin = BI_BITCAST;
    b->args = A.slice(aa);
    return b;
  }
  Expr* atomCall(Builtin bi, Type* t, Expr* p, Expr* a, Expr* b, const Loc& l) {
    Vec<Expr*> aa;
    aa.push(p);
    if (a)
      aa.push(a);
    if (b)
      aa.push(b);
    Expr* e = mk(EK::Call, t, l);
    e->builtin = bi;
    e->args = A.slice(aa);
    return e;
  }
  Stmt* atomFence(const Loc& l) { return exprStmt(atomCall(BI_ATOMIC_FENCE, types.tvoid, nullptr, nullptr, nullptr, l)); }
  // the object at pointer p of type t: through the lock where wider than the
  // word, else a load between fences
  Expr* atomLoad(Expr* p, Type* t, const Loc& l) {
    Type* r = atomRep(t);
    if (t->size() > types.ptrBytes || ((T.features & FT_ATOMIC_CALLS) && t->size() > 1))
      return atomBits(atomCall(BI_ATOMIC_LOAD, r, retype(p, types.ptr(r)), nullptr, nullptr, l), t);
    Vec<Stmt*> ss;
    ss.push(atomFence(l));
    Var* v = newVar(0, t, l);
    ss.push(let(v, deref(retype(p, types.ptr(types.volat(t))), l), l));
    ss.push(atomFence(l));
    return seq(ss, nameOf(v, l));
  }
  Expr* atomicAssign(Expr* l, Expr* r, const Loc& at_) {
    Type* t = l->ty->plain();
    r = convert(r, t, "assignment");
    Vec<Stmt*> ss;
    Var* v = newVar(0, t, at_);
    ss.push(let(v, r, at_));
    Expr* p = addrOf(l, types.ptr(l->ty));
    Type* rt = atomRep(t);
    if (t->size() >= 4 || t->size() > types.ptrBytes || (T.features & FT_ATOMIC_CALLS)) {
      ss.push(exprStmt(retypeVoid(atomCall(BI_ATOMIC_XCHG, rt, retype(p, types.ptr(rt)), atomBits(nameOf(v, at_), rt), nullptr, at_))));
    } else {
      ss.push(atomFence(at_));
      ss.push(store(deref(retype(p, types.ptr(types.volat(t))), at_), nameOf(v, at_)));
      ss.push(atomFence(at_));
    }
    return seq(ss, nameOf(v, at_));
  }
  // *p op= x on the object of type t at p (T_TILDE: GCC's nand, ~(old & x)),
  // the old value (post) or the new: integers' + - | & ^ by the fetch
  // operations, the others by a compare-exchange loop of the object's bits
  Expr* atomRmw(Tok op, Expr* p, Type* t, Expr* x, bool post, const Loc& at_) {
    Type* rt = atomRep(t);
    Vec<Stmt*> ss;
    Var* pv = newVar(0, types.ptr(rt), at_);
    ss.push(let(pv, retype(p, types.ptr(rt)), at_));
    Var* xv = newVar(0, x->ty->plain(), at_);
    ss.push(let(xv, x, at_));
    if (t->isInt() && x->ty->plain()->isInt() && (op == T_PLUS || op == T_MINUS || op == T_PIPE || op == T_AMP || op == T_CARET)) {
      Expr* val = cast(nameOf(xv, at_), t);
      if (op == T_MINUS)
        val = cast(unary(T_MINUS, val, at_), t);
      Builtin bi = op == T_PIPE ? BI_ATOMIC_OR : op == T_AMP ? BI_ATOMIC_AND
                                             : op == T_CARET ? BI_ATOMIC_XOR
                                                             : BI_ATOMIC_ADD;
      Var* old = newVar(0, t, at_);
      ss.push(let(old, atomCall(bi, t, retype(nameOf(pv, at_), types.ptr(t)), val, nullptr, at_), at_));
      return seq(ss, post ? nameOf(old, at_) : cast(binary(op, nameOf(old, at_), nameOf(xv, at_), at_), t));
    }
    // old = *p; do { nw = old op x; got = cas(p, old, nw); again = got != old; old = got; } while (again)
    Var *old = newVar(0, rt, at_), *nw = newVar(0, t, at_), *got = newVar(0, rt, at_), *again = newVar(0, types.tbool, at_);
    ss.push(let(old, deref(retype(nameOf(pv, at_), types.ptr(types.volat(rt))), at_), at_));
    ss.push(let(nw, nullptr, at_));
    ss.push(let(got, nullptr, at_));
    ss.push(let(again, nullptr, at_));
    Vec<Stmt*> body;
    Expr* ot = atomBits(nameOf(old, at_), t);
    Expr* v = op == T_TILDE ? unary(T_TILDE, binary(T_AMP, ot, nameOf(xv, at_), at_), at_) : binary(op, ot, nameOf(xv, at_), at_);
    body.push(store(nameOf(nw, at_), convert(v, t, "assignment")));
    body.push(store(nameOf(got, at_), atomCall(BI_ATOMIC_CMPXCHG, rt, nameOf(pv, at_), nameOf(old, at_), atomBits(nameOf(nw, at_), rt), at_)));
    body.push(store(nameOf(again, at_), binary(T_NE, nameOf(got, at_), nameOf(old, at_), at_)));
    body.push(store(nameOf(old, at_), nameOf(got, at_)));
    Stmt* b = mkS(SK::Block, at_);
    b->body = A.slice(body);
    Stmt* loop = mkS(SK::While, at_);
    loop->tail = true;
    loop->then_ = b;
    loop->e = nameOf(again, at_);
    ss.push(loop);
    return seq(ss, post ? atomBits(nameOf(old, at_), t) : nameOf(nw, at_));
  }
  Expr* atomicUpdate(Tok op, Expr* l, Expr* r, bool post, const Loc& at_) {
    return atomRmw(op, addrOf(l, types.ptr(l->ty)), l->ty->plain(), rv(r), post, at_);
  }
  // GCC's __atomic and __sync builtins (GCC manual, "Built-in Functions for
  // Memory Model Aware Atomic Operations" and "Legacy __sync Built-in
  // Functions"), at the name's '('; nullptr for other names. Every order is
  // sequentially consistent except the loads' and stores' relaxed, acquire
  // and release.
  // __c11_atomic_fetch_add and _sub (stdatomic.h's) scale pointers' operands.
  Expr* atomicBuiltin(std::string_view s, const Loc& l) {
    bool sync = s.substr(0, 7) == "__sync_", c11 = s.substr(0, 13) == "__c11_atomic_";
    if (!sync && !c11 && s.substr(0, 9) != "__atomic_")
      return nullptr;
    std::string_view n = s.substr(sync ? 7 : c11 ? 13
                                                 : 9);
    // fetch_OP and OP_fetch (__sync_: fetch_and_OP and OP_and_fetch)
    static const struct {
      const char* name;
      Tok op;
    } ops[] = {{"add", T_PLUS}, {"sub", T_MINUS}, {"and", T_AMP}, {"or", T_PIPE}, {"xor", T_CARET}, {"nand", T_TILDE}};
    std::string_view pre = sync ? "fetch_and_" : "fetch_", suf = sync ? "_and_fetch" : "_fetch";
    Tok op = T_EOF;
    bool post = false;
    for (auto& o : ops) {
      std::string_view on = o.name;
      if (n.size() == pre.size() + on.size() && n.substr(0, pre.size()) == pre && n.substr(pre.size()) == on)
        op = o.op, post = true;
      if (n.size() == on.size() + suf.size() && n.substr(0, on.size()) == on && n.substr(on.size()) == suf)
        op = o.op;
    }
    static const char* const atomicNames[] = {"load_n", "load", "store_n", "store", "exchange_n", "exchange", "compare_exchange_n", "compare_exchange", "test_and_set", "clear", "always_lock_free", "is_lock_free"};
    static const char* const syncNames[] = {"val_compare_and_swap", "bool_compare_and_swap", "lock_test_and_set", "lock_release"};
    bool known = op != T_EOF && (!c11 || (post && (op == T_PLUS || op == T_MINUS)));
    for (const char* x : atomicNames)
      known |= !sync && !c11 && n == x;
    for (const char* x : syncNames)
      known |= sync && n == x;
    if (!known)
      return nullptr;
    at++;
    expect(T_LPAREN);
    auto arg = [&]() {
      expect(T_COMMA);
      return assignment();
    };
    Vec<Stmt*> side;
    auto evalSide = [&](Expr* e) {
      i64 v = 0;
      if (!evalInt(e, v))
        side.push(exprStmt(rv(e)));
      return v;
    };
    auto order = [&]() {
      Expr* e = arg();
      i64 mo = 5;
      if (!evalInt(e, mo)) {
        side.push(exprStmt(rv(e)));
        mo = 5;
      }
      return mo;
    };
    auto done = [&](Expr* e) {
      expect(T_RPAREN);
      return side.n ? seq(side, e) : e;
    };
    if (n == "always_lock_free" || n == "is_lock_free") {
      i64 sz = constInt("a size");
      unevalDepth++;
      arg();
      unevalDepth--;
      bool lf = sz > 0 && (u64)sz <= types.ptrBytes && !(sz & (sz - 1)) && (T.features & (FT_ATOMIC | FT_CAS));
      return done(num(lf, types.tbool, l));
    }
    Expr* p = rv(assignment());
    if (!isPtr(p->ty))
      cError(p->loc, "expected pointer in atomic builtin");
    if (n == "test_and_set" || n == "clear")
      p = retype(p, types.ptr(types.tu8));
    Type* vt = p->ty->plain()->elem->plain();
    u64 vs = vt->size();
    bool word = (vt->isInt() || vt->kind == Type::Ptr || vt->kind == Type::Bool) && vs && vs <= 8 && !(vs & (vs - 1));
    bool scalar = word || (vt->isFloat() && vs && vs <= 8 && !(vs & (vs - 1)));
    if (n == "load_n") {
      if (!scalar)
        cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
      return done(atomBuiltinLoad(p, vt, order(), l));
    }
    if (n == "store_n") {
      if (!scalar)
        cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
      Expr* v = convert(arg(), vt, "argument");
      return done(atomBuiltinStore(p, vt, v, order(), l));
    }
    if (n == "clear")
      return done(atomBuiltinStore(p, vt, num(0, vt, l), order(), l));
    if (n == "lock_release") {
      if (!word)
        cError(p->loc, "atomic builtin requires an integer or pointer operand of 1, 2, 4 or 8 bytes");
      return done(atomBuiltinStore(p, vt, num(0, vt, l), 3, l));
    }
    // the generic forms: values through pointers
    auto ptrArg = [&]() {
      Expr* e = rv(arg());
      if (!isPtr(e->ty))
        cError(e->loc, "expected pointer in __atomic_%.*s", (int)n.size(), n.data());
      needComplete(e->ty->plain()->elem, e->loc);
      return e;
    };
    auto val = [&]() { return deref(ptrArg(), l); };
    if (n == "load") {
      if (!scalar)
        cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
      Expr* r = ptrArg();
      i64 mo = order();
      return done(retypeVoid(assign(deref(r, l), atomBuiltinLoad(p, vt, mo, l), l)));
    }
    if (n == "store") {
      if (!scalar)
        cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
      Expr* v = convert(val(), vt, "argument");
      return done(atomBuiltinStore(p, vt, v, order(), l));
    }
    if (n == "exchange_n" || n == "exchange" || n == "lock_test_and_set" || n == "test_and_set") {
      if (n == "exchange_n" || n == "exchange" ? !scalar : !word)
        cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
      Expr* v = n == "exchange" ? convert(val(), vt, "argument") : n == "test_and_set" ? num(1, vt, l)
                                                                                       : convert(arg(), vt, "argument");
      Expr* r = n == "exchange" ? ptrArg() : nullptr;
      if (!sync)
        order();
      Type* rt = vt->isFloat() ? atomRep(vt) : vt;
      Expr* x = atomCall(BI_ATOMIC_XCHG, rt, vt->isFloat() ? retype(p, types.ptr(rt)) : p, atomBits(v, rt), nullptr, l);
      if (vt->isFloat())
        x = atomBits(x, vt);
      if (r)
        return done(retypeVoid(assign(deref(r, l), x, l)));
      return done(n == "test_and_set" ? cast(x, types.tbool) : x);
    }
    if (n == "compare_exchange_n" || n == "compare_exchange") {
      if (!scalar)
        cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
      Expr* ep = ptrArg();
      Expr* des = n == "compare_exchange" ? val() : convert(arg(), vt, "argument");
      evalSide(arg());  // weak
      order();
      order();
      // old = cas(p, *ep, des); if (old != *ep) *ep = old; old == *ep
      Type* rt = vt->isFloat() ? atomRep(vt) : vt;
      Vec<Stmt*> ss;
      Var* pv = newVar(0, types.ptr(rt), l);
      Var* ev = newVar(0, ep->ty->plain(), l);
      ss.push(let(pv, vt->isFloat() ? retype(p, types.ptr(rt)) : p, l));
      ss.push(let(ev, ep, l));
      Var* exp = newVar(0, rt, l);
      ss.push(let(exp, atomBits(convert(deref(nameOf(ev, l), l), vt, "argument"), rt), l));
      Var* old = newVar(0, rt, l);
      ss.push(let(old, atomCall(BI_ATOMIC_CMPXCHG, rt, nameOf(pv, l), nameOf(exp, l), atomBits(convert(des, vt, "argument"), rt), l), l));
      Var* ok = newVar(0, types.tbool, l);
      ss.push(let(ok, isTrue(binary(T_EQ, nameOf(old, l), nameOf(exp, l), l)), l));
      Stmt* ifs = mkS(SK::If, l);
      ifs->e = isTrue(binary(T_NE, nameOf(old, l), nameOf(exp, l), l));
      ifs->then_ = exprStmt(assign(deref(nameOf(ev, l), l), atomBits(nameOf(old, l), vt), l));
      ss.push(ifs);
      return done(seq(ss, nameOf(ok, l)));
    }
    if (!word)
      cError(p->loc, "atomic builtin requires an integer or pointer operand of 1, 2, 4 or 8 bytes");
    if (n == "val_compare_and_swap" || n == "bool_compare_and_swap") {
      Expr* exp = convert(arg(), vt, "argument");
      Expr* des = convert(arg(), vt, "argument");
      expect(T_RPAREN);
      Vec<Stmt*> ss;
      Var* ev = newVar(0, vt, l);
      ss.push(let(ev, exp, l));
      Expr* cas = atomCall(BI_ATOMIC_CMPXCHG, vt, p, nameOf(ev, l), des, l);
      return seq(ss, n == "bool_compare_and_swap" ? binary(T_EQ, cas, nameOf(ev, l), l) : cas);
    }
    // the fetch operations; pointers add and subtract bytes, unscaled (as
    // if of type uintptr_t), except __c11_atomic_'s elements
    Expr* v = arg();
    if (!sync)
      order();
    if (vt->kind == Type::Ptr) {
      Expr* d = convert(v, tintptr(), "argument");
      if (c11)
        d = binary(T_STAR, d, num(stride(vt, l), tintptr(), l), l);
      return done(cast(atomRmw(op, p, tuintptr(), d, post, l), vt));
    }
    return done(atomRmw(op, p, vt, convert(v, vt, "argument"), post, l));
  }
  // __atomic_load_n's and __atomic_store_n's: through the lock where wider
  // than the word, seq_cst stores of words and every store where the
  // operations take a lock exchanges, else accesses between the fences of
  // their order
  Expr* atomBuiltinLoad(Expr* p, Type* vt, i64 mo, const Loc& l) {
    if (vt->size() > types.ptrBytes || ((T.features & FT_ATOMIC_CALLS) && vt->size() > 1)) {
      Type* rt = vt->isFloat() ? atomRep(vt) : vt;
      Expr* r = atomCall(BI_ATOMIC_LOAD, rt, vt->isFloat() ? retype(p, types.ptr(rt)) : p, nullptr, nullptr, l);
      return vt->isFloat() ? atomBits(r, vt) : r;
    }
    Expr* ld = deref(retype(p, types.ptr(types.volat(vt))), l);
    if (mo == 0)
      return ld;
    Vec<Stmt*> ss;
    if (mo >= 5)
      ss.push(atomFence(l));
    Var* res = newVar(0, vt, l);
    ss.push(let(res, ld, l));
    ss.push(atomFence(l));
    return seq(ss, nameOf(res, l));
  }
  Expr* atomBuiltinStore(Expr* p, Type* vt, Expr* v, i64 mo, const Loc& l) {
    if ((mo >= 5 && vt->size() >= 4) || vt->size() > types.ptrBytes || (T.features & FT_ATOMIC_CALLS)) {
      Type* rt = vt->isFloat() ? atomRep(vt) : vt;
      return retypeVoid(atomCall(BI_ATOMIC_XCHG, rt, vt->isFloat() ? retype(p, types.ptr(rt)) : p, atomBits(v, rt), nullptr, l));
    }
    Vec<Stmt*> ss;
    if (mo != 0)
      ss.push(atomFence(l));
    ss.push(exprStmt(assign(deref(retype(p, types.ptr(types.volat(vt))), l), v, l)));
    if (mo >= 5)
      ss.push(atomFence(l));
    Stmt* bl = mkS(SK::Block, l);
    bl->body = A.slice(ss);
    Expr* e = mk(EK::Block, types.tvoid, l);
    e->st = bl;
    return e;
  }
  Expr* assign(Expr* l, Expr* r, const Loc& at_) {
    modifiable(l);
    if (l->ty->atom)
      return atomicAssign(l, r, at_);
    r = convert(r, l->ty, "assignment");
    Vec<Stmt*> ss;
    l = once(l, ss);
    if (l->ty->kind == Type::Struct || (cxx && !isBits(l))) {
      ss.push(store(l, r));
      ss.back()->loc = at_;
      return seq(ss, l);
    }
    Var* v = newVar(0, l->ty->plain(), at_);
    ss.push(let(v, r, at_));
    ss.push(store(l, nameOf(v, at_)));
    ss.back()->loc = at_;
    Expr* x = nameOf(v, at_);
    x->cRank = l->cRank;
    x->cPtrConst = l->cPtrConst;
    if (Sym es = getExprEnum(l))
      setExprEnum(x, es);
    if (isBits(l)) {
      // the value is the one stored
      const BitRef& b = bitRefs[(u32)l->ival];
      u32 n = v->ty->kind == Type::Bool ? 0 : v->ty->bits;
      if (n > b.bits)
        x = cast(shift(T_SHR, cast(shift(T_SHL, cast(x, n > 32 ? types.tu64 : types.tu32), (n > 32 ? 64 : 32) - b.bits), v->ty->sign ? (n > 32 ? types.ti64 : types.ti32) : (n > 32 ? types.tu64 : types.tu32)), (n > 32 ? 64 : 32) - b.bits), v->ty);
    }
    return seq(ss, x);
  }
  // l op= r; post: the value is the one before
  Expr* update(Tok op, Expr* l, Expr* r, bool post, const Loc& at_) {
    modifiable(l);
    if (l->ty->atom)
      return atomicUpdate(op, l, r, post, at_);
    Vec<Stmt*> ss;
    l = once(l, ss);
    Expr* old = rv(l);
    if (post) {
      Var* v = newVar(0, l->ty->plain(), at_);
      ss.push(let(v, old, at_));
      old = nameOf(v, at_);
      old->cRank = l->cRank;
      old->cPtrConst = l->cPtrConst;
      if (Sym es = getExprEnum(l))
        setExprEnum(old, es);
    }
    Expr* x = assign(l, binary(op, old, r, at_), at_);
    if (!post && !ss.n)
      return x;
    if (!post)
      return seq(ss, x);
    ss.push(exprStmt(x));
    dropValue(ss.back());
    Expr* pr = seq(ss, old);
    pr->cXval = true;
    return pr;
  }
  // a statement's expression without its value
  static void dropValue(Stmt* s) {
    while (s->k == SK::Expr && s->e->k == EK::Block) {
      if (s->e->ty && s->e->ty->plain()->kind == Type::Struct && s->e->ty->plain()->sd->dtor)
        return;
      Stmt* b = s->e->st;
      bool tail = b->tail;
      *s = *b;
      s->tail = false;
      s->ty = nullptr;
      if (!tail || !s->body.n)
        return;
      Stmt* last = s->body[s->body.n - 1];
      last->tail = false;
      last->ty = nullptr;
      if (last->e->k == EK::Name) {
        s->body.n--;
        return;
      }
      s = last;
    }
  }

  Expr* select(Expr* c, Expr* a, Expr* b, const Loc& l) {
    if (cxx && isLval(a) && isLval(b) && a->cXval == b->cXval && a->ty->plain() == b->ty->plain() && !isBits(a) &&
        !isBits(b)) {
      Type* pt = types.ptr(a->ty->plain());
      Expr* p = select(c, addrOf(a, pt), addrOf(b, pt), l);
      Expr* d = deref(p, l);
      d->cConst = a->cConst || b->cConst || a->k == EK::Str || b->k == EK::Str;
      d->cPtrConst = a->cPtrConst || b->cPtrConst;
      d->cXval = a->cXval && b->cXval;
      if (a->cRank || b->cRank)
        d->cRank = a->cRank ? a->cRank : b->cRank;
      return d;
    }
    c = isTrue(c);
    bool known = c->k == EK::Int;
    if (known && !c->ival)
      unevalDepth++;
    a = rv(a);
    if (known && !c->ival)
      unevalDepth--;
    if (known && c->ival)
      unevalDepth++;
    b = rv(b);
    if (known && c->ival)
      unevalDepth--;
    Type *x = a->ty->plain(), *y = b->ty->plain(), *t;
    Sym enumA = getExprEnum(a);
    if (!enumA && a->k == EK::Int && a->sym)
      enumA = a->sym;
    Sym enumB = getExprEnum(b);
    if (!enumB && b->k == EK::Int && b->sym)
      enumB = b->sym;
    Sym sameEnum = (enumA && enumA == enumB && x == y) ? enumA : 0;
    if (sameEnum) {
      t = x;
    } else if (cxx && x == y && (x->kind == Type::Bool || (x->kind == Type::Int && x->bits < 32))) {
      t = x;
    } else if ((x->isNum() || x->kind == Type::Bool) && (y->isNum() || y->kind == Type::Bool)) {
      a = promote(a);
      b = promote(b);
      t = common(a->ty, b->ty);
      u8 crk = 0;
      if (t->kind == Type::Int && t->bits == 64) {
        u8 ar = a->ty->plain()->bits == 64 ? a->cRank : 0;
        u8 br = b->ty->plain()->bits == 64 ? b->cRank : 0;
        if (ar == 2 || br == 2)
          crk = 2;
        else if (ar == 1 || br == 1)
          crk = 1;
      }
      if (known && !c->ival)
        unevalDepth++;
      a = cast(a, t);
      if (known && !c->ival)
        unevalDepth--;
      if (known && c->ival)
        unevalDepth++;
      b = cast(b, t);
      if (known && c->ival)
        unevalDepth--;
      if (crk)
        a->cRank = b->cRank = crk;
    } else if (x->kind == Type::Void || y->kind == Type::Void) {
      t = types.tvoid;
    } else if (x->kind == Type::Struct || y->kind == Type::Struct) {
      if (x != y && cxx) {
        if (x->kind == Type::Struct)
          if (Expr* cv = cxxTryConvOp(a, y, false, l)) {
            a = cv;
            x = a->ty->plain();
          }
        if (x != y && y->kind == Type::Struct)
          if (Expr* cv = cxxTryConvOp(b, x, false, l)) {
            b = cv;
            y = b->ty->plain();
          }
        if (x != y && x->kind == Type::Struct)
          if (Expr* cv = cxxTryConvCtor(b, (CStruct*)x->sd, false, l)) {
            b = cv;
            y = b->ty->plain();
          }
        if (x != y && y->kind == Type::Struct)
          if (Expr* cv = cxxTryConvCtor(a, (CStruct*)y->sd, false, l)) {
            a = cv;
            x = a->ty->plain();
          }
        if (x == y) {
          bool anyC = a->cConst || b->cConst;
          if (isLval(a)) {
            Expr* pa = mk(EK::Cast, x, l);
            pa->a = a;
            a = pa;
          }
          if (isLval(b)) {
            Expr* pb = mk(EK::Cast, y, l);
            pb->a = b;
            b = pb;
          }
          a->cConst = b->cConst = anyC;
        }
      }
      if (x != y)
        cError(l, "the operands are %s and %s", tn(x), tn(y));
      t = x;
    } else {
      // 6.5.15: a null constant takes the other type, void * wins
      t = isNullConst(a) ? y : isNullConst(b)                                    ? x
                           : y->kind == Type::Ptr && y->elem->kind == Type::Void ? y
                                                                                 : x;
      a = convert(a, t, "conditional");
      b = convert(b, t, "conditional");
    }
    if (c->k == EK::Int) {
      Expr* r = c->ival ? a : b;
      if (cxx && isLval(r) && t->kind != Type::Struct) {
        Expr* w = mk(EK::Cast, t, l);
        w->a = r;
        w->cRank = r->cRank;
        w->cPtrConst = r->cPtrConst;
        return w;
      }
      return r;
    }
    if (cxx && t->kind == Type::Struct) {
      CStruct* cs = (CStruct*)t->sd;
      if (cs->dtorFn)
        cxxEnsureFuncDefined(cs->dtorFn);
      bool noCopyMove = (!cs->copyCtor || cs->copyCtor->isDeleted) && (!cs->moveCtor || cs->moveCtor->isDeleted);
      if ((cs->copyCtor || cs->moveCtor) &&
          !(noCopyMove && !isLval(a) && a->k != EK::Deref && !isLval(b) && b->k != EK::Deref)) {
        Vec<Stmt*> ss;
        Var* tmp = newVar(strtab.internf("__cond_%u", statics++), t, l);
        tmp->mem = true;
        ss.push(let(tmp, nullptr, l));
        Vec<Stmt*> ts, es;
        Vec<Expr*> ta, ea;
        ta.push(a->k == EK::Cast && a->a && a->a->ty->plain() == t ? a->a : a);
        ea.push(b->k == EK::Cast && b->a && b->a->ty->plain() == t ? b->a : b);
        cxxConstruct(cs, addrOf(nameOf(tmp, l), types.ptr(t)), ta, l, ts);
        cxxConstruct(cs, addrOf(nameOf(tmp, l), types.ptr(t)), ea, l, es);
        Stmt* tb = mkS(SK::Block, l);
        tb->body = A.slice(ts);
        Stmt* eb = mkS(SK::Block, l);
        eb->body = A.slice(es);
        Stmt* ifs = mkS(SK::If, l);
        ifs->e = c;
        ifs->then_ = tb;
        ifs->else_ = eb;
        ss.push(ifs);
        Expr* res = seq(ss, nameOf(tmp, l));
        res->cXval = true;
        res->cConst = a->cConst || b->cConst;
        return res;
      }
    }
    Stmt* s = mkS(SK::If, l);
    s->e = c;
    s->then_ = exprStmt(a);
    s->else_ = exprStmt(b);
    if (t->kind == Type::Void) {
      Vec<Stmt*> ss;
      ss.push(s);
      Stmt* bl = mkS(SK::Block, l);
      bl->body = A.slice(ss);
      Expr* e = mk(EK::Block, t, l);
      e->st = bl;
      return e;
    }
    s->ty = s->then_->ty = s->else_->ty = t;
    s->then_->tail = s->else_->tail = true;
    Expr* e = mk(EK::If, t, l);
    e->st = s;
    if (t->kind == Type::Ptr) {
      e->cPtrConst = a->cPtrConst || b->cPtrConst;
      if (a->cRank || b->cRank)
        e->cRank = a->cRank ? a->cRank : b->cRank;
    } else if (a->cRank && a->cRank == b->cRank) {
      e->cRank = a->cRank;
    }
    if (sameEnum)
      setExprEnum(e, sameEnum);
    return e;
  }

  Expr* cxxOuterThis(const Loc& l) {
    return field(nameOf(thisVar, l), types.ptr(curClass->lamOuterClass->ty), curClass->lamThisOff, l);
  }
  Expr* expr() {
    Expr* e = assignment();
    while (k() == T_COMMA) {
      at++;
      Vec<Stmt*> ss;
      ss.push(exprStmt(rv(e)));
      dropValue(ss[0]);
      Expr* r = assignment();
      if (cxx && isLval(r) && !isBits(r) && r->ty->plain()->kind != Type::Array) {
        Expr* p = seq(ss, addrOf(r, types.ptr(r->ty->plain())));
        Expr* d = deref(p, r->loc);
        d->cConst = r->cConst;
        d->cXval = r->cXval;
        e = d;
      } else {
        e = seq(ss, rv(r));
      }
    }
    return e;
  }
  Expr* cxxBracedExpr(Type* rt, const Loc& l) {
    rt = rt->plain();
    if (rt->kind == Type::Struct) {
      needComplete(rt, l);
      CStruct* cs = (CStruct*)rt->sd;
      if (std::string_view(S(cs->name)) == "initializer_list" && cs->tmplArgs.n && cs->tmplArgs[0].isType) {
        Type* elemTy = cs->tmplArgs[0].ty->plain();
        expect(T_LBRACE);
        Vec<Stmt*> ss;
        Vec<Expr*> rawArgs;
        cxxParseArgList(rawArgs, nullptr, nullptr, T_RBRACE);
        expect(T_RBRACE);
        u64 n = rawArgs.n;
        Expr* arrPtr = mk(EK::Null, types.ptr(elemTy), l);
        if (n) {
          Type* arrTy = types.array(elemTy, n);
          Var* arrV = newVar(strtab.internf("__il_%u", statics++), arrTy, l);
          arrV->mem = true;
          ss.push(let(arrV, nullptr, l));
          for (u64 i = 0; i < n; i++) {
            Expr* el = index(nameOf(arrV, l), num(i, types.ti64, l), l);
            Expr* a = rawArgs[(u32)i];
            if (elemTy->kind == Type::Struct) {
              CStruct* ecs = (CStruct*)elemTy->sd;
              if (a->k == EK::Block && !a->st && a->ty->kind == Type::Void) {
                TokPos sv = savePos();
                at = (u32)a->ival;
                expect(T_LBRACE);
                Vec<Expr*> bargs;
                cxxParseArgList(bargs, nullptr, nullptr, T_RBRACE);
                expect(T_RBRACE);
                restorePos(sv);
                cxxConstruct(ecs, addrOf(el, types.ptr(elemTy)), bargs, a->loc, ss, false, true);
              } else {
                Vec<Expr*> ea;
                ea.push(a);
                cxxConstruct(ecs, addrOf(el, types.ptr(elemTy)), ea, l, ss);
              }
            } else {
              if (a->k == EK::Block && !a->st && a->ty->kind == Type::Void) {
                TokPos sv = savePos();
                at = (u32)a->ival;
                a = cxxBracedExpr(elemTy, a->loc);
                restorePos(sv);
              }
              ss.push(store(el, convert(a, elemTy, "initializer_list element")));
            }
          }
          arrPtr = addrOf(nameOf(arrV, l), types.ptr(elemTy));
        }
        Var* ilV = newVar(strtab.internf("__il_obj_%u", statics++), cs->ty, l);
        ilV->mem = true;
        ss.push(let(ilV, zero(cs->ty, l), l));
        Expr* ilPtr = addrOf(nameOf(ilV, l), types.ptr(cs->ty));
        if (cs->members.n >= 2) {
          ss.push(store(field(ilPtr, cs->members[0].ty, cs->members[0].off, l), arrPtr));
          ss.push(store(field(ilPtr, cs->members[1].ty, cs->members[1].off, l), num(n, cs->members[1].ty, l)));
        }
        Expr* res = seq(ss, nameOf(ilV, l));
        res->cXval = true;
        return res;
      }
      if (!cs->hasUserCtor && !(k() == T_LBRACE && k(1) == T_RBRACE && cs->defCtor)) {
        Vec<Stmt*> ss;
        Var* tmp = newVar(strtab.internf("__br_%u", statics++), rt, l);
        tmp->mem = true;
        if (!cs->isUnion && !cs->base && k() == T_LBRACE && k(1) != T_DOT &&
            !(cs->fields.n == 1 && cs->fields[0].ty->kind == Type::Array) &&
            (cs->dtorFn || cs->moveCtor || cs->copyCtor)) {
          ss.push(let(tmp, nullptr, l));
          cxxAggregateInit(cs, nameOf(tmp, l), l, ss);
        } else {
          Expr* lit = initializer(rt, l, &ss);
          ss.push(let(tmp, lit, l));
        }
        Expr* res = seq(ss, nameOf(tmp, l));
        res->cXval = true;
        return res;
      }
      expect(T_LBRACE);
      Vec<Expr*> args;
      cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
      expect(T_RBRACE);
      return cxxTempConstruct(cs, args, l, true);
    }
    expect(T_LBRACE);
    Expr* e = k() == T_RBRACE ? zero(rt, l) : convert(assignment(), rt, "initializer");
    expect(T_RBRACE);
    return e;
  }
  Expr* assignment() {
    Depth _d(*this, loc());
    if (cxx && acceptKey(K_throw))
      return cxxThrowExpr(loc());
    Expr* l = conditional();
    Loc at_ = loc();
    Tok op;
    Tok rawOp = (Tok)k();
    switch (k()) {
    case T_ASSIGN: {
      at++;
      Expr* r = (cxx && k() == T_LBRACE) ? cxxBracedExpr(l->ty->plain(), at_) : assignment();
      if (cxx) {
        if (Expr* ov = cxxTryAssignOp(l, r, at_))
          return ov;
        if (l->ty->plain()->kind == Type::Struct && ((CStruct*)l->ty->plain()->sd)->isEmptyClass) {
          Vec<Stmt*> ss;
          Expr* lp = addrOf(l, types.ptr(l->ty->plain()));
          Var* pv = newVar(strtab.internf("__ea_%u", statics++), lp->ty, at_);
          ss.push(let(pv, lp, at_));
          ss.push(effect(r));
          return deref(seq(ss, nameOf(pv, at_)), at_);
        }
      }
      return assign(l, r, at_);
    }
    case T_PLUSEQ: op = T_PLUS; break;
    case T_MINUSEQ: op = T_MINUS; break;
    case T_STAREQ: op = T_STAR; break;
    case T_SLASHEQ: op = T_SLASH; break;
    case T_PERCENTEQ: op = T_PERCENT; break;
    case T_AMPEQ: op = T_AMP; break;
    case T_PIPEEQ: op = T_PIPE; break;
    case T_CARETEQ: op = T_CARET; break;
    case T_SHLEQ: op = T_SHL; break;
    case T_SHREQ: op = T_SHR; break;
    default: return l;
    }
    at++;
    Expr* r = assignment();
    if (cxx)
      if (Expr* ov = cxxTryBinaryOp(rawOp, l, r, at_))
        return ov;
    return update(op, l, r, false, at_);
  }
  Expr* conditional() {
    Depth _d(*this, loc());
    Expr* c = binaries(1);
    Loc l = loc();
    if (!accept(C_QUEST))
      return c;
    if (accept(T_COLON)) {
      // GNU: a ?: b
      c = rv(c);
      Vec<Stmt*> ss;
      Var* v = newVar(0, c->ty->plain(), l);
      ss.push(let(v, c, l));
      Expr* n = nameOf(v, l);
      return seq(ss, select(n, n, conditional(), l));
    }
    i64 cv = 0;
    bool known = evalInt(c, cv);
    if (known && !cv)
      unevalDepth++;
    Expr* a = expr();
    if (known && !cv)
      unevalDepth--;
    expect(T_COLON);
    if (known && cv)
      unevalDepth++;
    Expr* b = conditional();
    if (known && cv)
      unevalDepth--;
    return select(c, a, b, l);
  }
  Expr* binaries(int min) {
    Expr* a = castExpr();
    for (;;) {
      u16 op = k();
      if (inTmplArg && (op == T_GT || op == T_SHR))
        return a;
      int p = cPrec(op);
      if (!p || p < min)
        return a;
      Loc l = loc();
      at++;
      bool dead = false;
      if (op == T_ANDAND || op == T_OROR) {
        i64 av = 0;
        if (evalInt(a, av))
          dead = op == T_ANDAND ? !av : av != 0;
      }
      if (dead)
        unevalDepth++;
      Expr* volatile b = nullptr;
      if (dead && cSfinaeJmp) {
        u32 savedParseDepth = parseDepth;
        u32 savedDepth = depth;
        u32 savedBlockUsedNs = blockUsedNs.n;
        u32 instMark = sfinaeInsts.n;
        u32 savedUneval = unevalDepth;
        u32 smark = enter();
        jmp_buf jb;
        jmp_buf* prevJmp = cSfinaeJmp;
        cSfinaeJmp = &jb;
        volatile bool rhsOk = false;
        if (setjmp(jb) == 0) {
          b = binaries(p + 1);
          rhsOk = true;
        }
        cSfinaeJmp = prevJmp;
        unevalDepth = savedUneval;
        parseDepth = savedParseDepth;
        if (!rhsOk) {
          rollbackSfinaeInsts(instMark);
          leave(smark);
          depth = savedDepth;
          blockUsedNs.resize(savedBlockUsedNs);
          // Skip remaining tokens of the dead RHS operand
          u32 par = 0, ang = 0, brc = 0;
          while (at < toks.n) {
            u16 tk = k();
            if (tk == T_LPAREN || tk == T_LBRACK)
              par++;
            else if ((tk == T_RPAREN || tk == T_RBRACK) && par > 0)
              par--;
            else if (tk == T_LBRACE)
              brc++;
            else if (tk == T_RBRACE && brc > 0)
              brc--;
            else if (par == 0 && brc == 0) {
              if (tk == T_LT)
                ang++;
              else if (tk == T_GT && ang > 0)
                ang--;
              else if (tk == T_SHR && ang > 0)
                ang = ang >= 2 ? ang - 2 : 0;
              else if (ang == 0) {
                if (tk == T_SEMI || tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE || tk == T_COMMA ||
                    (inTmplArg && (tk == T_GT || tk == T_SHR)))
                  break;
                int cp = cPrec(tk);
                if (cp && cp < p + 1)
                  break;
              }
            }
            at++;
          }
          b = num(0, types.tbool, l);
        } else {
          sfinaeInsts.resize(instMark);
          leave(smark);
        }
      } else {
        b = binaries(p + 1);
      }
      if (dead)
        unevalDepth--;
      a = binary((Tok)op, a, b, l);
    }
  }
  Expr* castExpr() {
    if (k() != T_LPAREN || !isType(1))
      return unaryExpr();
    if (cxx) {
      // C++17 fold expression '(pat op ...)' is never a C-style cast
      {
        u32 scan = at + 1, par = 0, brc = 0;
        while (scan < toks.n) {
          u16 tk = toks[scan].k;
          if (tk == T_LPAREN || tk == T_LBRACK)
            par++;
          else if (tk == T_RPAREN) {
            if (par == 0 && brc == 0)
              break;
            if (par > 0)
              par--;
          } else if (tk == T_RBRACK && par > 0)
            par--;
          else if (tk == T_LBRACE)
            brc++;
          else if (tk == T_RBRACE && brc > 0)
            brc--;
          else if (par == 0 && brc == 0 && tk == T_ELLIPSIS)
            return unaryExpr();
          scan++;
        }
      }
      // Distinguish '(T(expr))' parenthesized functional cast from '(T)expr' C-style cast
      u32 after = 0;
      u32 nextTok = 0;
      if (cxxLookupTypeAt(1, &after))
        nextTok = after;
      else if (key(1) == K_bool || key(1) == K_char || key(1) == K_short || key(1) == K_int ||
               key(1) == K_long || key(1) == K_signed || key(1) == K_unsigned || key(1) == K_float ||
               key(1) == K_double || key(1) == K_void)
        nextTok = 2;
      else if (k(1) == T_IDENT && !key(1)) {
        if (Ent* e = cxxLookupName(peek(1).s); e && e->k == Ent::Pack)
          return unaryExpr();
      }
      if (nextTok && ((k(nextTok) == T_LPAREN && k(nextTok + 1) != T_STAR && k(nextTok + 1) != T_AMP &&
                       !isType(nextTok + 1)) ||
                      k(nextTok) == T_LBRACE))
        return unaryExpr();
    }
    Loc l = loc();
    Depth _d(*this, l);
    at++;
    u8 rk = 0;
    bool ptrConst = false;
    CxxScope* esc = nullptr;
    Type* t = typeName_(&rk, nullptr, nullptr, nullptr, &ptrConst, &esc);
    expect(T_RPAREN);
    if (k() == T_LBRACE)
      return postfix(compound(t, l));
    Expr* e = rv(castExpr());
    if (t->kind == Type::Struct && t->plain() == e->ty->plain())
      return e;
    Expr* r = cast(e, t);
    if (r == e && !esc && (getExprEnum(e) || (e->k == EK::Int && e->sym))) {
      r = mk(EK::Cast, t->plain(), l);
      r->a = e;
    }
    r->cRank = rk;
    r->cPtrConst = ptrConst;
    if (esc)
      setExprEnum(r, esc->name);
    return r;
  }
  // 6.5.2.5: an object of the enclosing block; within a struct, so arrays
  // are assigned like one
  Expr* compound(Type* t, const Loc& l) {
    Vec<Stmt*> ss;
    Expr* init = initializer(t, l, &ss);
    if (!fn) {
      Var* g = global(strtab.internf(".compound.%u", statics++), t, l);
      addGlobal(g, constant(init));
      return nameOf(g, l);
    }
    CStruct* d = A.make<CStruct>();
    d->name = strtab.intern("compound");
    Vec<Field> fs;
    Field f;
    f.ty = t;
    fs.push(f);
    d->fields = A.slice(fs);
    d->size = t->size();
    d->align = t->align();
    d->state = 2;
    Type* w = types.A.make<Type>();
    w->kind = Type::Struct;
    w->sd = d;
    d->ty = w;
    Var* v = newVar(0, w, l);
    hoisted.push(let(v, nullptr, l));
    Expr* lit = mk(EK::StructLit, w, l);
    Vec<Expr*> one;
    one.push(init);
    lit->args = A.slice(one);
    Stmt* s = mkS(SK::Assign, l);
    s->lhs = nameOf(v, l);
    s->e = lit;
    ss.push(s);
    Var* p = newVar(0, types.ptr(w), l);
    ss.push(let(p, addrOf(nameOf(v, l), p->ty), l));
    Expr* o = deref(cast(seq(ss, nameOf(p, l)), types.ptr(t)), l);
    return o;
  }
  Expr* sizeofExpr(bool align) {
    Loc l = loc();
    at++;
    if (cxx && !align && accept(T_ELLIPSIS)) {
      expect(T_LPAREN);
      Sym nm = ident("parameter pack");
      expect(T_RPAREN);
      Ent* e = cxxLookupName(nm);
      if (e && e->k == Ent::Pack)
        return num(e->packElems ? e->packElems->n : 0, tuintptr(), l);
      if (e && e->k == Ent::ValPack)
        return num(e->valPack ? e->valPack->n : 0, tuintptr(), l);
      cError(l, "'%s' is not a parameter pack", S(nm));
    }
    Type* t;
    if (k() == T_LPAREN && isType(1)) {
      at++;
      t = typeName_();
      expect(T_RPAREN);
    } else {
      unevalDepth++;
      Expr* e = unaryExpr();
      unevalDepth--;
      if (isBits(e))
        cError(l, "sizeof of a bit-field");
      t = e->ty;
    }
    if (t->kind == Type::Void)
      return num(1, tuintptr(), l);
    if (t->kind != Type::Array || !align)
      needComplete(t, l);
    if (!align && isVla(t))
      return vlaSize(t, l);
    return num(align ? t->align() : t->size(), tuintptr(), l);
  }
  Expr* unaryExpr() {
    Depth _d(*this, loc());
    Loc l = loc();
    switch (k()) {
    case C_INC:
    case C_DEC: {
      bool isInc = k() == C_INC;
      Tok op = isInc ? T_PLUS : T_MINUS;
      at++;
      Expr* e = unaryExpr();
      if (cxx)
        if (Expr* ov = cxxTryUnaryOp(isInc ? "operator++" : "operator--", e, false, l))
          return ov;
      return update(op, e, num(1, types.ti32, l), false, l);
    }
    case T_AMP: {
      at++;
      if (cxx) {
        CxxScope* qsc = nullptr;
        u32 nextOff = 0;
        if (peekScopePrefix(0, qsc, nextOff) && qsc->isClass && qsc->cls && k(nextOff) == T_IDENT && !key(nextOff)) {
          Sym fnm = peek(nextOff).s;
          u64 foff = 0;
          if (const Member_* mb = cxxFindField(qsc->cls, fnm, foff)) {
            at += nextOff + 1;
            return num(foff, memberPtrType(qsc->cls, mb->ty), l);
          }
        }
      }
      Expr* e = castExpr();
      if (isFnName(e))
        return e;
      if (!isLval(e))
        cError(l, "the address of a value");
      if (isBits(e))
        cError(l, "the address of a bit-field");
      Expr* r = addrOf(e, ptrTo(e->ty));
      r->cRank = e->cRank;
      if (e->cConst)
        r->cPtrConst = true;
      return r;
    }
    case T_STAR: {
      at++;
      Expr* e = castExpr();
      if (cxx && e->ty->plain()->kind == Type::Struct)
        if (Expr* ov = cxxTryUnaryOp("operator*", e, false, l))
          return ov;
      e = rv(e);
      if (e->ty->kind == Type::Fn)
        return e;
      if (e->ty->kind != Type::Ptr)
        cError(l, "'*' of %s, not a pointer", tn(e->ty));
      Expr* r = deref(e, l);
      if (e->cPtrConst)
        r->cConst = true;
      if (e->cRank)
        r->cRank = e->cRank;
      return r;
    }
    case T_PLUS: {
      at++;
      Expr* e = castExpr();
      return complexElemOf(e->ty) ? rv(e) : promote(e);
    }
    case T_MINUS:
    case T_TILDE:
    case T_BANG: {
      Tok op = (Tok)k();
      at++;
      return unary(op, castExpr(), l);
    }
    default: break;
    }
    if (cxx && (key() == K_new || (k() == C_DCOLON && key(1) == K_new)))
      return cxxNewExpr(l);
    if (cxx && (key() == K_delete || (k() == C_DCOLON && key(1) == K_delete)))
      return cxxDeleteExpr(l);
    if (acceptKey(K___extension__))
      return castExpr();
    if (key() == K___real__ || key() == K___imag__) {
      bool isImag = key() == K___imag__;
      at++;
      Expr* e = unaryExpr();
      if (Type* ce = complexElemOf(e->ty))
        return field(e, ce, isImag ? ce->size() : 0, l);
      return isImag ? (e->ty->isFloat() ? fnum(0.0, e->ty->plain(), l) : num(0, e->ty->plain(), l)) : e;
    }
    if (key() == K_sizeof || key() == K__Alignof || key() == K_alignof)
      return sizeofExpr(key() == K__Alignof || key() == K_alignof);
    return postfix(primary());
  }
  // the member, its offset added to off; anonymous members are searched too
  const Member_* findMember(Type* t, Sym s, Vec<const Member_*>& path) {
    for (const Member_& x : ((CStruct*)t->sd)->members) {
      path.push(&x);
      if (x.name == s)
        return &x;
      if (!x.name && x.ty->kind == Type::Struct)
        if (const Member_* r = findMember(x.ty, s, path))
          return r;
      path.pop();
    }
    return nullptr;
  }
  Expr* member(Expr* e, Sym s, const Loc& l) {
    Type* t = e->ty->kind == Type::Ptr ? e->ty->elem : e->ty;
    if (t->kind != Type::Struct)
      cError(l, "'%s' of %s, not a struct", S(s), tn(t));
    needComplete(t, l);
    if (cxx) {
      u64 off = 0;
      if (const Member_* x = cxxFindField((CStruct*)t->sd, s, off)) {
        bool vol = t->vol;
        if (x->bits)
          return bitMember(e, *x, vol, l);
        if (x->isRef) {
          Expr* fp = field(e, types.ptr(x->ty->plain()), off, l);
          fp->sym = x->name;
          Expr* d = deref(fp, l);
          d->cRank = x->rank;
          d->cConst = x->isConst;
          d->cPtrConst = x->ptrConst;
          if (x->enumScope)
            setExprEnum(d, x->enumScope->name);
          return d;
        }
        bool objConst = e->ty->kind == Type::Ptr ? e->cPtrConst : e->cConst;
        Expr* f = field(e, vol ? types.volat(x->ty) : x->ty, off, l);
        f->sym = x->name;
        f->cRank = x->rank;
        f->cConst = x->isConst || (objConst && !x->isMutable);
        f->cPtrConst = x->ptrConst;
        if (x->enumScope)
          setExprEnum(f, x->enumScope->name);
        return f;
      }
      // Static data member accessed via obj.statVar or ptr->statVar
      if (Ent* se = cxxLookupInScope(((CStruct*)t->sd)->scope, s, false))
        if (se->k == Ent::Var_ || se->k == Ent::Enum)
          return use(se, s, l);
      cError(l, "%s has no member '%s'", tn(t), S(s));
    }
    Vec<const Member_*> path;
    if (!findMember(t, s, path))
      cError(l, "%s has no member '%s'", tn(t), S(s));
    bool vol = t->vol;
    for (const Member_* x : path) {
      if (x->bits)
        return bitMember(e, *x, vol, l);
      e = field(e, vol ? types.volat(x->ty) : x->ty, x->off, l);
      e->sym = x->name;
      e->cRank = x->rank;
      vol = e->ty->vol;
    }
    return e;
  }
  Expr* field(Expr* a, Type* t, u64 off, const Loc& l) {
    Expr* f = mk(EK::Field, t, l);
    f->a = a;
    f->ival = off;
    return f;
  }
  Type* bitUnitUnion(u32 n) {
    u32 idx = n == 1 ? 0 : n == 2 ? 1
                       : n == 4   ? 2
                                  : 3;
    if (!bitUnion[idx]) {
      CStruct* d = A.make<CStruct>();
      d->name = strtab.intern("bits");
      d->isUnion = true;
      d->size = d->align = n;
      d->state = 2;
      Type* un = types.A.make<Type>();
      un->kind = Type::Struct;
      un->sd = d;
      bitUnion[idx] = un;
    }
    return bitUnion[idx];
  }
  // its unit is the aligned one of its type; a union field, so that it
  // aliases the members it shares bytes with
  Expr* bitMember(Expr* e, const Member_& x, bool vol, const Loc& l) {
    Type* st = e->ty->kind == Type::Ptr ? e->ty->elem : e->ty;
    u64 ssize = st->sd->size;
    u32 n = (u32)x.ty->size();
    auto fits = [&](u32 u) {
      return u <= st->sd->align && u * 8 >= x.bits && x.bit / (u * 8) == (x.bit + x.bits - 1) / (u * 8) &&
             (x.bit / (u * 8)) * u + u <= ssize;
    };
    if (!fits(n)) {
      n = 0;
      for (u32 u : {1u, 2u, 4u, 8u})
        if (fits(u)) {
          n = u;
          break;
        }
    }
    BitRef r;
    r.bits = x.bits;
    if (n) {
      Type* u = n == 1 ? types.tu8 : n == 2 ? types.tu16
                                 : n == 4   ? types.tu32
                                            : types.tu64;
      if (vol || x.ty->vol)
        u = types.volat(u);
      r.shift = x.bit % (n * 8);
      if (T.bigEndian)
        r.shift = n * 8 - r.shift - r.bits;
      u64 off = x.bit / (n * 8) * n;
      r.unit = field(field(e, bitUnitUnion(n), off, l), u, 0, l);
    } else {
      r.shift = x.bit;
      r.byByte = true;
      r.vol = vol || x.ty->vol;
      r.unit = e;
    }
    Expr* f = mk(EK::Field, x.ty, l);
    f->op = T_COLON;
    f->ival = bitRefs.n;
    f->a = e;
    if (x.enumScope)
      setExprEnum(f, x.enumScope->name);
    bitRefs.push(r);
    return f;
  }
  Expr* memberField(Expr* base, const Member_& mb, const Loc& l) {
    Expr* f = mb.isBit ? bitMember(base, mb, false, l)
                       : field(base, mb.isRef ? types.ptr(mb.ty->plain()) : mb.ty, mb.off, l);
    if (mb.enumScope)
      setExprEnum(f, mb.enumScope->name);
    return f;
  }
  Expr* postfix(Expr* e) {
    for (;;) {
      Loc l = loc();
      switch (k()) {
      case T_LBRACK: {
        if (cxx && k(1) == T_LBRACK && e->ty->plain()->kind == Type::Bool)
          return e;
        at++;
        Expr* i = expr();
        expect(T_RBRACK);
        if (cxx && e->ty->plain()->kind == Type::Struct) {
          if (Expr* ov = cxxTrySubscript(e, i, l)) {
            e = ov;
            break;
          }
        }
        if (isInt(e->ty))
          std::swap(e, i);
        i = promote(i);
        if (!i->ty->isInt())
          cError(l, "the index is %s, not an integer", tn(i->ty));
        if (isVla(e->ty) || (e->ty->kind == Type::Ptr && isVla(e->ty->elem))) {
          Expr* base = isVla(e->ty) ? retype(vlaPtr(e), types.ptr(e->ty->elem)) : rv(e);
          if (isVla(base->ty->elem))
            e = deref(advance(base, i, false, l), l);
          else
            e = index(base, i, l);
          break;
        }
        if (e->ty->kind != Type::Array || e->k == EK::Str || !isLval(e))
          e = rv(e);
        if (e->ty->kind != Type::Array && e->ty->kind != Type::Ptr)
          cError(l, "%s cannot be indexed", tn(e->ty));
        needComplete(e->ty->elem, l);
        e = index(e, i, l);
        break;
      }
      case T_LPAREN:
        if (cxx && e->ty->plain()->kind == Type::Struct) {
          at++;
          Vec<Expr*> args;
          cxxParseArgList(args, nullptr, nullptr, T_RPAREN);
          expect(T_RPAREN);
          e = cxxTryCallOp(e, args, l);
        } else {
          e = call(e);
        }
        break;
      case T_DOT:
      case C_ARROW: {
        bool arrow = k() == C_ARROW;
        at++;
        if (cxx && accept(T_STAR)) {
          Expr* pm = rv(castExpr());
          const MemberPtrInfo* mi = findMemberPtr(pm->ty);
          if (!mi)
            cError(l, "right operand of '%s*' is not a pointer to member", arrow ? "->" : ".");
          Expr* basePtr = arrow ? rv(e) : addrOf(e, types.ptr(e->ty->plain()));
          if (isFnType(mi->elem)) {
            Type* ft = mi->elem->elem;
            Vec<Type*> ps;
            ps.push(types.ptr(mi->cls ? mi->cls->ty : basePtr->ty->elem->plain()));
            for (Type* pt : ft->params)
              ps.push(pt);
            e = cast(pm, types.fn(ft->elem, ps));
            pmfBound.push(makePair(e, basePtr));
            break;
          }
          Expr* p = advance(retype(basePtr, types.ptr(types.tu8)), cast(pm, tintptr()), false, l);
          e = deref(retype(p, types.ptr(mi->elem)), l);
          break;
        }
        if (cxx && arrow && e->ty->plain()->kind == Type::Struct) {
          u32 guard = 0;
          while (e->ty->plain()->kind == Type::Struct && guard++ < 16) {
            Expr* nxt = cxxTryArrowOp(e, l);
            if (!nxt)
              break;
            e = nxt;
          }
        }
        bool objConst = arrow ? e->cPtrConst : e->cConst;
        bool objVol = arrow ? (e->ty->plain()->kind == Type::Ptr && e->ty->plain()->elem->vol) : e->ty->vol;
        e = rv(e);
        if (cxx && k() == T_TILDE) {
          Type* st = arrow ? (e->ty->kind == Type::Ptr ? e->ty->elem->plain() : nullptr) : e->ty->plain();
          if (st && st->kind != Type::Struct) {
            // Pseudo-destructor call on scalar/pointer type: p[i].~T() or p->~T()
            at++;
            if (k() == T_IDENT)
              at++;
            expect(T_LPAREN);
            expect(T_RPAREN);
            e = retypeVoid(e);
            break;
          }
        }
        if (arrow != (e->ty->kind == Type::Ptr))
          cError(l, arrow ? "'->' of %s, not a pointer" : "'.' of %s, not a struct", tn(e->ty));
        if (cxx) {
          Type* st = arrow ? e->ty->elem->plain() : e->ty->plain();
          if (st->kind == Type::Struct) {
            CStruct* cls = (CStruct*)st->sd;
            needComplete(st, l);
            // Explicit destructor call: obj.~Cls() or p->~Cls()
            if (accept(T_TILDE)) {
              ident("destructor name");
              expect(T_LPAREN);
              expect(T_RPAREN);
              Expr* objPtr = arrow ? e : addrOf(e, types.ptr(st));
              Vec<Stmt*> ss;
              ss.push(cxxDestruct(cls, objPtr, l, false));
              Stmt* blk = mkS(SK::Block, l);
              blk->body = A.slice(ss);
              e = mk(EK::Block, types.tvoid, l);
              e->st = blk;
              break;
            }
            CStruct* targetCls = cls;
            bool nonVirt = !arrow && e->k != EK::Deref;
            CxxScope* qsc = nullptr;
            u32 nextOff = 0;
            if (peekScopePrefix(0, qsc, nextOff) && qsc->isClass && qsc->cls) {
              at += nextOff;
              targetCls = qsc->cls;
              nonVirt = true;
            }
            acceptKey(K_template);
            Sym s = key() == K_operator ? parseOperatorName() : (k() == T_IDENT ? toks[at++].s : 0);
            if (!s)
              cError(loc(), "expected a member's name");
            {
              Vec<CxxFunc*> mcands;
              Vec<CxxFuncTmpl*> mftmpls;
              cxxCollectMethods(targetCls, s, mcands, &mftmpls);
              bool hasExpl = mftmpls.n && k() == T_LT && skipAngleBrackets(at) < toks.n && toks[skipAngleBrackets(at)].k == T_LPAREN;
              if (hasExpl || ((mcands.n || mftmpls.n) && k() == T_LPAREN)) {
                Vec<CxxTmplArg> explArgs;
                if (hasExpl)
                  parseTemplateArgs(explArgs, mftmpls.n == 1 ? &mftmpls[0]->params : nullptr);
                expect(T_LPAREN);
                Vec<Expr*> args;
                Vec<bool> lv, cs;
                cxxParseArgList(args, &lv, &cs, T_RPAREN);
                expect(T_RPAREN);
                if (!arrow && e->k == EK::Name && e->var && e->var->value && e->var->value->k == EK::Str && !args.n) {
                  std::string_view mn = S(s);
                  u64 slen = e->var->value->ty->kind == Type::Array && e->var->value->ty->len ? e->var->value->ty->len - 1 : 0;
                  if (mn == "empty") {
                    e = num(slen == 0 ? 1 : 0, types.tbool, l);
                    continue;
                  }
                  if (mn == "size" || mn == "length") {
                    e = num(slen, tuintptr(), l);
                    continue;
                  }
                }
                CxxFunc* cf = cxxResolveCall(mcands, mftmpls, explArgs, hasExpl, args, lv, cs, l, S(s), false, objConst, objVol,
                                             !arrow && !isLval(e));
                if (cf->member == MK_STATIC) {
                  e = cxxCallFunc(cf, nullptr, args, l, true);
                } else {
                  Vec<Stmt*> pre;
                  Expr* objPtr = arrow ? e : (isLval(e) ? addrOf(e, types.ptr(st)) : cxxBindRef(e, st, true, pre, l));
                  Expr* res = cxxCallFunc(cf, objPtr, args, l, nonVirt);
                  e = pre.n ? seq(pre, res) : res;
                }
                break;
              }
            }
            e = member(e, s, l);
            break;
          }
        }
        if (k() != T_IDENT)
          cError(loc(), "expected a member's name");
        Sym s = toks[at++].s;
        e = member(e, s, l);
        break;
      }
      case C_INC:
      case C_DEC: {
        bool isInc = k() == C_INC;
        at++;
        if (cxx && e->ty->plain()->kind == Type::Struct) {
          if (Expr* ov = cxxTryUnaryOp(isInc ? "operator++" : "operator--", e, true, l)) {
            e = ov;
            break;
          }
        }
        e = update(isInc ? T_PLUS : T_MINUS, e, num(1, types.ti32, l), true, l);
        break;
      }
      default: return e;
      }
    }
  }
  Expr* call(Expr* f) {
    Loc l = loc();
    at++;
    f = rv(f);
    if (f->ty->kind != Type::Fn)
      cError(l, "a call of %s, not a function", tn(f->ty));
    Type* ft = f->ty->plain();
    bool dots = variadic(ft), open = noproto(ft);
    u32 np = ft->params.n - (dots || open);
    Vec<Expr*> av;
    Vec<Type*> ts;
    if (cxx) {
      if (Expr* pmfThis = getPmfThis(f); pmfThis && np >= 1) {
        av.push(convert(pmfThis, ft->params[0], "argument"));
        ts.push(ft->params[0]);
      }
      Vec<Expr*> raw;
      cxxParseArgList(raw, nullptr, nullptr, T_RPAREN);
      for (Expr* a : raw) {
        if (av.n < np) {
          Type* pt = ft->params[av.n];
          if (pt->plain()->kind == Type::Ptr) {
            Type* pe = pt->plain()->elem->plain();
            Type* ae = a->ty->plain();
            u64 boff = 0;
            if (isLval(a)) {
              if (ae == pe)
                a = addrOf(a, pt);
              else if (ae->kind == Type::Struct && pe->kind == Type::Struct &&
                       baseOffset((CStruct*)ae->sd, (CStruct*)pe->sd, boff))
                a = cxxPtrAdjust(addrOf(a, types.ptr(ae)), pt, (i64)boff, l);
              else
                a = convert(a, pt, "argument");
            } else if (ae == pe && !isPtr(ae)) {
              Vec<Stmt*> tmpSs;
              a = cxxBindRef(a, pe, true, tmpSs, l);
              if (tmpSs.n)
                a = seq(tmpSs, a);
            } else {
              a = convert(a, pt, "argument");
            }
          } else {
            a = convert(a, pt, "argument");
          }
        } else {
          a = promote(a);
          if (a->ty->plain() == types.tf32)
            a = cast(a, types.tf64);
          if (!isScalar(a->ty) && a->ty->kind != Type::Struct)
            cError(a->loc, "an argument of %s", tn(a->ty));
        }
        av.push(a);
        ts.push(av.n <= np ? ft->params[av.n - 1] : a->ty->plain());
      }
    } else if (k() != T_RPAREN)
      do {
        Expr* a = assignment();
        if (av.n < np) {
          Type* pt = ft->params[av.n];
          if (pt->plain()->kind == Type::Ptr) {
            Type* pe = pt->plain()->elem->plain();
            Type* ae = a->ty->plain();
            u64 boff = 0;
            if (isLval(a)) {
              if (ae == pe)
                a = addrOf(a, pt);
              else if (ae->kind == Type::Struct && pe->kind == Type::Struct &&
                       baseOffset((CStruct*)ae->sd, (CStruct*)pe->sd, boff))
                a = cxxPtrAdjust(addrOf(a, types.ptr(ae)), pt, (i64)boff, l);
              else
                a = convert(a, pt, "argument");
            } else if (ae == pe && !isPtr(ae)) {
              Vec<Stmt*> tmpSs;
              a = cxxBindRef(a, pe, true, tmpSs, l);
              if (tmpSs.n)
                a = seq(tmpSs, a);
            } else {
              a = convert(a, pt, "argument");
            }
          } else {
            a = convert(a, pt, "argument");
          }
        } else {
          // 6.5.2.2: the default argument promotions
          a = promote(a);
          if (a->ty->plain() == types.tf32)
            a = cast(a, types.tf64);
          if (!isScalar(a->ty) && a->ty->kind != Type::Struct)
            cError(a->loc, "an argument of %s", tn(a->ty));
        }
        av.push(a);
        ts.push(av.n <= np ? ft->params[av.n - 1] : a->ty->plain());
      } while (accept(T_COMMA));
    expect(T_RPAREN);
    if (av.n < np || (av.n > np && !dots && !open))
      cError(l, "%u arguments, the function takes %u", av.n, np);
    if (ft->elem->kind != Type::Void)
      needComplete(ft->elem, l);
    Expr* e = mk(EK::Call, ft->elem, l);
    if (dots || open) {
      // a call through the type of just these arguments
      if (dots)
        varArgs(av, ts, np, l);
      Type* t = types.fn(ft->elem, ts);
      if (dots && isFnName(f) && !f->fn->checked && f->fn->pub)
        e->fn = variant(f->fn, t);
      else
        e->a = retype(f, t);
    } else if (isFnName(f)) {
      e->fn = f->fn;
    } else {
      e->a = f;
    }
    e->args = A.slice(av);
    if (cxx) {
      if (u8 rf = getFnRetRef(ft)) {
        e = deref(e, l);
        if (rf & 2)
          e->cXval = true;
        if (rf & 4)
          e->cConst = true;
        if (rf & 8)
          e->cPtrConst = true;
      }
    }
    return e;
  }
  // a function of '...' as declared by the arguments of one call, so that
  // calls with their own signature are direct
  Vec<Func*> variants;
  Func* variant(Func* f, Type* t) {
    for (Func* v : variants)
      if (v->name == f->name && v->ty == t)
        return v;
    Func* v = A.make<Func>();
    v->name = f->name;
    v->loc = f->loc;
    v->pub = true;
    v->ty = t;
    v->ret = t->elem;
    addFunc(v);
    variants.push(v);
    return v;
  }
  // how the ABIs pass the arguments of '...' other than as declared ones
  void varArgs(Vec<Expr*>& av, Vec<Type*>& ts, u32 np, const Loc& l) {
    std::string_view n = T.name;
    if (n.substr(0, 6) == "x86-64" && !T.pe) {
      // al bounds the vector registers used (System V x86-64 ABI 3.5.7)
      u32 fp = 0;
      for (Type* t : ts) {
        if (t->kind == Type::Struct)
          cError(l, "a struct as an argument of '...' is not supported yet");
        fp += t->isFloat();
      }
      av.push(num(fp < 8 ? fp : 8, types.tcount, l));
      ts.push(types.tcount);
      return;
    }
    if (n == "i386")
      return;
    if (n == "ppc") {
      // without floats cr6 needs no value (System V PowerPC ABI 3-21)
      for (u32 i = np; i < av.n; i++)
        if (!isScalar(ts[i]) || ts[i]->isFloat())
          cError(l, "floats and structs as arguments of '...' are not supported on %s yet", T.name);
      return;
    }
    if (n != "rv64" && n != "arm64")
      cError(l, "calls of functions with '...' are not supported on %s yet", T.name);
    for (u32 i = np; i < av.n; i++) {
      if (ts[i]->kind == Type::Struct)
        cError(l, "a struct as an argument of '...' is not supported yet");
      // RISC-V psABI: variadic floats in the integer registers
      if (n == "rv64" && ts[i]->isFloat()) {
        Expr* b = mk(EK::Call, types.ti64, av[i]->loc);
        b->builtin = BI_BITCAST;
        Vec<Expr*> one;
        one.push(av[i]);
        b->args = A.slice(one);
        av[i] = b;
        ts[i] = types.ti64;
      }
    }
  }
  Expr* builtinCall(const BuiltinName& b) {
    Loc l = loc();
    at++;
    expect(T_LPAREN);
    u32 w = b.bits ? b.bits : tulong->bits;
    Type* t = b.fp ? (w == 32 ? types.tf32 : types.tf64) : w == 16 ? types.tu16
                                                       : w == 32   ? types.tu32
                                                                   : types.tu64;
    Vec<Expr*> av;
    av.push(convert(assignment(), t, "argument"));
    expect(T_RPAREN);
    Expr* e = mk(EK::Call, t, l);
    e->builtin = b.bi;
    e->args = A.slice(av);
    return b.same ? e : cast(e, types.ti32);
  }
  Expr* use(Ent* e, Sym s, const Loc& l) {
    Expr* x;
    if (e->k == Ent::Enum) {
      Expr* r = num((u64)e->val, e->ty, l);
      if (e->enumScope) {
        r->sym = e->enumScope->name;
        setExprEnum(r, e->enumScope->name);
      }
      return r;
    }
    if (e->k == Ent::Typedef)
      cError(l, "unexpected type name '%s'", S(s));
    if (e->k == Ent::Pack || e->k == Ent::ValPack)
      cError(l, "unexpanded parameter pack '%s'", S(s));
    if (e->k == Ent::Overload && e->overloads && e->overloads->n) {
      CxxFunc* cf = (*e->overloads)[0];
      if (!cf->defined && (cf->bodyTok || cf->initListTok) && (cf->owner || cf->friendClass))
        cxxInstantiateClassTmplMethod(cf);
      x = mk(EK::Name, cf->fn->ty, l);
      x->fn = cf->fn;
      addFunc(cf->fn);
      x->sym = s;
      if (cf->fn->pub) {
        Extern* g = ext(cf->fn->name);
        if (!g->used)
          g->useLoc = l;
        g->used = true;
      }
      return x;
    }
    if (e->k == Ent::Overload && e->ftmpls && e->ftmpls->n) {
      x = mk(EK::Name, types.tvoid, l);
      x->sym = s;
      setExprTmplSet(x, e);
      return x;
    }
    if (e->k == Ent::Func_) {
      x = mk(EK::Name, e->ty->elem, l);
      x->fn = e->fn;
      addFunc(e->fn);
    } else if (!e->var) {
      if (cxx) {
        if (CxxClassTmpl* ct = entAsClassTmpl(e); ct && (k() == T_LPAREN || k() == T_LBRACE)) {
          bool braced = accept(T_LBRACE);
          if (!braced)
            expect(T_LPAREN);
          u16 endTok = braced ? T_RBRACE : T_RPAREN;
          Vec<Expr*> cargs;
          cxxParseArgList(cargs, nullptr, nullptr, endTok);
          expect(endTok);
          CStruct* cls = cxxCtadDeduce(ct, cargs, l);
          if (cls)
            return cxxTempConstruct(cls, cargs, l, braced);
        }
      }
      cError(l, "cannot use '%s' as a value", S(s));
    } else if (u64 loff = 0; cxx && curClass && curClass->isLambda && thisVar && e->depth < fnBaseDepth &&
                             !e->var->global && e->var->name && cxxFindField(curClass, e->var->name, loff)) {
      return member(nameOf(thisVar, l), e->var->name, l);
    } else if (e->isRef) {
      Expr* p = nameOf(e->var, l);
      p->sym = s;
      if (e->var->global && e->var->pub) {
        Extern* g = ext(e->var->name);
        if (!g->used)
          g->useLoc = l;
        g->used = true;
      }
      Expr* d = deref(p, l);
      d->cConst = e->cnst;
      d->cPtrConst = e->ptrConst;
      d->cRank = e->rank;
      if (Sym es = e->enumScope ? e->enumScope->name : e->enumName)
        setExprEnum(d, es);
      return d;
    } else if (isVla(e->ty)) {
      return mkVlaExpr(nameOf(e->var, l), e->ty, l);
    } else {
      x = nameOf(e->var, l);
      x->ty = e->ty;
      x->cRank = e->rank;
      x->cPtrConst = e->ptrConst;
      x->cConst = e->cnst;
      if (Sym es = e->enumScope ? e->enumScope->name : e->enumName)
        setExprEnum(x, es);
    }
    x->sym = s;
    if (e->fn ? e->fn->pub : e->var->global && e->var->pub) {
      Extern* g = ext(e->fn ? e->fn->name : e->var->name);
      if (!g->used)
        g->useLoc = l;
      g->used = true;
    }
    return x;
  }
  u32 valueDepth = 0;  // the block that gives a value, 0 for none
  Expr* primary() {
    Depth _d(*this, loc());
    Loc l = loc();
    const CTok& t = peek();
    switch (t.k) {
    case T_LPAREN: {
      at++;
      if (k() == T_LBRACE) {
        // GNU: ({ ... }) has the value of its last expression
        u32 outer = valueDepth;
        valueDepth = depth + 1;
        Stmt* b = block();
        valueDepth = outer;
        expect(T_RPAREN);
        Stmt* last = b->body.n ? b->body[b->body.n - 1] : nullptr;
        bool val = last && last->k == SK::Expr && last->e->ty->kind != Type::Void;
        Expr* e = mk(EK::Block, val ? last->e->ty->plain() : types.tvoid, l);
        if (val) {
          last->tail = b->tail = true;
          last->ty = b->ty = e->ty;
        }
        e->st = b;
        return e;
      }
      if (cxx) {
        // C++17 fold expressions: (pat op ...), (... op pat), (init op ... op pat), (pat op ... op init)
        {
          u32 scan = at, par = 0, brc = 0, elPos = 0, endPos = 0;
          while (scan < toks.n) {
            u16 tk = toks[scan].k;
            if (tk == T_LPAREN || tk == T_LBRACK)
              par++;
            else if (tk == T_RPAREN) {
              if (par == 0 && brc == 0) {
                endPos = scan;
                break;
              }
              if (par > 0)
                par--;
            } else if (tk == T_RBRACK && par > 0)
              par--;
            else if (tk == T_LBRACE)
              brc++;
            else if (tk == T_RBRACE && brc > 0)
              brc--;
            else if (par == 0 && brc == 0 && tk == T_ELLIPSIS)
              elPos = scan;
            scan++;
          }
          if (elPos && endPos > at) {
            auto hasPackIn = [&](u32 s, u32 e) -> bool {
              for (u32 j = s; j < e; j++)
                if (toks[j].k == T_IDENT && !(toks[j].s < kw.n && kw[toks[j].s]))
                  if (Ent* pe = cxxLookupName(toks[j].s); pe && (pe->k == Ent::Pack || pe->k == Ent::ValPack))
                    return true;
              return false;
            };
            u32 patS = 0, patE = 0, initS = 0, initE = 0;
            u16 foldOp = 0;
            bool leftFold = false;
            if (elPos == at && elPos + 2 < endPos) {
              leftFold = true;
              foldOp = toks[elPos + 1].k;
              patS = elPos + 2;
              patE = endPos;
            } else if (elPos + 1 == endPos && elPos >= at + 2) {
              leftFold = false;
              foldOp = toks[elPos - 1].k;
              patS = at;
              patE = elPos - 1;
            } else if (elPos >= at + 2 && elPos + 2 < endPos) {
              foldOp = toks[elPos - 1].k;
              if (hasPackIn(elPos + 2, endPos)) {
                leftFold = true;
                initS = at;
                initE = elPos - 1;
                patS = elPos + 2;
                patE = endPos;
              } else {
                leftFold = false;
                patS = at;
                patE = elPos - 1;
                initS = elPos + 2;
                initE = endPos;
              }
            }
            if (foldOp && patS < patE) {
              Vec<Pair<Sym, Ent*>> packs;
              u32 packLen = 0;
              bool foundPack = false;
              for (u32 j = patS; j < patE; j++)
                if (toks[j].k == T_IDENT && !(toks[j].s < kw.n && kw[toks[j].s]))
                  if (Ent* pe = cxxLookupName(toks[j].s); pe && (pe->k == Ent::Pack || pe->k == Ent::ValPack)) {
                    bool dup = false;
                    for (const auto& pp : packs)
                      if (pp.first == toks[j].s)
                        dup = true;
                    if (!dup) {
                      packs.push(makePair(toks[j].s, pe));
                      packLen = pe->k == Ent::Pack ? (pe->packElems ? pe->packElems->n : 0)
                                                   : (pe->valPack ? pe->valPack->n : 0);
                      foundPack = true;
                    }
                  }
              if (foundPack) {
                auto evalSlice = [&](u32 s) -> Expr* {
                  TokPos sv = savePos();
                  at = s;
                  pendingGt = false;
                  inTmplArg = false;
                  Expr* r = castExpr();
                  if (k() != foldOp && k() != T_RPAREN) {
                    at = s;
                    r = binaries(cPrec(foldOp) + 1);
                  }
                  restorePos(sv);
                  return r;
                };
                auto combine = [&](Expr* lhs, Expr* rhs) -> Expr* {
                  if (foldOp == T_COMMA) {
                    Vec<Stmt*> ss;
                    ss.push(effect(lhs));
                    return seq(ss, rhs);
                  }
                  return binary((Tok)foldOp, lhs, rhs, l);
                };
                Vec<Expr*> elems;
                for (u32 pi = 0; pi < packLen; pi++) {
                  u32 mk = enter();
                  for (const auto& pp : packs) {
                    if (pp.second->k == Ent::Pack) {
                      cxxBindTmplArg(pp.first, (*pp.second->packElems)[pi], l);
                    } else {
                      Ent* ve = (*pp.second->valPack)[pi];
                      if (names.n <= pp.first)
                        names.resize(pp.first + 1);
                      undo.push(Undo{pp.first, false, names[pp.first]});
                      names[pp.first] = ve;
                    }
                  }
                  elems.push(evalSlice(patS));
                  leave(mk);
                }
                Expr* res = nullptr;
                if (initS < initE) {
                  Expr* iv = evalSlice(initS);
                  if (leftFold) {
                    res = iv;
                    for (u32 pi = 0; pi < elems.n; pi++)
                      res = combine(res, elems[pi]);
                  } else {
                    res = iv;
                    for (u32 pi = elems.n; pi-- > 0;)
                      res = combine(elems[pi], res);
                  }
                } else if (!elems.n) {
                  res = foldOp == T_ANDAND  ? num(1, types.tbool, l)
                        : foldOp == T_OROR  ? num(0, types.tbool, l)
                        : foldOp == T_COMMA ? retypeVoid(num(0, types.ti32, l))
                                            : num(0, types.ti32, l);
                } else if (leftFold) {
                  res = elems[0];
                  for (u32 pi = 1; pi < elems.n; pi++)
                    res = combine(res, elems[pi]);
                } else {
                  res = elems.back();
                  for (u32 pi = elems.n - 1; pi-- > 0;)
                    res = combine(elems[pi], res);
                }
                at = endPos + 1;
                return res;
              }
            }
          }
        }
        // Parenthesized function/template call: (std::min)(a, b)
        CxxScope* qsc = nullptr;
        u32 nextOff = 0;
        bool hasQ = peekScopePrefix(0, qsc, nextOff);
        u32 nmOff = hasQ ? nextOff : 0;
        if (k(nmOff) == T_IDENT && !key(nmOff) && k(nmOff + 1) == T_RPAREN && k(nmOff + 2) == T_LPAREN) {
          Sym nm = peek(nmOff).s;
          Ent* ov = hasQ ? cxxLookupInScope(qsc, nm, false) : cxxLookupName(nm);
          if (ov && ov->k == Ent::Overload && ((ov->overloads && ov->overloads->n) || (ov->ftmpls && ov->ftmpls->n))) {
            at += nmOff + 3;  // consume [scope::]name ) (
            Vec<Expr*> args;
            Vec<bool> lv, cs;
            cxxParseArgList(args, &lv, &cs, T_RPAREN);
            expect(T_RPAREN);
            Vec<CxxFunc*> cands;
            Vec<CxxFuncTmpl*> ftmpls;
            if (ov->overloads)
              for (CxxFunc* cf : *ov->overloads)
                cands.push(cf);
            if (ov->ftmpls)
              for (CxxFuncTmpl* ft : *ov->ftmpls)
                ftmpls.push(ft);
            Vec<CxxTmplArg> noExpl;
            CxxFunc* cf = cxxResolveCall(cands, ftmpls, noExpl, false, args, lv, cs, l, S(nm));
            return cxxCallFunc(cf, nullptr, args, l);
          }
        }
      }
      bool savedInTmpl = inTmplArg;
      inTmplArg = false;
      Expr* e = expr();
      inTmplArg = savedInTmpl;
      expect(T_RPAREN);
      return e;
    }
    case C_NUM: at++; return number(t);
    case C_CHAR: {
      at++;
      const char* p = S(t.s);
      bool u8c = p[0] == 'u' && p[1] == '8';
      bool wide = *p != '\'';
      while (*p != '\'')
        p++;
      p++;
      u32 v = *p == '\\' ? cEscape(p) : (u8)*p++;
      if (*p != '\'')
        cError(l, "a character constant of one character is supported");
      if (cxx && !wide) {
        Expr* r = num(wrap(v, tchar), tchar, l);
        r->cRank = 3;
        return r;
      }
      return num(wide ? v : wrap(v, tchar), u8c ? types.tu8 : types.ti32, l);
    }
    case T_STR: return string();
    default: break;
    }
    if (cxx) {
      if (k() == T_LBRACK && k(1) != T_LBRACK)
        return cxxLambdaExpr(l);
      switch (key()) {
      case K_true: at++; return num(1, types.tbool, l);
      case K_false: at++; return num(0, types.tbool, l);
      case K_nullptr: {
        at++;
        Expr* e = mk(EK::Null, types.ptr(types.tvoid), l);
        e->cRank = 6;
        return e;
      }
      case K_noexcept:
        if (k(1) == T_LPAREN) {
          at++;
          skipParens();
          return num(1, types.tbool, l);
        }
        break;
      case K_requires: return cxxRequiresExpr(l);
      case K_this:
        at++;
        if (!thisVar)
          cError(l, "'this' used outside non-static member function");
        if (curClass && curClass->lamOuterClass) {
          if (!curClass->lamHasThis)
            cError(l, "'this' was not captured for this lambda function");
          return cxxOuterThis(l);
        }
        return nameOf(thisVar, l);
      case K_static_cast:
      case K_reinterpret_cast:
      case K_const_cast:
      case K_dynamic_cast: return cxxCastExpr(key(), l);
      case K_typeid: return cxxTypeidExpr(l);
      case K_operator: {
        Sym opNm = parseOperatorName();
        if (k() == T_LPAREN) {
          expect(T_LPAREN);
          Vec<Expr*> args;
          Vec<bool> lv, cs;
          cxxParseArgList(args, &lv, &cs, T_RPAREN);
          expect(T_RPAREN);
          if (curClass && thisVar) {
            Vec<CxxFunc*> mcands;
            Vec<CxxFuncTmpl*> mftmpls;
            cxxCollectMethods(curClass, opNm, mcands, &mftmpls);
            if (mcands.n || mftmpls.n) {
              Vec<CxxTmplArg> noExpl;
              CxxFunc* cf = cxxResolveCall(mcands, mftmpls, noExpl, false, args, lv, cs, l, S(opNm), false, thisConst);
              return cxxCallFunc(cf, nameOf(thisVar, l), args, l);
            }
          }
          if (Ent* oe = cxxLookupName(opNm); oe && oe->k == Ent::Overload) {
            static const Vec<CxxFuncTmpl*> emptyTmpls;
            Vec<CxxTmplArg> noExpl;
            CxxFunc* cf = cxxResolveCall(*oe->overloads, oe->ftmpls ? *oe->ftmpls : emptyTmpls, noExpl, false, args, lv, cs, l, S(opNm));
            return cxxCallFunc(cf, nullptr, args, l);
          }
        }
        cError(l, "'%s' is not declared", S(opNm));
      }
      default: break;
      }
      if (k() == T_IDENT && !key() && k(1) == T_LPAREN) {
        std::string_view tr = S(peek().s);
        if (cxxIsTypeTraitName(tr))
          return cxxEvalTypeTrait(tr, l);
      }
      switch (key()) {
      case K_auto:
        if (k(1) == T_LPAREN || k(1) == T_LBRACE) {
          bool braced = k(1) == T_LBRACE;
          at += 2;
          Expr* arg = rv(assignment());
          expect(braced ? T_RBRACE : T_RPAREN);
          if (arg->ty->plain()->kind == Type::Struct) {
            CStruct* cs = (CStruct*)arg->ty->plain()->sd;
            needComplete(cs->ty, l);
            if (!cs->copyCtor && !cs->moveCtor)
              return arg;
            Vec<Expr*> a1;
            a1.push(arg);
            return cxxTempConstruct(cs, a1, l, braced);
          }
          return arg;
        }
        break;
      case K_decltype:
      case K___decltype: {
        TokPos dsv = savePos();
        Spec sp;
        specifiers(sp);
        if (k() == T_LPAREN || k() == T_LBRACE) {
          bool braced = accept(T_LBRACE);
          if (!braced)
            expect(T_LPAREN);
          u16 endTok = braced ? T_RBRACE : T_RPAREN;
          Vec<Expr*> args;
          cxxParseArgList(args, nullptr, nullptr, endTok);
          expect(endTok);
          if (sp.ty->plain()->kind == Type::Struct)
            return cxxTempConstruct((CStruct*)sp.ty->plain()->sd, args, l, braced);
          Expr* r = args.n ? cast(rv(args[0]), sp.ty) : zero(sp.ty, l);
          r->cRank = sp.rank;
          return r;
        }
        restorePos(dsv);
        break;
      }
      case K_bool:
      case K_char:
      case K_wchar_t:
      case K_char8_t:
      case K_char16_t:
      case K_char32_t:
      case K_short:
      case K_int:
      case K_long:
      case K_signed:
      case K_unsigned:
      case K_float:
      case K_double:
      case K_void: {
        Spec sp;
        specifiers(sp);
        bool braced = accept(T_LBRACE);
        if (!braced)
          expect(T_LPAREN);
        u16 endTok = braced ? T_RBRACE : T_RPAREN;
        if (accept(endTok)) {
          if (sp.ty->kind == Type::Void)
            return retypeVoid(num(0, types.ti32, l));
          Expr* z = zero(sp.ty, l);
          z->cRank = sp.rank;
          return z;
        }
        Expr* arg = rv(braced ? assignment() : expr());
        expect(endTok);
        Expr* r = cast(arg, sp.ty);
        if (r == arg && getExprEnum(r) && !sp.enumScope) {
          Expr* c = mk(EK::Cast, sp.ty->plain(), l);
          c->a = r;
          r = c;
        }
        r->cRank = sp.rank;
        return r;
      }
      default: break;
      }
      // Qualified name or qualified type functional cast: [::] (Scope ::)+ name
      CxxScope* qsc = nullptr;
      u32 nextOff = 0;
      if (peekScopePrefix(0, qsc, nextOff)) {
        u32 after = 0;
        if (Ent* te = cxxLookupTypeAt(0, &after)) {
          if (k(after) == T_LPAREN || k(after) == T_LBRACE) {
            bool braced = k(after) == T_LBRACE;
            if (te->ty->plain()->kind == Type::Struct)
              needComplete(te->ty->plain(), l);
            if (braced && (te->ty->plain()->kind == Type::Array ||
                           (te->ty->plain()->kind == Type::Struct && !((CStruct*)te->ty->plain()->sd)->hasUserCtor))) {
              at += after;
              Type* tty = te->ty;
              Vec<Stmt*> pre;
              Expr* lit = initializer(tty, l, &pre);
              Var* tmp = newVar(strtab.internf("__agg_%u", statics++), tty, l);
              tmp->mem = true;
              pre.push(let(tmp, lit, l));
              Expr* res = seq(pre, nameOf(tmp, l));
              res->cXval = true;
              return res;
            }
            at += after + 1;
            u16 endTok = braced ? T_RBRACE : T_RPAREN;
            Vec<Expr*> args;
            cxxParseArgList(args, nullptr, nullptr, endTok);
            expect(endTok);
            if (te->ty->plain()->kind == Type::Struct)
              return cxxTempConstruct((CStruct*)te->ty->plain()->sd, args, l, braced);
            Expr* a0 = args.n ? rv(args[0]) : nullptr;
            Expr* r = a0 ? cast(a0, te->ty) : zero(te->ty, l);
            if (r == a0 && getExprEnum(r) && !te->enumScope) {
              Expr* c = mk(EK::Cast, te->ty->plain(), l);
              c->a = r;
              r = c;
            }
            r->cRank = te->rank;
            if (te->enumScope)
              setExprEnum(r, te->enumScope->name);
            return r;
          }
        }
        at += nextOff;
        acceptKey(K_template);
        Sym nm = key() == K_operator ? parseOperatorName() : ident("a qualified name");
        if (qsc->isClass && qsc->cls) {
          Vec<CxxFunc*> mcands;
          Vec<CxxFuncTmpl*> mftmpls;
          cxxCollectMethods(qsc->cls, nm, mcands, &mftmpls);
          bool hasExpl = mftmpls.n && k() == T_LT && skipAngleBrackets(at) < toks.n && toks[skipAngleBrackets(at)].k == T_LPAREN;
          if (hasExpl || ((mcands.n || mftmpls.n) && k() == T_LPAREN)) {
            Vec<CxxTmplArg> explArgs;
            if (hasExpl)
              parseTemplateArgs(explArgs, mftmpls.n == 1 ? &mftmpls[0]->params : nullptr);
            expect(T_LPAREN);
            Vec<Expr*> args;
            Vec<bool> lv, cs;
            cxxParseArgList(args, &lv, &cs, T_RPAREN);
            expect(T_RPAREN);
            CxxFunc* cf = cxxResolveCall(mcands, mftmpls, explArgs, hasExpl, args, lv, cs, l, S(nm), false, thisConst);
            if (cf->member == MK_STATIC)
              return cxxCallFunc(cf, nullptr, args, l, true);
            if (!thisVar || !curClass || !isBaseOf(qsc->cls, curClass))
              cError(l, "cannot call non-static member '%s' without object", S(nm));
            return cxxCallFunc(cf, nameOf(thisVar, l), args, l, true);
          }
          if (thisVar && curClass && isBaseOf(qsc->cls, curClass)) {
            if (std::string_view(S(nm)) == "operator=" && k() == T_LPAREN) {
              at++;
              Vec<Expr*> args;
              cxxParseArgList(args, nullptr, nullptr, T_RPAREN);
              expect(T_RPAREN);
              if (args.n == 1 && !qsc->cls->isEmptyClass) {
                u64 off = 0;
                baseOffset(curClass, qsc->cls, off);
                Expr* dst = cxxPtrAdjust(nameOf(thisVar, l), types.ptr(qsc->cls->ty), (i64)off, l);
                Expr* src = args[0];
                if (src->ty->plain() != qsc->cls->ty && src->ty->plain()->kind == Type::Struct) {
                  u64 soff = 0;
                  if (baseOffset((CStruct*)src->ty->plain()->sd, qsc->cls, soff))
                    src = deref(cxxPtrAdjust(addrOf(src, types.ptr(src->ty->plain())), types.ptr(qsc->cls->ty), (i64)soff, l), l);
                }
                Vec<Stmt*> ps;
                ps.push(store(deref(dst, l), rv(src)));
                return seq(ps, deref(dst, l));
              }
              return deref(nameOf(thisVar, l), l);
            }
          }
          if (thisVar && curClass && isBaseOf(qsc->cls, curClass)) {
            u64 off = 0;
            if (cxxFindField(qsc->cls, nm, off))
              return member(retype(nameOf(thisVar, l), types.ptr(qsc->cls->ty)), nm, l);
          }
          if (unevalDepth) {
            u64 off = 0;
            if (cxxFindField(qsc->cls, nm, off))
              return member(mk(EK::Null, types.ptr(qsc->cls->ty), l), nm, l);
          }
          if (Ent* se = cxxLookupInScope(qsc, nm, false)) {
            if (se->k == Ent::VarTmpl && k() == T_LT) {
              Vec<CxxTmplArg> targs;
              parseTemplateArgs(targs, &se->vtmpl->params);
              return use(instantiateVarTmpl(se->vtmpl, targs, l), nm, l);
            }
            return use(se, nm, l);
          }
          cError(l, "'%s' is not a member of '%s'", S(nm), S(qsc->name));
        }
        Ent* e = cxxLookupInScope(qsc, nm, false);
        if (!e && qsc == globalNs)
          e = get(names, nm);
        if (!e)
          cError(l, "'%s' is not declared in scope", S(nm));
        if (e->k == Ent::VarTmpl && k() == T_LT) {
          Vec<CxxTmplArg> targs;
          parseTemplateArgs(targs, &e->vtmpl->params);
          return use(instantiateVarTmpl(e->vtmpl, targs, l), nm, l);
        }
        if (e->k == Ent::Overload) {
          static const Vec<CxxFuncTmpl*> emptyTmpls;
          const Vec<CxxFuncTmpl*>& ftmpls = e->ftmpls ? *e->ftmpls : emptyTmpls;
          bool hasExpl = ftmpls.n && k() == T_LT && skipAngleBrackets(at) < toks.n && toks[skipAngleBrackets(at)].k == T_LPAREN;
          if (hasExpl || k() == T_LPAREN) {
            Vec<CxxTmplArg> explArgs;
            if (hasExpl)
              parseTemplateArgs(explArgs, ftmpls.n == 1 ? &ftmpls[0]->params : nullptr);
            expect(T_LPAREN);
            Vec<Expr*> args;
            Vec<bool> lv, cs;
            cxxParseArgList(args, &lv, &cs, T_RPAREN);
            expect(T_RPAREN);
            static const Vec<CxxFunc*> emptyFns;
            CxxFunc* cf = cxxResolveCall(e->overloads ? *e->overloads : emptyFns, ftmpls, explArgs, hasExpl, args, lv, cs, l, S(nm));
            return cxxCallFunc(cf, nullptr, args, l);
          }
          if (ftmpls.n && k() == T_LT) {
            Vec<CxxTmplArg> explArgs;
            parseTemplateArgs(explArgs, ftmpls.n == 1 ? &ftmpls[0]->params : nullptr);
            CxxFuncTmpl* chosen = ftmpls[0];
            for (CxxFuncTmpl* cand : ftmpls)
              if (cand->params.n >= explArgs.n) {
                chosen = cand;
                break;
              }
            while (explArgs.n < chosen->params.n && chosen->params[explArgs.n].defStart)
              explArgs.push(cxxEvalTmplDefault(chosen->params[explArgs.n], chosen->params, explArgs, chosen->scope, chosen->owner));
            CxxFunc* cf = instantiateFuncTmpl(chosen, explArgs, l);
            addFunc(cf->fn);
            Expr* fe = mk(EK::Name, cf->fn->ty, l);
            fe->fn = cf->fn;
            return fe;
          }
        }
        return use(e, nm, l);
      }
      // Unqualified type functional cast / temporary construction: T(args) or T{args}
      u32 after = 0;
      if (Ent* te = cxxLookupTypeAt(0, &after)) {
        bool shadowedByVal = false;
        if (after == 1 && k() == T_IDENT && !key() && !(curClass && peek().s == curClass->name)) {
          Ent* ve = cxxLookupName(peek().s);
          if (ve && ve->k != Ent::Typedef && ve->k != Ent::Tag && ve->k != Ent::ClassTmpl &&
              ve->k != Ent::AliasTmpl)
            shadowedByVal = true;
        }
        if (!shadowedByVal && (k(after) == T_LPAREN || k(after) == T_LBRACE)) {
          bool braced = k(after) == T_LBRACE;
          if (te->ty->plain()->kind == Type::Struct)
            needComplete(te->ty->plain(), l);
          if (braced && (te->ty->plain()->kind == Type::Array ||
                         (te->ty->plain()->kind == Type::Struct && !((CStruct*)te->ty->plain()->sd)->hasUserCtor))) {
            at += after;
            Type* tty = te->ty;
            Vec<Stmt*> pre;
            Expr* lit = initializer(tty, l, &pre);
            Var* tmp = newVar(strtab.internf("__agg_%u", statics++), tty, l);
            tmp->mem = true;
            pre.push(let(tmp, lit, l));
            Expr* res = seq(pre, nameOf(tmp, l));
            res->cXval = true;
            return res;
          }
          at += after + 1;
          u16 endTok = braced ? T_RBRACE : T_RPAREN;
          Vec<Expr*> args;
          cxxParseArgList(args, nullptr, nullptr, endTok);
          expect(endTok);
          if (te->ty->plain()->kind == Type::Struct)
            return cxxTempConstruct((CStruct*)te->ty->plain()->sd, args, l, braced);
          Expr* a0 = args.n ? rv(args[0]) : nullptr;
          Expr* r = a0 ? cast(a0, te->ty) : zero(te->ty, l);
          if (r == a0 && getExprEnum(r) && !te->enumScope) {
            Expr* c = mk(EK::Cast, te->ty->plain(), l);
            c->a = r;
            r = c;
          }
          r->cRank = te->rank;
          if (te->enumScope)
            setExprEnum(r, te->enumScope->name);
          return r;
        }
      }
    }
    if (key() == K__Generic) {
      at++;
      expect(T_LPAREN);
      unevalDepth++;
      Expr* ctrl = assignment();
      unevalDepth--;
      Type* ct = ctrl->ty->plain();
      u8 crk = ctrl->cRank;
      if (ct->kind == Type::Array)
        ct = types.ptr(ct->elem), crk = 0;
      Expr* match = nullptr;
      Expr* def = nullptr;
      u32 defPos = 0;
      struct SeenTy {
        Type* ty;
        u8 rank;
      };
      Vec<SeenTy> seen;
      while (accept(T_COMMA)) {
        if (acceptKey(K_default)) {
          expect(T_COLON);
          if (def)
            cError(l, "duplicate default in _Generic");
          defPos = at;
          unevalDepth++;
          def = assignment();
          unevalDepth--;
        } else {
          u8 rk = 0;
          Type* ty = typeName_(&rk)->plain();
          expect(T_COLON);
          for (SeenTy prev : seen)
            if (prev.ty == ty && prev.rank == rk)
              cError(l, "duplicate type %s in _Generic", tn(ty));
          seen.push(SeenTy{ty, rk});
          bool hit = ty == ct && rk == crk;
          if (!hit)
            unevalDepth++;
          Expr* e = assignment();
          if (!hit)
            unevalDepth--;
          if (hit && !match)
            match = e;
        }
      }
      expect(T_RPAREN);
      if (!match && def && !unevalDepth) {
        u32 end = at;
        at = defPos;
        def = assignment();
        at = end;
      }
      Expr* res = match ? match : def;
      if (!res)
        cError(l, "no matching type %s in _Generic", tn(ct));
      return res;
    }
    if (key() == K___builtin_va_start || key() == K___builtin_va_end ||
        key() == K___builtin_va_copy || key() == K___builtin_va_arg) {
      u8 bk = key();
      at++;
      expect(T_LPAREN);
      if (T.cc != CC_SYSV_X64 && T.cc != CC_AAPCS64)
        cError(l, "stdarg builtins are not supported on this target yet");
      auto vaPtr = [&](Expr* e) -> Expr* {
        if (T.cc == CC_AAPCS64 && e->ty->plain() == tvaTag) {
          taken(e);
          Expr* a = mk(EK::AddrOf, types.ptr(tvaTag), e->loc);
          a->a = e;
          return a;
        }
        e = rv(e);
        if (e->ty->plain() != types.ptr(tvaTag))
          cError(e->loc, "expected va_list");
        return e;
      };
      auto vaField = [&](Var* pv, u32 idx) -> Expr* {
        const Field& fd = tvaTag->sd->fields[idx];
        Expr* f = mk(EK::Field, fd.ty, l);
        f->a = nameOf(pv, l);
        f->sym = fd.name;
        f->ival = (i64)fd.off;
        return f;
      };
      if (bk == K___builtin_va_start) {
        if (!fn || !fn->variadic)
          cError(l, "va_start used in a non-variadic function");
        Expr* ap = vaPtr(assignment());
        expect(T_COMMA);
        assignment();
        expect(T_RPAREN);
        Expr* c = mk(EK::Call, types.tvoid, l);
        c->builtin = BI_VASTART;
        Vec<Expr*> a;
        a.push(ap);
        c->args = A.slice(a);
        return c;
      }
      if (bk == K___builtin_va_end) {
        Expr* ap = vaPtr(assignment());
        expect(T_RPAREN);
        return retypeVoid(ap);
      }
      if (bk == K___builtin_va_copy) {
        Expr* d = vaPtr(assignment());
        expect(T_COMMA);
        Expr* s = vaPtr(assignment());
        expect(T_RPAREN);
        return retypeVoid(assign(deref(d, l), deref(s, l), l));
      }
      // __builtin_va_arg(ap, T): System V AMD64 ABI 3.5.7
      Expr* ap = vaPtr(assignment());
      expect(T_COMMA);
      Type* ty = typeName_();
      expect(T_RPAREN);
      needComplete(ty, l);
      noLongDouble(ty, l);
      if (ty->kind == Type::Struct || ty->kind == Type::Array)
        cError(l, "va_arg of aggregate type is not supported yet");
      bool isFp = ty->isFloat();
      Type* pu8 = types.ptr(types.tu8);
      Vec<Stmt*> ss;
      Var* pv = newVar(0, types.ptr(tvaTag), l);
      ss.push(let(pv, ap, l));
      Var* av = newVar(0, pu8, l);
      ss.push(let(av, nullptr, l));
      if (T.cc == CC_AAPCS64) {
        u32 offField = isFp ? 4 : 3;
        u32 topField = isFp ? 2 : 1;
        i64 step = isFp ? 16 : 8;
        Var* ov = newVar(0, types.ti32, l);
        ss.push(let(ov, vaField(pv, offField), l));
        // then: a = p->top + (isize)o; p->offs = o + step;
        Vec<Stmt*> th;
        Expr* ptrAdd = mk(EK::Binary, pu8, l);
        ptrAdd->op = T_PLUS;
        ptrAdd->a = vaField(pv, topField);
        ptrAdd->b = cast(nameOf(ov, l), tintptr());
        th.push(exprStmt(assign(nameOf(av, l), ptrAdd, l)));
        th.push(exprStmt(assign(vaField(pv, offField), binary(T_PLUS, nameOf(ov, l), num(step, types.ti32, l), l), l)));
        // else: a = p->__stack; p->__stack = a + 8;
        Vec<Stmt*> el;
        el.push(exprStmt(assign(nameOf(av, l), vaField(pv, 0), l)));
        Expr* ovAdd = mk(EK::Binary, pu8, l);
        ovAdd->op = T_PLUS;
        ovAdd->a = nameOf(av, l);
        ovAdd->b = num(8, tintptr(), l);
        el.push(exprStmt(assign(vaField(pv, 0), ovAdd, l)));
        Stmt* ifs = mkS(SK::If, l);
        ifs->e = binary(T_LT, nameOf(ov, l), num(0, types.ti32, l), l);
        ifs->then_ = mkS(SK::Block, l);
        ifs->then_->body = A.slice(th);
        ifs->else_ = mkS(SK::Block, l);
        ifs->else_->body = A.slice(el);
        ss.push(ifs);
        return seq(ss, deref(retype(nameOf(av, l), types.ptr(ty)), l));
      }
      u32 offField = isFp ? 1 : 0;
      i64 limit = isFp ? 160 : 40;
      i64 step = isFp ? 16 : 8;
      Var* ov = newVar(0, types.tu32, l);
      ss.push(let(ov, vaField(pv, offField), l));
      // then: a = p->reg_save_area + o; p->offset = o + step;
      Vec<Stmt*> th;
      Expr* ptrAdd = mk(EK::Binary, pu8, l);
      ptrAdd->op = T_PLUS;
      ptrAdd->a = vaField(pv, 3);
      ptrAdd->b = cast(nameOf(ov, l), tintptr());
      th.push(exprStmt(assign(nameOf(av, l), ptrAdd, l)));
      th.push(exprStmt(assign(vaField(pv, offField), binary(T_PLUS, nameOf(ov, l), num(step, types.tu32, l), l), l)));
      // else: a = p->overflow_arg_area; p->overflow_arg_area = a + 8;
      Vec<Stmt*> el;
      el.push(exprStmt(assign(nameOf(av, l), vaField(pv, 2), l)));
      Expr* ovAdd = mk(EK::Binary, pu8, l);
      ovAdd->op = T_PLUS;
      ovAdd->a = nameOf(av, l);
      ovAdd->b = num(8, tintptr(), l);
      el.push(exprStmt(assign(vaField(pv, 2), ovAdd, l)));
      Stmt* ifs = mkS(SK::If, l);
      ifs->e = binary(T_LE, nameOf(ov, l), num(limit, types.tu32, l), l);
      ifs->then_ = mkS(SK::Block, l);
      ifs->then_->body = A.slice(th);
      ifs->else_ = mkS(SK::Block, l);
      ifs->else_->body = A.slice(el);
      ss.push(ifs);
      return seq(ss, deref(retype(nameOf(av, l), types.ptr(ty)), l));
    }
    if (key() == K___builtin_offsetof) {
      at++;
      expect(T_LPAREN);
      Type* s = typeName_();
      expect(T_COMMA);
      Expr* e = deref(mk(EK::Null, types.ptr(s), l), l);
      Sym n = ident("a member's name");
      e = member(e, n, l);
      while (k() == T_DOT || k() == T_LBRACK) {
        if (accept(T_DOT)) {
          e = member(e, ident("a member's name"), l);
        } else {
          at++;
          Expr* idx = fold(expr());
          expect(T_RBRACK);
          if (e->ty->kind != Type::Array && e->ty->kind != Type::Ptr)
            cError(l, "%s cannot be indexed", tn(e->ty));
          needComplete(e->ty->elem, l);
          e = index(e, idx, l);
        }
      }
      expect(T_RPAREN);
      Address a;
      if (!lvAddress(e, a))
        cError(l, "not a constant offset");
      return num((u64)a.off, tuintptr(), l);
    }
    if (t.k != T_IDENT || key())
      cError(l, "expected an expression, found '%s'", at < toks.n ? S(t.s) : "end of file");
    std::string_view s = S(t.s);
    if (k(1) == T_LPAREN &&
        (s == "__isnan" || s == "__isnanf" || s == "__builtin_isnan" || s == "__isinf" || s == "__isinff" ||
         s == "__builtin_isinf" || s == "__isfinite" || s == "__isfinitef" || s == "__builtin_isfinite" ||
         s == "__signbit" || s == "__signbitf" || s == "__builtin_signbit")) {
      at++;
      expect(T_LPAREN);
      Expr* a = rv(assignment());
      expect(T_RPAREN);
      bool isF = s == "__isnanf" || s == "__isinff" || s == "__isfinitef" || s == "__signbitf";
      bool isGen = s.size() > 10 && s.substr(0, 10) == "__builtin_";
      Type* ft = isGen && a->ty->plain()->isFloat() ? a->ty->plain() : (isF ? types.tf32 : types.tf64);
      if (ft == tldouble) {
        noLongDouble(ft, l);
        ft = types.tf64;
      }
      a = convert(a, ft, "argument");
      if (s == "__isnan" || s == "__isnanf" || s == "__builtin_isnan") {
        Vec<Stmt*> ss;
        Var* v = newVar(0, ft, l);
        ss.push(let(v, a, l));
        return seq(ss, cast(binary(T_NE, nameOf(v, l), nameOf(v, l), l), types.ti32));
      }
      Type* ut = ft->bits == 32 ? types.tu32 : types.tu64;
      Vec<Expr*> ba;
      ba.push(a);
      Expr* bc = mk(EK::Call, ut, l);
      bc->builtin = BI_BITCAST;
      bc->args = A.slice(ba);
      if (s == "__signbit" || s == "__signbitf" || s == "__builtin_signbit")
        return cast(binary(T_SHR, bc, num(ft->bits - 1, ut, l), l), types.ti32);
      u64 mask = ft->bits == 32 ? 0x7fffffffu : 0x7fffffffffffffffull;
      u64 inf = ft->bits == 32 ? 0x7f800000u : 0x7ff0000000000000ull;
      if (s == "__isfinite" || s == "__isfinitef" || s == "__builtin_isfinite")
        return cast(binary(T_NE, binary(T_AMP, bc, num(inf, ut, l), l), num(inf, ut, l), l), types.ti32);
      return cast(binary(T_EQ, binary(T_AMP, bc, num(mask, ut, l), l), num(inf, ut, l), l), types.ti32);
    }
    if (cxx) {
      Ent* locE = get(names, t.s);
      if (locE && locE->k == Ent::Overload && fn && locE->depth >= fnBaseDepth && k(1) == T_LPAREN) {
        at += 2;
        Vec<Expr*> args;
        Vec<bool> lv, cs;
        cxxParseArgList(args, &lv, &cs, T_RPAREN);
        expect(T_RPAREN);
        Vec<CxxFunc*> cands;
        Vec<CxxFuncTmpl*> allTmpls;
        if (locE->overloads)
          for (CxxFunc* f : *locE->overloads)
            cands.push(f);
        if (locE->ftmpls)
          for (CxxFuncTmpl* ft : *locE->ftmpls)
            allTmpls.push(ft);
        auto addAdlScope = [&](CxxScope* sc) {
          if (!sc)
            return;
          Ent* ae = cxxLookupInScope(sc, t.s, false);
          if (ae && ae->k == Ent::Overload) {
            if (ae->overloads)
              for (CxxFunc* f : *ae->overloads) {
                bool dup = false;
                for (CxxFunc* ex : cands)
                  if (ex == f)
                    dup = true;
                if (!dup)
                  cands.push(f);
              }
            if (ae->ftmpls)
              for (CxxFuncTmpl* ft : *ae->ftmpls) {
                bool dup = false;
                for (CxxFuncTmpl* ex : allTmpls)
                  if (ex == ft)
                    dup = true;
                if (!dup)
                  allTmpls.push(ft);
              }
          }
        };
        auto addAdlCls = [&](auto& self, CStruct* cs) -> void {
          if (!cs)
            return;
          if (cs->scope)
            for (CxxScope* ns = cs->scope->parent; ns; ns = ns->parent)
              if (!ns->isClass)
                addAdlScope(ns);
          for (const auto& b : cs->cxxBases)
            self(self, b.base);
        };
        for (Expr* a : args) {
          Type* aty = a->ty->plain();
          if (aty->kind == Type::Ptr)
            aty = aty->elem->plain();
          if (aty->kind == Type::Struct)
            addAdlCls(addAdlCls, (CStruct*)aty->sd);
          else if (aty->kind == Type::Int) {
            Sym es = getExprEnum(a);
            if (!es && a->k == EK::Int && a->sym)
              es = a->sym;
            if (es) {
              CxxScope* esc = nullptr;
              if (Ent* te = cxxLookupTag(es); te && te->enumScope)
                esc = te->enumScope;
              else
                esc = cxxLookupScope(es);
              if (esc)
                for (CxxScope* ns = esc->parent; ns; ns = ns->parent)
                  if (!ns->isClass)
                    addAdlScope(ns);
            }
          }
        }
        Vec<CxxTmplArg> noExpl;
        CxxFunc* cf = cxxResolveCall(cands, allTmpls, noExpl, false, args, lv, cs, l, S(t.s));
        return cxxCallFunc(cf, nullptr, args, l);
      }
      if (locE && locE->k != Ent::Typedef &&
          (locE->isTmplParam || (fn && locE->depth >= fnBaseDepth) ||
           (locE->k == Ent::Var_ && locE->var && locE->var->value && locE->var->value->k == EK::Int) ||
           (curClass && curClass->lamOuterClass && locE->depth > 0 && locE->k == Ent::Var_ && locE->var && locE->var->global))) {
        if (locE->k == Ent::VarTmpl && k(1) == T_LT) {
          at++;
          Vec<CxxTmplArg> targs;
          parseTemplateArgs(targs, &locE->vtmpl->params);
          return use(instantiateVarTmpl(locE->vtmpl, targs, l), t.s, l);
        }
        at++;
        return use(locE, t.s, l);
      }
      if (curClass) {
        u64 off = 0;
        if (curClass->lamOuterClass && thisVar && cxxFindField(curClass, t.s, off)) {
          at++;
          return member(nameOf(thisVar, l), t.s, l);
        }
        CStruct* cls = curClass->lamOuterClass ? curClass->lamOuterClass : curClass;
        Expr* clsThis = curClass->lamOuterClass ? (curClass->lamHasThis ? cxxOuterThis(l) : nullptr)
                                                : (thisVar ? nameOf(thisVar, l) : nullptr);
        if (clsThis && !curClass->lamOuterClass && curCxxFn && curCxxFn->isConstMethod)
          clsThis->cPtrConst = true;
        Vec<CxxFunc*> mcands;
        Vec<CxxFuncTmpl*> mftmpls;
        cxxCollectMethods(cls, t.s, mcands, &mftmpls);
        bool hasExpl = mftmpls.n && k(1) == T_LT && skipAngleBrackets(at + 1) < toks.n && toks[skipAngleBrackets(at + 1)].k == T_LPAREN;
        if (hasExpl || ((mcands.n || mftmpls.n) && k(1) == T_LPAREN)) {
          at++;
          Vec<CxxTmplArg> explArgs;
          if (hasExpl)
            parseTemplateArgs(explArgs, mftmpls.n == 1 ? &mftmpls[0]->params : nullptr);
          expect(T_LPAREN);
          Vec<Expr*> args;
          Vec<bool> lv, cs;
          cxxParseArgList(args, &lv, &cs, T_RPAREN);
          expect(T_RPAREN);
          CxxFunc* cf = cxxResolveCall(mcands, mftmpls, explArgs, hasExpl, args, lv, cs, l, S(t.s), false,
                                       curClass->lamOuterClass ? curClass->lamOuterThisConst : thisConst);
          if (cf->member == MK_STATIC)
            return cxxCallFunc(cf, nullptr, args, l, true);
          if (!clsThis)
            cError(l, "cannot call non-static member '%s' in static method", S(t.s));
          return cxxCallFunc(cf, clsThis, args, l, false);
        }
        if (clsThis && cxxFindField(cls, t.s, off)) {
          at++;
          return member(clsThis, t.s, l);
        }
        if (Ent* cm = cxxLookupInScope(cls->scope, t.s, false)) {
          if (cm->k == Ent::VarTmpl && k(1) == T_LT) {
            at++;
            Vec<CxxTmplArg> targs;
            parseTemplateArgs(targs, &cm->vtmpl->params);
            Ent* inst = instantiateVarTmpl(cm->vtmpl, targs, l);
            return use(inst, t.s, l);
          }
          if (cm->k == Ent::Var_ || cm->k == Ent::Enum || cm->k == Ent::Func_) {
            at++;
            return use(cm, t.s, l);
          }
          if (cm->k == Ent::Overload && cm->overloads && cm->overloads->n == 1 && (*cm->overloads)[0]->member == MK_STATIC) {
            at++;
            CxxFunc* scf = (*cm->overloads)[0];
            if (!scf->defined && (scf->bodyTok || scf->initListTok) && (scf->owner || scf->friendClass))
              cxxInstantiateClassTmplMethod(scf);
            Func* sf = scf->fn;
            addFunc(sf);
            Expr* fe = mk(EK::Name, sf->ty, l);
            fe->fn = sf;
            return fe;
          }
        }
      }
      if (Ent* e = cxxLookupName(t.s)) {
        if (e->k == Ent::VarTmpl && k(1) == T_LT) {
          at++;
          Vec<CxxTmplArg> targs;
          parseTemplateArgs(targs, &e->vtmpl->params);
          return use(instantiateVarTmpl(e->vtmpl, targs, l), t.s, l);
        }
        if (e->k == Ent::Overload) {
          static const Vec<CxxFuncTmpl*> emptyTmpls;
          const Vec<CxxFuncTmpl*>& ftmpls = e->ftmpls ? *e->ftmpls : emptyTmpls;
          bool hasExpl = ftmpls.n && k(1) == T_LT && skipAngleBrackets(at + 1) < toks.n && toks[skipAngleBrackets(at + 1)].k == T_LPAREN;
          if (hasExpl || k(1) == T_LPAREN) {
            at++;
            Vec<CxxTmplArg> explArgs;
            if (hasExpl)
              parseTemplateArgs(explArgs, ftmpls.n == 1 ? &ftmpls[0]->params : nullptr);
            expect(T_LPAREN);
            Vec<Expr*> args;
            Vec<bool> lv, cs;
            cxxParseArgList(args, &lv, &cs, T_RPAREN);
            expect(T_RPAREN);
            Vec<CxxFunc*> cands;
            Vec<CxxFuncTmpl*> allTmpls;
            if (e->overloads)
              for (CxxFunc* f : *e->overloads)
                cands.push(f);
            for (CxxFuncTmpl* ft : ftmpls)
              allTmpls.push(ft);
            // C++ [basic.lookup.argdep]: merge ADL candidates from argument types
            auto addAdlScope = [&](CxxScope* sc) {
              if (!sc)
                return;
              Ent* ae = cxxLookupInScope(sc, t.s, false);
              if (ae && ae->k == Ent::Overload) {
                if (ae->overloads)
                  for (CxxFunc* f : *ae->overloads) {
                    bool dup = false;
                    for (CxxFunc* ex : cands)
                      if (ex == f)
                        dup = true;
                    if (!dup)
                      cands.push(f);
                  }
                if (ae->ftmpls)
                  for (CxxFuncTmpl* ft : *ae->ftmpls) {
                    bool dup = false;
                    for (CxxFuncTmpl* ex : allTmpls)
                      if (ex == ft)
                        dup = true;
                    if (!dup)
                      allTmpls.push(ft);
                  }
              }
            };
            if (blockUsedNs.n) {
              for (u32 bi = blockUsedNs.n; bi-- > 0;)
                addAdlScope(blockUsedNs[bi].second);
              for (CxxScope* sc = curNs; sc; sc = sc->parent)
                addAdlScope(sc);
              addAdlScope(globalNs);
            }
            auto addAdlCls = [&](auto& self, CStruct* cs) -> void {
              if (!cs)
                return;
              if (cs->scope)
                for (CxxScope* ns = cs->scope->parent; ns; ns = ns->parent)
                  if (!ns->isClass)
                    addAdlScope(ns);
              for (const auto& b : cs->cxxBases)
                self(self, b.base);
            };
            for (Expr* a : args) {
              Type* aty = a->ty->plain();
              if (aty->kind == Type::Ptr)
                aty = aty->elem->plain();
              if (aty->kind == Type::Struct)
                addAdlCls(addAdlCls, (CStruct*)aty->sd);
              else if (aty->kind == Type::Int) {
                Sym es = getExprEnum(a);
                if (!es && a->k == EK::Int && a->sym)
                  es = a->sym;
                if (es) {
                  CxxScope* esc = nullptr;
                  if (Ent* te = cxxLookupTag(es); te && te->enumScope)
                    esc = te->enumScope;
                  else
                    esc = cxxLookupScope(es);
                  if (esc)
                    for (CxxScope* ns = esc->parent; ns; ns = ns->parent)
                      if (!ns->isClass)
                        addAdlScope(ns);
                }
              }
            }
            CxxFunc* cf = cxxResolveCall(cands, allTmpls, explArgs, hasExpl, args, lv, cs, l, S(t.s));
            return cxxCallFunc(cf, nullptr, args, l);
          }
          if (ftmpls.n && k(1) == T_LT) {
            at++;
            Vec<CxxTmplArg> explArgs;
            parseTemplateArgs(explArgs, ftmpls.n == 1 ? &ftmpls[0]->params : nullptr);
            CxxFuncTmpl* chosen = ftmpls[0];
            for (CxxFuncTmpl* cand : ftmpls)
              if (cand->params.n >= explArgs.n) {
                chosen = cand;
                break;
              }
            while (explArgs.n < chosen->params.n && chosen->params[explArgs.n].defStart)
              explArgs.push(cxxEvalTmplDefault(chosen->params[explArgs.n], chosen->params, explArgs, chosen->scope, chosen->owner));
            CxxFunc* cf = instantiateFuncTmpl(chosen, explArgs, l);
            addFunc(cf->fn);
            Expr* fe = mk(EK::Name, cf->fn->ty, l);
            fe->fn = cf->fn;
            return fe;
          }
        }
        if (e->k == Ent::Overload && e->overloads && e->overloads->n >= 1) {
          at++;
          Func* sf = (*e->overloads)[0]->fn;
          addFunc(sf);
          Expr* fe = mk(EK::Name, sf->ty, l);
          fe->fn = sf;
          return fe;
        }
        at++;
        return use(e, t.s, l);
      }
    } else if (Ent* e = get(names, t.s)) {
      at++;
      return use(e, t.s, l);
    }
    if (k(1) == T_LPAREN && (s == "__builtin_alloca" || s == "alloca")) {
      at++;
      expect(T_LPAREN);
      Vec<Expr*> args;
      args.push(convert(assignment(), tuintptr(), "argument"));
      expect(T_RPAREN);
      Expr* e = mk(EK::Call, types.ptr(types.tvoid), l);
      e->builtin = BI_ALLOCA;
      e->args = A.slice(args);
      return e;
    }
    if (t.s < bname.n && bname[t.s])
      return builtinCall(builtinNames[bname[t.s] - 1]);
    if (s == "__func__" || s == "__FUNCTION__" || s == "__PRETTY_FUNCTION__") {
      at++;
      Expr* e = mk(EK::Str, types.array(tchar, strtab.len(fn ? fn->name : 0) + 1), l);
      e->sym = fn ? fn->name : strtab.intern("");
      return e;
    }
    if (s == "__builtin_expect") {
      at++;
      expect(T_LPAREN);
      Expr* e = convert(assignment(), tlong, "argument");
      expect(T_COMMA);
      assignment();
      expect(T_RPAREN);
      return e;
    }
    if (s == "__builtin_prefetch") {
      at++;
      expect(T_LPAREN);
      Vec<Expr*> args;
      args.push(convert(assignment(), types.ptr(types.tu8), "argument"));
      if (accept(T_COMMA)) {
        args.push(convert(assignment(), types.ti32, "argument"));
        if (accept(T_COMMA))
          assignment();
      }
      expect(T_RPAREN);
      Expr* e = mk(EK::Call, types.tvoid, l);
      e->builtin = BI_PREFETCH;
      e->args = A.slice(args);
      return e;
    }
    if (s == "__builtin_unreachable") {
      at++;
      expect(T_LPAREN);
      expect(T_RPAREN);
      Expr* e = mk(EK::Call, types.tvoid, l);
      e->builtin = BI_UNREACHABLE;
      return e;
    }
    if (s == "__builtin_inf" || s == "__builtin_huge_val" || s == "__builtin_inff" || s == "__builtin_huge_valf" ||
        s == "__builtin_infl" || s == "__builtin_huge_vall") {
      bool f32 = s.back() == 'f';
      at++;
      expect(T_LPAREN);
      expect(T_RPAREN);
      return fnum(__builtin_inf(), f32 ? types.tf32 : types.tf64, l);
    }
    if (s == "__builtin_nan" || s == "__builtin_nanf" || s == "__builtin_nanl" ||
        s == "__builtin_nans" || s == "__builtin_nansf" || s == "__builtin_nansl") {
      bool f32 = s.back() == 'f';
      at++;
      expect(T_LPAREN);
      if (k() != T_RPAREN)
        assignment();
      expect(T_RPAREN);
      return fnum(__builtin_nan(""), f32 ? types.tf32 : types.tf64, l);
    }
    if (s == "__builtin___clear_cache") {
      at++;
      expect(T_LPAREN);
      Expr* a = assignment();
      expect(T_COMMA);
      Expr* b = assignment();
      expect(T_RPAREN);
      Vec<Stmt*> ss;
      ss.push(effect(a));
      ss.push(effect(b));
      return seq(ss, retypeVoid(num(0, types.ti32, l)));
    }
    if (s == "__builtin_add_overflow" || s == "__builtin_sub_overflow" || s == "__builtin_mul_overflow") {
      at++;
      expect(T_LPAREN);
      Expr* ea = rv(assignment());
      expect(T_COMMA);
      Expr* eb = rv(assignment());
      expect(T_COMMA);
      Expr* er = rv(assignment());
      expect(T_RPAREN);
      Type* rt = er->ty->plain()->elem->plain();
      Type* ut = !rt->sign ? rt : rt->bits == 8 ? types.tu8
                              : rt->bits == 16  ? types.tu16
                              : rt->bits == 32  ? types.tu32
                                                : types.tu64;
      Vec<Stmt*> ss;
      Var* va = newVar(strtab.internf("__ova_%u", statics++), rt, l);
      Var* vb = newVar(strtab.internf("__ovb_%u", statics++), rt, l);
      Var* vp = newVar(strtab.internf("__ovp_%u", statics++), er->ty->plain(), l);
      Var* vr = newVar(strtab.internf("__ovr_%u", statics++), rt, l);
      ss.push(let(va, convert(ea, rt, "overflow operand"), l));
      ss.push(let(vb, convert(eb, rt, "overflow operand"), l));
      ss.push(let(vp, er, l));
      Tok op = s == "__builtin_add_overflow" ? T_PLUS : s == "__builtin_sub_overflow" ? T_MINUS
                                                                                      : T_STAR;
      Expr* res = cast(mkBin(op, cast(nameOf(va, l), ut), cast(nameOf(vb, l), ut), ut, l), rt);
      ss.push(let(vr, res, l));
      ss.push(store(deref(nameOf(vp, l), l), nameOf(vr, l)));
      Expr* ov = nullptr;
      if (op == T_PLUS) {
        if (!rt->sign) {
          ov = mkBin(T_LT, nameOf(vr, l), nameOf(va, l), types.tbool, l);
        } else {
          Expr* x1 = mkBin(T_CARET, nameOf(vr, l), nameOf(va, l), rt, l);
          Expr* x2 = mkBin(T_CARET, nameOf(vr, l), nameOf(vb, l), rt, l);
          ov = mkBin(T_LT, mkBin(T_AMP, x1, x2, rt, l), num(0, rt, l), types.tbool, l);
        }
      } else if (op == T_MINUS) {
        if (!rt->sign) {
          ov = mkBin(T_LT, nameOf(va, l), nameOf(vb, l), types.tbool, l);
        } else {
          Expr* x1 = mkBin(T_CARET, nameOf(va, l), nameOf(vb, l), rt, l);
          Expr* x2 = mkBin(T_CARET, nameOf(va, l), nameOf(vr, l), rt, l);
          ov = mkBin(T_LT, mkBin(T_AMP, x1, x2, rt, l), num(0, rt, l), types.tbool, l);
        }
      } else {
        Expr* aNz = mkBin(T_NE, nameOf(va, l), num(0, rt, l), types.tbool, l);
        Expr* divNe = mkBin(T_NE, mkBin(T_SLASH, nameOf(vr, l), nameOf(va, l), rt, l), nameOf(vb, l), types.tbool, l);
        if (!rt->sign) {
          ov = mkBin(T_ANDAND, aNz, divNe, types.tbool, l);
        } else {
          u64 minVal = 1ull << (rt->bits - 1);
          Expr* neg1 = mkBin(T_EQ, nameOf(va, l), num((u64)-1, rt, l), types.tbool, l);
          Expr* isMin = mkBin(T_EQ, nameOf(vb, l), num(minVal, rt, l), types.tbool, l);
          ov = mkBin(T_ANDAND, aNz, mkBin(T_OROR, mkBin(T_ANDAND, neg1, isMin, types.tbool, l), divNe, types.tbool, l), types.tbool, l);
        }
      }
      return seq(ss, ov);
    }
    if (s == "__atomic_thread_fence" || s == "__sync_synchronize" || s == "__atomic_signal_fence") {
      at++;
      expect(T_LPAREN);
      i64 mo = 5;
      Vec<Stmt*> side;
      if (s != "__sync_synchronize") {
        Expr* me = assignment();
        if (!evalInt(me, mo)) {
          side.push(exprStmt(rv(me)));
          mo = 5;
        }
      }
      expect(T_RPAREN);
      if (s == "__atomic_signal_fence" || mo == 0) {
        AsmStmt* a = A.make<AsmStmt>();
        a->vol = true;
        a->clobMem = true;
        Vec<AsmClob> clobs;
        clobs.push(AsmClob{strtab.intern("memory"), l});
        a->clobs = A.slice(clobs);
        Stmt* sm = mkS(SK::Asm, l);
        sm->asm_ = a;
        side.push(sm);
        Stmt* bl = mkS(SK::Block, l);
        bl->body = A.slice(side);
        Expr* e = mk(EK::Block, types.tvoid, l);
        e->st = bl;
        return e;
      }
      Expr* e = mk(EK::Call, types.tvoid, l);
      e->builtin = BI_ATOMIC_FENCE;
      return side.n ? seq(side, e) : e;
    }
    if (Expr* e = atomicBuiltin(s, l))
      return e;
    if (s.size() > 10 && s.substr(0, 10) == "__builtin_" && k(1) == T_LPAREN) {
      Sym raw = strtab.intern(s.substr(10));
      Ent* ge = cxx ? cxxLookupName(raw) : nullptr;
      if (!ge && cxx)
        ge = cxxLookupInScope(globalNs, raw, false);
      if (!ge)
        ge = get(names, raw);
      if (s == "__builtin_bit_cast") {
        at++;
        expect(T_LPAREN);
        Type* dst = typeName_();
        expect(T_COMMA);
        Expr* src = rv(assignment());
        expect(T_RPAREN);
        dst = dst->plain();
        Type* st = src->ty->plain();
        if (dst == st)
          return src;
        if (isScalar(dst) && isScalar(st) && dst->size() == st->size()) {
          Vec<Expr*> av;
          av.push(src);
          Expr* ce = mk(EK::Call, dst, l);
          ce->builtin = BI_BITCAST;
          ce->args = A.slice(av);
          return ce;
        }
        Vec<Stmt*> ss;
        Var* tmp = newVar(0, st, l);
        tmp->mem = true;
        ss.push(let(tmp, src, l));
        return seq(ss, deref(retype(addrOf(nameOf(tmp, l), types.ptr(st)), types.ptr(dst)), l));
      }
      if (s == "__builtin_popcountg" || s == "__builtin_clzg" || s == "__builtin_ctzg") {
        at++;
        expect(T_LPAREN);
        Expr* a = fold(assignment());
        Expr* defVal = nullptr;
        if (accept(T_COMMA))
          defVal = fold(assignment());
        expect(T_RPAREN);
        if (a->k == EK::Int) {
          u64 v = a->ival;
          u32 bits = a->ty->bits ? a->ty->bits : 32;
          if (bits < 64)
            v &= (1ull << bits) - 1;
          i64 res = 0;
          if (s == "__builtin_popcountg")
            res = __builtin_popcountll(v);
          else if (v == 0)
            res = defVal && defVal->k == EK::Int ? (i64)defVal->ival : (i64)bits;
          else if (s == "__builtin_clzg")
            res = __builtin_clzll(v) - (64 - (i64)bits);
          else
            res = __builtin_ctzll(v);
          return num((u64)res, types.ti32, l);
        }
        u8 bi = s == "__builtin_popcountg" ? BI_POPCOUNT : s == "__builtin_clzg" ? BI_CLZ
                                                                                 : BI_CTZ;
        Type* ut = a->ty->bits <= 32 ? types.tu32 : types.tu64;
        Vec<Expr*> av;
        av.push(convert(a, ut, "argument"));
        Expr* ce = mk(EK::Call, ut, l);
        ce->builtin = bi;
        ce->args = A.slice(av);
        return cast(ce, types.ti32);
      }
      if (s == "__builtin_ia32_pause") {
        at++;
        expect(T_LPAREN);
        expect(T_RPAREN);
        return mk(EK::Int, types.tvoid, l);
      }
      if (s == "__builtin_constant_p") {
        at++;
        expect(T_LPAREN);
        unevalDepth++;
        Expr* a = fold(assignment());
        unevalDepth--;
        expect(T_RPAREN);
        return num(a->k == EK::Int || a->k == EK::Float ? 1 : 0, types.ti32, l);
      }
      if (s == "__builtin_fpclassify") {
        at++;
        expect(T_LPAREN);
        Expr* cNan = assignment();
        expect(T_COMMA);
        Expr* cInf = assignment();
        expect(T_COMMA);
        Expr* cNorm = assignment();
        expect(T_COMMA);
        Expr* cSub = assignment();
        expect(T_COMMA);
        Expr* cZero = assignment();
        expect(T_COMMA);
        Expr* x = rv(assignment());
        expect(T_RPAREN);
        (void)cSub;
        Expr* xd = x->ty->plain() == types.tf64 ? x : cast(x, types.tf64);
        Var* xv = newVar(strtab.internf("__fpc_%u", statics++), types.tf64, l);
        Expr* isNan = mkBin(T_NE, nameOf(xv, l), nameOf(xv, l), types.tbool, l);
        Expr* isZero = mkBin(T_EQ, nameOf(xv, l), fnum(0.0, types.tf64, l), types.tbool, l);
        Expr* diff = mkBin(T_MINUS, nameOf(xv, l), nameOf(xv, l), types.tf64, l);
        Expr* isInf = mkBin(T_NE, diff, diff, types.tbool, l);
        auto mkCond = [&](Expr* cond, Expr* th, Expr* el) {
          Stmt* st = mkS(SK::If, l);
          st->ty = types.ti32;
          st->e = cond;
          st->then_ = effect(convert(th, types.ti32, "fpclassify"));
          st->else_ = effect(convert(el, types.ti32, "fpclassify"));
          st->then_->tail = st->else_->tail = true;
          Expr* r = mk(EK::If, types.ti32, l);
          r->st = st;
          return r;
        };
        Vec<Stmt*> ss;
        ss.push(let(xv, xd, l));
        return seq(ss, mkCond(isNan, cNan, mkCond(isZero, cZero, mkCond(isInf, cInf, cNorm))));
      }
      if (s == "__builtin_addressof") {
        at++;
        expect(T_LPAREN);
        Expr* a = assignment();
        expect(T_RPAREN);
        return addrOf(a, ptrTo(a->ty));
      }
      if (s == "__builtin_source_location") {
        at++;
        expect(T_LPAREN);
        expect(T_RPAREN);
        if (unevalDepth) {
          Expr* e = mk(EK::Int, types.ptr(types.tvoid), l);
          e->cPtrConst = true;
          return e;
        }
        if (!srcLocImplTy) {
          CStruct* d = A.make<CStruct>();
          d->name = strtab.intern("__source_location_impl");
          Vec<Field> fs;
          Type* pc = types.ptr(tchar);
          fs.push(Field{strtab.intern("_M_file_name"), true, l, nullptr, pc, 0});
          fs.push(Field{strtab.intern("_M_function_name"), true, l, nullptr, pc, types.ptrBytes});
          fs.push(Field{strtab.intern("_M_line"), true, l, nullptr, types.tu32, 2 * types.ptrBytes});
          fs.push(Field{strtab.intern("_M_column"), true, l, nullptr, types.tu32, 2 * types.ptrBytes + 4});
          d->fields = A.slice(fs);
          d->size = 2 * types.ptrBytes + 8;
          d->align = types.ptrBytes;
          d->state = 2;
          Type* w = types.A.make<Type>();
          w->kind = Type::Struct;
          w->sd = d;
          d->ty = w;
          srcLocImplTy = w;
        }
        Loc sl = srcLocSite.line ? srcLocSite : l;
        Sym fSym = strtab.intern(sl.file < srcFiles.n ? srcFiles[sl.file].name : "");
        Sym fnSym = fn ? fn->name : strtab.intern("");
        Expr* fa = mk(EK::Addr, types.ptr(tchar), l);
        fa->sym = fSym;
        Expr* fna = mk(EK::Addr, types.ptr(tchar), l);
        fna->sym = fnSym;
        Vec<Expr*> elems;
        elems.push(fa);
        elems.push(fna);
        elems.push(num(sl.line, types.tu32, l));
        elems.push(num(sl.col, types.tu32, l));
        Expr* lit = mk(EK::StructLit, srcLocImplTy, l);
        lit->args = A.slice(elems);
        Var* g = global(strtab.internf(".srcloc.%u", statics++), srcLocImplTy, l);
        g->mut = false;
        addGlobal(g, lit);
        Expr* r = mk(EK::Addr, types.ptr(types.tvoid), l);
        r->var = g;
        r->cPtrConst = true;
        return r;
      }
      if (!ge && s == "__builtin_trap") {
        at++;
        expect(T_LPAREN);
        expect(T_RPAREN);
        Expr* e = mk(EK::Call, types.tvoid, l);
        e->builtin = BI_UNREACHABLE;
        return e;
      }
      if ((!ge || ge->k != Ent::Func_) && s.size() > 11 && s.substr(0, 11) == "__builtin_c") {
        std::string_view fn = s.substr(10);
        Type* et = types.tf64;
        if (fn.size() > 4 && fn.substr(fn.size() - 4) == "f128")
          et = types.tf64, fn = fn.substr(0, fn.size() - 4);
        else if (fn.size() > 1 && fn.back() == 'f')
          et = types.tf32, fn = fn.substr(0, fn.size() - 1);
        else if (fn.size() > 1 && fn.back() == 'l')
          et = tldouble, fn = fn.substr(0, fn.size() - 1);
        bool isRealRet = fn == "cabs" || fn == "carg";
        bool isCplx1 = fn == "ccos" || fn == "ccosh" || fn == "cexp" || fn == "clog" || fn == "csin" ||
                       fn == "csinh" || fn == "csqrt" || fn == "ctan" || fn == "ctanh" || fn == "cacos" ||
                       fn == "cacosh" || fn == "casin" || fn == "casinh" || fn == "catan" || fn == "catanh" ||
                       fn == "cproj";
        bool isCplx2 = fn == "cpow";
        if (isRealRet || isCplx1 || isCplx2) {
          Type* ct = complexType(et, l);
          Vec<Type*> ps;
          ps.push(ct);
          if (isCplx2)
            ps.push(ct);
          Type* rt = isRealRet ? et : ct;
          Type* ft = types.fn(rt, ps);
          Func* fn_ = A.make<Func>();
          fn_->name = raw;
          fn_->loc = l;
          fn_->pub = true;
          fn_->ty = ft;
          fn_->ret = rt;
          Extern* x = ext(raw);
          x->fn = fn_;
          x->used = true;
          x->useLoc = l;
          at++;
          Expr* e = mk(EK::Name, ft, l);
          e->fn = fn_;
          addFunc(fn_);
          return e;
        }
      }
      if (!ge && (s == "__builtin_vsnprintf" || s == "__builtin_strlen" || s == "__builtin_abort" ||
                  s == "__builtin_memcpy" || s == "__builtin_memmove" || s == "__builtin_memset" ||
                  s == "__builtin_memcmp" || s == "__builtin_memchr" || s == "__builtin_ceil" ||
                  s == "__builtin_ceilf" || s == "__builtin_floor" || s == "__builtin_floorf" ||
                  s == "__builtin_frexp" || s == "__builtin_frexpf" || s == "__builtin_frexpl" ||
                  s == "__builtin_strcmp" || s == "__builtin_strncmp" || s == "__builtin_strcpy" ||
                  s == "__builtin_strchr")) {
        Vec<Type*> ps;
        Type* rt = types.ti32;
        if (s == "__builtin_vsnprintf") {
          ps.push(ptrTo(tchar));
          ps.push(tuintptr());
          ps.push(ptrTo(tchar));
          ps.push(tvalist->kind == Type::Array ? ptrTo(tvalist->elem) : tvalist);
        } else if (s == "__builtin_strlen") {
          ps.push(ptrTo(tchar));
          rt = tuintptr();
        } else if (s == "__builtin_strcmp") {
          ps.push(ptrTo(tchar));
          ps.push(ptrTo(tchar));
        } else if (s == "__builtin_strncmp") {
          ps.push(ptrTo(tchar));
          ps.push(ptrTo(tchar));
          ps.push(tuintptr());
        } else if (s == "__builtin_strcpy") {
          ps.push(ptrTo(tchar));
          ps.push(ptrTo(tchar));
          rt = ptrTo(tchar);
        } else if (s == "__builtin_strchr") {
          ps.push(ptrTo(tchar));
          ps.push(types.ti32);
          rt = ptrTo(tchar);
        } else if (s == "__builtin_memcpy" || s == "__builtin_memmove") {
          ps.push(ptrTo(types.tvoid));
          ps.push(ptrTo(types.tvoid));
          ps.push(tuintptr());
          rt = ptrTo(types.tvoid);
        } else if (s == "__builtin_memset") {
          ps.push(ptrTo(types.tvoid));
          ps.push(types.ti32);
          ps.push(tuintptr());
          rt = ptrTo(types.tvoid);
        } else if (s == "__builtin_memcmp") {
          ps.push(ptrTo(types.tvoid));
          ps.push(ptrTo(types.tvoid));
          ps.push(tuintptr());
        } else if (s == "__builtin_memchr") {
          ps.push(ptrTo(types.tvoid));
          ps.push(types.ti32);
          ps.push(tuintptr());
          rt = ptrTo(types.tvoid);
        } else if (s == "__builtin_ceil" || s == "__builtin_floor") {
          ps.push(types.tf64);
          rt = types.tf64;
        } else if (s == "__builtin_ceilf" || s == "__builtin_floorf") {
          ps.push(types.tf32);
          rt = types.tf32;
        } else if (s == "__builtin_frexp" || s == "__builtin_frexpl") {
          ps.push(types.tf64);
          ps.push(ptrTo(types.ti32));
          rt = types.tf64;
        } else if (s == "__builtin_frexpf") {
          ps.push(types.tf32);
          ps.push(ptrTo(types.ti32));
          rt = types.tf32;
        } else {
          rt = types.tvoid;
        }
        Type* ft = types.fn(rt, ps);
        Func* fn_ = A.make<Func>();
        fn_->name = raw;
        fn_->loc = l;
        fn_->pub = true;
        fn_->ty = ft;
        fn_->ret = rt;
        Extern* x = ext(raw);
        x->fn = fn_;
        x->used = true;
        x->useLoc = l;
        at++;
        Expr* e = mk(EK::Name, ft, l);
        e->fn = fn_;
        addFunc(fn_);
        return e;
      }
      if (ge && ge->k == Ent::Func_) {
        at++;
        return use(ge, raw, l);
      }
      if (ge && ge->k == Ent::Overload) {
        at++;
        expect(T_LPAREN);
        Vec<Expr*> args;
        Vec<bool> lv, cs;
        cxxParseArgList(args, &lv, &cs, T_RPAREN);
        expect(T_RPAREN);
        static const Vec<CxxFuncTmpl*> emptyTmpls;
        Vec<CxxTmplArg> noExpl;
        Vec<CxxFunc*> cCands;
        for (CxxFunc* x : *ge->overloads)
          if (x->isExternC)
            cCands.push(x);
        const Vec<CxxFunc*>& cands = cCands.n ? cCands : *ge->overloads;
        CxxFunc* cf = cxxResolveCall(cands, cCands.n ? emptyTmpls : (ge->ftmpls ? *ge->ftmpls : emptyTmpls), noExpl,
                                     false, args, lv, cs, l, S(raw));
        return cxxCallFunc(cf, nullptr, args, l);
      }
    }
    if (cxx && k(1) == T_LPAREN) {
      // ADL fallback for unqualified call f(args...) not found in lexical scope
      TokPos adlSave = savePos();
      at += 2;
      Vec<Expr*> args;
      Vec<bool> lv, cs;
      cxxParseArgList(args, &lv, &cs, T_RPAREN);
      expect(T_RPAREN);
      Vec<CxxFunc*> fcands;
      Vec<CxxFuncTmpl*> fftmpls;
      Vec<CStruct*> adlVisited;
      auto addAdlType = [&](auto& self, Type* aty) -> void {
        if (!aty)
          return;
        aty = aty->plain();
        while (aty->kind == Type::Ptr || aty->kind == Type::Array)
          aty = aty->elem->plain();
        if (aty->kind == Type::Fn) {
          self(self, aty->elem);
          for (Type* pt : aty->params)
            self(self, pt);
          return;
        }
        if (aty->kind == Type::Struct) {
          CStruct* cls = (CStruct*)aty->sd;
          for (CStruct* v : adlVisited)
            if (v == cls)
              return;
          adlVisited.push(cls);
          for (CxxScope* ns = cls->scope ? cls->scope->parent : nullptr; ns; ns = ns->parent) {
            if (Ent* fe = cxxLookupInScope(ns, t.s, false); fe && fe->k == Ent::Overload) {
              if (fe->overloads)
                for (CxxFunc* cf : *fe->overloads) {
                  bool dup = false;
                  for (CxxFunc* ex : fcands)
                    if (ex == cf)
                      dup = true;
                  if (!dup)
                    fcands.push(cf);
                }
              if (fe->ftmpls)
                for (CxxFuncTmpl* ft : *fe->ftmpls) {
                  bool dup = false;
                  for (CxxFuncTmpl* ex : fftmpls)
                    if (ex == ft)
                      dup = true;
                  if (!dup)
                    fftmpls.push(ft);
                }
            }
          }
          for (const CStruct::BaseSub& bs : cls->cxxBases)
            self(self, bs.base->ty);
          for (const CxxTmplArg& ta : cls->tmplArgs) {
            if (ta.isPack && ta.packElems) {
              for (const CxxTmplArg& pe : *ta.packElems)
                if (pe.isType && pe.ty)
                  self(self, pe.ty);
            } else if (ta.isType && ta.ty) {
              self(self, ta.ty);
            }
          }
        }
      };
      for (Expr* a : args)
        addAdlType(addAdlType, a->ty);
      if (fcands.n || fftmpls.n) {
        Vec<CxxTmplArg> noExpl;
        CxxFunc* cf = cxxResolveCall(fcands, fftmpls, noExpl, false, args, lv, cs, l, S(t.s));
        return cxxCallFunc(cf, nullptr, args, l);
      }
      restorePos(adlSave);
    }
    if (k(1) == T_LPAREN)
      cError(l, "a call of '%s', which is not declared", S(t.s));
    cError(l, "'%s' is not declared", S(t.s));
  }
  // 6.4.4.1 and 6.4.4.2
  Expr* number(const CTok& t) {
    std::string_view s = S(t.s);
    const char* p = S(t.s);
    bool hex = s.size() > 1 && p[0] == '0' && (p[1] | 32) == 'x', bin = s.size() > 1 && p[0] == '0' && (p[1] | 32) == 'b';
    bool flt = false;
    for (char c : s)
      flt |= c == '.' || (hex ? (c | 32) == 'p' : (c | 32) == 'e');
    char* e;
    if (flt) {
      double v = strtod(p, &e);
      std::string_view sfx = e;
      if (sfx == "l" || sfx == "L") {
        noLongDouble(tldouble, t.loc);
        return fnum(v, tldouble, t.loc);
      }
      if (sfx == "f" || sfx == "F")
        return fnum(strtof(p, &e), types.tf32, t.loc);
      if (sfx.size()) {
        if (cxx) {
          Sym udlSym = strtab.internf("operator\"\"%.*s", (int)sfx.size(), sfx.data());
          if (Ent* ue = cxxLookupName(udlSym); ue && ue->k == Ent::Overload) {
            Vec<Expr*> args;
            Expr* a = fnum(v, types.tf64, t.loc);
            args.push(a);
            Vec<bool> lv, cs;
            lv.push(false);
            cs.push(false);
            Vec<CxxTmplArg> noExpl;
            Vec<CxxFunc*> cands;
            Vec<CxxFuncTmpl*> ftmpls;
            if (ue->overloads)
              for (CxxFunc* f : *ue->overloads)
                cands.push(f);
            if (ue->ftmpls)
              for (CxxFuncTmpl* ft : *ue->ftmpls)
                ftmpls.push(ft);
            if (CxxFunc* cf = cxxResolveCall(cands, ftmpls, noExpl, false, args, lv, cs, t.loc, S(udlSym), true))
              return cxxCallFunc(cf, nullptr, args, t.loc);
          }
        }
        cError(t.loc, "'%s' is no number", p);
      }
      return fnum(v, types.tf64, t.loc);
    }
    errno = 0;
    const char* start = bin ? p + 2 : p;
    u64 v = strtoull(start, &e, bin ? 2 : 0);
    if (e == start)
      cError(t.loc, "'%s' is no number", p);
    if (errno)
      cError(t.loc, "'%s' is too large", p);
    char* sfxStart = e;
    bool u = false, badSfx = false;
    u32 l = 0;
    char lc = 0;
    for (; *e; e++)
      if ((*e | 32) == 'u') {
        if (u) {
          badSfx = true;
          break;
        }
        u = true;
      } else if ((*e | 32) == 'l') {
        if (l == 2 || (l == 1 && (*e != lc || (e[-1] | 32) != 'l'))) {
          badSfx = true;
          break;
        }
        lc = *e;
        l++;
      } else {
        badSfx = true;
        break;
      }
    if (badSfx) {
      if (cxx && *sfxStart) {
        Sym udlSym = strtab.internf("operator\"\"%s", sfxStart);
        if (Ent* ue = cxxLookupName(udlSym); ue && ue->k == Ent::Overload) {
          // 1. Prefer non-template integer literal operator: operator""suf(unsigned long long)
          Vec<CxxFunc*> intCands;
          if (ue->overloads)
            for (CxxFunc* f : *ue->overloads)
              if (f->params.n == 1 && f->params[0].ty->plain()->isInt())
                intCands.push(f);
          if (intCands.n) {
            Vec<Expr*> args;
            Expr* a = num(v, types.tu64, t.loc);
            a->cRank = 2;
            args.push(a);
            Vec<bool> lv, cs;
            lv.push(false);
            cs.push(false);
            Vec<CxxTmplArg> noExpl;
            Vec<CxxFuncTmpl*> noTmpls;
            if (CxxFunc* cf = cxxResolveCall(intCands, noTmpls, noExpl, false, args, lv, cs, t.loc, S(udlSym), true))
              return cxxCallFunc(cf, nullptr, args, t.loc);
          }
          // 2. Literal operator template: template<char... Digits> operator""suf()
          if (ue->ftmpls && ue->ftmpls->n) {
            Vec<CxxTmplArg> dargs;
            for (const char* q = p; q < sfxStart; q++) {
              if (*q == '\'')
                continue;
              CxxTmplArg da;
              da.isType = false;
              da.val = (i64)(i8)*q;
              da.valTy = tchar;
              dargs.push(da);
            }
            Vec<CxxFunc*> noCands;
            Vec<CxxFuncTmpl*> ftmpls;
            for (CxxFuncTmpl* ft : *ue->ftmpls)
              ftmpls.push(ft);
            Vec<Expr*> noArgs;
            Vec<bool> noLv, noCs;
            if (CxxFunc* cf = cxxResolveCall(noCands, ftmpls, dargs, true, noArgs, noLv, noCs, t.loc, S(udlSym), true))
              return cxxCallFunc(cf, nullptr, noArgs, t.loc);
          }
        }
      }
      cError(t.loc, "'%s' is no number", p);
    }
    bool dec = p[0] != '0';
    Type* cand[] = {types.ti32, types.tu32, tlong, tulong, types.ti64, types.tu64};
    for (u32 i = l > 1 ? 4 : l * 2; i < countof(cand); i++) {
      Type* c = cand[i];
      if ((u && c->sign) || (!u && dec && !c->sign))
        continue;
      if (c->bits == 64 ? !c->sign || (i64)v >= 0 : v >> (c->bits - c->sign) == 0) {
        Expr* r = num(v, c, t.loc);
        r->cRank = i >= 4 ? 2 : i >= 2 ? 1
                                       : 0;
        return r;
      }
    }
    Expr* r = num(v, types.tu64, t.loc);
    r->cRank = 2;
    return r;
  }
  Expr* string() {
    Loc l = loc();
    u8 wide = 0;  // 0 narrow/u8, 1 L (wchar_t=i32), 2 u (u16), 3 U (u32)
    for (u32 n = 0; k(n) == T_STR; n++) {
      const char* p = S(peek(n).s);
      if (p[0] == 'L')
        wide = 1;
      else if (p[0] == 'u' && p[1] != '8')
        wide = 2;
      else if (p[0] == 'U')
        wide = 3;
    }
    if (wide) {
      Type* et = wide == 1 ? types.ti32 : wide == 2 ? types.tu16
                                                    : types.tu32;
      Vec<Expr*> elems;
      for (; k() == T_STR; at++) {
        const char* p = S(peek().s);
        while (*p++ != '"')
          ;
        while (*p != '"') {
          u32 c;
          if (*p == '\\') {
            c = cEscape(p);
          } else {
            auto cont = [](char ch) { return ((u8)ch & 0xc0) == 0x80; };
            u8 b0 = (u8)*p++;
            if (b0 < 0x80)
              c = b0;
            else if ((b0 & 0xe0) == 0xc0 && cont(p[0]))
              c = ((u32)(b0 & 0x1f) << 6) | ((u8)*p++ & 0x3f);
            else if ((b0 & 0xf0) == 0xe0 && cont(p[0]) && cont(p[1])) {
              c = ((u32)(b0 & 0x0f) << 12) | ((u32)((u8)p[0] & 0x3f) << 6) | ((u8)p[1] & 0x3f);
              p += 2;
            } else if ((b0 & 0xf8) == 0xf0 && cont(p[0]) && cont(p[1]) && cont(p[2])) {
              c = ((u32)(b0 & 0x07) << 18) | ((u32)((u8)p[0] & 0x3f) << 12) | ((u32)((u8)p[1] & 0x3f) << 6) |
                  ((u8)p[2] & 0x3f);
              p += 3;
            } else
              c = b0;
          }
          elems.push(num(c, et, l));
        }
      }
      elems.push(num(0, et, l));
      Type* arrTy = types.array(et, elems.n);
      Expr* lit = mk(EK::ArrayLit, arrTy, l);
      lit->args = A.slice(elems);
      Var* g = global(strtab.internf(".wstr.%u", statics++), arrTy, l);
      g->mut = false;
      g->value = lit;
      addGlobal(g, lit);
      return nameOf(g, l);
    }
    StrBuf b;
    for (; k() == T_STR; at++) {
      const char* p = S(peek().s);
      while (*p++ != '"')
        ;
      while (*p != '"')
        if (*p == '\\') {
          bool uni = p[1] == 'u' || p[1] == 'U';
          u32 c = cEscape(p);
          if (uni && c >= 0x80) {
            // UTF-8
            if (c >= 0x10000)
              b.put((char)(0xf0 | c >> 18)).put((char)(0x80 | (c >> 12 & 0x3f))).put((char)(0x80 | (c >> 6 & 0x3f)));
            else if (c >= 0x800)
              b.put((char)(0xe0 | c >> 12)).put((char)(0x80 | (c >> 6 & 0x3f)));
            else
              b.put((char)(0xc0 | c >> 6));
            c = 0x80 | (c & 0x3f);
          }
          b.put((char)c);
        } else {
          b.put(*p++);
        }
    }
    Expr* e = mk(EK::Str, types.array(tchar, b.size() + 1), l);
    e->sym = b.intern();
    e->cRank = 3;
    if (cxx)
      e->cPtrConst = true;
    if (cxx && k() == T_IDENT && !key()) {
      Sym udlName = strtab.internf("operator\"\"%s", S(peek().s));
      if (Ent* oe = cxxLookupName(udlName); oe && oe->k == Ent::Overload) {
        at++;
        Vec<Expr*> uargs;
        Vec<bool> ulv, ucs;
        uargs.push(e);
        ulv.push(true);
        ucs.push(true);
        uargs.push(num(b.size(), tuintptr(), l));
        ulv.push(false);
        ucs.push(false);
        static const Vec<CxxFuncTmpl*> noTmpls;
        Vec<CxxTmplArg> noExpl;
        CxxFunc* cf = cxxResolveCall(*oe->overloads, oe->ftmpls ? *oe->ftmpls : noTmpls, noExpl, false, uargs, ulv, ucs, l, S(udlName));
        return cxxCallFunc(cf, nullptr, uargs, l);
      }
    }
    return e;
  }

  // --- initializers (6.7.9) ---
  struct Init {
    static constexpr bool relocatable = true;
    Vec<Init*> sub;  // elements, or members as written
    Expr* e = nullptr;
    i32 which = -1;  // a union's member
  };
  static bool isChar(Type* t) { return t->kind == Type::Int && t->bits == 8; }
  Init* subInit(Init* i, u32 n) {
    while (i->sub.n <= n)
      i->sub.push(nullptr);
    if (!i->sub[n])
      i->sub[n] = A.make<Init>();
    return i->sub[n];
  }
  static u32 numSubs(Type* t) { return t->kind == Type::Struct ? ((CStruct*)t->sd)->members.n : t->len ? (u32)t->len
                                                                                                       : UINT32_MAX; }
  static Type* subType(Type* t, u32 n) { return t->kind == Type::Struct ? ((CStruct*)t->sd)->members[n].ty : t->elem; }
  bool strInit(Type* t, Init* i) {
    bool brace = false;
    if (k() == T_LBRACE && k(1) == T_STR) {
      u32 j = 2;
      while (k(j) == T_STR)
        j++;
      brace = k(j) == T_RBRACE || (k(j) == T_COMMA && k(j + 1) == T_RBRACE);
    }
    if (t->kind != Type::Array || !isChar(t->elem) || (k() != T_STR && !brace))
      return false;
    at += brace;
    Expr* s = string();
    if (brace) {
      accept(T_COMMA);
      expect(T_RBRACE);
    }
    u32 n = strtab.len(s->sym);
    if (t->len && n > t->len)
      cError(s->loc, "the string is longer than its array");
    if (!t->len || n < t->len)
      n++;
    i->sub.clear();
    for (u32 j = 0; j < n; j++)
      subInit(i, j)->e = num(j < strtab.len(s->sym) ? (u8)S(s->sym)[j] : 0, t->elem->plain(), s->loc);
    return true;
  }
  void initOf(Type* t, Init* i) {
    Depth _d(*this, loc());
    if (strInit(t, i))
      return;
    if (accept(T_LBRACE)) {
      if (t->kind == Type::Array || t->kind == Type::Struct) {
        if (cxx && t->kind == Type::Struct) {
          needComplete(t, loc());
          if (((CStruct*)t->sd)->hasUserCtor) {
            at--;
            i->sub.clear();
            i->e = cxxBracedExpr(t, loc());
            return;
          }
        }
        if (cxx && t->kind == Type::Struct && k() != T_RBRACE && k() != T_DOT && k() != T_LBRACE) {
          bool isPackElem = false;
          {
            u32 ps = at, par = 0, ang = 0;
            while (ps < toks.n) {
              u16 tk = toks[ps].k;
              if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
                par++;
              else if (tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE) {
                if (par == 0)
                  break;
                par--;
              } else if (par == 0) {
                if (tk == T_LT)
                  ang++;
                else if (tk == T_GT && ang > 0)
                  ang--;
                else if (tk == T_SHR && ang > 0)
                  ang = ang >= 2 ? ang - 2 : 0;
                else if (tk == T_COMMA && ang == 0)
                  break;
                else if (tk == T_ELLIPSIS && ang == 0 && ps + 1 < toks.n &&
                         (toks[ps + 1].k == T_COMMA || toks[ps + 1].k == T_RBRACE)) {
                  isPackElem = true;
                  break;
                }
              }
              ps++;
            }
          }
          if (!isPackElem) {
            u32 sv = at;
            Expr* e = assignment();
            if (e->ty->plain() == t->plain() && (k() == T_RBRACE || (k() == T_COMMA && k(1) == T_RBRACE))) {
              accept(T_COMMA);
              i->sub.clear();
              i->e = rv(e);
              expect(T_RBRACE);
              return;
            }
            at = sv;
          }
        }
        i->sub.clear();
        i->e = nullptr;
        initList(t, i, true);
      } else if (k() == T_RBRACE) {
        i->e = zero(t, loc());
      } else {
        initOf(t, i);
        accept(T_COMMA);
      }
      expect(T_RBRACE);
      return;
    }
    if (t->kind != Type::Array && t->kind != Type::Struct) {
      i->e = convert(assignment(), t, "initializer");
      return;
    }
    if (t->kind == Type::Struct) {
      // a value of the struct, else of its first member without braces
      u32 from = at;
      Expr* e = assignment();
      if (e->ty->plain() == t->plain()) {
        i->e = e;
        return;
      }
      if (cxx && ((CStruct*)t->sd)->hasUserCtor) {
        i->e = convert(e, t, "initializer");
        return;
      }
      at = from;
    }
    initList(t, i, false);
  }
  void initList(Type* t, Init* i, bool braces) {
    nested = false;
    u32 n = 0, max = numSubs(t);
    for (bool first = true;; first = false) {
      if (k() == T_RBRACE)
        return;
      if (!first) {
        if (k() != T_COMMA || (!braces && (n >= max || k(1) == T_DOT || k(1) == T_LBRACK || k(1) == T_RBRACE)))
          return;
        at++;
        if (k() == T_RBRACE)
          return;
      }
      if (braces && (k() == T_DOT || (k() == T_LBRACK && (!cxx || t->kind == Type::Array)))) {
        nested = false;
        n = designator(t, i) + 1;
      } else {
        if (nested)
          cError(loc(), "a value going on after a nested designator is not supported yet");
        if (cxx) {
          u32 argStart = at, scan = at, par = 0, ang = 0, ellPos = 0;
          while (scan < toks.n) {
            u16 tk = toks[scan].k;
            if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
              par++;
            else if (tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE) {
              if (par == 0)
                break;
              par--;
            } else if (par == 0) {
              if (tk == T_LT)
                ang++;
              else if (tk == T_GT && ang > 0)
                ang--;
              else if (tk == T_SHR && ang > 0)
                ang = ang >= 2 ? ang - 2 : 0;
              else if (tk == T_COMMA && ang == 0)
                break;
              else if (tk == T_ELLIPSIS && ang == 0 && scan + 1 < toks.n &&
                       (toks[scan + 1].k == T_COMMA || toks[scan + 1].k == T_RBRACE)) {
                ellPos = scan;
                break;
              }
            }
            scan++;
          }
          if (ellPos) {
            Vec<Pair<Sym, Ent*>> packs;
            i32 packLen = -1;
            for (u32 j = argStart; j < ellPos; j++) {
              if (toks[j].k != T_IDENT)
                continue;
              Sym s = toks[j].s;
              Ent* pe = cxxLookupName(s);
              if (!pe || (pe->k != Ent::Pack && pe->k != Ent::ValPack))
                continue;
              bool dup = false;
              for (const auto& p : packs)
                if (p.first == s)
                  dup = true;
              if (!dup) {
                packs.push(makePair(s, pe));
                i32 pn = pe->k == Ent::Pack ? (pe->packElems ? (i32)pe->packElems->n : 0)
                                            : (pe->valPack ? (i32)pe->valPack->n : 0);
                if (packLen < 0)
                  packLen = pn;
              }
            }
            if (packLen < 0)
              cError(toks[ellPos].loc, "pack expansion contains no parameter packs");
            for (i32 idx = 0; idx < packLen; idx++) {
              while (t->kind == Type::Struct && n < max && isSynthMember(((CStruct*)t->sd)->members[n].name))
                n++;
              if (n >= max)
                cError(loc(), "too many initializers");
              u32 mark = enter();
              for (const auto& p : packs) {
                if (p.second->k == Ent::Pack) {
                  cxxBindTmplArg(p.first, (*p.second->packElems)[idx], toks[argStart].loc);
                } else {
                  Ent* elem = (*p.second->valPack)[idx];
                  if (names.n <= p.first)
                    names.resize(p.first + 1);
                  undo.push(Undo{p.first, false, names[p.first]});
                  names[p.first] = elem;
                }
              }
              at = argStart;
              initOf(subType(t, n), subInit(i, n));
              leave(mark);
              n++;
            }
            at = ellPos + 1;
            nested = false;
            continue;
          }
        }
        while (cxx && t->kind == Type::Struct && n < max && isSynthMember(((CStruct*)t->sd)->members[n].name))
          n++;
        if (n >= max)
          cError(loc(), "too many initializers");
        if (t->kind == Type::Struct && t->sd->isUnion)
          setUnion(i, n);
        if (cxx && t->kind == Type::Struct && ((CStruct*)t->sd)->members[n].isRef) {
          const Member_& mb = ((CStruct*)t->sd)->members[n];
          subInit(i, n)->e = cxxBindRef(assignment(), mb.ty, mb.isConst, initPre, loc());
        } else {
          initOf(subType(t, n), subInit(i, n));
        }
        nested = false;
        n++;
      }
      if (t->kind == Type::Struct && t->sd->isUnion)
        max = n;
    }
  }
  static void setUnion(Init* i, u32 n) {
    if (i->which != (i32)n)
      i->sub.clear();
    i->which = (i32)n;
  }
  // the last designator named a part of a part
  bool nested = false;
  Vec<Stmt*> initPre;
  void hoistInit(Init* i) {
    if (!i)
      return;
    if (i->e) {
      Expr* val = fold(i->e);
      bool simple = !fn || val->k == EK::Int || val->k == EK::Float || val->k == EK::Bool || val->k == EK::Null ||
                    val->k == EK::Str;
      if (!simple) {
        Var* tmp = newVar(strtab.intern(""), val->ty->plain(), val->loc);
        initPre.push(let(tmp, val, val->loc));
        val = nameOf(tmp, val->loc);
      }
      i->e = val;
      return;
    }
    for (Init* s : i->sub)
      hoistInit(s);
  }
  void mergeInit(Init* dst, const Init* src) {
    if (src->e) {
      dst->sub.clear();
      dst->e = src->e;
      dst->which = src->which;
      return;
    }
    if (src->which >= 0)
      setUnion(dst, (u32)src->which);
    for (u32 k = 0; k < src->sub.n; k++)
      if (src->sub[k])
        mergeInit(subInit(dst, k), src->sub[k]);
  }
  // .a[3].b = value; the index after the first is where the list goes on
  u32 designator(Type* t, Init* i) {
    u32 n = 0, to;
    if (accept(T_LBRACK)) {
      if (t->kind != Type::Array)
        cError(loc(), "an index into %s", tn(t));
      i64 v = constInt("an index");
      i64 hi = v;
      if (accept(T_ELLIPSIS))
        hi = constInt("an index");
      if (v < 0 || hi < v || (u64)hi >= numSubs(t))
        cError(loc(), "the index is outside the array");
      n = (u32)v;
      to = (u32)hi;
      expect(T_RBRACK);
    } else {
      expect(T_DOT);
      Loc l = loc();
      Sym s = ident("a member's name");
      Vec<const Member_*> path;
      if (t->kind != Type::Struct || !findMember(t, s, path))
        cError(l, "%s has no member '%s'", tn(t), S(s));
      n = (u32)(path[0] - ((CStruct*)t->sd)->members.p);
      to = n;
      if (t->sd->isUnion)
        setUnion(i, n);
      if (path.n > 1) {
        // a member of an anonymous one
        at -= 2;
        designator(subType(t, n), subInit(i, n));
        nested = true;
        return n;
      }
    }
    Type* st = subType(t, n);
    bool deep = k() == T_DOT || k() == T_LBRACK;
    if (deep) {
      if (to == n) {
        designator(st, subInit(i, n));
      } else {
        Init* tmp = A.make<Init>();
        designator(st, tmp);
        hoistInit(tmp);
        for (u32 j = n; j <= to; j++)
          mergeInit(subInit(i, j), tmp);
      }
    } else {
      expect(T_ASSIGN);
      Init* first = subInit(i, n);
      initOf(st, first);
      if (to > n) {
        hoistInit(first);
        for (u32 j = n + 1; j <= to; j++) {
          Init* x = subInit(i, j);
          x->sub.clear();
          x->e = nullptr;
          x->which = -1;
          mergeInit(x, first);
        }
      }
    }
    nested = deep;
    return to;
  }
  // the literal of type t from i; null for zero
  Expr* literal(Type* t, Init* i, const Loc& l) {
    if (!i)
      return nullptr;
    if (i->e)
      return i->e;
    if (t->kind == Type::Array) {
      Expr* e = mk(EK::ArrayLit, t, l);
      Vec<Expr*> es;
      for (Init* s : i->sub) {
        Expr* x = literal(t->elem, s, l);
        es.push(x ? x : zero(t->elem, l));
      }
      e->args = A.slice(es);
      return e;
    }
    if (t->kind != Type::Struct)
      return nullptr;
    CStruct* d = (CStruct*)t->sd;
    Expr* e = zero(t, l);
    for (u32 n = 0; n < (cxx && !d->isUnion ? d->members.n : i->sub.n); n++) {
      const Member_& x = d->members[n];
      Expr* v = n < i->sub.n ? literal(x.ty, i->sub[n], l) : nullptr;
      if (!v && cxx && !d->isUnion && x.defInitTok && !x.isRef) {
        TokPos saved = savePos();
        CStruct* savedCls = curClass;
        curClass = d;
        at = x.defInitTok;
        pendingGt = false;
        inTmplArg = false;
        if (accept(T_ASSIGN)) {
          if (k() == T_LBRACE) {
            Type* mty = x.ty;
            v = initializer(mty, l);
          } else {
            v = convert(assignment(), x.ty, "member initializer");
          }
        } else if (k() == T_LBRACE) {
          Type* mty = x.ty;
          v = initializer(mty, l);
        }
        curClass = savedCls;
        restorePos(saved);
      }
      if (!v || (d->isUnion && i->which != (i32)n))
        continue;
      if (!x.bits) {
        e->args[(u32)x.field] = v;
        continue;
      }
      v = fold(v);
      if (v->k != EK::Int)
        cError(v->loc, "a bit-field's initializer has to be constant so far");
      if (d->isUnion) {
        Type* u = d->fields[(u32)x.field].ty;
        e->args[(u32)x.field] = num((v->ival & (~0ull >> (64 - x.bits))) << (T.bigEndian ? u->bits - x.bits : 0), u, l);
        continue;
      }
      for (u32 b = 0; b < x.bits; b++) {
        // memory order: from the low bits on little endian, else the high ones
        u32 pos = x.bit + b;
        u64 on = T.bigEndian ? v->ival >> (x.bits - 1 - b) & 1 : v->ival >> b & 1;
        for (u32 f = 0; f < d->fields.n; f++)
          if (!S(d->fields[f].name)[0] && d->fields[f].off == pos / 8) {
            if (!e->args[f])
              e->args[f] = num(0, types.tu8, l);
            e->args[f]->ival |= on << (T.bigEndian ? 7 - pos % 8 : pos % 8);
          }
      }
    }
    return e;
  }
  // reads an initializer; completes an array's length
  Expr* initializer(Type*& t, const Loc& l, Vec<Stmt*>* pre = nullptr) {
    if (!(t->kind == Type::Array && !t->len))
      needComplete(t, l);
    u32 preMark = initPre.n;
    Init* i = A.make<Init>();
    if (t->kind == Type::Array && k() != T_LBRACE && k() != T_STR)
      cError(loc(), "an array's initializer needs braces");
    initOf(t, i);
    if (t->kind == Type::Array && !t->len) {
      if (!i->sub.n)
        cError(l, "an array without elements");
      t = types.array(t->elem, i->sub.n);
    }
    Expr* e = literal(t, i, l);
    if (!e)
      e = zero(t, l);
    if (initPre.n > preMark) {
      if (pre) {
        for (u32 k = preMark; k < initPre.n; k++)
          pre->push(initPre[k]);
      } else {
        Vec<Stmt*> ss;
        for (u32 k = preMark; k < initPre.n; k++)
          ss.push(initPre[k]);
        e = seq(ss, e);
      }
      initPre.n = preMark;
    }
    return e;
  }

  // --- declarations (6.7) ---
  void staticAssert() {
    Loc l = loc();
    at++;
    expect(T_LPAREN);
    Expr* ce = conditional();
    if (cxx && !isInt(ce->ty))
      ce = convert(ce, types.tbool, "a static assertion");
    ce = fold(ce);
    if (ce->k != EK::Int || !isInt(ce->ty))
      cError(l, "a static assertion has to be an integer constant");
    i64 v = (i64)ce->ival;
    const char* msg = "";
    if (accept(T_COMMA))
      msg = S(string()->sym);
    expect(T_RPAREN);
    expect(T_SEMI);
    if (!v)
      cError(l, "static assertion failed: %s", msg);
  }
  void addFunc(Func* f) {
    if (f->used)
      return;
    if (f->index < m.funcs.n && m.funcs[f->index] == f)
      return;
    f->used = true;
    f->index = m.funcs.n;
    m.funcs.push(f);
  }
  Var* global(Sym name, Type* t, const Loc& l) {
    Var* v = A.make<Var>();
    v->name = name;
    v->ty = t;
    v->loc = l;
    v->global = v->mut = v->mem = true;
    v->state = 2;
    return v;
  }
  void addGlobal(Var* v, Expr* init) {
    // an initializer of only zeros needs no data
    if (init && (v->mut || v->tls) && allZero(init))
      init = nullptr;
    if (v->pub) {
      Extern* x = ext(v->name);
      x->var = v;
      x->defined = true;
    }
    Stmt* s = mkS(SK::Let, v->loc);
    s->var = v;
    s->e = init;
    m.globals.push(s);
  }
  static bool allZero(Expr* e) {
    if (e->k == EK::ArrayLit || e->k == EK::StructLit) {
      for (Expr* x : e->args)
        if (x && !allZero(x))
          return false;
      return true;
    }
    return (e->k == EK::Int || e->k == EK::Float) && !e->ival;
  }
  // "name" after a declarator names its symbol
  Sym asmName(Sym s) {
    if (acceptKey(K___asm__)) {
      expect(T_LPAREN);
      s = string()->sym;
      expect(T_RPAREN);
    }
    return s;
  }
  // a declaration's function attributes, accumulated over redeclarations (C and C++)
  void fnAttrs(Func* f, const Spec& sp) {
    f->isConst |= sp.isConst;
    f->isPure |= sp.isPure;
    f->noinline |= sp.noinline;
    f->inlineHint |= sp.alwaysInline;
    if (sp.section)
      f->section = sp.section;
  }
  // the constructor (1) and destructor (2) attributes: the definition's address in .init_array, .fini_array
  void addHooks(Func* f, u8 hooks, const Loc& loc) {
    if (hooks & 1)
      addHook(f, ".init_array", loc);
    if (hooks & 2)
      addHook(f, ".fini_array", loc);
  }
  void addHook(Func* f, const char* sec, const Loc& loc) {
    StrBuf nb;
    nb.put("__rivr_").put(sec + 1).put('_').putU64(statics++);
    Var* gv = global(nb.intern(), f->ty, loc);
    gv->section = strtab.intern(sec);
    Expr* fnRef = mk(EK::Addr, f->ty, loc);
    fnRef->fn = f;
    addGlobal(gv, fnRef);
  }
  Func* declareFunc(Declor& d, const Spec& sp) {
    Type* ft = d.ty->elem;
    Ent* old = get(names, d.name);
    if (old && old->k == Ent::Func_ && old->ty != d.ty && !noproto(old->ty->elem) && !noproto(ft))
      cError(d.loc, "'%s' is declared with another type", S(d.name));
    Func* f = nullptr;
    bool stat = sp.store == K_static || (old && old->k == Ent::Func_ && !old->fn->pub);
    if (old && old->k == Ent::Func_)
      f = old->fn;
    Sym link = d.name;
    Spec lsp = sp;
    while (key() == K___attribute__ || key() == K___asm__ || (cxx && k() == T_LBRACK && k(1) == T_LBRACK))
      if (key() == K___asm__)
        link = asmName(link);
      else
        attributes(&lsp);
    u8 hooks = (old && old->k == Ent::Func_ ? old->hooks : 0) | (lsp.ctor ? 1 : 0) | (lsp.dtor ? 2 : 0);
    Extern* x = stat ? nullptr : ext(link);
    if (!f && x && x->fn) {
      f = x->fn;
      // rivr's function, or the one of another file
      if (f->ty != ft && !sameAbi(f->ty, ft))
        cError(d.loc, "'%s' is defined with another type", S(link));
    }
    if (!f) {
      f = A.make<Func>();
      f->name = link;
      f->loc = d.loc;
      f->pub = !stat;
    }
    fnAttrs(f, lsp);
    // glibc <sys/cdefs.h> erases __attribute__((__const__)) when __GNUC__ is undefined.
    if (!f->isConst && ft->params.n == 0) {
      std::string_view fnm = S(link);
      if (fnm == "__ctype_b_loc" || fnm == "__ctype_tolower_loc" || fnm == "__ctype_toupper_loc" ||
          fnm == "__errno_location")
        f->isConst = true;
      if (fnm == "__jit_debug_register_code")
        f->noinline = true;
    }
    if (x && !x->fn) {
      if (x->var)
        cError(d.loc, "'%s' is a variable elsewhere", S(link));
      x->fn = f;
    }
    if (!f->checked && (!f->ty || noproto(f->ty))) {
      f->ty = ft;
      f->ret = ft->elem;
    }
    Ent* e = bind(d.name, Ent::Func_, noproto(ft) && old && old->k == Ent::Func_ ? old->ty : d.ty, d.loc);
    e->fn = f;
    e->hooks = hooks;
    return f;
  }
  bool sameAbi(Type* a, Type* b) const {
    if (noproto(a) || noproto(b))
      return true;
    auto same = [](Type* x, Type* y) {
      if (isPtr(x) && isPtr(y))
        return true;
      return (x->kind == y->kind || (isInt(x) && isInt(y))) && x->size() == y->size();
    };
    if (a->params.n != b->params.n || !same(a->elem, b->elem))
      return false;
    for (u32 i = 0; i < a->params.n; i++)
      if (!same(a->params[i], b->params[i]))
        return false;
    return true;
  }
  void define(Declor& d, const Spec& sp) {
    Func* f = declareFunc(d, sp);
    Extern* x = f->pub ? ext(f->name) : nullptr;
    if (f->checked || (x && x->defined))
      cError(d.loc, "redefinition of '%s'", S(d.name));
    if (x)
      x->defined = true;
    Type* ft = d.ty->elem;
    if (variadic(ft)) {
      if (T.cc != CC_SYSV_X64 && T.cc != CC_AAPCS64)
        cError(d.loc, "definitions of functions with '...' are not supported yet");
      f->variadic = true;
      Vec<Type*> fixed;
      for (u32 k = 0; k + 1 < ft->params.n; k++)
        fixed.push(ft->params[k]);
      ft = types.fn(ft->elem, fixed);
    }
    if (noproto(ft)) {
      Vec<Type*> none;
      ft = types.fn(ft->elem, none);
    }
    // calls read before went through the type without a prototype
    f->ty = ft;
    f->ret = ft->elem;
    f->loc = d.loc;
    f->checked = true;
    f->inlineHint = sp.inl || sp.alwaysInline;
    addFunc(f);
    addHooks(f, get(names, d.name)->hooks, d.loc);
    fn = f;
    jumps = false;
    labels.clear();
    hoisted.clear();
    bitRefs.clear();
    vlaTypes.clear();
    u32 mark = enter();
    fnBaseDepth = depth;
    Vec<Param> ps;
    for (Param_& p : d.params) {
      needComplete(p.ty, p.loc);
      noLongDouble(p.ty, p.loc);
      Var* v = newVar(p.name, p.ty, p.loc);
      v->param = true;
      Param q;
      q.name = p.name;
      q.loc = p.loc;
      q.var = v;
      ps.push(q);
      if (p.name) {
        Ent* e = bind(p.name, Ent::Var_, p.ty, p.loc);
        e->var = v;
        e->rank = p.rank;
      }
    }
    f->params = A.slice(ps);
    Stmt* body = block(false);
    leave(mark);
    Vec<Stmt*> ss;
    for (Stmt* h : hoisted)
      ss.push(h);
    for (Stmt* s : body->body)
      ss.push(s);
    // 5.1.2.2.3 for main; elsewhere the value is not used by the caller
    if (f->ret->kind != Type::Void) {
      Stmt* r = mkS(SK::Return, body->end);
      r->e = std::string_view(S(f->name)) == "main" ? num(0, f->ret, body->end) : zero(f->ret, body->end);
      ss.push(r);
    }
    body->body = A.slice(ss);
    f->body = body;
    for (LabelRef& r : labels)
      if (!r.defined)
        cError(r.loc, "the label '%s' is not defined", S(r.name));
    // a jump may enter any block, so variables are in memory until the
    // optimizer gives them values again
    if (jumps)
      for (Var* v : f->vars)
        v->mem = true;
    fn = nullptr;
  }

  // true if a declaration was read; the statements of local ones in out
  void declaration(Vec<Stmt*>* out) {
    Spec leadAttr;
    attributes(&leadAttr);
    if (key() == K__Static_assert || (cxx && key() == K_static_assert)) {
      staticAssert();
      return;
    }
    if (cxx && !out && key() == K_template) {
      cxxParseTemplateDecl(false, 0);
      return;
    }
    if (cxx && !out && (key() == K_namespace || (key() == K_inline && key(1) == K_namespace))) {
      cxxNamespace();
      return;
    }
    if (cxx && key() == K_using) {
      cxxUsing(out);
      return;
    }
    if (cxx && !out && key() == K_extern && key(1) == K_template) {
      at += 2;
      while (at < toks.n && k() != T_SEMI)
        at++;
      expect(T_SEMI);
      return;
    }
    if (cxx && !out && key() == K_extern && k(1) == T_STR) {
      cxxExternC();
      return;
    }
    // Out-of-line constructor or destructor definition: [inline|constexpr] Cls::Cls(...) or Cls::~Cls()
    if (cxx && !out) {
      u32 ctorSave = at;
      bool ctorInl = false, ctorCexpr = false, ctorExpl = false;
      while (key() == K_inline || key() == K_constexpr || key() == K_consteval || key() == K_constinit ||
             key() == K_explicit || key() == K___attribute__ ||
             (k() == T_LBRACK && k(1) == T_LBRACK)) {
        if (key() == K_inline) {
          ctorInl = true;
          at++;
        } else if (key() == K_constexpr || key() == K_consteval) {
          ctorCexpr = true;
          ctorInl = true;
          at++;
        } else if (key() == K_explicit) {
          ctorExpl = true;
          at++;
        } else {
          attributes();
        }
      }
      if (k() == T_IDENT && !key() && k(1) == T_LPAREN) {
        if (Ent* ce = cxxLookupName(peek().s); ce && ce->k == Ent::ClassTmpl) {
          u32 dgSave = at;
          at++;
          skipParens();
          if (k() == C_ARROW) {
            while (at < toks.n && k() != T_SEMI)
              at++;
            accept(T_SEMI);
            return;
          }
          at = dgSave;
        }
      }
      CxxScope* qsc = nullptr;
      u32 nextOff = 0;
      if (peekScopePrefix(0, qsc, nextOff) && qsc->isClass && qsc->cls) {
        (void)ctorInl;
        (void)ctorCexpr;
        (void)ctorExpl;
        CStruct* cls = qsc->cls;
        if (k(nextOff) == T_TILDE && k(nextOff + 1) == T_IDENT && peek(nextOff + 1).s == cls->name) {
          Loc dl = loc();
          at += nextOff + 2;
          Declor dc;
          dc.name = cls->name;
          dc.loc = dl;
          dc.isDtor = true;
          CStruct* savedCls = curClass;
          curClass = cls;
          dc.ty = suffix(types.tvoid, &dc.params, false, false, false, &dc);
          curClass = savedCls;
          if (!cls->dtorFn)
            cError(dl, "destructor '%s::~%s' was not declared in class", S(cls->name), S(cls->name));
          if ((ctorInl || ctorCexpr) && cls->dtorFn->fn && cls->dtorFn->fn->pub)
            cls->dtorFn->fn->weak = true;
          if (accept(T_ASSIGN)) {
            if (acceptKey(K_default)) {
              expect(T_SEMI);
              cxxEmitDefaultedFn(cls, cls->dtorFn);
              return;
            }
            if (acceptKey(K_delete)) {
              expect(T_SEMI);
              cls->dtorFn->isDeleted = true;
              cls->dtor = nullptr;
              return;
            }
          }
          cxxDefineFunc(cls->dtorFn, false);
          return;
        }
        if (key(nextOff) == K_operator && isType(nextOff + 1)) {
          Loc ol = loc();
          at += nextOff + 1;
          CStruct* savedCls = curClass;
          curClass = cls;
          Spec tsp;
          specifiers(tsp);
          Type* convTy = tsp.ty;
          bool isCnst = tsp.cnst, isRef = tsp.isRef, isRval = tsp.isRvalRef;
          for (;;) {
            if (accept(T_STAR)) {
              convTy = ptrTo(convTy);
              isCnst = false;
              isRef = false;
              isRval = false;
              while (key() == K_const || key() == K_volatile || key() == K_restrict) {
                if (key() == K_const)
                  isCnst = true;
                at++;
              }
            } else if (accept(T_ANDAND)) {
              if (!isRef) {
                isRef = true;
                isRval = true;
              }
            } else if (accept(T_AMP)) {
              isRef = true;
              isRval = false;
            } else {
              break;
            }
          }
          Declor dc;
          dc.name = strtab.internf("operator %s", typeName(convTy->plain()));
          dc.loc = ol;
          dc.isOp = true;
          dc.isRef = isRef;
          dc.isRvalRef = isRval;
          dc.cnst = isCnst;
          dc.ty = suffix(convTy, &dc.params, isCnst, false, isRef, &dc);
          curClass = savedCls;
          Spec osp;
          osp.inl = ctorInl;
          osp.isConstexpr = ctorCexpr;
          osp.isExplicit = ctorExpl;
          CxxFunc* cf = cxxDeclareFunc(dc, osp, cls->scope, cls, MK_METHOD, 0);
          cf->isConvOp = true;
          cxxDefineFunc(cf, false);
          return;
        }
        if (k(nextOff) == T_IDENT && peek(nextOff).s == cls->name && k(nextOff + 1) == T_LPAREN) {
          Loc cl = loc();
          at += nextOff + 1;
          Declor dc;
          dc.name = cls->name;
          dc.loc = cl;
          CStruct* savedCls = curClass;
          curClass = cls;
          dc.ty = suffix(types.tvoid, &dc.params, false, false, false, &dc);
          curClass = savedCls;
          Spec csp;
          csp.inl = ctorInl;
          csp.isConstexpr = ctorCexpr;
          csp.isExplicit = ctorExpl;
          CxxFunc* cf = cxxDeclareFunc(dc, csp, cls->scope, cls, MK_CTOR, 0);
          if (accept(T_ASSIGN)) {
            if (acceptKey(K_default)) {
              expect(T_SEMI);
              cxxEmitDefaultedFn(cls, cf);
              return;
            }
            if (acceptKey(K_delete)) {
              expect(T_SEMI);
              cf->isDeleted = true;
              return;
            }
          }
          bool alreadyUsed = cf->fn && cf->fn->pub && ext(cf->fn->name)->used;
          if (inOutOfLineReplay && !cf->defined && !alreadyUsed) {
            if (k() == T_COLON)
              cf->initListTok = at;
            else
              cf->bodyTok = at;
            if (cf->fn && cf->fn->pub)
              cf->fn->weak = true;
            cxxSkipDeclOrBody();
            return;
          }
          cxxDefineFunc(cf, k() == T_COLON);
          return;
        }
      }
      at = ctorSave;
    }
    Spec sp = leadAttr;
    specifiers(sp);
    if (inExternCDecl && !sp.store)
      sp.store = K_extern;
    if (accept(T_SEMI))
      return;
    // C++17 structured bindings: [const] auto [&|&&] [a, b, ...] = expr;
    if (cxx && out && sp.isAuto) {
      u32 sbSave = at;
      bool sbRef = false, sbRval = false;
      if (accept(T_ANDAND)) {
        sbRef = true;
        sbRval = true;
      } else if (accept(T_AMP)) {
        sbRef = true;
      }
      if (accept(T_LBRACK)) {
        Loc sbl = loc();
        Vec<Sym> bnames;
        do {
          bnames.push(ident("structured binding name"));
        } while (accept(T_COMMA));
        expect(T_RBRACK);
        Expr* ie = nullptr;
        if (accept(T_ASSIGN))
          ie = assignment();
        else if (accept(T_LPAREN)) {
          ie = assignment();
          expect(T_RPAREN);
        } else if (accept(T_LBRACE)) {
          ie = assignment();
          expect(T_RBRACE);
        } else {
          cError(loc(), "structured binding requires an initializer");
        }
        expect(T_SEMI);
        cxxStructuredBinding(bnames, ie, sbRef, sp.cnst, sbl, *out);
        (void)sbRval;
        return;
      }
      at = sbSave;
    }
    for (bool first = true;; first = false) {
      Declor d;
      declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
      if (!d.name)
        cError(d.loc, "expected a name, found '%s'", S(peek().s));
      if (sp.store == K_typedef) {
        attributes();
        if (out)
          materializeVla(d.ty, *out, d.loc);
        if (cxx && d.ty->plain() == sp.ty->plain() && d.ty->plain()->kind == Type::Struct) {
          CStruct* cs = (CStruct*)d.ty->plain()->sd;
          if (std::string_view(S(cs->name)) == "anonymous") {
            cs->name = d.name;
            if (cs->scope)
              cs->scope->name = d.name;
          }
        }
        Ent* td = nullptr;
        if (cxx && !out && curNs != globalNs) {
          td = A.make<Ent>();
          td->k = Ent::Typedef;
          td->ty = d.ty;
          td->depth = depth;
          td->loc = d.loc;
        } else {
          td = bind(d.name, Ent::Typedef, d.ty, d.loc);
        }
        td->cnst = d.cnst;
        td->ptrConst = d.ptrConst || (sp.ptrConst && d.ty == sp.ty);
        td->isRef = d.isRef;
        td->isRvalRef = d.isRvalRef;
        if (d.ty == sp.ty || ((d.ty->kind == Type::Ptr || d.ty->kind == Type::Array) && sp.ty && d.ty->elem->plain() == sp.ty->plain()))
          td->rank = sp.rank;
        cxxRecordScope(d.name, td, false);
      } else if (isFnType(d.ty)) {
        if (sp.tls)
          cError(d.loc, "'_Thread_local' cannot be applied to a function");
        Spec lsp = sp;
        if (cxx) {
          Sym asmLink = 0;
          while (key() == K___attribute__ || key() == K___asm__ || (k() == T_LBRACK && k(1) == T_LBRACK))
            if (key() == K___asm__)
              asmLink = asmName(d.name);
            else
              attributes(&lsp);
          CxxScope* fsc = d.qualScope ? d.qualScope : curNs;
          CStruct* owner = (d.qualScope && d.qualScope->isClass) ? d.qualScope->cls : nullptr;
          u8 mk = owner ? MK_METHOD : MK_NONE;
          CxxFunc* cf = cxxDeclareFunc(d, lsp, fsc, owner, mk, 0);
          if (sp.isAuto && cf->retTy->plain() == types.tvoid)
            cf->autoRet = true;
          if (asmLink && cf->fn) {
            cf->mangled = asmLink;
            cf->fn->name = asmLink;
          }
          if (first && !out && k() == T_ASSIGN && key(1) == K_delete) {
            cf->isDeleted = true;
            at += 2;
            expect(T_SEMI);
            return;
          }
          if (first && !out && k() == T_ASSIGN && key(1) == K_default && cf->owner) {
            at += 2;
            expect(T_SEMI);
            cxxEmitDefaultedFn(cf->owner, cf);
            return;
          }
          if (first && !out && k() == T_LBRACE) {
            bool alreadyUsed = cf->fn && cf->fn->pub && ext(cf->fn->name)->used;
            if (inOutOfLineReplay && cf->owner && cf->owner->tmpl && !cf->isVirtual && !cf->defined && !alreadyUsed) {
              cf->bodyTok = at;
              if (cf->fn && cf->fn->pub)
                cf->fn->weak = true;
              skipBraces();
              return;
            }
            cxxDefineFunc(cf, false);
            return;
          }
        } else {
          if (first && !out)
            attributes(&lsp);
          if (first && !out && k() == T_LBRACE) {
            define(d, lsp);
            return;
          }
          declareFunc(d, lsp);
        }
      } else {
        if (sp.isConstexpr)
          d.cnst = true;
        variable(d, sp, out);
      }
      if (!accept(T_COMMA))
        break;
    }
    expect(T_SEMI);
  }
  void variable(Declor& d, const Spec& sp, Vec<Stmt*>* out) {
    Sym link = asmName(d.name);
    if (cxx && !out) {
      CxxScope* vsc = d.qualScope ? d.qualScope : curNs;
      link = mangleGlobal(d.name, vsc);
    }
    Spec lsp = sp;
    attributes(&lsp);
    noLongDouble(d.ty, d.loc);
    if (cxx && sp.ctadTmpl && d.ty->kind == Type::Void && (k() == T_LBRACE || k() == T_LPAREN)) {
      TokPos sv = savePos();
      bool braced = accept(T_LBRACE);
      if (!braced)
        expect(T_LPAREN);
      u16 endTok = braced ? T_RBRACE : T_RPAREN;
      Vec<Expr*> cargs;
      cxxParseArgList(cargs, nullptr, nullptr, endTok);
      expect(endTok);
      CStruct* cls = cxxCtadDeduce(sp.ctadTmpl, cargs, d.loc);
      restorePos(sv);
      if (cls) {
        d.ty = cls->ty;
        lsp.isAuto = false;
      }
    }
    if (d.ty->kind == Type::Void && !(cxx && sp.isAuto))
      cError(d.loc, "'%s' is void", S(d.name));
    if (out && lsp.store != K_extern) {
      localVar(d, lsp, *out);
      return;
    }
    if (cxx)
      cxxCheckAbstract(d.ty, d.loc);
    bool stat = sp.store == K_static ||
                (cxx && !out &&
                 (isInAnonNs(d.qualScope ? d.qualScope : curNs) ||
                  ((d.cnst || sp.isConstexpr) && sp.store != K_extern && !sp.inl &&
                   !(d.qualScope && d.qualScope->isClass))));
    bool init = k() == T_ASSIGN;
    Expr* autoInit = nullptr;
    if (cxx && !out && sp.isAuto && d.ty->kind == Type::Void && init) {
      at++;
      autoInit = assignment();
      d.ty = autoInit->ty->plain();
      if (d.isRef) {
        d.ty = types.ptr(d.ty);
        autoInit = addrOf(autoInit, d.ty);
      }
    }
    CxxScope* vsc = cxx && !out ? (d.qualScope ? d.qualScope : curNs) : nullptr;
    Ent* old = (cxx && !out && vsc) ? vsc->findEnt(d.name) : get(names, d.name);
    Extern* x = nullptr;
    Var* v = nullptr;
    if (old && old->k == Ent::Var_ && old->var->global && (old->depth == depth || out || (cxx && vsc))) {
      v = old->var;
      if (cxx && sp.store != K_static && v->pub)
        stat = false;
      else
        stat |= !v->pub;
    }
    // static ones are completed at the end of their file too
    x = stat ? (v ? staticOf(v) : nullptr) : ext(link);
    if (!v && x)
      v = x->var;
    if (!v) {
      v = global(link, d.ty, d.loc);
      v->pub = !stat;
      v->weak = cxx && !stat && (sp.inl || sp.isConstexpr);
      v->tls = lsp.tls;
      v->mut = !d.cnst || d.ty->anyVol();
    } else if (v->tls != lsp.tls) {
      cError(d.loc, "conflicting '_Thread_local' declaration of '%s'", S(d.name));
    } else if (cxx && !stat && (sp.inl || sp.isConstexpr)) {
      v->weak = true;
    }
    if (!x) {
      x = A.make<Extern>();
      x->name = link;
      statObjs.push(x);
    }
    if (x->fn)
      cError(d.loc, "'%s' is a function elsewhere", S(link));
    x->var = v;
    if (v->ty->kind == Type::Array && !v->ty->len && d.ty->kind == Type::Array)
      v->ty = d.ty;
    if (!(d.ty->kind == Type::Array && !d.ty->len) && d.ty->size() != v->ty->size())
      cError(d.loc, "'%s' is declared with another type", S(d.name));
    // the type as declared here, with the length known from before
    Ent* e = nullptr;
    if (cxx && !out && vsc && (vsc->isClass || vsc != globalNs)) {
      if (old) {
        e = old;
      } else {
        e = A.make<Ent>();
        e->k = Ent::Var_;
        e->ty = d.ty->kind == Type::Array && !d.ty->len ? v->ty : d.ty;
        e->depth = depth;
        e->loc = d.loc;
        e->var = v;
        e->cnst = d.cnst;
        e->ptrConst = d.ptrConst;
        vsc->setEnt(d.name, e);
      }
    } else {
      e = bind(d.name, Ent::Var_, d.ty->kind == Type::Array && !d.ty->len ? v->ty : d.ty, d.loc);
      e->var = v;
      e->cnst = d.cnst;
      e->ptrConst = d.ptrConst;
      if (cxx && !out)
        cxxRecordScope(d.name, e, false);
    }
    if (d.ty == sp.ty || ((d.ty->kind == Type::Ptr || d.ty->kind == Type::Array) && sp.ty && d.ty->elem->plain() == sp.ty->plain())) {
      e->rank = sp.rank;
      e->enumScope = sp.enumScope;
    }
    if (lsp.align > v->align)
      v->align = lsp.align;
    if (lsp.section)
      v->section = lsp.section;
    if (sp.store != K_extern || init)
      x->tentative = true;
    struct QualInitGuard {
      CParser& p;
      CxxScope* sns;
      CStruct* scls;
      ~QualInitGuard() {
        p.curNs = sns;
        p.curClass = scls;
      }
    } qig{*this, curNs, curClass};
    if (cxx && !out && d.qualScope) {
      if (d.qualScope->isClass && d.qualScope->cls) {
        curClass = d.qualScope->cls;
        CxxScope* ns = d.qualScope->parent;
        while (ns && ns->isClass)
          ns = ns->parent;
        if (ns)
          curNs = ns;
      } else {
        curNs = d.qualScope;
      }
    }
    if (cxx && !out && sp.store != K_extern && !init && d.ty->plain()->kind == Type::Struct) {
      needComplete(d.ty, d.loc);
      CStruct* cs = (CStruct*)d.ty->plain()->sd;
      bool hasArgs = k() == T_LPAREN || k() == T_LBRACE;
      if (hasArgs || cs->defCtor || cs->ctorTmpls.n || cs->hasVptr) {
        Vec<Expr*> cargs;
        bool fromBraced = false;
        if (accept(T_LPAREN)) {
          cxxParseArgList(cargs, nullptr, nullptr, T_RPAREN);
          expect(T_RPAREN);
        } else if (accept(T_LBRACE)) {
          fromBraced = true;
          cxxParseArgList(cargs, nullptr, nullptr, T_RBRACE);
          expect(T_RBRACE);
        }
        v->mut = true;
        x->tentative = true;
        cxxConstruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), cargs, d.loc, cxxGlobalInits, false, fromBraced);
        return;
      }
    }
    if (cxx && !out && sp.store != K_extern && init && d.ty->plain()->kind == Type::Struct) {
      needComplete(d.ty, d.loc);
      CStruct* cs = (CStruct*)d.ty->plain()->sd;
      if (cs->hasUserCtor || cs->defCtor || cs->hasVptr) {
        if (!autoInit)
          at++;
        v->mut = true;
        x->tentative = true;
        if (!autoInit && k() == T_LBRACE) {
          at++;
          Vec<Expr*> cargs;
          cxxParseArgList(cargs, nullptr, nullptr, T_RBRACE);
          expect(T_RBRACE);
          cxxConstruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), cargs, d.loc, cxxGlobalInits, false, true);
        } else {
          Expr* ie = autoInit ? autoInit : assignment();
          if (sp.isConstexpr && std::string_view(S(cs->name)) == "basic_string_view" && ie->k == EK::Str)
            v->value = ie;
          Vec<Expr*> cargs;
          cargs.push(ie);
          cxxConstruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), cargs, d.loc, cxxGlobalInits, false, false);
        }
        return;
      }
    }
    if (init || (cxx && (k() == T_LPAREN || k() == T_LBRACE))) {
      bool parenInit = !init && accept(T_LPAREN);
      bool braceInit = !init && !parenInit && k() == T_LBRACE;
      if (!parenInit && !braceInit && !autoInit)
        at++;
      if (x->defined)
        cError(d.loc, "redefinition of '%s'", S(d.name));
      Type* t = d.ty;
      if (braceInit) {
        at++;
        if (accept(T_RBRACE)) {
          x->init = zero(t, d.loc);
        } else {
          x->init = constant(initializer(t, d.loc));
          expect(T_RBRACE);
        }
      } else {
        x->init = constant(autoInit ? autoInit : initializer(t, d.loc));
        if (parenInit)
          expect(T_RPAREN);
      }
      x->defined = true;
      v->ty = e->ty = t;
      v->mut = !d.cnst || t->anyVol();
      v->loc = d.loc;
      if ((d.cnst || sp.isConstexpr) && x->init &&
          (x->init->k == EK::Int || x->init->k == EK::Float || x->init->k == EK::Str ||
           x->init->k == EK::ArrayLit || x->init->k == EK::StructLit))
        v->value = x->init;
    }
  }
  Vec<Extern*> statObjs;
  Extern* staticOf(Var* v) {
    for (Extern* x : statObjs)
      if (x->var == v)
        return x;
    return nullptr;
  }
  void localVar(Declor& d, const Spec& sp, Vec<Stmt*>& out) {
    if (isVla(d.ty)) {
      if (sp.store == K_static)
        cError(d.loc, "variable-length array cannot be static");
      if (sp.tls)
        cError(d.loc, "variable-length array cannot be '_Thread_local'");
      if (k() == T_ASSIGN)
        cError(d.loc, "variable-length array cannot have an initializer");
      materializeVla(d.ty, out, d.loc);
      Var* spVar = newVar(strtab.internf("__vla_sp_%u", statics++), types.ptr(types.tvoid), d.loc);
      Expr* saveCall = mk(EK::Call, types.ptr(types.tvoid), d.loc);
      saveCall->builtin = BI_STACK_SAVE;
      out.push(let(spVar, saveCall, d.loc));
      Expr* restCall = mk(EK::Call, types.tvoid, d.loc);
      restCall->builtin = BI_STACK_RESTORE;
      Vec<Expr*> rargs;
      rargs.push(nameOf(spVar, d.loc));
      restCall->args = A.slice(rargs);
      Stmt* def = mkS(SK::Defer, d.loc);
      def->then_ = exprStmt(restCall);
      out.push(def);
      Var* v = newVar(d.name, types.ptr(types.tu8), d.loc);
      Expr* allocCall = mk(EK::Call, types.ptr(types.tu8), d.loc);
      allocCall->builtin = BI_ALLOCA;
      Vec<Expr*> aargs;
      aargs.push(vlaSize(d.ty, d.loc));
      allocCall->args = A.slice(aargs);
      out.push(let(v, allocCall, d.loc));
      Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
      e->var = v;
      return;
    }
    materializeVla(d.ty, out, d.loc);
    if (cxx && sp.isAuto) {
      // C++11 auto variable type deduction
      Expr* ie = nullptr;
      if (accept(T_ASSIGN)) {
        ie = assignment();
      } else if (accept(T_LPAREN)) {
        ie = assignment();
        expect(T_RPAREN);
      } else if (accept(T_LBRACE)) {
        ie = assignment();
        expect(T_RBRACE);
      } else {
        cError(d.loc, "'auto' variable '%s' requires an initializer", S(d.name));
      }
      Type* ity = ie->ty->plain();
      if (d.ty->kind == Type::Ptr) {
        if (ity->kind == Type::Array) {
          ie = rv(ie);
          ity = ie->ty->plain();
        }
        if (ity->kind != Type::Ptr)
          cError(d.loc, "cannot deduce 'auto*' from non-pointer %s", tn(ity));
        d.ty = ity;
      } else if (d.isRef) {
        if (d.isRvalRef && isLval(ie))
          d.isRvalRef = false;
        d.cnst |= ie->cConst;
        d.ptrConst |= ie->cPtrConst;
        d.ty = ity;
      } else {
        d.ty = ity->kind == Type::Array ? types.ptr(ity->elem) : ity;
        needComplete(d.ty, d.loc);
      }
      if (d.isRef) {
        Expr* rptr = cxxBindRef(ie, d.ty, d.cnst, out, d.loc, d.isRvalRef, true);
        Var* v = newVar(d.name, types.ptr(d.ty->plain()), d.loc);
        v->mut = false;
        v->align = sp.align;
        Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
        e->var = v;
        e->isRef = true;
        e->isRvalRef = d.isRvalRef;
        e->cnst = d.cnst;
        e->ptrConst = d.ptrConst;
        out.push(let(v, rptr, d.loc));
        return;
      }
      Var* v = newVar(d.name, d.ty, d.loc);
      v->mut = !d.cnst;
      v->align = sp.align;
      Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
      e->var = v;
      e->cnst = d.cnst;
      e->ptrConst = d.ptrConst || ie->cPtrConst;
      e->rank = ie->cRank;
      e->enumName = getExprEnum(ie);
      if (!e->enumName && ie->k == EK::Int && ie->sym)
        e->enumName = ie->sym;
      if (d.ty->plain()->kind == Type::Struct) {
        CStruct* cs = (CStruct*)d.ty->plain()->sd;
        v->mem = true;
        bool noCopyMove = (!cs->copyCtor || cs->copyCtor->isDeleted) && (!cs->moveCtor || cs->moveCtor->isDeleted);
        if ((!cs->copyCtor && !cs->moveCtor) || (noCopyMove && !isLval(ie) && ie->k != EK::Deref)) {
          out.push(let(v, rv(ie), d.loc));
        } else {
          out.push(let(v, nullptr, d.loc));
          Vec<Expr*> args;
          args.push(ie);
          cxxConstruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), args, d.loc, out);
        }
        if (cs->dtorFn) {
          Stmt* def = mkS(SK::Defer, d.loc);
          def->then_ = cxxDestruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), d.loc, false);
          out.push(def);
        }
        return;
      }
      Expr* iv = rv(ie);
      if (d.cnst || sp.isConstexpr) {
        Expr* fi = fold(iv);
        if (fi->k == EK::Int || fi->k == EK::Float)
          v->value = fi;
      }
      out.push(let(v, iv, d.loc));
      return;
    }
    if (sp.store == K_static) {
      bool weakLocal = cxx && fn && fn->pub && (fn->weak || fn->inlineHint);
      Sym vSym = 0, gSym = 0;
      if (weakLocal) {
        std::string_view fnm = S(fn->name);
        if (fnm.size() >= 2 && fnm[0] == '_' && fnm[1] == 'Z')
          fnm = fnm.substr(2);
        std::string_view vnm = S(d.name);
        auto makeLocalSym = [&](const char* pfx, u32 disc) {
          StrBuf b;
          b.put(pfx).put(fnm).put('E').putU64(vnm.size()).put(vnm);
          if (disc)
            b.put('_').putU64(disc - 1);
          return b.intern();
        };
        u32 disc = 0;
        for (;;) {
          vSym = makeLocalSym("_ZZ", disc);
          bool exists = false;
          for (Stmt* gl : m.globals)
            if (gl->var && gl->var->name == vSym) {
              exists = true;
              break;
            }
          if (!exists)
            break;
          disc++;
        }
        gSym = makeLocalSym("_ZGVZ", disc);
      } else {
        vSym = strtab.internf("%s.%u", S(d.name), statics++);
        gSym = strtab.internf("__guard.%u", statics++);
      }
      Var* v = global(vSym, d.ty, d.loc);
      v->pub = weakLocal;
      v->weak = weakLocal;
      v->tls = sp.tls;
      v->mut = !d.cnst || d.ty->anyVol();
      Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
      e->var = v;
      if (d.ty == sp.ty || ((d.ty->kind == Type::Ptr || d.ty->kind == Type::Array) && sp.ty && d.ty->elem->plain() == sp.ty->plain())) {
        e->rank = sp.rank;
        e->enumScope = sp.enumScope;
      }
      if (cxx && d.ty->plain()->kind == Type::Struct) {
        needComplete(d.ty, d.loc);
        CStruct* cs = (CStruct*)d.ty->plain()->sd;
        bool hasInit = k() == T_ASSIGN || k() == T_LPAREN || k() == T_LBRACE;
        if (cs->hasUserCtor || (!hasInit && (cs->defCtor || cs->hasVptr))) {
          v->mut = true;
          v->align = sp.align;
          addGlobal(v, nullptr);
          Var* g = global(gSym, types.tbool, d.loc);
          g->mut = true;
          g->pub = weakLocal;
          g->weak = weakLocal;
          addGlobal(g, nullptr);
          Vec<Stmt*> gs;
          gs.push(store(nameOf(g, d.loc), num(1, types.tbool, d.loc)));
          Vec<Expr*> args;
          bool fromBraced = false;
          if (accept(T_LPAREN)) {
            cxxParseArgList(args, nullptr, nullptr, T_RPAREN);
            expect(T_RPAREN);
          } else if (accept(T_LBRACE)) {
            fromBraced = true;
            cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
            expect(T_RBRACE);
          } else if (accept(T_ASSIGN)) {
            if (accept(T_LBRACE)) {
              fromBraced = true;
              cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
              expect(T_RBRACE);
            } else {
              args.push(assignment());
            }
          }
          cxxConstruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), args, d.loc, gs, false, fromBraced);
          Stmt* gb = mkS(SK::Block, d.loc);
          gb->body = A.slice(gs);
          Stmt* ifs = mkS(SK::If, d.loc);
          ifs->e = unary(T_BANG, nameOf(g, d.loc), d.loc);
          ifs->then_ = gb;
          out.push(ifs);
          return;
        }
      }
      Expr* init = nullptr;
      bool dynInit = false;
      Vec<Stmt*> initPre;
      if (accept(T_ASSIGN)) {
        Expr* raw = initializer(d.ty, d.loc, &initPre);
        v->ty = e->ty = d.ty;
        v->mut = !d.cnst || d.ty->anyVol();
        if (cxx && (initPre.n || !isStaticConstExpr(raw))) {
          dynInit = true;
          v->mut = true;
          init = raw;
        } else {
          init = constant(raw);
          if ((d.cnst || sp.isConstexpr) && init->k == EK::Int)
            v->value = init;
        }
      } else if (cxx && accept(T_LBRACE)) {
        v->ty = e->ty = d.ty;
        v->mut = !d.cnst || d.ty->anyVol();
        if (accept(T_RBRACE)) {
          init = zero(d.ty, d.loc);
        } else {
          Expr* raw = initializer(d.ty, d.loc, &initPre);
          expect(T_RBRACE);
          if (initPre.n || !isStaticConstExpr(raw)) {
            dynInit = true;
            v->mut = true;
            init = raw;
          } else {
            init = constant(raw);
            if ((d.cnst || sp.isConstexpr) && init->k == EK::Int)
              v->value = init;
          }
        }
      }
      needComplete(v->ty, d.loc);
      v->align = sp.align;
      if (dynInit) {
        addGlobal(v, nullptr);
        Var* g = global(gSym, types.tbool, d.loc);
        g->mut = true;
        g->pub = weakLocal;
        g->weak = weakLocal;
        addGlobal(g, nullptr);
        Vec<Stmt*> gs;
        gs.push(store(nameOf(g, d.loc), num(1, types.tbool, d.loc)));
        for (Stmt* ps : initPre)
          gs.push(ps);
        if (init->k == EK::ArrayLit) {
          auto emitArr = [&](auto& self, Expr* dst, Expr* lit) -> void {
            if (lit->k == EK::ArrayLit) {
              for (u32 ai = 0; ai < lit->args.n; ai++)
                self(self, index(dst, num(ai, tuintptr(), d.loc), d.loc), lit->args[ai]);
            } else if (lit->k == EK::StructLit) {
              Var* tmp = newVar(strtab.internf("__sinit_%u", statics++), dst->ty, d.loc);
              tmp->mem = true;
              gs.push(let(tmp, lit, d.loc));
              gs.push(store(dst, nameOf(tmp, d.loc)));
            } else {
              gs.push(store(dst, lit));
            }
          };
          emitArr(emitArr, nameOf(v, d.loc), init);
        } else if (init->k == EK::StructLit) {
          Var* tmp = newVar(strtab.internf("__sinit_%u", statics++), v->ty, d.loc);
          tmp->mem = true;
          gs.push(let(tmp, init, d.loc));
          gs.push(store(nameOf(v, d.loc), nameOf(tmp, d.loc)));
        } else {
          gs.push(store(nameOf(v, d.loc), init));
        }
        Stmt* gb = mkS(SK::Block, d.loc);
        gb->body = A.slice(gs);
        Stmt* ifs = mkS(SK::If, d.loc);
        ifs->e = unary(T_BANG, nameOf(g, d.loc), d.loc);
        ifs->then_ = gb;
        out.push(ifs);
      } else {
        addGlobal(v, init);
      }
      return;
    }
    if (sp.tls)
      cError(d.loc, "block-scope '_Thread_local' variable must be 'static' or 'extern'");
    if (cxx && d.isRef) {
      Expr* ie = nullptr;
      if (accept(T_ASSIGN)) {
        ie = assignment();
      } else if (accept(T_LPAREN)) {
        ie = assignment();
        expect(T_RPAREN);
      } else {
        cError(d.loc, "reference '%s' must be initialized", S(d.name));
      }
      Expr* rptr = cxxBindRef(ie, d.ty, d.cnst, out, d.loc, d.isRvalRef, true);
      Var* v = newVar(d.name, types.ptr(d.ty->plain()), d.loc);
      v->mut = false;
      v->align = sp.align;
      Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
      e->var = v;
      e->isRef = true;
      e->isRvalRef = d.isRvalRef;
      e->cnst = d.cnst;
      e->ptrConst = d.ptrConst;
      out.push(let(v, rptr, d.loc));
      return;
    }
    if (cxx)
      cxxCheckAbstract(d.ty, d.loc);
    Var* v = newVar(d.name, d.ty, d.loc);
    v->mut = !d.cnst;
    v->align = sp.align;
    Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
    e->var = v;
    e->cnst = d.cnst;
    e->ptrConst = d.ptrConst;
    if (d.ty == sp.ty || ((d.ty->kind == Type::Ptr || d.ty->kind == Type::Array) && sp.ty && d.ty->elem->plain() == sp.ty->plain())) {
      e->rank = sp.rank;
      e->enumScope = sp.enumScope;
    }
    if (cxx && d.ty->plain()->kind == Type::Struct) {
      needComplete(d.ty, d.loc);
      CStruct* cs = (CStruct*)d.ty->plain()->sd;
      v->mem = true;
      if (accept(T_LPAREN)) {
        Vec<Expr*> args;
        cxxParseArgList(args, nullptr, nullptr, T_RPAREN);
        expect(T_RPAREN);
        out.push(let(v, nullptr, d.loc));
        cxxConstruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), args, d.loc, out);
      } else if (k() == T_LBRACE) {
        bool hasNonTriv = false;
        if (!cs->hasUserCtor && !cs->isUnion)
          for (const Member_& mb : cs->members)
            if (!isSynthMember(mb.name) && !mb.isRef &&
                (cxxNeedsMemberMoveCtor(mb.ty->plain()) || cxxNeedsMemberCtor(mb.ty->plain())))
              hasNonTriv = true;
        if (!cs->hasUserCtor && !hasNonTriv) {
          Expr* init = initializer(d.ty, d.loc, &out);
          out.push(let(v, init, d.loc));
        } else if (!cs->hasUserCtor) {
          out.push(let(v, nullptr, d.loc));
          cxxAggregateInit(cs, nameOf(v, d.loc), d.loc, out);
        } else {
          at++;
          Vec<Expr*> args;
          cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
          expect(T_RBRACE);
          out.push(let(v, nullptr, d.loc));
          cxxConstruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), args, d.loc, out, false, true);
        }
      } else if (accept(T_ASSIGN)) {
        if (k() == T_LBRACE) {
          if (cs->hasUserCtor) {
            at++;
            Vec<Expr*> args;
            cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
            expect(T_RBRACE);
            out.push(let(v, nullptr, d.loc));
            cxxConstruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), args, d.loc, out, false, true);
          } else {
            Expr* init = initializer(d.ty, d.loc, &out);
            out.push(let(v, init, d.loc));
          }
        } else {
          Expr* ie = assignment();
          bool noCopyMove = (!cs->copyCtor || cs->copyCtor->isDeleted) && (!cs->moveCtor || cs->moveCtor->isDeleted);
          if (ie->ty->plain() == cs->ty &&
              ((!cs->copyCtor && !cs->moveCtor) || (noCopyMove && !isLval(ie) && ie->k != EK::Deref))) {
            out.push(let(v, rv(ie), d.loc));
          } else {
            out.push(let(v, nullptr, d.loc));
            Vec<Expr*> args;
            args.push(ie);
            cxxConstruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), args, d.loc, out);
          }
        }
      } else {
        out.push(let(v, nullptr, d.loc));
        if (cs->defCtor || cs->ctorTmpls.n || cs->hasVptr) {
          Vec<Expr*> none;
          cxxConstruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), none, d.loc, out);
        }
      }
      if (cs->dtorFn) {
        Stmt* def = mkS(SK::Defer, d.loc);
        def->then_ = cxxDestruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), d.loc, false);
        out.push(def);
      }
      return;
    }
    if (cxx && d.ty->plain()->kind == Type::Array && k() != T_ASSIGN && k() != T_LBRACE &&
        (cxxNeedsMemberCtor(d.ty->plain()) || cxxNeedsMemberDtor(d.ty->plain()))) {
      needComplete(d.ty, d.loc);
      v->mem = true;
      out.push(let(v, nullptr, d.loc));
      if (cxxNeedsMemberCtor(d.ty->plain()))
        cxxConstructMember(d.ty->plain(), nameOf(v, d.loc), out, d.loc);
      if (cxxNeedsMemberDtor(d.ty->plain())) {
        Vec<Stmt*> ds;
        cxxDestructMember(d.ty->plain(), nameOf(v, d.loc), ds, d.loc);
        Stmt* db = mkS(SK::Block, d.loc);
        db->body = A.slice(ds);
        Stmt* def = mkS(SK::Defer, d.loc);
        def->then_ = db;
        out.push(def);
      }
      return;
    }
    Expr* init = nullptr;
    if (accept(T_ASSIGN)) {
      init = initializer(d.ty, d.loc, &out);
      v->ty = e->ty = d.ty;
    } else if (cxx && accept(T_LPAREN)) {
      Expr* ie = k() == T_RPAREN ? zero(d.ty, d.loc) : convert(assignment(), d.ty, "initializer");
      expect(T_RPAREN);
      init = ie;
    } else if (cxx && k() == T_LBRACE) {
      init = initializer(d.ty, d.loc, &out);
      v->ty = e->ty = d.ty;
    }
    if (init && (d.cnst || sp.isConstexpr)) {
      Expr* fi = fold(init);
      if (fi->k == EK::Int)
        v->value = fi;
    }
    needComplete(d.ty, d.loc);
    out.push(let(v, init, d.loc));
  }

  // --- statements (6.8) ---
  Stmt* block(bool scope = true) {
    Stmt* b = mkS(SK::Block, loc());
    expect(T_LBRACE);
    u32 mark = scope ? enter() : 0;
    Vec<Stmt*> ss;
    while (k() != T_RBRACE) {
      if (at >= toks.n)
        cError(b->loc, "'{' without '}'");
      u32 skipAttr = 0;
      if (cxx) {
        while (k(skipAttr) == T_LBRACK && k(skipAttr + 1) == T_LBRACK) {
          u32 d = 2;
          skipAttr += 2;
          while (d && k(skipAttr) != T_EOF) {
            if (k(skipAttr) == T_LBRACK)
              d++;
            else if (k(skipAttr) == T_RBRACK)
              d--;
            skipAttr++;
          }
        }
      }
      bool isDecl = (isType(skipAttr) && !(key(skipAttr) == K_NONE && k(skipAttr + 1) == T_COLON)) ||
                    key(skipAttr) == K__Static_assert ||
                    (cxx && (key(skipAttr) == K_static_assert || key(skipAttr) == K_using));
      if (cxx && isDecl && key(skipAttr) != K_static_assert && key(skipAttr) != K__Static_assert &&
          key(skipAttr) != K_using) {
        // Distinguish 'T(args)...' or 'T{args}...' temporary/functional-cast expression from declaration
        u32 after = 0;
        if (cxxLookupTypeAt(skipAttr, &after) &&
            (k(after) == T_LPAREN || k(after) == T_LBRACE ||
             k(after) == T_DOT || k(after) == C_ARROW))
          isDecl = false;
      }
      if (cxx && !isDecl && k(skipAttr) == T_IDENT && !key(skipAttr) && k(skipAttr + 1) == T_IDENT &&
          !key(skipAttr + 1) && (k(skipAttr + 2) == T_LBRACE || k(skipAttr + 2) == T_LPAREN)) {
        if (Ent* cte = cxxLookupName(peek(skipAttr).s))
          if (cte->k == Ent::ClassTmpl) {
            at += skipAttr;
            Loc dl = loc();
            at++;  // template name
            Sym vname = ident("variable name");
            bool braced = accept(T_LBRACE);
            if (!braced)
              expect(T_LPAREN);
            Vec<Expr*> cargs;
            cxxParseArgList(cargs, nullptr, nullptr, braced ? T_RBRACE : T_RPAREN);
            expect(braced ? T_RBRACE : T_RPAREN);
            expect(T_SEMI);
            Vec<CxxTmplArg> targs;
            for (Expr* a : cargs) {
              CxxTmplArg ta;
              ta.isType = true;
              ta.ty = a->ty->plain();
              ta.rank = a->cRank;
              targs.push(ta);
            }
            CStruct* cs = instantiateClassTmpl(cte->ctmpl, targs, dl);
            Var* v = newVar(vname, cs->ty, dl);
            v->mut = true;
            Ent* ve = bind(vname, Ent::Var_, cs->ty, dl);
            ve->var = v;
            ss.push(let(v, nullptr, dl));
            if (braced && !cs->hasUserCtor && !cs->hasVptr && cargs.n) {
              for (u32 fi = 0; fi < cargs.n && fi < cs->members.n; fi++) {
                const Member_& mb = cs->members[fi];
                if (!mb.name && mb.isBit)
                  continue;
                ss.push(store(memberField(nameOf(v, dl), mb, dl), convert(cargs[fi], mb.ty, "initializer")));
              }
            } else {
              cxxConstruct(cs, addrOf(nameOf(v, dl), types.ptr(cs->ty)), cargs, dl, ss, false, braced);
            }
            if (cs->dtorFn) {
              Stmt* def = mkS(SK::Defer, dl);
              def->then_ = cxxDestruct(cs, addrOf(nameOf(v, dl), types.ptr(cs->ty)), dl, false);
              ss.push(def);
            }
            continue;
          }
      }
      if (isDecl)
        declaration(&ss);
      else
        statement(ss);
    }
    b->end = loc();
    at++;
    if (scope)
      leave(mark);
    b->body = A.slice(ss);
    return b;
  }
  Stmt* one() {
    Vec<Stmt*> ss;
    Loc l = loc();
    u32 mark = enter();
    statement(ss);
    leave(mark);
    if (ss.n == 1)
      return ss[0];
    Stmt* b = mkS(SK::Block, l);
    b->body = A.slice(ss);
    return b;
  }
  Stmt* loopBody() {
    ctl.push(nullptr);
    Stmt* s = one();
    ctl.pop();
    return s;
  }
  Expr* condition() {
    expect(T_LPAREN);
    Expr* e = isTrue(expr());
    expect(T_RPAREN);
    return e;
  }
  Stmt* effect(Expr* e) {
    Stmt* s = exprStmt(rv(e));
    dropValue(s);
    return s;
  }
  LabelRef& labelRef(Sym s, const Loc& l) {
    for (LabelRef& r : labels)
      if (r.name == s)
        return r;
    LabelRef r{s, mkS(SK::Label, l), false, l};
    labels.push(r);
    jumps = true;
    return labels.back();
  }
  Stmt* jump(Stmt* label, const Loc& l) {
    Stmt* g = mkS(SK::Goto, l);
    g->then_ = label;
    return g;
  }
  void statement(Vec<Stmt*>& out) {
    Depth _d(*this, loc());
    Loc l = loc();
    attributes();
    if (k() == T_LBRACE) {
      out.push(block());
      return;
    }
    if (accept(T_SEMI))
      return;
    if (k() == T_IDENT && !key() && k(1) == T_COLON) {
      LabelRef& r = labelRef(peek().s, l);
      if (r.defined)
        cError(l, "the label '%s' is already defined", S(r.name));
      r.defined = true;
      r.label->loc = l;
      out.push(r.label);
      at += 2;
      attributes();
      if (k() != T_RBRACE) {
        if (isType())
          declaration(&out);
        else
          statement(out);
      }
      return;
    }
    switch (key()) {
    case K__Static_assert:
    case K_static_assert:
      staticAssert();
      return;
    case K_if: {
      // C++23 if [!] consteval { ... } [else { ... }]
      if (cxx && (key(1) == K_consteval || (k(1) == T_BANG && key(2) == K_consteval))) {
        bool neg = k(1) == T_BANG;
        at += neg ? 3 : 2;
        Stmt* s = mkS(SK::If, l);
        s->e = num(neg ? 1 : 0, types.tbool, l);
        s->tail = true;
        s->then_ = one();
        if (acceptKey(K_else))
          s->else_ = one();
        out.push(s);
        return;
      }
      // C++17 if constexpr (cond)
      if (cxx && key(1) == K_constexpr) {
        at += 2;
        expect(T_LPAREN);
        u32 mark = enter();
        Vec<Stmt*> pre;
        if (cxxHasTopSemiInParen()) {
          if (isType())
            declaration(&pre);
          else if (!accept(T_SEMI)) {
            pre.push(effect(expr()));
            expect(T_SEMI);
          }
        }
        i64 cv = constInt("if constexpr condition");
        expect(T_RPAREN);
        if (cv) {
          pre.push(one());
          if (acceptKey(K_else))
            cxxSkipStmt();
        } else {
          cxxSkipStmt();
          if (acceptKey(K_else))
            pre.push(one());
        }
        leave(mark);
        if (pre.n == 1) {
          out.push(pre[0]);
        } else if (pre.n > 1) {
          Stmt* b = mkS(SK::Block, l);
          b->body = A.slice(pre);
          out.push(b);
        }
        return;
      }
      // C++17 if (init; cond) or C++98 if (T x = expr)
      if (cxx && k(1) == T_LPAREN) {
        u32 save = at;
        at += 2;
        bool hasInit = cxxHasTopSemiInParen();
        bool cd = !hasInit && isCxxCondDecl();
        at = save;
        if (hasInit || cd) {
          at++;
          expect(T_LPAREN);
          u32 mark = enter();
          Vec<Stmt*> ss;
          if (hasInit) {
            if (isType())
              declaration(&ss);
            else if (!accept(T_SEMI)) {
              ss.push(effect(expr()));
              expect(T_SEMI);
            }
          }
          Stmt* s = mkS(SK::If, l);
          s->e = isCxxCondDecl() ? cxxCondDecl(ss) : isTrue(expr());
          expect(T_RPAREN);
          s->then_ = one();
          if (acceptKey(K_else))
            s->else_ = one();
          leave(mark);
          ss.push(s);
          Stmt* b = mkS(SK::Block, l);
          b->body = A.slice(ss);
          out.push(b);
          return;
        }
      }
      Stmt* root = mkS(SK::If, l);
      Stmt* s = root;
      for (;;) {
        at++;
        s->e = condition();
        s->then_ = one();
        if (!acceptKey(K_else))
          break;
        if (key() == K_if) {
          if (cxx && (key(1) == K_constexpr || (k(1) == T_LPAREN && [&]() {
                        u32 sv = at;
                        at += 2;
                        bool sp = cxxHasTopSemiInParen() || isCxxCondDecl();
                        at = sv;
                        return sp;
                      }()))) {
            Vec<Stmt*> es;
            statement(es);
            if (es.n == 1)
              s->else_ = es[0];
            else if (es.n > 1) {
              Stmt* b = mkS(SK::Block, loc());
              b->body = A.slice(es);
              s->else_ = b;
            }
            break;
          }
          Stmt* next = mkS(SK::If, loc());
          s->else_ = next;
          s = next;
          continue;
        }
        s->else_ = one();
        break;
      }
      out.push(root);
      return;
    }
    case K_while: {
      if (cxx && k(1) == T_LPAREN) {
        u32 save = at;
        at += 2;
        bool cd = isCxxCondDecl();
        at = save;
        if (cd) {
          at++;
          expect(T_LPAREN);
          u32 mark = enter();
          Vec<Stmt*> lb;
          Expr* cond = cxxCondDecl(lb);
          expect(T_RPAREN);
          Stmt* brkIf = mkS(SK::If, l);
          brkIf->e = unary(T_BANG, cond, l);
          brkIf->then_ = mkS(SK::Break, l);
          lb.push(brkIf);
          lb.push(loopBody());
          leave(mark);
          Stmt* b = mkS(SK::Block, l);
          b->body = A.slice(lb);
          Stmt* s = mkS(SK::While, l);
          s->e = num(1, types.tbool, l);
          s->then_ = b;
          out.push(s);
          return;
        }
      }
      at++;
      Stmt* s = mkS(SK::While, l);
      s->e = condition();
      s->then_ = loopBody();
      out.push(s);
      return;
    }
    case K_do: {
      at++;
      Stmt* s = mkS(SK::While, l);
      s->tail = true;  // tested after the body
      s->then_ = loopBody();
      if (!acceptKey(K_while))
        cError(loc(), "expected 'while' after the body of 'do'");
      s->e = condition();
      expect(T_SEMI);
      out.push(s);
      return;
    }
    case K_try:
      if (cxx) {
        cxxTryStmt(l, out);
        return;
      }
      break;
    case K_for: {
      at++;
      expect(T_LPAREN);
      // C++11 range-based for: for (decl : range) body
      if (cxx) {
        u32 colonPos = cxxFindRangeColon();
        if (colonPos) {
          cxxRangeFor(l, colonPos, out);
          return;
        }
      }
      u32 mark = enter();
      Vec<Stmt*> ss;
      if (isType())
        declaration(&ss);
      else if (!accept(T_SEMI)) {
        ss.push(effect(expr()));
        expect(T_SEMI);
      }
      // C++20 range-based for with init-statement: for (init; decl : range) body
      if (cxx) {
        u32 colonPos = cxxFindRangeColon();
        if (colonPos) {
          cxxRangeFor(l, colonPos, ss);
          leave(mark);
          Stmt* b = mkS(SK::Block, l);
          b->body = A.slice(ss);
          out.push(b);
          return;
        }
      }
      Stmt* s = mkS(SK::While, l);
      s->e = k() == T_SEMI ? num(1, types.tbool, l) : isTrue(expr());
      expect(T_SEMI);
      if (k() != T_RPAREN)
        s->else_ = effect(expr());
      expect(T_RPAREN);
      s->then_ = loopBody();
      leave(mark);
      ss.push(s);
      Stmt* b = mkS(SK::Block, l);
      b->body = A.slice(ss);
      out.push(b);
      return;
    }
    case K_switch: switchStmt(out); return;
    case K_case:
    case K_default: {
      Sw* sw = nullptr;
      for (u32 i = ctl.n; i-- > 0 && !sw;)
        sw = ctl[i];
      if (!sw)
        cError(l, "'%s' outside a switch", S(peek().s));
      typename Sw::Item it{nullptr, nullptr, mkS(SK::Label, l)};
      if (acceptKey(K_case)) {
        it.lo = num((u64)constInt("a case"), sw->ty, l);
        if (accept(T_ELLIPSIS))
          it.hi = num((u64)constInt("a case"), sw->ty, l);
      } else {
        at++;
        for (auto& o : sw->items)
          if (!o.lo)
            cError(l, "a second 'default'");
      }
      expect(T_COLON);
      sw->items.push(it);
      out.push(it.label);
      if (k() != T_RBRACE) {
        if (isType())
          declaration(&out);
        else
          statement(out);
      }
      return;
    }
    case K_break: {
      at++;
      expect(T_SEMI);
      if (!ctl.n)
        cError(l, "'break' outside a loop or switch");
      Stmt* s = mkS(SK::Break, l);
      if (ctl.back())
        ctl.back()->breaks.push(s);
      out.push(s);
      return;
    }
    case K_continue: {
      at++;
      expect(T_SEMI);
      bool in = false;
      for (Sw* c : ctl)
        in |= !c;
      if (!in)
        cError(l, "'continue' outside a loop");
      out.push(mkS(SK::Continue, l));
      return;
    }
    case K_goto: {
      at++;
      Sym s = ident("a label");
      out.push(jump(labelRef(s, l).label, l));
      expect(T_SEMI);
      return;
    }
    case K_return: {
      at++;
      Stmt* s = mkS(SK::Return, l);
      if (k() != T_SEMI) {
        if (cxx && k() == T_LBRACE && fn->ret->kind != Type::Void) {
          Type* rt = fn->ret->plain();
          if (rt->kind == Type::Struct) {
            needComplete(rt, l);
            CStruct* cs = (CStruct*)rt->sd;
            if (!cs->hasUserCtor) {
              Expr* lit = initializer(rt, l, &out);
              Var* tmp = newVar(strtab.internf("__ret_%u", statics++), rt, l);
              tmp->mem = true;
              out.push(let(tmp, lit, l));
              s->e = nameOf(tmp, l);
            } else {
              at++;
              Vec<Expr*> args;
              cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
              expect(T_RBRACE);
              if (cs->nonTrivial) {
                Expr* sr = mk(EK::Call, types.ptr(cs->ty), l);
                sr->builtin = BI_SRET_ADDR;
                cxxConstruct(cs, sr, args, l, out, false, true);
                s->e = sr;
              } else {
                s->e = cxxTempConstruct(cs, args, l, true);
              }
            }
          } else {
            at++;
            Expr* e = k() == T_RBRACE ? zero(rt, l) : convert(assignment(), rt, "return");
            expect(T_RBRACE);
            s->e = e;
          }
        } else {
          Expr* e = expr();
          if (cxx && curCxxFn && curCxxFn->autoRet) {
            Type* dt = e->ty->plain();
            if (curCxxFn->retRef) {
              if (curCxxFn->retRvalRef && isLval(e) && !e->cXval)
                curCxxFn->retRvalRef = false;
              curCxxFn->retConst |= e->cConst;
            }
            fn->ret = curCxxFn->retRef ? types.ptr(dt) : dt;
            curCxxFn->retTy = dt;
            curCxxFn->retRank = e->cRank;
            curCxxFn->retPtrConst = e->cPtrConst;
            fn->ty = types.fn(fn->ret, fn->ty->params);
            curCxxFn->autoRet = false;
          }
          if (fn->ret->kind == Type::Void)
            out.push(effect(e));
          else if (cxx && curCxxFn && curCxxFn->retRef)
            s->e = cxxBindRef(e, curCxxFn->retTy, curCxxFn->retConst, out, l, curCxxFn->retRvalRef);
          else if (cxx && fn->ret->plain()->kind == Type::Struct &&
                   ((CStruct*)fn->ret->plain()->sd)->nonTrivial) {
            CStruct* cs = (CStruct*)fn->ret->plain()->sd;
            bool noCopyMove = (!cs->copyCtor || cs->copyCtor->isDeleted) && (!cs->moveCtor || cs->moveCtor->isDeleted);
            if (e->ty->plain() == cs->ty && noCopyMove && (!isLval(e) || e->cXval || e->k == EK::Block)) {
              Expr* sr = mk(EK::Call, types.ptr(cs->ty), l);
              sr->builtin = BI_SRET_ADDR;
              out.push(store(deref(sr, l), rv(e)));
              s->e = sr;
            } else {
              bool isLocalOrByValParam = e->k == EK::Name && e->var && !e->var->global;
              if (!isLocalOrByValParam && e->k == EK::Deref && e->a->k == EK::Name && e->a->var && e->a->var->param &&
                  curCxxFn) {
                for (const CxxParam& cp : curCxxFn->params)
                  if (cp.name == e->a->var->name && !cp.isRef) {
                    isLocalOrByValParam = true;
                    break;
                  }
              }
              if (e->ty->plain() == fn->ret->plain() && isLocalOrByValParam && !e->cConst &&
                  cs->moveCtor && !cs->moveCtor->isDeleted)
                e->cXval = true;
              Expr* sr = mk(EK::Call, types.ptr(cs->ty), l);
              sr->builtin = BI_SRET_ADDR;
              Vec<Expr*> rargs;
              rargs.push(e);
              cxxConstruct(cs, sr, rargs, l, out);
              s->e = sr;
            }
          } else if (cxx && fn->ret->plain()->kind == Type::Struct && e->ty->plain() == fn->ret->plain() &&
                     (((CStruct*)fn->ret->plain()->sd)->moveCtor || ((CStruct*)fn->ret->plain()->sd)->copyCtor)) {
            CStruct* cs = (CStruct*)fn->ret->plain()->sd;
            bool noCopyMove = (!cs->copyCtor || cs->copyCtor->isDeleted) && (!cs->moveCtor || cs->moveCtor->isDeleted);
            if (noCopyMove && (!isLval(e) || e->cXval || e->k == EK::Block)) {
              s->e = rv(e);
            } else {
              if (e->k == EK::Name && e->var && !e->var->global && !e->cConst && cs->moveCtor && !cs->moveCtor->isDeleted)
                e->cXval = true;
              Var* rtmp = newVar(strtab.internf("__ret_%u", statics++), cs->ty, l);
              rtmp->mem = true;
              out.push(let(rtmp, nullptr, l));
              Vec<Expr*> rargs;
              rargs.push(e);
              cxxConstruct(cs, addrOf(nameOf(rtmp, l), types.ptr(cs->ty)), rargs, l, out);
              s->e = nameOf(rtmp, l);
            }
          } else
            s->e = convert(e, fn->ret, "return");
        }
      } else if (fn->ret->kind != Type::Void) {
        s->e = zero(fn->ret, l);
      }
      expect(T_SEMI);
      out.push(s);
      return;
    }
    case K___asm__: {
      cAsmStmt(l, out);
      return;
    }
    default: break;
    }
    Expr* e = expr();
    out.push(valueDepth == depth && k(1) == T_RBRACE ? exprStmt(rv(e)) : effect(e));
    expect(T_SEMI);
  }
  void cAsmStmt(Loc l, Vec<Stmt*>& out) {
    at++;
    bool vol = false, isGoto = false;
    while (key() == K_volatile || key() == K_inline || key() == K_goto) {
      vol |= key() == K_volatile;
      isGoto |= key() == K_goto;
      at++;
    }
    if (isGoto)
      cError(l, "'asm goto' is not supported");
    expect(T_LPAREN);
    std::string_view tmpl = S(string()->sym);
    AsmStmt* a = A.make<AsmStmt>();
    Vec<AsmCode> code;
    Vec<AsmOp> outs, ins;
    Vec<AsmClob> clobs;

    bool isX86 = T.cc == CC_SYSV_X64 || T.cc == CC_MS_X64 || T.cc == CC_I386;
    bool isX64 = T.cc == CC_SYSV_X64 || T.cc == CC_MS_X64;
    bool isArm64 = T.cc == CC_AAPCS64;
    bool isRv64 = T.cc == CC_LP64D;

    auto mapRegName = [&](std::string_view r, Loc rl) -> u32 {
      if (r.size() && r[0] == '%')
        r.remove_prefix(1);
      std::string_view rn = r;
      if (isX86) {
        if (r == "a" || r == "al" || r == "ah" || r == "ax" || r == "eax" || r == "rax")
          rn = isX64 ? "rax" : "eax";
        else if (r == "b" || r == "bl" || r == "bh" || r == "bx" || r == "ebx" || r == "rbx")
          rn = isX64 ? "rbx" : "ebx";
        else if (r == "c" || r == "cl" || r == "ch" || r == "cx" || r == "ecx" || r == "rcx")
          rn = isX64 ? "rcx" : "ecx";
        else if (r == "d" || r == "dl" || r == "dh" || r == "dx" || r == "edx" || r == "rdx")
          rn = isX64 ? "rdx" : "edx";
        else if (r == "S" || r == "si" || r == "sil" || r == "esi" || r == "rsi")
          rn = isX64 ? "rsi" : "esi";
        else if (r == "D" || r == "di" || r == "dil" || r == "edi" || r == "rdi")
          rn = isX64 ? "rdi" : "edi";
        else if (r == "bp" || r == "ebp" || r == "rbp")
          rn = isX64 ? "rbp" : "ebp";
        else if (r == "sp" || r == "esp" || r == "rsp")
          rn = isX64 ? "rsp" : "esp";
        else if (isX64 && r.size() >= 3 && r[0] == 'r' && (r.back() == 'd' || r.back() == 'w' || r.back() == 'b'))
          rn = r.substr(0, r.size() - 1);
      }
      u32 p = T.regByName(rn);
      if (p == ~0u)
        cError(rl, "unsupported inline assembly register '%.*s'", (int)r.size(), r.data());
      return p;
    };

    struct ParsedOp {
      Sym symName = 0;
      std::string_view constr;
      Loc loc;
      Expr* e = nullptr;
      bool isOut = false;
      bool isRW = false;
      bool earlyClob = false;
      bool isImm = false;
      bool isMem = false;
      bool isXmm = false;
      bool isQ = false;
      bool hasTie = false;
      i64 immVal = 0;
      i32 tiedTo = -1;
      u32 phys = ~0u;
    };
    Vec<ParsedOp> ops;
    u32 nOuts = 0;

    auto parseOpList = [&](bool isOut) {
      if (k() == T_COLON || k() == T_RPAREN)
        return;
      do {
        ParsedOp op;
        op.loc = loc();
        op.isOut = isOut;
        if (accept(T_LBRACK)) {
          if (k() != T_IDENT)
            cError(loc(), "expected symbolic operand name");
          op.symName = toks[at++].s;
          expect(T_RBRACK);
        }
        op.constr = S(string()->sym);
        expect(T_LPAREN);
        op.e = assignment();
        expect(T_RPAREN);
        ops.push(op);
        if (isOut)
          nOuts++;
      } while (accept(T_COMMA));
    };

    RegSet clobMask;
    bool basic = true;  // without operands: no %-substitution in the template
    // C_DCOLON ('::') in asm(...) splits into two empty ':' sections (e.g. '::: "memory"')
    bool pendingColon = false;
    auto asmColon = [&]() -> bool {
      if (pendingColon) {
        pendingColon = false;
        return true;
      }
      if (accept(C_DCOLON)) {
        pendingColon = true;
        return true;
      }
      return accept(T_COLON);
    };
    if (asmColon()) {
      basic = false;
      if (!pendingColon)
        parseOpList(true);
      if (asmColon()) {
        if (!pendingColon)
          parseOpList(false);
        if (asmColon()) {
          if (k() != T_COLON && k() != C_DCOLON && k() != T_RPAREN) {
            do {
              Loc cl = loc();
              Sym nm = string()->sym;
              std::string_view cs = S(nm);
              if (cs == "memory") {
                a->clobMem = true;
                clobs.push(AsmClob{nm, cl, 0});
              } else if (cs == "cc") {
                a->clobCC = true;
                clobs.push(AsmClob{nm, cl, 0});
              } else {
                u32 phys = mapRegName(cs, cl);
                clobMask.set(phys);
                clobs.push(AsmClob{nm, cl, phys});
              }
            } while (accept(T_COMMA));
          }
        }
      }
    }
    expect(T_RPAREN);
    expect(T_SEMI);

    // Register pools for general-purpose and XMM allocation
    Vec<u32> gpPool, qPool, xmmPool;
    if (isX64) {
      for (const char* rn : {"rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11"})
        gpPool.push(T.regByName(rn));
      for (const char* rn : {"rax", "rcx", "rdx", "rbx"})
        qPool.push(T.regByName(rn));
      for (const char* rn : {"xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7"})
        xmmPool.push(T.regByName(rn));
    } else if (isX86) {
      for (const char* rn : {"eax", "ecx", "edx", "esi", "edi", "ebx"})
        gpPool.push(T.regByName(rn));
      for (const char* rn : {"eax", "ecx", "edx", "ebx"})
        qPool.push(T.regByName(rn));
      for (const char* rn : {"xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5"})
        xmmPool.push(T.regByName(rn));
    } else if (isArm64) {
      for (const char* rn : {"x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x9", "x10", "x11", "x12"})
        gpPool.push(T.regByName(rn));
    } else if (isRv64) {
      for (const char* rn : {"a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7", "t0", "t1", "t2", "t3"})
        gpPool.push(T.regByName(rn));
    } else {
      for (u32 r : T.ri.order[RC_INT])
        if (T.ri.callerSaved.has(r))
          gpPool.push(r);
    }

    auto orSet = [](RegSet x, const RegSet& y) -> RegSet {
      for (u32 i = 0; i < NPHYS / 64; i++)
        x.w[i] |= y.w[i];
      return x;
    };
    RegSet usedOut, usedIn, earlyClobMask;

    auto checkRegType = [&](Type* t, bool xmm, Loc rl) {
      Type* p = t->plain();
      if (xmm) {
        if (!p->isFloat())
          cError(rl, "floating-point operand required for inline assembly constraint");
      } else {
        if (!(p->isInt() || p->kind == Type::Bool || p->kind == Type::Ptr) || p->size() > types.ptrBytes)
          cError(rl, "scalar word-sized operand required for inline assembly constraint");
      }
    };

    // Pass 1: parse constraint letters & assign fixed registers
    for (u32 idx = 0; idx < ops.n; idx++) {
      ParsedOp& op = ops[idx];
      if (isBits(op.e))
        cError(op.loc, "bit-field in inline assembly operand");
      if (op.isOut)
        modifiable(op.e);
      std::string_view cs = op.constr;
      while (cs.size() && (cs[0] == '=' || cs[0] == '+' || cs[0] == '&' || cs[0] == '%')) {
        if (cs[0] == '+')
          op.isRW = true;
        else if (cs[0] == '&')
          op.earlyClob = true;
        cs.remove_prefix(1);
      }
      if (cs.empty())
        cError(op.loc, "empty inline assembly constraint");
      if (!op.isOut && cs[0] >= '0' && cs[0] <= '9') {
        u32 ti = 0;
        while (cs.size() && cs[0] >= '0' && cs[0] <= '9') {
          ti = ti * 10 + (u32)(cs[0] - '0');
          cs.remove_prefix(1);
        }
        if (ti >= nOuts)
          cError(op.loc, "tied operand %u out of range", ti);
        if (ops[ti].isMem || ops[ti].isImm)
          cError(op.loc, "cannot tie input operand to memory or immediate output %u", ti);
        if (ops[ti].hasTie || ops[ti].isRW)
          cError(op.loc, "duplicate tied operand for output %u", ti);
        ops[ti].hasTie = true;
        if (ops[ti].phys != ~0u) {
          if (usedIn.has(ops[ti].phys))
            cError(op.loc, "tied operand conflicts with fixed input register");
          usedIn.set(ops[ti].phys);
        }
        op.isXmm = ops[ti].isXmm;
        op.e = rv(op.e);
        checkRegType(op.e->ty, op.isXmm, op.loc);
        op.tiedTo = (i32)ti;
        continue;
      }
      bool hasReg = false, hasMem = false, hasImm = false, hasXmm = false, hasQ = false;
      u32 fixed = ~0u;
      for (char ch : cs) {
        if (isX86 && (ch == 'a' || ch == 'b' || ch == 'c' || ch == 'd' || ch == 'S' || ch == 'D')) {
          char buf[2] = {ch, 0};
          fixed = mapRegName(std::string_view(buf, 1), op.loc);
        } else if (ch == 'r' || ch == 'g' || ch == 'w') {
          hasReg = true;
        } else if (ch == 'q') {
          hasQ = true;
          hasReg = true;
        } else if (ch == 'x') {
          hasXmm = true;
        } else if (ch == 'm') {
          hasMem = true;
        } else if (ch == 'i' || ch == 'n' || ch == 'I' || ch == 'N') {
          hasImm = true;
        }
      }
      if (fixed != ~0u) {
        if (clobMask.has(fixed))
          cError(op.loc, "inline assembly operand conflicts with clobber");
        op.phys = fixed;
        if (op.isOut) {
          if (usedOut.has(fixed))
            cError(op.loc, "duplicate fixed output register in inline assembly");
          if (op.isRW && usedIn.has(fixed))
            cError(op.loc, "duplicate fixed input register in inline assembly");
          checkRegType(op.e->ty, false, op.loc);
          usedOut.set(fixed);
          if (op.isRW)
            usedIn.set(fixed);
          if (op.earlyClob)
            earlyClobMask.set(fixed);
        } else {
          if (usedIn.has(fixed))
            cError(op.loc, "duplicate fixed input register in inline assembly");
          if (earlyClobMask.has(fixed))
            cError(op.loc, "fixed input register conflicts with early-clobber output");
          op.e = rv(op.e);
          checkRegType(op.e->ty, false, op.loc);
          usedIn.set(fixed);
        }
      } else if (!op.isOut && hasImm && evalInt(op.e, op.immVal)) {
        op.isImm = true;
      } else if (hasMem && !hasReg && !hasXmm) {
        if (!op.isOut && !isLval(op.e))
          cError(op.loc, "memory operand in inline assembly must be an lvalue");
        op.isMem = true;
      } else if (hasXmm && !hasReg) {
        if (!op.isOut)
          op.e = rv(op.e);
        checkRegType(op.e->ty, true, op.loc);
        op.isXmm = true;
      } else if (hasQ) {
        if (!op.isOut)
          op.e = rv(op.e);
        checkRegType(op.e->ty, false, op.loc);
        op.isQ = true;
      } else if (hasReg) {
        if (!op.isOut)
          op.e = rv(op.e);
        checkRegType(op.e->ty, false, op.loc);
      } else {
        cError(op.loc, "unsupported inline assembly constraint '%.*s'", (int)op.constr.size(), op.constr.data());
      }
    }

    auto allocReg = [&](const Vec<u32>& pool, const RegSet& forbid, Loc rl) -> u32 {
      for (u32 r : pool)
        if (!forbid.has(r))
          return r;
      cError(rl, "no free register available for inline assembly operand");
      return 0;
    };

    // Pass 2: assign registers to non-fixed outputs
    for (u32 idx = 0; idx < nOuts; idx++) {
      ParsedOp& op = ops[idx];
      if (op.phys != ~0u)
        continue;
      RegSet forbid = orSet(clobMask, usedOut);
      if (op.earlyClob || op.isRW || op.isMem || op.hasTie)
        forbid = orSet(forbid, usedIn);
      const Vec<u32>& pool = op.isXmm ? xmmPool : (op.isQ && qPool.n ? qPool : gpPool);
      op.phys = allocReg(pool, forbid, op.loc);
      usedOut.set(op.phys);
      if (op.isRW || op.isMem || op.hasTie)
        usedIn.set(op.phys);
      if (op.earlyClob)
        earlyClobMask.set(op.phys);
    }

    // Pass 3a: assign tied inputs before free inputs so free inputs never collide with tied targets
    for (u32 idx = nOuts; idx < ops.n; idx++) {
      ParsedOp& op = ops[idx];
      if (op.tiedTo >= 0) {
        op.phys = ops[(u32)op.tiedTo].phys;
        usedIn.set(op.phys);
      }
    }

    // Pass 3b: assign registers to non-fixed, non-tied inputs
    for (u32 idx = nOuts; idx < ops.n; idx++) {
      ParsedOp& op = ops[idx];
      if (op.isImm || op.phys != ~0u)
        continue;
      RegSet forbid = orSet(orSet(clobMask, usedIn), earlyClobMask);
      const Vec<u32>& pool = op.isXmm ? xmmPool : (op.isQ && qPool.n ? qPool : gpPool);
      op.phys = allocReg(pool, forbid, op.loc);
      usedIn.set(op.phys);
    }

    // Build AsmOp lists for lowering
    for (u32 idx = 0; idx < ops.n; idx++) {
      ParsedOp& op = ops[idx];
      if (op.isImm)
        continue;
      Sym cs = strtab.intern(op.constr);
      if (op.isOut) {
        if (op.isMem) {
          a->clobMem = true;
          ins.push(AsmOp{cs, op.loc, addrOf(op.e, types.ptr(types.tu8)), op.phys});
        } else {
          if (op.isRW)
            op.e = once(op.e, out);
          outs.push(AsmOp{cs, op.loc, op.e, op.phys});
          if (op.isRW)
            ins.push(AsmOp{cs, op.loc, rv(op.e), op.phys});
        }
      } else {
        Expr* ie = op.isMem ? addrOf(op.e, types.ptr(types.tu8)) : op.e;
        ins.push(AsmOp{cs, op.loc, ie, op.phys});
      }
    }

    // Assemble the template: GNU syntax (x86 in AT&T order); a literal register
    // is %%name in extended asm, %name in basic asm
    auto trim = [](std::string_view s) -> std::string_view {
      while (s.size() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
        s.remove_prefix(1);
      while (s.size() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.remove_suffix(1);
      return s;
    };
    auto emitB = [&](u8 b) { code.push(AsmCode{nullptr, b, 1}); };
    auto emitN = [&](u64 v, u32 n) {
      for (u32 k = 0; k < n; k++)
        emitB((u8)(v >> (k * 8)));
    };
    auto emit32 = [&](u32 v) { emitN(v, 4); };
    auto bad = [&](const char* what, std::string_view s) {
      cError(l, "%s in inline assembly: '%.*s'", what, (int)s.size(), s.data());
    };
    // a number as GNU as reads it: 0x hex, 0b binary, a leading 0 octal, '-' negates
    auto number = [&](std::string_view s, i64& v) -> bool {
      bool neg = s.size() && s[0] == '-';
      if (neg)
        s.remove_prefix(1);
      u32 base = 10;
      if (s.size() > 2 && s[0] == '0' && (s[1] | 32) == 'x')
        base = 16, s.remove_prefix(2);
      else if (s.size() > 2 && s[0] == '0' && (s[1] | 32) == 'b')
        base = 2, s.remove_prefix(2);
      else if (s.size() > 1 && s[0] == '0')
        base = 8, s.remove_prefix(1);
      u64 u = 0;
      for (char ch : s) {
        u32 d = ch >= '0' && ch <= '9' ? (u32)(ch - '0') : (ch | 32) >= 'a' && (ch | 32) <= 'f' ? (u32)((ch | 32) - 'a' + 10)
                                                                                                : 99;
        if (d >= base || u > (~0ull - d) / base)
          return false;
        u = u * base + d;
      }
      v = (i64)(neg ? 0 - u : u);
      return s.size() > 0;
    };
    // an operand reference after '%': an optional modifier letter, then N or [name]
    auto opRef = [&](std::string_view s, char& mod) -> const ParsedOp& {
      std::string_view t = s;
      mod = 0;
      if (t.size() > 1 && (t[0] | 32) >= 'a' && (t[0] | 32) <= 'z' && (t[1] == '[' || (t[1] >= '0' && t[1] <= '9')))
        mod = t[0], t.remove_prefix(1);
      u32 oi = ~0u;
      if (t.size() > 2 && t[0] == '[' && t.back() == ']') {
        Sym nm = strtab.intern(t.substr(1, t.size() - 2));
        for (u32 j = 0; j < ops.n; j++)
          if (ops[j].symName == nm)
            oi = j;
      } else if (t.size() && t.size() < 4 && t.find_first_not_of("0123456789") == std::string_view::npos) {
        oi = 0;
        for (char ch : t)
          oi = oi * 10 + (u32)(ch - '0');
      }
      if (oi >= ops.n)
        bad("invalid operand reference", s);
      return ops[oi];
    };
    std::string_view pct = basic ? "%" : "%%";
    bool lock = false;  // x86: the line's instruction has the lock prefix

    // an x86 operand: a register (hardware number, bytes; high byte %ah..%bh or a
    // byte register that needs REX), an immediate, memory disp(base,index,scale)
    struct XOp {
      enum K : u8 { None,
                    Reg,
                    Mem,
                    Imm } k = None;
      u32 reg = 0, width = 0, scale = 1, aw = 0;
      bool hi8 = false, rex8 = false;
      i32 base = -1, index = -1;
      i64 imm = 0;  // Imm: the value, Mem: the displacement
    };
    auto x86Reg = [&](std::string_view n, XOp& r) -> bool {
      static const char* const r16[] = {"ax", "cx", "dx", "bx", "sp", "bp", "si", "di"};
      static const char* const r8[] = {"al", "cl", "dl", "bl", "ah", "ch", "dh", "bh", "spl", "bpl", "sil", "dil"};
      r.k = XOp::Reg;
      for (u32 i = 0; i < countof(r8); i++)
        if (n == r8[i]) {
          r.reg = i < 8 ? i : i - 4, r.width = 1, r.hi8 = i >= 4 && i < 8, r.rex8 = i >= 8;
          return isX64 || !r.rex8;
        }
      for (u32 i = 0; i < countof(r16); i++) {
        std::string_view s = r16[i];
        r.reg = i;
        if (n == s)
          return r.width = 2, true;
        if (n.size() == 3 && n.substr(1) == s && (n[0] == 'e' || (n[0] == 'r' && isX64)))
          return r.width = n[0] == 'e' ? 4 : 8, true;
      }
      if (!isX64 || n.size() < 2 || n[0] != 'r')
        return false;
      n.remove_prefix(1);
      r.width = n.back() == 'd' ? 4 : n.back() == 'w' ? 2
                                  : n.back() == 'b'   ? 1
                                                      : 8;
      if (r.width != 8)
        n.remove_suffix(1);
      r.rex8 = r.width == 1;
      i64 v;
      return n.size() && n[0] != '0' && number(n, v) && v >= 8 && v < 16 && (r.reg = (u32)v, true);
    };
    // a register: %%name, or an operand reference (also an immediate or memory operand)
    auto xRegOp = [&](std::string_view s, XOp& r) -> bool {
      if (s.substr(0, pct.size()) == pct) {
        if (!x86Reg(s.substr(pct.size()), r))
          bad("unknown register", s);
        return true;
      }
      if (basic || s.size() < 2 || s[0] != '%')
        return false;
      char mod;
      const ParsedOp& p = opRef(s.substr(1), mod);
      if (p.isImm) {
        r.k = XOp::Imm, r.imm = p.immVal;
        return true;
      }
      if (p.isXmm || p.phys >= (isX64 ? 16u : 8u))
        bad("not a general register operand", s);
      if (p.isMem) {
        r.k = XOp::Mem, r.base = (i32)p.phys, r.aw = isX64 ? 8 : 4;
        return true;
      }
      r.k = XOp::Reg, r.reg = p.phys;
      r.width = mod == 'b' || mod == 'h' ? 1 : mod == 'w' ? 2
                                           : mod == 'k'   ? 4
                                           : mod == 'q'   ? 8
                                                          : (u32)p.e->ty->size();
      r.hi8 = mod == 'h';
      if (r.hi8 && r.reg >= 4)
        bad("no high byte register for", s);
      r.hi8 ? r.reg += 4 : 0;
      r.rex8 = r.width == 1 && !r.hi8 && r.reg >= 4;
      if ((r.width != 1 && r.width != 2 && r.width != 4 && r.width != 8) || (r.width == 8 && !isX64) || (r.rex8 && !isX64))
        bad("no register of the operand's size for", s);
      return true;
    };
    auto xOp = [&](std::string_view t) -> XOp {
      XOp r;
      if (t.size() > 1 && t[0] == '$') {
        t.remove_prefix(1);
        if (number(t, r.imm) || (t[0] == '%' && xRegOp(t, r) && r.k == XOp::Imm))
          return r.k = XOp::Imm, r;
        bad("invalid immediate", t);
      }
      size_t lp = t.find('(');
      if (lp != std::string_view::npos && t.back() == ')') {
        std::string_view d = trim(t.substr(0, lp)), in = t.substr(lp + 1, t.size() - lp - 2);
        if (d.size() && !number(d, r.imm))
          bad("invalid displacement", t);
        Vec<std::string_view> part;
        for (size_t c; (c = in.find(',')) != std::string_view::npos; in.remove_prefix(c + 1))
          part.push(trim(in.substr(0, c)));
        part.push(trim(in));
        i64 sc = 1;
        if (part.n > 3 || (part.n == 3 && (!number(part[2], sc) || (sc != 1 && sc != 2 && sc != 4 && sc != 8))))
          bad("invalid memory operand", t);
        r.scale = (u32)sc;
        if (isX64 ? r.imm != (i32)r.imm : r.imm < INT32_MIN || r.imm > (i64)UINT32_MAX)
          bad("displacement out of range", t);
        for (u32 j = 0; j < part.n && j < 2; j++) {
          XOp g;
          if (part[j].empty() && j == 0 && part.n > 1)
            continue;
          if (!xRegOp(part[j], g) || g.k != XOp::Reg || g.hi8 || g.width < 4 || (r.aw && r.aw != g.width))
            bad("invalid address register", t);
          r.aw = g.width;
          (j ? r.index : r.base) = (i32)g.reg;
        }
        r.k = XOp::Mem;
        return r;
      }
      if (xRegOp(t, r))
        return r;
      if (number(t, r.imm) && (isX64 ? r.imm == (i32)r.imm : r.imm >= INT32_MIN && r.imm <= (i64)UINT32_MAX))
        return r.k = XOp::Mem, r;
      bad("unsupported operand", t);
      return r;
    };
    // [67] [66] [legacy prefix] [REX] opcode (plus m's register number when plus)
    // and the ModRM byte of m with the reg field from ro or ext, then the immediate
    auto xEnc = [&](u32 w, u8 legacy, u32 opc, const XOp* ro, u32 ext, const XOp& m, bool plus, i64 imm, u32 nimm) {
      u32 rr = ro ? ro->reg : ext, b = m.k == XOp::Reg ? m.reg : m.base < 0 ? 0
                                                                            : (u32)m.base,
          x = m.index < 0 ? 0 : (u32)m.index;
      u8 rex = (u8)((w == 8 ? 8 : 0) | (rr >> 3 & 1) << 2 | (x >> 3 & 1) << 1 | (b >> 3 & 1));
      bool force = (ro && ro->rex8) || (m.k == XOp::Reg && m.rex8), hi = (ro && ro->hi8) || (m.k == XOp::Reg && m.hi8);
      if ((rex || force) && hi)
        bad("a high byte register in an instruction with REX", tmpl);
      if (m.k == XOp::Mem && isX64 && m.aw == 4)
        emitB(0x67);
      if (w == 2)
        emitB(0x66);
      if (lock)
        emitB(0xF0);
      if (legacy)
        emitB(legacy);
      if (rex || force)
        emitB(0x40 | rex);
      for (u32 s = opc > 0xFFFF ? 16 : opc > 0xFF ? 8
                                                  : 0;
           ; s -= 8) {
        emitB((u8)((opc >> s) + (plus && !s ? b & 7 : 0)));
        if (!s)
          break;
      }
      if (m.k == XOp::Reg && !plus)
        emitB((u8)(0xC0 | (rr & 7) << 3 | (b & 7)));
      else if (m.k == XOp::Mem) {
        i64 d = isX64 ? m.imm : (i64)(i32)m.imm;
        u32 ss = m.scale == 1 ? 0 : m.scale == 2 ? 1
                                : m.scale == 4   ? 2
                                                 : 3;
        if (m.index >= 0 && x == 4)
          bad("an invalid index register", tmpl);
        if (m.base < 0 && m.index < 0 && !isX64) {
          emitB((u8)((rr & 7) << 3 | 5));
          emitN((u64)d, 4);
        } else if (m.base < 0) {
          emitB((u8)((rr & 7) << 3 | 4));
          emitB((u8)(ss << 6 | (m.index < 0 ? 4 : x & 7) << 3 | 5));
          emitN((u64)d, 4);
        } else {
          u32 mod = d == 0 && (b & 7) != 5 ? 0 : d >= -128 && d <= 127 ? 1
                                                                       : 2;
          bool sib = m.index >= 0 || (b & 7) == 4;
          emitB((u8)(mod << 6 | (rr & 7) << 3 | (sib ? 4 : b & 7)));
          if (sib)
            emitB((u8)(ss << 6 | (m.index < 0 ? 4 : x & 7) << 3 | (b & 7)));
          emitN((u64)d, mod == 1 ? 1 : mod == 2 ? 4
                                                : 0);
        }
      }
      emitN((u64)imm, nimm);
    };
    // an immediate of an operation of w bytes (8: sign-extended from 32 bits)
    auto fits = [](i64 v, u32 w) { return w == 8 ? v == (i32)v : w == 4 ? v >= INT32_MIN && v <= (i64)UINT32_MAX
                                                                        : v >= -(1ll << (w * 8 - 1)) && v < (1ll << w * 8); };
    auto sext = [](i64 v, u32 w) { return w == 8 ? v : (i64)((u64)v << (64 - 8 * w)) >> (64 - 8 * w); };

    // an AArch64 register x0..x30, xzr (w forms with w32) or a register operand
    auto aReg = [&](std::string_view s, bool& w32) -> u32 {
      char mod = 0;
      w32 = false;
      if (!basic && s.size() > 1 && s[0] == '%') {
        const ParsedOp& p = opRef(s.substr(1), mod);
        if (p.isImm || p.isMem || p.isXmm || (p.phys >= 31 && p.phys != T.regByName("xzr")))
          bad("not a general register operand", s);
        w32 = mod == 'w' || (mod != 'x' && p.e->ty->size() <= 4);
        return p.phys & 31;
      }
      i64 v;
      if (s == "xzr" || s == "wzr")
        return w32 = s[0] == 'w', 31;
      if (s.size() > 1 && (s[0] == 'x' || s[0] == 'w') && (s.size() == 2 || s[1] != '0') && number(s.substr(1), v) && v >= 0 && v < 31)
        return w32 = s[0] == 'w', (u32)v;
      bad("invalid register", s);
      return 0;
    };
    // an RV64 register x0..x31, its ABI name, or a register operand
    auto rReg = [&](std::string_view s) -> u32 {
      char mod;
      i64 v;
      if (!basic && s.size() > 1 && s[0] == '%') {
        const ParsedOp& p = opRef(s.substr(1), mod);
        if (p.isImm || p.isMem || p.phys >= 32)
          bad("not a general register operand", s);
        return p.phys;
      }
      if (s.size() > 1 && s[0] == 'x' && (s.size() == 2 || s[1] != '0') && number(s.substr(1), v) && v >= 0 && v < 32)
        return (u32)v;
      u32 r = s == "fp" ? 8 : T.regByName(s);
      if (r >= 32)
        bad("invalid register", s);
      return r;
    };

    u32 nInsts = 0;
    size_t pos = 0;
    while (pos < tmpl.size()) {
      size_t end = pos;
      while (end < tmpl.size() && tmpl[end] != '\n' && tmpl[end] != ';')
        end++;
      std::string_view line = tmpl.substr(pos, end - pos);
      pos = end < tmpl.size() ? end + 1 : end;
      // Strip line comments (//, and # on non-ARM64 where # is not an immediate prefix)
      if (auto c = line.find("//"); c != std::string_view::npos)
        line = line.substr(0, c);
      if (!isArm64)
        if (auto c = line.find('#'); c != std::string_view::npos)
          line = line.substr(0, c);
      line = trim(line);
      lock = isX86 && line.substr(0, 4) == "lock" && (line.size() == 4 || line[4] == ' ' || line[4] == '\t');
      if (lock)
        line = trim(line.substr(4));
      if (lock && line.empty())
        emitB(0xF0);
      if (line.empty())
        continue;
      nInsts++;

      size_t sp = 0;
      while (sp < line.size() && line[sp] != ' ' && line[sp] != '\t')
        sp++;
      std::string_view mn = line.substr(0, sp);
      std::string_view rest = trim(line.substr(sp));
      Vec<std::string_view> argStrs;
      for (size_t i = 0, depth = 0, from = 0; i <= rest.size() && rest.size(); i++)
        if (i == rest.size() || (rest[i] == ',' && !depth)) {
          argStrs.push(trim(rest.substr(from, i - from)));
          from = i + 1;
        } else if (rest[i] == '(')
          depth++;
        else if (rest[i] == ')' && depth)
          depth--;
      u32 na = argStrs.n;

      if (isX86) {
        // instructions without operands: the opcode bytes and the modes that have them
        static const struct {
          const char* mn;
          u32 opc;
          u8 n, mode;  // mode: 0 both, 1 only 64-bit, 2 only 32-bit
        } plain[] = {{"nop", 0x90, 1, 0}, {"pause", 0xF390, 2, 0}, {"mfence", 0x0FAEF0, 3, 0}, {"lfence", 0x0FAEE8, 3, 0}, {"sfence", 0x0FAEF8, 3, 0}, {"cpuid", 0x0FA2, 2, 0}, {"rdtsc", 0x0F31, 2, 0}, {"rdtscp", 0x0F01F9, 3, 0}, {"syscall", 0x0F05, 2, 0}, {"ud2", 0x0F0B, 2, 0}, {"ret", 0xC3, 1, 0}, {"retq", 0xC3, 1, 1}, {"retl", 0xC3, 1, 2}, {"hlt", 0xF4, 1, 0}, {"cli", 0xFA, 1, 0}, {"sti", 0xFB, 1, 0}, {"cld", 0xFC, 1, 0}, {"std", 0xFD, 1, 0}, {"clc", 0xF8, 1, 0}, {"stc", 0xF9, 1, 0}, {"cmc", 0xF5, 1, 0}, {"int3", 0xCC, 1, 0}, {"leave", 0xC9, 1, 0}, {"cltd", 0x99, 1, 0}, {"cwtl", 0x98, 1, 0}, {"cltq", 0x4898, 2, 1}, {"cqto", 0x4899, 2, 1}};
        bool done = false;
        for (const auto& p : plain)
          if (mn == p.mn && !na && !lock && p.mode != (isX64 ? 2 : 1)) {
            for (u32 s = p.n * 8; s; s -= 8)
              emitB((u8)(p.opc >> (s - 8)));
            done = true;
          }
        if (done)
          continue;
        // the operations with operands; ALU 0-7 and shifts 8-15 by their ModRM extension
        enum { ADD,
               OR,
               ADC,
               SBB,
               AND,
               SUB,
               XOR,
               CMP,
               ROL,
               ROR,
               RCL,
               RCR,
               SHL,
               SHR,
               SAL,
               SAR,
               TEST,
               NOT,
               NEG,
               MUL,
               IMUL,
               DIV,
               IDIV,
               INC,
               DEC,
               MOV,
               XCHG,
               LEA,
               BSF,
               BSR,
               POPCNT,
               LZCNT,
               TZCNT,
               BSWAP,
               PUSH,
               POP,
               XADD,
               CMPXCHG,
               NOPS };
        static const char* const names[] = {"add", "or", "adc", "sbb", "and", "sub", "xor", "cmp", "rol", "ror", "rcl", "rcr", "shl", "shr", "sal", "sar", "test", "not", "neg", "mul", "imul", "div", "idiv", "inc", "dec", "mov", "xchg", "lea", "bsf", "bsr", "popcnt", "lzcnt", "tzcnt", "bswap", "push", "pop", "xadd", "cmpxchg"};
        static_assert(countof(names) == NOPS, "names of x86 operations");
        auto find = [&](std::string_view s) -> u32 {
          for (u32 i = 0; i < NOPS; i++)
            if (s == names[i])
              return i;
          return NOPS;
        };
        u32 op = find(mn), w = 0;
        if (op == NOPS && mn.size() > 1) {
          char c = mn.back();
          w = c == 'b' ? 1 : c == 'w'        ? 2
                         : c == 'l'          ? 4
                         : c == 'q' && isX64 ? 8
                                             : 0;
          op = w ? find(mn.substr(0, mn.size() - 1)) : (u32)NOPS;
        }
        if (op == NOPS || na > 3)
          bad("unsupported instruction", line);
        Vec<XOp> a;
        for (std::string_view s : argStrs)
          a.push(xOp(s));
        bool shift = op >= ROL && op <= SAR;
        // the operation's size from its suffix and register operands (not a shift count)
        for (u32 j = shift && na == 2 ? 1 : op == LEA ? 1
                                                      : 0;
             j < na; j++)
          if (a[j].k == XOp::Reg && !(op == IMUL && na == 3 && j == 0)) {
            if (w && w != a[j].width)
              bad("operand size mismatch", line);
            w = a[j].width;
          }
        if (!w)
          w = (op == PUSH || op == POP) && isX64 ? 8 : 4;
        bool memDst = na && a[na - 1].k == XOp::Mem, lockable = (op < CMP || (op >= NOT && op <= NEG) || op == INC || op == DEC || op == XCHG || op == XADD || op == CMPXCHG);
        if (lock && (!lockable || !(memDst || (op == XCHG && na == 2 && a[0].k == XOp::Mem))))
          bad("lock on an instruction that cannot be locked", line);
        bool b8 = w == 1;
        if ((b8 && ((op >= LEA && op <= POP) || (op == IMUL && na > 1))) || (op == BSWAP && w == 2) || ((op == PUSH || op == POP) && w == (isX64 ? 4u : 8u)))
          bad("invalid operand size", line);
        u32 pw = (op == PUSH || op == POP) && w == 8 ? 4 : w;  // push and pop are 64-bit without REX.W
        auto isAcc = [](const XOp& o) { return o.k == XOp::Reg && o.reg == 0 && !o.hi8; };
        auto immOk = [&](const XOp& o, u32 bytes) {
          if (!fits(o.imm, bytes))
            bad("immediate out of range", line);
          return sext(o.imm, bytes);
        };
        u32 nimm = b8 ? 1 : w == 2 ? 2
                                   : 4;
        XOp none;
        const XOp *s0 = na ? &a[0] : &none, *s1 = na > 1 ? &a[1] : &none;
        bool rmDst = s1->k == XOp::Reg || s1->k == XOp::Mem;
        if (op <= CMP && na == 2 && s0->k == XOp::Imm && rmDst) {
          i64 v = immOk(*s0, w);
          if (!b8 && v >= -128 && v <= 127)
            xEnc(w, 0, 0x83, nullptr, op, *s1, false, v, 1);
          else if (isAcc(*s1))
            xEnc(w, 0, op * 8 + (b8 ? 4 : 5), nullptr, 0, none, false, v, nimm);
          else
            xEnc(w, 0, b8 ? 0x80 : 0x81, nullptr, op, *s1, false, v, nimm);
        } else if ((op <= CMP || op == MOV || op == TEST || op == XCHG) && na == 2 && s0->k == XOp::Reg && rmDst && !(op == XCHG && s1->k == XOp::Reg && !b8 && (isAcc(*s0) || isAcc(*s1)))) {
          u32 opc = op == MOV ? 0x88 : op == TEST ? 0x84
                                   : op == XCHG   ? 0x86
                                                  : op * 8;
          if (op == MOV && !isX64 && isAcc(*s0) && s1->k == XOp::Mem && s1->base < 0 && s1->index < 0)
            xEnc(w, 0, b8 ? 0xA2 : 0xA3, nullptr, 0, none, false, s1->imm, 4);
          else
            xEnc(w, 0, opc + !b8, s0, 0, *s1, false, 0, 0);
        } else if ((op <= CMP || op == MOV || op == TEST || op == XCHG) && na == 2 && s0->k == XOp::Mem && s1->k == XOp::Reg) {
          u32 opc = op == MOV ? 0x8A : op == TEST ? 0x84
                                   : op == XCHG   ? 0x86
                                                  : op * 8 + 2;
          if (op == MOV && !isX64 && isAcc(*s1) && s0->base < 0 && s0->index < 0)
            xEnc(w, 0, b8 ? 0xA0 : 0xA1, nullptr, 0, none, false, s0->imm, 4);
          else
            xEnc(w, 0, opc + !b8, s1, 0, *s0, false, 0, 0);
        } else if (op == XCHG && na == 2 && s0->k == XOp::Reg && s1->k == XOp::Reg) {
          const XOp& o = isAcc(*s0) ? *s1 : *s0;  // the short form with the accumulator
          if (isAcc(o) && w == 4 && isX64)
            xEnc(w, 0, 0x87, &o, 0, o, false, 0, 0);
          else
            xEnc(isAcc(o) && w == 8 ? 4 : w, 0, 0x90, nullptr, 0, o, true, 0, 0);
        } else if (op == MOV && na == 2 && s0->k == XOp::Imm && s1->k == XOp::Reg) {
          if (w == 8 && fits(s0->imm, 8))
            xEnc(w, 0, 0xC7, nullptr, 0, *s1, false, s0->imm, 4);
          else
            xEnc(w, 0, b8 ? 0xB0 : 0xB8, nullptr, 0, *s1, true, w == 8 ? s0->imm : immOk(*s0, w), w == 8 ? 8 : nimm);
        } else if (op == MOV && na == 2 && s0->k == XOp::Imm && s1->k == XOp::Mem) {
          xEnc(w, 0, b8 ? 0xC6 : 0xC7, nullptr, 0, *s1, false, immOk(*s0, w), nimm);
        } else if (op == TEST && na == 2 && s0->k == XOp::Imm && rmDst) {
          i64 v = immOk(*s0, w);
          if (isAcc(*s1))
            xEnc(w, 0, b8 ? 0xA8 : 0xA9, nullptr, 0, none, false, v, nimm);
          else
            xEnc(w, 0, b8 ? 0xF6 : 0xF7, nullptr, 0, *s1, false, v, nimm);
        } else if (shift && (na == 1 || na == 2) && (na == 1 ? s0 : s1)->k >= XOp::Reg && (na == 1 ? s0 : s1)->k <= XOp::Mem) {
          const XOp& d = na == 1 ? *s0 : *s1;
          u32 ext = op == SAL ? 4 : op - ROL;
          if (na == 1 || (s0->k == XOp::Imm && immOk(*s0, 1) == 1))
            xEnc(w, 0, b8 ? 0xD0 : 0xD1, nullptr, ext, d, false, 0, 0);
          else if (s0->k == XOp::Imm)
            xEnc(w, 0, b8 ? 0xC0 : 0xC1, nullptr, ext, d, false, s0->imm, 1);
          else if (s0->k == XOp::Reg && s0->reg == 1 && s0->width == 1 && !s0->hi8)
            xEnc(w, 0, b8 ? 0xD2 : 0xD3, nullptr, ext, d, false, 0, 0);
          else
            bad("invalid shift count", line);
        } else if (op >= NOT && op <= IDIV && na == 1 && (s0->k == XOp::Reg || s0->k == XOp::Mem)) {
          xEnc(w, 0, b8 ? 0xF6 : 0xF7, nullptr, op - TEST + 1, *s0, false, 0, 0);
        } else if (op == IMUL && na >= 2 && a[na - 1].k == XOp::Reg && (a[na - 2].k == XOp::Reg || a[na - 2].k == XOp::Mem) && (na == 2 || a[0].k == XOp::Imm)) {
          i64 v = na == 3 ? immOk(a[0], w) : 0;
          if (na == 2)
            xEnc(w, 0, 0x0FAF, &a[1], 0, a[0], false, 0, 0);
          else if (v >= -128 && v <= 127)
            xEnc(w, 0, 0x6B, &a[2], 0, a[1], false, v, 1);
          else
            xEnc(w, 0, 0x69, &a[2], 0, a[1], false, v, nimm);
        } else if ((op == INC || op == DEC) && na == 1 && (s0->k == XOp::Reg || s0->k == XOp::Mem)) {
          if (!isX64 && !b8 && s0->k == XOp::Reg)
            xEnc(w, 0, op == INC ? 0x40 : 0x48, nullptr, 0, *s0, true, 0, 0);
          else
            xEnc(w, 0, b8 ? 0xFE : 0xFF, nullptr, op - INC, *s0, false, 0, 0);
        } else if (op == LEA && na == 2 && s0->k == XOp::Mem && s1->k == XOp::Reg) {
          xEnc(w, 0, 0x8D, s1, 0, *s0, false, 0, 0);
        } else if (op >= BSF && op <= TZCNT && na == 2 && (s0->k == XOp::Reg || s0->k == XOp::Mem) && s1->k == XOp::Reg) {
          static const u32 opc[] = {0x0FBC, 0x0FBD, 0x0FB8, 0x0FBD, 0x0FBC};
          xEnc(w, op >= POPCNT ? 0xF3 : 0, opc[op - BSF], s1, 0, *s0, false, 0, 0);
        } else if (op == BSWAP && na == 1 && s0->k == XOp::Reg) {
          xEnc(w, 0, 0x0FC8, nullptr, 0, *s0, true, 0, 0);
        } else if ((op == PUSH || op == POP) && na == 1 && s0->k == XOp::Reg) {
          xEnc(pw, 0, op == PUSH ? 0x50 : 0x58, nullptr, 0, *s0, true, 0, 0);
        } else if ((op == PUSH || op == POP) && na == 1 && s0->k == XOp::Mem) {
          xEnc(pw, 0, op == PUSH ? 0xFF : 0x8F, nullptr, op == PUSH ? 6 : 0, *s0, false, 0, 0);
        } else if (op == PUSH && na == 1 && s0->k == XOp::Imm) {
          i64 v = immOk(*s0, w);
          if (v >= -128 && v <= 127)
            xEnc(pw, 0, 0x6A, nullptr, 0, none, false, v, 1);
          else
            xEnc(pw, 0, 0x68, nullptr, 0, none, false, v, w == 2 ? 2 : 4);
        } else if ((op == XADD || op == CMPXCHG) && na == 2 && s0->k == XOp::Reg && rmDst) {
          xEnc(w, 0, (op == XADD ? 0x0FC0 : 0x0FB0) + !b8, s0, 0, *s1, false, 0, 0);
        } else
          bad("unsupported operands", line);
        continue;
      }
      if (isArm64) {
        static const struct {
          const char* mn;
          u32 enc;
        } plain[] = {{"nop", 0xD503201F}, {"yield", 0xD503203F}, {"wfe", 0xD503205F}, {"wfi", 0xD503207F}, {"sev", 0xD503209F}, {"sevl", 0xD50320BF}};
        bool done = false;
        for (const auto& p : plain)
          if (mn == p.mn && !na)
            emit32(p.enc), done = true;
        if (done)
          continue;
        // a barrier's option: a name or #0..#15 (isb and clrex: only sy or a number)
        auto option = [&](std::string_view s, bool names) -> u32 {
          static const char* const opt[] = {"", "oshld", "oshst", "osh", "", "nshld", "nshst", "nsh", "", "ishld", "ishst", "ish", "", "ld", "st", "sy"};
          i64 v;
          for (u32 i = 0; i < countof(opt); i++)
            if (s == opt[i] && *opt[i] && (names || i == 15))
              return i;
          if (s.size() > 1 && s[0] == '#' && number(s.substr(1), v) && v >= 0 && v < 16)
            return (u32)v;
          bad("invalid barrier option", s);
          return 0;
        };
        if ((mn == "dmb" || mn == "dsb") && na == 1) {
          emit32((mn == "dmb" ? 0xD50330BFu : 0xD503309Fu) | option(argStrs[0], true) << 8);
          continue;
        }
        if ((mn == "isb" || mn == "clrex") && na <= 1) {
          emit32((mn == "isb" ? 0xD50330DFu : 0xD503305Fu) | (na ? option(argStrs[0], false) : 15) << 8);
          continue;
        }
        if ((mn == "mrs" || mn == "msr") && na == 2) {
          // system registers: op0, op1, CRn, CRm, op2
          static const struct {
            const char* name;
            u8 op0, op1, crn, crm, op2;
          } sys[] = {{"nzcv", 3, 3, 4, 2, 0}, {"daif", 3, 3, 4, 2, 1}, {"fpcr", 3, 3, 4, 4, 0}, {"fpsr", 3, 3, 4, 4, 1}, {"tpidr_el0", 3, 3, 13, 0, 2}, {"tpidrro_el0", 3, 3, 13, 0, 3}, {"cntfrq_el0", 3, 3, 14, 0, 0}, {"cntpct_el0", 3, 3, 14, 0, 1}, {"cntvct_el0", 3, 3, 14, 0, 2}, {"ctr_el0", 3, 3, 0, 0, 1}, {"dczid_el0", 3, 3, 0, 0, 7}, {"midr_el1", 3, 0, 0, 0, 0}, {"mpidr_el1", 3, 0, 0, 0, 5}};
          bool rd = mn == "mrs", w32;
          std::string_view name = argStrs[rd ? 1 : 0];
          u32 rt = aReg(argStrs[rd ? 0 : 1], w32), f = ~0u;
          for (const auto& s : sys)
            if (name == s.name)
              f = (u32)s.op0 << 19 | (u32)s.op1 << 16 | (u32)s.crn << 12 | (u32)s.crm << 8 | (u32)s.op2 << 5;
          if (f == ~0u || w32)
            bad("unsupported system register or register", line);
          emit32((rd ? 0xD5200000u : 0xD5000000u) | f | rt);
          continue;
        }
        bad("unsupported instruction", line);
      }
      if (isRv64) {
        static const struct {
          const char* mn;
          u32 enc;
        } plain[] = {{"nop", 0x00000013}, {"fence.i", 0x0000100F}, {"fence.tso", 0x8330000F}, {"ecall", 0x00000073}, {"ebreak", 0x00100073}};
        bool done = false;
        for (const auto& p : plain)
          if (mn == p.mn && !na)
            emit32(p.enc), done = true;
        if (done)
          continue;
        // fence's sets: letters of i, o, r, w in that order
        auto set = [&](std::string_view s) -> u32 {
          u32 v = 0, at = 0;
          for (char ch : s) {
            size_t i = std::string_view("iorw").find(ch, at);
            if (i == std::string_view::npos)
              bad("invalid fence set", s);
            v |= 8u >> i, at = (u32)i + 1;
          }
          if (!v)
            bad("invalid fence set", s);
          return v;
        };
        if (mn == "fence" && (na == 0 || na == 2)) {
          emit32((na ? set(argStrs[0]) << 24 | set(argStrs[1]) << 20 : 0x0FF00000u) | 0x0F);
          continue;
        }
        auto csr = [&](std::string_view s) -> u32 {
          static const struct {
            const char* name;
            u32 n;
          } names[] = {{"fflags", 1}, {"frm", 2}, {"fcsr", 3}, {"cycle", 0xC00}, {"time", 0xC01}, {"instret", 0xC02}};
          i64 v;
          for (const auto& c : names)
            if (s == c.name)
              return c.n;
          if (!number(s, v) || v < 0 || v > 0xFFF)
            bad("unsupported CSR", s);
          return (u32)v;
        };
        std::string_view rdc = mn == "rdcycle" ? "cycle" : mn == "rdtime"  ? "time"
                                                       : mn == "rdinstret" ? "instret"
                                                                           : "";
        if (rdc.size() && na == 1) {
          emit32(csr(rdc) << 20 | 2u << 12 | rReg(argStrs[0]) << 7 | 0x73);
          continue;
        }
        if (mn == "csrr" && na == 2) {
          emit32(csr(argStrs[1]) << 20 | 2u << 12 | rReg(argStrs[0]) << 7 | 0x73);
          continue;
        }
        if ((mn == "csrw" || mn == "csrs" || mn == "csrc") && na == 2) {
          emit32(csr(argStrs[0]) << 20 | rReg(argStrs[1]) << 15 | (mn == "csrw" ? 1u : mn == "csrs" ? 2u
                                                                                                    : 3u)
                                                                      << 12 |
                 0x73);
          continue;
        }
      }
      bad("unsupported instruction", line);
    }

    a->vol = vol || !nInsts || outs.n == 0;
    a->code = A.slice(code);
    a->outs = A.slice(outs);
    a->ins = A.slice(ins);
    a->clobs = A.slice(clobs);
    Stmt* s = mkS(SK::Asm, l);
    s->asm_ = a;
    out.push(s);
  }
  // control does not go on after s
  static bool ends(Stmt* s) {
    switch (s->k) {
    case SK::Break:
    case SK::Continue:
    case SK::Return:
    case SK::Goto: return true;
    case SK::Block: return s->body.n && ends(s->body[s->body.n - 1]);
    case SK::If: return s->else_ && ends(s->then_) && ends(s->else_);
    default: return false;
    }
  }
  void switchStmt(Vec<Stmt*>& out) {
    Loc l = loc();
    at++;
    expect(T_LPAREN);
    u32 initMark = 0;
    bool hasInit = cxx && cxxHasTopSemiInParen();
    Vec<Stmt*> initStmts;
    if (hasInit) {
      initMark = enter();
      if (isType())
        declaration(&initStmts);
      else if (!accept(T_SEMI)) {
        initStmts.push(effect(expr()));
        expect(T_SEMI);
      }
    }
    Expr* e = promote(expr());
    expect(T_RPAREN);
    if (!e->ty->isInt())
      cError(l, "a switch on %s", tn(e->ty));
    Sw sw;
    sw.ty = e->ty->plain();
    ctl.push(&sw);
    Stmt* body = one();
    ctl.pop();
    auto checkCases = [&](auto tag) {
      using V = decltype(tag);
      Vec<Pair<V, V>> seen;
      for (auto& i : sw.items)
        if (i.lo) {
          seen.push(makePair((V)i.lo->ival, (V)(i.hi ? i.hi : i.lo)->ival));
          if (seen.back().second < seen.back().first)
            cError(i.lo->loc, "an empty range");
        }
      msort(seen, [](const Pair<V, V>& a, const Pair<V, V>& b) { return a.first < b.first; });
      for (u32 i = 1; i < seen.n; i++)
        if (seen[i].first <= seen[i - 1].second) {
          if constexpr (std::is_signed_v<V>)
            cError(l, "the case %lld is there twice", (long long)seen[i].first);
          else
            cError(l, "the case %llu is there twice", (unsigned long long)seen[i].first);
        }
    };
    if (sw.ty->sign)
      checkCases(i64(0));
    else
      checkCases(u64(0));
    Stmt* s = mkS(SK::Switch, l);
    s->e = e;
    Vec<Case> cases;
    auto label = [&](const typename Sw::Item& i) {
      if (!i.hi)
        return i.lo;
      return mkBin(T_DOTDOT, i.lo, i.hi, sw.ty, i.lo->loc);
    };
    if (plainCases(sw, body)) {
      // groups of labels, each with its statements
      Slice<Stmt*> b = body->body;
      for (u32 i = 0, at_ = 0; i < b.n;) {
        Case c;
        c.loc = b[i]->loc;
        Vec<Expr*> ls;
        bool def = false;
        for (; i < b.n && b[i]->k == SK::Label; i++, at_++)
          if (sw.items[at_].lo)
            ls.push(label(sw.items[at_]));
          else
            def = true;
        if (!def)
          c.labels = A.slice(ls);
        Vec<Stmt*> ss;
        for (; i < b.n && b[i]->k != SK::Label; i++)
          ss.push(b[i]);
        c.body = mkS(SK::Block, c.loc);
        c.body->body = A.slice(ss);
        cases.push(c);
      }
      s->cases = A.slice(cases);
      if (hasInit) {
        leave(initMark);
        initStmts.push(s);
        Stmt* ib = mkS(SK::Block, l);
        ib->body = A.slice(initStmts);
        out.push(ib);
      } else {
        out.push(s);
      }
      return;
    }
    // any other form: jumps into the body
    jumps = true;
    Stmt* end = mkS(SK::Label, l);
    bool def = false;
    auto to = [&](Stmt* target, Expr* x) {
      Case c;
      c.loc = l;
      if (x) {
        Vec<Expr*> ls;
        ls.push(x);
        c.labels = A.slice(ls);
      }
      c.body = jump(target, l);
      cases.push(c);
    };
    for (auto& i : sw.items) {
      to(i.label, i.lo ? label(i) : nullptr);
      def |= !i.lo;
    }
    if (!def)
      to(end, nullptr);
    s->cases = A.slice(cases);
    for (Stmt* b : sw.breaks) {
      b->k = SK::Goto;
      b->then_ = end;
    }
    if (hasInit) {
      leave(initMark);
      initStmts.push(s);
      initStmts.push(body);
      initStmts.push(end);
      Stmt* ib = mkS(SK::Block, l);
      ib->body = A.slice(initStmts);
      out.push(ib);
    } else {
      out.push(s);
      out.push(body);
      out.push(end);
    }
  }
  // the cases are at the top of the body, without declarations there, and
  // none falls through to the next
  static bool plainCases(const Sw& sw, Stmt* body) {
    if (body->k != SK::Block || !body->body.n)
      return false;
    Slice<Stmt*> b = body->body;
    u32 n = 0;
    for (u32 i = 0; i < b.n; i++) {
      if (b[i]->k == SK::Let || (!i && b[i]->k != SK::Label))
        return false;
      if (b[i]->k != SK::Label)
        continue;
      if (n >= sw.items.n || sw.items[n++].label != b[i])
        return false;
      if (i && b[i - 1]->k != SK::Label && !ends(b[i - 1]))
        return false;
    }
    return n == sw.items.n;
  }

  // --- C++ Tier 1 Engine ---
  static const char* mangleOpCode(std::string_view op, bool unary) {
    if (op == "operator+")
      return unary ? "ps" : "pl";
    if (op == "operator-")
      return unary ? "ng" : "mi";
    if (op == "operator*")
      return unary ? "de" : "ml";
    if (op == "operator/")
      return "dv";
    if (op == "operator%")
      return "rm";
    if (op == "operator==")
      return "eq";
    if (op == "operator!=")
      return "ne";
    if (op == "operator<")
      return "lt";
    if (op == "operator<=")
      return "le";
    if (op == "operator>")
      return "gt";
    if (op == "operator>=")
      return "ge";
    if (op == "operator<=>")
      return "ss";
    if (op == "operator[]")
      return "ix";
    if (op == "operator()")
      return "cl";
    if (op == "operator=")
      return "aS";
    if (op == "operator+=")
      return "pL";
    if (op == "operator-=")
      return "mI";
    if (op == "operator*=")
      return "mL";
    if (op == "operator/=")
      return "dV";
    if (op == "operator%=")
      return "rM";
    if (op == "operator&=")
      return "aN";
    if (op == "operator|=")
      return "oR";
    if (op == "operator^=")
      return "eO";
    if (op == "operator<<=")
      return "lS";
    if (op == "operator>>=")
      return "rS";
    if (op == "operator&&")
      return "aa";
    if (op == "operator||")
      return "oo";
    if (op == "operator,")
      return "cm";
    if (op == "operator++")
      return "pp";
    if (op == "operator--")
      return "mm";
    if (op == "operator!")
      return "nt";
    if (op == "operator~")
      return "co";
    if (op == "operator->")
      return "pt";
    if (op == "operator<<")
      return "ls";
    if (op == "operator>>")
      return "rs";
    if (op == "operator&")
      return unary ? "ad" : "an";
    if (op == "operator|")
      return "or";
    if (op == "operator^")
      return "eo";
    if (op == "operator new")
      return "nw";
    if (op == "operator new[]")
      return "na";
    if (op == "operator delete")
      return "dl";
    if (op == "operator delete[]")
      return "da";
    return nullptr;
  }
  static void mangleNamePart(StrBuf& b, std::string_view s) {
    b.putU64(s.size()).put(s);
  }
  struct MangleSubs {
    Vec<Sym> entries;
    i32 find(Sym s) const {
      for (u32 i = 0; i < entries.n; i++)
        if (entries[i] == s)
          return (i32)i;
      return -1;
    }
    void add(Sym s) {
      if (find(s) < 0)
        entries.push(s);
    }
    static void emitRef(StrBuf& b, u32 idx) {
      b.put('S');
      if (idx > 0) {
        u32 n = idx - 1;
        char buf[16];
        u32 len = 0;
        do {
          u32 d = n % 36;
          buf[len++] = (char)(d < 10 ? '0' + d : 'A' + (d - 10));
          n /= 36;
        } while (n);
        for (u32 i = len; i > 0; i--)
          b.put(buf[i - 1]);
      }
      b.put('_');
    }
  };
  bool mangleIsDirectStd(CxxScope* sc) const {
    return sc && sc != globalNs && (!sc->parent || sc->parent == globalNs) && !sc->isClass &&
           std::string_view(S(sc->name)) == "std";
  }
  const char* mangleStdClassAbbr(CStruct* cs) const {
    if (!cs || !cs->scope || !mangleIsDirectStd(cs->scope->parent))
      return nullptr;
    std::string_view nm = S(cs->name);
    if ((nm == "basic_ostream" || nm == "basic_istream" || nm == "basic_iostream") &&
        cs->tmplArgs.n == 2 && cs->tmplArgs[0].isType && cs->tmplArgs[0].rank == 3 &&
        cs->tmplArgs[1].isType && cs->tmplArgs[1].ty->plain()->kind == Type::Struct) {
      CStruct* tr = (CStruct*)cs->tmplArgs[1].ty->plain()->sd;
      if (std::string_view(S(tr->name)) == "char_traits" && tr->scope &&
          mangleIsDirectStd(tr->scope->parent) && tr->tmplArgs.n == 1 &&
          tr->tmplArgs[0].isType && tr->tmplArgs[0].rank == 3) {
        if (nm == "basic_ostream")
          return "So";
        if (nm == "basic_istream")
          return "Si";
        return "Sd";
      }
    }
    return nullptr;
  }
  bool mangleIsStdAllocator(CStruct* cs) const {
    return cs && cs->scope && mangleIsDirectStd(cs->scope->parent) &&
           std::string_view(S(cs->name)) == "allocator";
  }
  void mangleTmplArgsTo(StrBuf& b, const Vec<CxxTmplArg>& args, MangleSubs* subs) const {
    b.put('I');
    for (const CxxTmplArg& a : args) {
      if (a.isPack) {
        b.put('J');
        if (a.packElems)
          for (const CxxTmplArg& e : *a.packElems)
            mangleTmplArgOne(b, e, subs);
        b.put('E');
      } else {
        mangleTmplArgOne(b, a, subs);
      }
    }
    b.put('E');
  }
  void mangleScopeChain(StrBuf& b, CxxScope* sc, MangleSubs* subs = nullptr, bool isLast = false) const {
    if (!sc || sc == globalNs)
      return;
    if (mangleIsDirectStd(sc)) {
      b.put("St");
      return;
    }
    if (sc->isClass && sc->cls) {
      if (const char* abbr = mangleStdClassAbbr(sc->cls)) {
        b.put(abbr);
        return;
      }
    }
    // Check substitution for non-final prefix (and full class when referenced as type)
    if (subs && !isLast) {
      StrBuf key;
      mangleScopeChain(key, sc, nullptr, false);
      Sym ks = key.intern();
      i32 idx = subs->find(ks);
      if (idx >= 0) {
        MangleSubs::emitRef(b, (u32)idx);
        return;
      }
      if (sc->isClass && sc->cls && mangleIsStdAllocator(sc->cls)) {
        b.put("Sa");
        if (sc->cls->tmplArgs.n) {
          mangleTmplArgsTo(b, sc->cls->tmplArgs, subs);
          subs->add(ks);
        }
        return;
      }
      mangleScopeChain(b, sc->parent, subs, false);
      mangleNamePart(b, S(sc->name));
      if (sc->isClass && sc->cls && sc->cls->tmplArgs.n) {
        StrBuf preKey;
        mangleScopeChain(preKey, sc->parent, nullptr, false);
        mangleNamePart(preKey, S(sc->name));
        subs->add(preKey.intern());
        mangleTmplArgsTo(b, sc->cls->tmplArgs, subs);
      } else if (sc->isClass && sc->cls && sc->cls->tmplArgsMangled) {
        b.put(S(sc->cls->tmplArgsMangled));
      }
      if (sc->isClass && sc->cls && sc->cls->localId)
        b.put("_L").putU64(sc->cls->localId);
      subs->add(ks);
      return;
    }
    if (sc->isClass && sc->cls && mangleIsStdAllocator(sc->cls)) {
      b.put("Sa");
      if (sc->cls->tmplArgs.n)
        mangleTmplArgsTo(b, sc->cls->tmplArgs, subs);
      return;
    }
    if (subs && sc->isClass && sc->cls && sc->cls->tmplArgs.n) {
      StrBuf preKey;
      mangleScopeChain(preKey, sc->parent, nullptr, false);
      mangleNamePart(preKey, S(sc->name));
      Sym pks = preKey.intern();
      i32 pidx = subs->find(pks);
      if (pidx >= 0) {
        MangleSubs::emitRef(b, (u32)pidx);
        mangleTmplArgsTo(b, sc->cls->tmplArgs, subs);
        return;
      }
      mangleScopeChain(b, sc->parent, subs, false);
      mangleNamePart(b, S(sc->name));
      subs->add(pks);
      mangleTmplArgsTo(b, sc->cls->tmplArgs, subs);
      return;
    }
    mangleScopeChain(b, sc->parent, subs, false);
    mangleNamePart(b, S(sc->name));
    if (sc->isClass && sc->cls && sc->cls->tmplArgs.n)
      mangleTmplArgsTo(b, sc->cls->tmplArgs, subs);
    else if (sc->isClass && sc->cls && sc->cls->tmplArgsMangled)
      b.put(S(sc->cls->tmplArgsMangled));
    if (sc->isClass && sc->cls && sc->cls->localId)
      b.put("_L").putU64(sc->cls->localId);
  }
  void mangleType(StrBuf& b, Type* t, bool isRef, bool isConst, bool ptrConst, u8 rank,
                  bool isRvalRef = false, CxxScope* enumScope = nullptr, MangleSubs* subs = nullptr) const {
    bool isVol = t->vol;
    Type* origT = t;
    t = t->plain();
    if (isRef) {
      if (subs) {
        StrBuf key;
        mangleType(key, origT, true, isConst, ptrConst, rank, isRvalRef, enumScope, nullptr);
        Sym ks = key.intern();
        i32 idx = subs->find(ks);
        if (idx >= 0) {
          MangleSubs::emitRef(b, (u32)idx);
          return;
        }
        b.put(isRvalRef ? 'O' : 'R');
        if (isConst || isVol) {
          StrBuf ckey;
          mangleType(ckey, origT, false, isConst, ptrConst, rank, false, enumScope, nullptr);
          Sym cks = ckey.intern();
          i32 cidx = subs->find(cks);
          if (cidx >= 0) {
            MangleSubs::emitRef(b, (u32)cidx);
          } else {
            if (isVol)
              b.put('V');
            if (isConst)
              b.put('K');
            mangleType(b, t, false, false, ptrConst, rank, false, enumScope, subs);
            subs->add(cks);
          }
        } else {
          mangleType(b, t, false, false, ptrConst, rank, false, enumScope, subs);
        }
        subs->add(ks);
        return;
      }
      b.put(isRvalRef ? 'O' : 'R');
      if (isVol)
        b.put('V');
      if (isConst)
        b.put('K');
    } else if (isConst || isVol) {
      if (subs) {
        StrBuf key;
        mangleType(key, origT, false, isConst, ptrConst, rank, false, enumScope, nullptr);
        Sym ks = key.intern();
        i32 idx = subs->find(ks);
        if (idx >= 0) {
          MangleSubs::emitRef(b, (u32)idx);
          return;
        }
        if (isVol)
          b.put('V');
        if (isConst)
          b.put('K');
        mangleType(b, t, false, false, ptrConst, rank, false, enumScope, subs);
        subs->add(ks);
        return;
      }
      if (isVol)
        b.put('V');
      if (isConst)
        b.put('K');
    }
    if (enumScope && t->kind == Type::Int) {
      if (subs) {
        StrBuf key;
        mangleType(key, t, false, false, false, 0, false, enumScope, nullptr);
        Sym ks = key.intern();
        i32 idx = subs->find(ks);
        if (idx >= 0) {
          MangleSubs::emitRef(b, (u32)idx);
          return;
        }
        if (enumScope->parent && enumScope->parent != globalNs) {
          if (mangleIsDirectStd(enumScope->parent)) {
            b.put("St");
            mangleNamePart(b, S(enumScope->name));
          } else {
            b.put('N');
            mangleScopeChain(b, enumScope, subs, true);
            b.put('E');
          }
        } else {
          mangleNamePart(b, S(enumScope->name));
        }
        subs->add(ks);
        return;
      }
      if (enumScope->parent && enumScope->parent != globalNs) {
        if (mangleIsDirectStd(enumScope->parent)) {
          b.put("St");
          mangleNamePart(b, S(enumScope->name));
        } else {
          b.put('N');
          mangleScopeChain(b, enumScope);
          b.put('E');
        }
      } else {
        mangleNamePart(b, S(enumScope->name));
      }
      return;
    }
    if (t->kind == Type::Ptr) {
      if (rank == 6 && t->elem->plain()->kind == Type::Void) {
        b.put("Dn");
        return;
      }
      u8 er = subs ? (rank ? rank : (t->elem->plain() == tchar ? 3 : 0)) : rank;
      if (subs) {
        StrBuf key;
        mangleType(key, t, false, false, ptrConst, er, false, nullptr, nullptr);
        Sym ks = key.intern();
        i32 idx = subs->find(ks);
        if (idx >= 0) {
          MangleSubs::emitRef(b, (u32)idx);
          return;
        }
        b.put('P');
        mangleType(b, t->elem, false, ptrConst, false, er, false, nullptr, subs);
        subs->add(ks);
        return;
      }
      b.put('P');
      mangleType(b, t->elem, false, ptrConst, false, er);
      return;
    }
    if (t->kind == Type::Void) {
      if (t->elem && t->elem->kind == Type::Fn) {
        Type* f = t->elem;
        b.put('F');
        if (u8 rr = getFnRetRef(f))
          mangleType(b, f->elem->elem, true, (rr & 4) != 0, (rr & 8) != 0, 0, (rr & 2) != 0);
        else
          mangleType(b, f->elem, false, false, false, 0);
        if (!f->params.n)
          b.put('v');
        else
          for (Type* pt : f->params)
            mangleType(b, pt, false, false, false, 0);
        b.put('E');
        return;
      }
      b.put('v');
      return;
    }
    if (t->kind == Type::Bool) {
      b.put('b');
      return;
    }
    if (t->kind == Type::Float) {
      if (t->bits == 32)
        b.put('f');
      else if (t->bits == 64)
        b.put('d');
      else
        b.put("DF16_");
      return;
    }
    if (const MemberPtrInfo* mi = findMemberPtr(t)) {
      if (subs) {
        StrBuf key;
        mangleType(key, t, false, false, false, 0, false, nullptr, nullptr);
        Sym ks = key.intern();
        i32 idx = subs->find(ks);
        if (idx >= 0) {
          MangleSubs::emitRef(b, (u32)idx);
          return;
        }
        b.put('M');
        if (mi->cls)
          mangleType(b, mi->cls->ty, false, false, false, 0, false, nullptr, subs);
        else
          b.put('v');
        mangleType(b, mi->elem, false, false, false, 0, false, nullptr, subs);
        subs->add(ks);
        return;
      }
      b.put('M');
      if (mi->cls)
        mangleType(b, mi->cls->ty, false, false, false, 0);
      else
        b.put('v');
      mangleType(b, mi->elem, false, false, false, 0);
      return;
    }
    if (t->kind == Type::Int) {
      if (rank == 5)
        b.put('w');
      else if (rank == 4)
        b.put(t->bits == 8 ? "Du" : t->bits == 16 ? "Ds"
                                                  : "Di");
      else if (rank == 3)
        b.put('c');
      else if (rank == 1)
        b.put(t->sign ? 'l' : 'm');
      else if (rank == 2)
        b.put(t->sign ? 'x' : 'y');
      else if (t->bits == 8)
        b.put(t->sign ? 'a' : 'h');
      else if (t->bits == 16)
        b.put(t->sign ? 's' : 't');
      else if (t->bits == 32)
        b.put(t->sign ? 'i' : 'j');
      else
        b.put(t->sign ? 'x' : 'y');
      return;
    }
    if (t->kind == Type::Array) {
      b.put('A');
      b.putU64(t->len);
      b.put('_');
      mangleType(b, t->elem, false, false, false, 0, false, nullptr, subs);
      return;
    }
    if (t->kind == Type::Struct) {
      CStruct* cs = (CStruct*)t->sd;
      if (cs->complexElem) {
        b.put('C');
        mangleType(b, cs->complexElem, false, false, false, 0, false, nullptr, subs);
        return;
      }
      if (const char* abbr = mangleStdClassAbbr(cs)) {
        b.put(abbr);
        return;
      }
      if (subs) {
        StrBuf key;
        bool isNestedCls = !cs->localId && !mangleIsStdAllocator(cs) && cs->scope && cs->scope->parent &&
                           cs->scope->parent != globalNs && !mangleIsDirectStd(cs->scope->parent);
        if (isNestedCls)
          mangleScopeChain(key, cs->scope, nullptr, false);
        else
          mangleType(key, t, false, false, false, 0, false, nullptr, nullptr);
        Sym ks = key.intern();
        i32 idx = subs->find(ks);
        if (idx >= 0) {
          MangleSubs::emitRef(b, (u32)idx);
          return;
        }
        if (cs->localId) {
          char buf[64];
          snprintf(buf, sizeof buf, "L%u_%s", cs->localId, S(cs->name));
          mangleNamePart(b, buf);
        } else if (mangleIsStdAllocator(cs)) {
          b.put("Sa");
          if (cs->tmplArgs.n)
            mangleTmplArgsTo(b, cs->tmplArgs, subs);
        } else if (cs->scope && cs->scope->parent && cs->scope->parent != globalNs) {
          if (mangleIsDirectStd(cs->scope->parent)) {
            if (cs->tmplArgs.n) {
              StrBuf preKey;
              preKey.put("St");
              mangleNamePart(preKey, S(cs->name));
              Sym pks = preKey.intern();
              i32 pidx = subs->find(pks);
              if (pidx >= 0) {
                MangleSubs::emitRef(b, (u32)pidx);
              } else {
                b.put("St");
                mangleNamePart(b, S(cs->name));
                subs->add(pks);
              }
              mangleTmplArgsTo(b, cs->tmplArgs, subs);
            } else {
              b.put("St");
              mangleNamePart(b, S(cs->name));
              if (cs->tmplArgsMangled)
                b.put(S(cs->tmplArgsMangled));
            }
          } else {
            b.put('N');
            mangleScopeChain(b, cs->scope, subs, true);
            b.put('E');
          }
        } else {
          mangleNamePart(b, S(cs->name));
          if (cs->tmplArgs.n) {
            StrBuf preKey;
            mangleNamePart(preKey, S(cs->name));
            subs->add(preKey.intern());
            mangleTmplArgsTo(b, cs->tmplArgs, subs);
          } else if (cs->tmplArgsMangled) {
            b.put(S(cs->tmplArgsMangled));
          }
        }
        subs->add(ks);
        return;
      }
      if (cs->localId) {
        char buf[64];
        snprintf(buf, sizeof buf, "L%u_%s", cs->localId, S(cs->name));
        mangleNamePart(b, buf);
      } else if (mangleIsStdAllocator(cs)) {
        b.put("Sa");
        if (cs->tmplArgs.n)
          mangleTmplArgsTo(b, cs->tmplArgs, nullptr);
      } else if (cs->scope && cs->scope->parent && cs->scope->parent != globalNs) {
        if (mangleIsDirectStd(cs->scope->parent)) {
          b.put("St");
          mangleNamePart(b, S(cs->name));
          if (cs->tmplArgs.n)
            mangleTmplArgsTo(b, cs->tmplArgs, nullptr);
          else if (cs->tmplArgsMangled)
            b.put(S(cs->tmplArgsMangled));
        } else {
          b.put('N');
          mangleScopeChain(b, cs->scope);
          b.put('E');
        }
      } else {
        mangleNamePart(b, S(cs->name));
        if (cs->tmplArgs.n)
          mangleTmplArgsTo(b, cs->tmplArgs, nullptr);
        else if (cs->tmplArgsMangled)
          b.put(S(cs->tmplArgsMangled));
      }
      return;
    }
    if (t->kind == Type::Fn) {
      b.put("PF");
      mangleType(b, t->elem, false, false, false, 0, false, nullptr, subs);
      if (!t->params.n)
        b.put('v');
      else
        for (Type* p : t->params)
          mangleType(b, p, false, false, false, 0, false, nullptr, subs);
      b.put('E');
      return;
    }
    b.put('v');
  }
  Sym mangleFunc(const CxxFunc* cf) const {
    std::string_view nm = S(cf->name);
    if (cf->isExternC)
      return cf->name;
    if (!cf->owner && (!cf->scope || cf->scope == globalNs) && nm == "main")
      return cf->name;
    StrBuf b;
    MangleSubs subs;
    b.put("_Z");
    bool directStd = !cf->owner && cf->scope && mangleIsDirectStd(cf->scope);
    bool nested = !directStd && (cf->owner || (cf->scope && cf->scope != globalNs));
    if (directStd) {
      b.put("St");
    } else if (nested) {
      b.put('N');
      if (cf->isConstMethod)
        b.put('K');
      if (cf->isVolatileMethod)
        b.put('V');
      if (cf->refQual == 1)
        b.put('R');
      else if (cf->refQual == 2)
        b.put('O');
      mangleScopeChain(b, cf->owner ? cf->owner->scope : cf->scope, &subs, false);
    }
    bool unaryOp = (cf->member == MK_METHOD && cf->params.n == 0) || (!cf->owner && cf->params.n == 1);
    if (cf->member == MK_CTOR)
      b.put("C1");
    else if (cf->member == MK_DTOR)
      b.put("D1");
    else if (const char* oc = mangleOpCode(nm, unaryOp))
      b.put(oc);
    else if (cf->isConvOp || (nm.size() > 9 && nm.substr(0, 9) == "operator ")) {
      b.put("cv");
      mangleType(b, cf->retTy, cf->retRef, cf->retConst, cf->retPtrConst, cf->retRank, cf->retRvalRef, cf->retEnumScope,
                 &subs);
    } else
      mangleNamePart(b, nm);
    // Itanium C++ ABI: propagate [abi:cxx11] ("B5cxx11") from return type when not already in scope/params
    if (!cf->tmplArgsMangled && cf->member != MK_CTOR && cf->member != MK_DTOR && cf->retTy) {
      auto scopeHasCxx11 = [&](CxxScope* sc) -> bool {
        for (; sc; sc = sc->parent)
          if (sc->name && std::string_view(S(sc->name)) == "__cxx11")
            return true;
        return false;
      };
      auto typeHasCxx11 = [&](auto& self, Type* t) -> bool {
        if (!t)
          return false;
        t = t->plain();
        while (t->kind == Type::Ptr || t->kind == Type::Array)
          t = t->elem->plain();
        if (t->kind != Type::Struct || !t->sd)
          return false;
        CStruct* cs = (CStruct*)t->sd;
        if (scopeHasCxx11(cs->scope))
          return true;
        for (const CxxTmplArg& a : cs->tmplArgs)
          if (a.isType && self(self, a.ty))
            return true;
        return false;
      };
      if (typeHasCxx11(typeHasCxx11, cf->retTy) && !scopeHasCxx11(cf->owner ? cf->owner->scope : cf->scope)) {
        bool inParam = false;
        for (const CxxParam& p : cf->params)
          if (typeHasCxx11(typeHasCxx11, p.ty)) {
            inParam = true;
            break;
          }
        if (!inParam)
          b.put("B5cxx11");
      }
    }
    if (cf->tmplArgsMangled)
      b.put(S(cf->tmplArgsMangled));
    if (nested)
      b.put('E');
    if (!cf->params.n && !cf->isVariadic) {
      b.put('v');
    } else {
      for (const CxxParam& p : cf->params)
        mangleType(b, p.isRef ? p.ty : p.ty->plain(), p.isRef, p.isRef && p.isConst, p.ptrConst, p.rank, p.isRvalRef,
                   p.enumScope, &subs);
      if (cf->isVariadic)
        b.put('z');
    }
    return b.intern();
  }
  Sym mangleGlobal(Sym name, CxxScope* sc) const {
    if (externCDepth || !sc || sc == globalNs)
      return name;
    StrBuf b;
    if ((!sc->parent || sc->parent == globalNs) && !sc->isClass && std::string_view(S(sc->name)) == "std") {
      b.put("_ZSt");
      mangleNamePart(b, S(name));
      return b.intern();
    }
    b.put("_ZN");
    mangleScopeChain(b, sc);
    mangleNamePart(b, S(name));
    b.put('E');
    return b.intern();
  }
  static bool cxxSameSig(const CxxFunc* a, const CxxFunc* b) {
    if (a->params.n != b->params.n || a->isVariadic != b->isVariadic || a->isConstMethod != b->isConstMethod ||
        a->isVolatileMethod != b->isVolatileMethod || a->refQual != b->refQual || a->reqTok != b->reqTok)
      return false;
    std::string_view an = strtab.str(a->name);
    if (a->isConvOp || b->isConvOp || (an.size() > 9 && an.substr(0, 9) == "operator "))
      if (a->retTy->plain() != b->retTy->plain() || a->retConst != b->retConst || a->retRef != b->retRef ||
          a->retRvalRef != b->retRvalRef)
        return false;
    for (u32 i = 0; i < a->params.n; i++) {
      const CxxParam &pa = a->params[i], &pb = b->params[i];
      if (pa.ty->plain() != pb.ty->plain() || pa.isRef != pb.isRef || pa.isRvalRef != pb.isRvalRef)
        return false;
      if (pa.isRef && pa.isConst != pb.isConst)
        return false;
      if (pa.ty->kind == Type::Ptr &&
          (pa.ptrConst != pb.ptrConst || pa.ty->elem->vol != pb.ty->elem->vol || (pa.rank == 6) != (pb.rank == 6)))
        return false;
      if (pa.ty->kind == Type::Int && (pa.rank != pb.rank || pa.enumScope != pb.enumScope))
        return false;
    }
    return true;
  }
  Ent* cxxEnsureOverloadEnt(CxxScope* sc, Sym name, const Loc& l) {
    Ent* e = sc ? sc->findEnt(name) : get(names, name);
    if (e && e->k == Ent::Overload)
      return e;
    if (e && e->k == Ent::Func_) {
      // Promote existing single C/rivr function into an overload set
      CxxFunc* cf = A.make<CxxFunc>();
      cf->fn = e->fn;
      cf->name = name;
      cf->mangled = e->fn->name;
      cf->scope = sc ? sc : globalNs;
      cf->isExternC = true;
      Type* ft = e->ty->elem;
      cf->retTy = ft->elem;
      cf->isVariadic = variadic(ft);
      u32 np = ft->params.n - (cf->isVariadic || noproto(ft));
      for (u32 i = 0; i < np; i++) {
        CxxParam p;
        p.ty = ft->params[i];
        cf->params.push(p);
      }
      Ent* ov = A.make<Ent>();
      ov->k = Ent::Overload;
      ov->depth = e->depth;
      ov->loc = l;
      ov->overloads = A.make<Vec<CxxFunc*>>();
      ov->overloads->push(cf);
      if (sc)
        sc->setEnt(name, ov);
      if (!sc || sc == globalNs) {
        if (names.n <= name)
          names.resize(name + 1);
        undo.push(Undo{name, false, names[name]});
        names[name] = ov;
      }
      return ov;
    }
    Ent* ov = A.make<Ent>();
    ov->k = Ent::Overload;
    ov->depth = depth;
    ov->loc = l;
    ov->overloads = A.make<Vec<CxxFunc*>>();
    if (sc)
      sc->setEnt(name, ov);
    if (!sc || sc == globalNs) {
      if (names.n <= name)
        names.resize(name + 1);
      undo.push(Undo{name, false, names[name]});
      names[name] = ov;
    }
    return ov;
  }
  static bool cxxIsNonTrivialByVal(Type* t) {
    Type* pt = t ? t->plain() : nullptr;
    return pt && pt->kind == Type::Struct && pt->sd && ((CStruct*)pt->sd)->nonTrivial;
  }
  static bool cxxByHiddenPtr(const CxxParam& cp) { return cp.isRef || cxxIsNonTrivialByVal(cp.ty); }
  CxxFunc* cxxDeclareFunc(Declor& d, const Spec& sp, CxxScope* sc, CStruct* owner, u8 member, u8 access) {
    Type* ft = d.ty->elem;
    CxxFunc* cand = A.make<CxxFunc>();
    cand->name = d.name;
    cand->scope = sc ? sc : curNs;
    cand->owner = owner;
    cand->member = member;
    cand->access = access;
    cand->isVirtual = sp.isVirtual;
    cand->isPure = d.isPure;
    cand->isConstMethod = d.isConstMethod;
    cand->isVolatileMethod = d.isVolatileMethod;
    cand->refQual = d.refQual;
    cand->isConstexpr = sp.isConstexpr;
    cand->isExplicit = sp.isExplicit;
    cand->isExternC = !owner && (externCDepth > 0 || (cand->scope == globalNs && std::string_view(S(d.name)) == "main"));
    cand->isVariadic = variadic(ft);
    cand->retRef = d.isRef;
    cand->retRvalRef = d.isRvalRef;
    cand->retConst = d.cnst;
    cand->retTy = d.isRef ? ft->elem->elem : ft->elem;
    cand->retPtrConst = d.ptrConst || (sp.ptrConst && sp.ty && cand->retTy->plain() == sp.ty->plain());
    if (sp.isAuto && !d.hasTrailingRet && cand->retTy->plain() == types.tvoid)
      cand->autoRet = true;
    if (d.retRank)
      cand->retRank = d.retRank;
    else if (sp.ty && (cand->retTy->plain() == sp.ty->plain() ||
                       (cand->retTy->plain()->kind == Type::Ptr && cand->retTy->plain()->elem->plain() == sp.ty->plain())))
      cand->retRank = sp.rank;
    cand->retEnumScope = d.retEnumScope ? d.retEnumScope : (sp.ty && cand->retTy->plain() == sp.ty->plain() ? sp.enumScope : nullptr);
    cand->reqTok = d.reqTok;
    cand->loc = d.loc;
    for (const Param_& p : d.params) {
      CxxParam cp;
      cp.name = p.name;
      cp.packName = p.packName;
      cp.ty = p.ty;
      cp.isRef = p.isRef;
      cp.isRvalRef = p.isRvalRef;
      cp.isConst = p.isConst;
      cp.ptrConst = p.ptrConst;
      cp.rank = p.rank;
      cp.defStart = p.defStart;
      cp.defEnd = p.defEnd;
      cp.enumScope = p.enumScope;
      cp.loc = p.loc;
      cand->params.push(cp);
    }
    // Check existing overload with identical signature
    Vec<CxxFunc*>* list = nullptr;
    if (owner) {
      if (member == MK_CTOR)
        list = &owner->ctors;
      else if (member == MK_DTOR) {
        if (owner->dtorFn) {
          if ((sp.inl || sp.isConstexpr) && owner->dtorFn->fn && owner->dtorFn->fn->pub)
            owner->dtorFn->fn->weak = true;
          return owner->dtorFn;
        }
      } else {
        Ent* ov = cxxEnsureOverloadEnt(owner->scope, d.name, d.loc);
        list = ov->overloads;
      }
    } else {
      Ent* ov = cxxEnsureOverloadEnt(cand->scope, d.name, d.loc);
      list = ov->overloads;
    }
    if (list) {
      for (CxxFunc* ex : *list) {
        if (cxxSameSig(ex, cand)) {
          // Merge default arguments & parameter names
          for (u32 i = 0; i < ex->params.n; i++) {
            if (!ex->params[i].defStart && cand->params[i].defStart) {
              ex->params[i].defStart = cand->params[i].defStart;
              ex->params[i].defEnd = cand->params[i].defEnd;
            }
            if (cand->params[i].name)
              ex->params[i].name = cand->params[i].name;
            if (!ex->params[i].isRef)
              ex->params[i].isConst = cand->params[i].isConst;
          }
          if (ex->fn)
            fnAttrs(ex->fn, sp);
          ex->hooks |= (sp.ctor ? 1 : 0) | (sp.dtor ? 2 : 0);
          if ((sp.inl || sp.isConstexpr) && ex->fn && ex->fn->pub)
            ex->fn->weak = true;
          return ex;
        }
      }
    }
    cand->mangled = mangleFunc(cand);
    if (cand->reqTok && list) {
      for (CxxFunc* ex : *list)
        if (ex->mangled == cand->mangled) {
          cand->mangled = strtab.internf("%s.r%u", S(cand->mangled), cand->reqTok);
          break;
        }
    }
    bool isStat = sp.store == K_static || isInAnonNs(cand->scope);
    if (owner && member == MK_STATIC)
      isStat = isInAnonNs(owner->scope);
    // Build AST function type (prepend 'this' pointer for non-static methods/ctors/dtors)
    Vec<Type*> astParams;
    if (owner && member != MK_STATIC)
      astParams.push(types.ptr(owner->ty));
    for (const CxxParam& cp : cand->params)
      astParams.push(cxxByHiddenPtr(cp) ? types.ptr(cp.ty->plain()) : cp.ty->plain());
    if (cand->isVariadic)
      astParams.push(tdots);
    Type* astRet = cand->retRef ? types.ptr(cand->retTy->plain()) : cand->retTy->plain();
    Type* astFt = types.fn(astRet, astParams);
    Extern* x = isStat ? nullptr : ext(cand->mangled);
    Func* f = nullptr;
    if (x && x->fn) {
      f = x->fn;
    } else {
      f = A.make<Func>();
      f->name = cand->mangled;
      f->loc = d.loc;
      f->pub = !isStat;
      bool inTmpl = false;
      for (CxxScope* sc = owner ? owner->scope : nullptr; sc; sc = sc->parent)
        if (sc->isClass && sc->cls && sc->cls->tmpl)
          inTmpl = true;
      f->weak = !isStat && (sp.inl || sp.isConstexpr || inTmpl);
      f->ty = astFt;
      f->ret = astRet;
      f->inlineHint = sp.inl || sp.alwaysInline;
      f->noinline = std::string_view(S(cand->mangled)) == "__jit_debug_register_code";
      if (x)
        x->fn = f;
    }
    fnAttrs(f, sp);
    cand->hooks = (sp.ctor ? 1 : 0) | (sp.dtor ? 2 : 0);
    cand->fn = f;
    if (list)
      list->push(cand);
    if (!owner) {
      for (CxxScope* psc = cand->scope; psc && psc->isInline && psc->parent; psc = psc->parent) {
        Ent* existing = psc->parent->findEnt(d.name);
        if (existing && existing->k != Ent::Overload && existing->k != Ent::Func_)
          continue;
        Ent* pov = cxxEnsureOverloadEnt(psc->parent, d.name, d.loc);
        bool dup = false;
        for (CxxFunc* ex : *pov->overloads)
          if (ex == cand)
            dup = true;
        if (!dup)
          pov->overloads->push(cand);
      }
    }
    if (owner) {
      auto specialReqOk = [&]() -> bool {
        return !cand->reqTok || cxxEvalRequiresClause(cand->reqTok, owner->scope, nullptr, nullptr, cand->loc);
      };
      if (member == MK_DTOR) {
        if (specialReqOk()) {
          owner->dtorFn = cand;
          owner->dtor = cand->isDeleted ? nullptr : cand->fn;
        }
      } else if (member != MK_CTOR) {
        owner->methods.push(cand);
        if (cand->name == strtab.intern("operator=") && cand->params.n >= 1 && cand->params[0].isRef &&
            cand->params[0].ty->plain() == owner->ty && (cand->params.n == 1 || cand->params[1].defStart) &&
            specialReqOk()) {
          if (cand->params[0].isRvalRef)
            owner->moveAssign = cand;
          else
            owner->copyAssign = cand;
        }
      } else {
        owner->hasUserCtor = true;
        if ((!cand->params.n || cand->params[0].defStart) && specialReqOk())
          owner->defCtor = cand;
        if (cand->params.n >= 1 && cand->params[0].isRef && cand->params[0].ty->plain() == owner->ty &&
            (cand->params.n == 1 || cand->params[1].defStart) && specialReqOk()) {
          if (cand->params[0].isRvalRef) {
            owner->moveCtor = cand;
          } else {
            cand->isCopyCtor = true;
            owner->copyCtor = cand;
          }
        }
      }
    }
    return cand;
  }
  // Rank conversion of argument expression to CxxParam (-1 = not viable).
  CxxFunc* cxxResolveTmplFnPtr(Ent* ts, Type* fnPtrTy, const Loc& l) {
    if (!ts || !ts->ftmpls || !fnPtrTy)
      return nullptr;
    fnPtrTy = fnPtrTy->plain();
    while (fnPtrTy->kind == Type::Ptr && fnPtrTy->elem->kind == Type::Ptr)
      fnPtrTy = fnPtrTy->elem;
    Type* fty = fnPtrTy->kind == Type::Fn
                    ? fnPtrTy
                    : (fnPtrTy->kind == Type::Ptr && fnPtrTy->elem->kind == Type::Fn ? fnPtrTy->elem : nullptr);
    if (!fty)
      return nullptr;
    Vec<Expr*> synArgs;
    for (Type* pt : fty->params) {
      Type* p = pt->plain();
      Expr* se = nullptr;
      if (p->kind == Type::Ptr)
        se = deref(mk(EK::Null, p, l), l);
      else
        se = mk(EK::Int, p, l);
      synArgs.push(se);
    }
    Vec<CxxTmplArg> noExpl;
    for (CxxFuncTmpl* ft : *ts->ftmpls) {
      Vec<CxxTmplArg> deduced;
      if (!cxxDeduceFuncTmpl(ft, noExpl, synArgs, deduced))
        continue;
      CxxFunc* cf = instantiateFuncTmpl(ft, deduced, l, true);
      if (cf && cf->fn && cf->fn->ty->params.n == fty->params.n) {
        bool ok = cf->fn->ty->elem->plain() == fty->elem->plain();
        for (u32 i = 0; ok && i < fty->params.n; i++)
          if (cf->fn->ty->params[i]->plain() != fty->params[i]->plain())
            ok = false;
        if (ok)
          return cf;
      }
    }
    return nullptr;
  }
  i32 cxxRankArg(Expr* arg, bool argLval, bool argConst, const CxxParam& p, CStruct* skipConvCtorFor = nullptr) {
    if (arg->k == EK::Block && !arg->st && arg->ty->kind == Type::Void) {
      if (p.isRef && !p.isConst && !p.isRvalRef)
        return -1;
      if (p.ty->plain()->kind == Type::Struct &&
          std::string_view(S(((CStruct*)p.ty->plain()->sd)->name)) == "initializer_list")
        return 1;
      return 2;
    }
    if (arg->k == EK::Name && arg->ty->kind == Type::Void) {
      if (Ent* ts = getExprTmplSet(arg)) {
        if (cxxResolveTmplFnPtr(ts, p.ty, arg->loc))
          return 0;
        return -1;
      }
    }
    Type* from = arg->ty->plain();
    Type* to = p.ty->plain();
    bool decayed = false;
    if (from->kind == Type::Array && !(p.isRef && to->kind == Type::Array)) {
      from = types.ptr(from->elem);
      decayed = true;
    }
    if (p.isRef) {
      if (p.isRvalRef) {
        if (argLval)
          return -1;
        if (from == to)
          return 0;
        if (from->kind == Type::Struct && to->kind == Type::Struct && isBaseOf((CStruct*)to->sd, (CStruct*)from->sd))
          return 4;
        if (isScalar(from) && isScalar(to) && !(from->isFloat() && isPtr(to)) && !(isPtr(from) && to->isFloat())) {
          if (isPtr(to) && !isPtr(from) && !isNullConst(arg))
            return -1;
          if (isPtr(from) && !isPtr(to) && to->kind != Type::Bool)
            return -1;
          return 4;
        }
        return -1;
      }
      if (from == to) {
        if (!p.isConst) {
          if ((!argLval && !(arg->k == EK::Name && arg->fn)) || argConst)
            return -1;
          if (from->kind == Type::Int && p.rank != arg->cRank)
            return 2;
          return 0;
        }
        if (from->kind == Type::Int && p.rank != arg->cRank)
          return 3;
        return (argLval || (arg->k == EK::Name && arg->fn)) ? 0 : 1;
      }
      if (from->kind == Type::Struct && to->kind == Type::Struct) {
        i32 bd = baseDepth((CStruct*)from->sd, (CStruct*)to->sd);
        if (bd > 0) {
          if (!p.isConst && (!argLval || argConst))
            return -1;
          return 4 + bd * 2 + ((argLval && !argConst && !p.isConst) ? 0 : 1);
        }
      }
      if (!p.isConst)
        return -1;
      // const T& can bind to temporary via standard or user-defined conversion
      if (isScalar(from) && isScalar(to) && !(from->isFloat() && isPtr(to)) && !(isPtr(from) && to->isFloat())) {
        if (isPtr(to) && !isPtr(from) && !isNullConst(arg))
          return -1;
        if (isPtr(from) && !isPtr(to) && to->kind != Type::Bool)
          return -1;
        return 4;
      }
      if (from->kind == Type::Struct && to->kind == Type::Struct) {
        i32 bd = baseDepth((CStruct*)from->sd, (CStruct*)to->sd);
        if (bd > 0)
          return 4 + bd * 2;
      }
      if (from->kind == Type::Struct && cxxHasConvOp((CStruct*)from->sd, to, false))
        return 4;
      if (to->kind == Type::Struct && (CStruct*)to->sd != skipConvCtorFor &&
          cxxHasConvCtor((CStruct*)to->sd, arg, argLval, argConst, false))
        return 4;
      return -1;
    }
    if (from->kind == Type::Int && to->kind == Type::Int && p.enumScope) {
      Sym argEnum = getExprEnum(arg);
      if (!argEnum && arg->k == EK::Int && arg->sym)
        argEnum = arg->sym;
      else if (!argEnum && arg->k == EK::Name && arg->sym) {
        if (Ent* ve = cxxLookupName(arg->sym); ve && ve->enumScope)
          argEnum = ve->enumScope->name;
      }
      if (p.enumScope->isScopedEnum ? (p.enumScope->name != argEnum) : (argEnum && p.enumScope->name != argEnum))
        return -1;
    }
    if (from == to) {
      if (from->kind == Type::Ptr) {
        if (p.rank == 6)
          return arg->cRank == 6 ? 0 : -1;
        if (arg->cRank == 6)
          return 3;
        bool fromPtrConst = decayed ? argConst : arg->cPtrConst;
        if (fromPtrConst && !p.ptrConst)
          return -1;
        if (from->elem->vol && !to->elem->vol)
          return -1;
        i32 qual = ((!fromPtrConst && p.ptrConst) || (!from->elem->vol && to->elem->vol)) ? 1 : 0;
        return (decayed ? 1 : 0) + qual;
      }
      if (from->kind == Type::Int && p.rank != arg->cRank)
        return (arg->cRank == 0 && p.rank == 1 && from->bits == 64 && types.ptrBytes == 8) ? 1 : 3;
      return decayed ? 1 : 0;
    }
    if (isPtr(to) && isNullConst(arg))
      return 3;
    if (from->kind == Type::Ptr && to->kind == Type::Ptr) {
      if (p.rank == 6)
        return arg->cRank == 6 ? 0 : -1;
      if (arg->cRank == 6)
        return 3;
      Type *fe = from->elem->plain(), *te = to->elem->plain();
      bool fromConst = arg->cPtrConst;
      if (fromConst && !p.ptrConst)
        return -1;
      if (from->elem->vol && !to->elem->vol)
        return -1;
      if (fe == te)
        return ((!fromConst && p.ptrConst) || (!from->elem->vol && to->elem->vol)) ? 1 : 0;
      if (te->kind == Type::Void)
        return 3;
      if (fe->kind == Type::Struct && te->kind == Type::Struct) {
        i32 bd = baseDepth((CStruct*)fe->sd, (CStruct*)te->sd);
        if (bd > 0)
          return 4 + bd * 2;
      }
      return -1;
    }
    if (isPtr(from) && to->kind == Type::Bool)
      return 3;
    if (from->kind == Type::Struct && to->kind == Type::Struct) {
      i32 bd = baseDepth((CStruct*)from->sd, (CStruct*)to->sd);
      if (bd > 0)
        return 4 + bd * 2;
    }
    if (from->kind == Type::Struct && cxxHasConvOp((CStruct*)from->sd, to, false))
      return 4;
    if (to->kind == Type::Struct && cxxHasConvCtor((CStruct*)to->sd, arg, argLval, argConst, false))
      return 4;
    if (from->kind == Type::Struct || to->kind == Type::Struct || from->kind == Type::Void || to->kind == Type::Void)
      return -1;
    if (isPtr(from) || isPtr(to))
      return -1;
    // Numeric promotions vs standard conversions
    if ((from->kind == Type::Bool || (from->isInt() && from->bits < 32)) && to == types.ti32)
      return 2;
    if (from == types.tf32 && to == types.tf64)
      return 2;
    if (isScalar(from) && isScalar(to))
      return 3;
    return -1;
  }
  struct CxxMatch {
    static constexpr bool relocatable = true;
    CxxFunc* cf;
    Vec<i32> ranks;
    i32 constPen;
  };
  CxxFunc* cxxResolveOverload(const Vec<CxxFunc*>& cands, const Vec<Expr*>& args, const Vec<bool>& argLval,
                              const Vec<bool>& argConst, const Loc& l, const char* name, bool allowFail = false,
                              bool objConst = false, bool objVol = false, bool objRval = false) {
    Vec<CxxMatch> viable;
    for (CxxFunc* cf : cands) {
      if (cf->reqTok && (cf->member == MK_CTOR || cands.n > 1)) {
        u32 rmark = enter();
        CStruct* reqCls = cf->owner ? cf->owner : cf->friendClass;
        if (reqCls) {
          Vec<CStruct*> chain;
          for (CStruct* ow = reqCls; ow; ow = ow->deferredOwner)
            chain.push(ow);
          for (i32 ci = (i32)chain.n - 1; ci >= 0; ci--)
            for (const auto& b : chain[(u32)ci]->tmplBindings)
              cxxBindTmplArg(b.first, b.second, chain[(u32)ci]->loc);
        }
        CxxScope* reqScope = (reqCls && reqCls->scope) ? reqCls->scope : cf->scope;
        bool rOk = cxxEvalRequiresClause(cf->reqTok, reqScope, nullptr, nullptr, cf->loc);
        leave(rmark);
        if (!rOk)
          continue;
      }
      if (objConst && cf->member == MK_METHOD && !cf->isConstMethod)
        continue;
      if (objVol && cf->member == MK_METHOD && !cf->isVolatileMethod)
        continue;
      if (cf->member == MK_METHOD && cf->refQual) {
        if (!objRval && cf->refQual == 2)
          continue;
        if (objRval && cf->refQual == 1 && !cf->isConstMethod)
          continue;
      }
      u32 minArgs = 0;
      while (minArgs < cf->params.n && !cf->params[minArgs].defStart)
        minArgs++;
      if (args.n < minArgs || (args.n > cf->params.n && !cf->isVariadic))
        continue;
      CxxMatch m;
      m.cf = cf;
      m.constPen = ((!objConst && cf->member == MK_METHOD && cf->isConstMethod) ? 1 : 0) +
                   ((!objVol && cf->member == MK_METHOD && cf->isVolatileMethod) ? 2 : 0);
      bool ok = true;
      for (u32 i = 0; i < args.n; i++) {
        i32 r = i < cf->params.n
                    ? cxxRankArg(args[i], argLval[i], argConst[i], cf->params[i], cf->member == MK_CTOR ? cf->owner : nullptr)
                    : 5;
        if (r < 0) {
          ok = false;
          break;
        }
        m.ranks.push(r);
      }
      if (ok)
        viable.push(std::move(m));
    }
    if (!viable.n) {
      if (allowFail)
        return nullptr;
      cError(l, "no matching function for call to '%s'", name);
    }
    auto better = [](const CxxMatch& a, const CxxMatch& b) -> bool {
      bool anyBetter = false;
      for (u32 i = 0; i < a.ranks.n; i++) {
        if (a.ranks[i] > b.ranks[i])
          return false;
        if (a.ranks[i] < b.ranks[i])
          anyBetter = true;
      }
      if (anyBetter)
        return true;
      {
        bool aBetterRef = false, bBetterRef = false;
        for (u32 i = 0; i < a.ranks.n && i < a.cf->params.n && i < b.cf->params.n; i++) {
          const CxxParam& pa = a.cf->params[i];
          const CxxParam& pb = b.cf->params[i];
          if (pa.isRef && pb.isRef && pa.isConst != pb.isConst) {
            if (!pa.isConst)
              aBetterRef = true;
            else
              bBetterRef = true;
          }
        }
        if (aBetterRef && !bBetterRef)
          return true;
        if (bBetterRef && !aBetterRef)
          return false;
      }
      if (a.constPen != b.constPen)
        return a.constPen < b.constPen;
      if (a.cf->isTmplInst != b.cf->isTmplInst)
        return !a.cf->isTmplInst;
      if (a.cf->tmplSpecScore != b.cf->tmplSpecScore)
        return a.cf->tmplSpecScore > b.cf->tmplSpecScore;
      if ((a.cf->reqTok != 0) != (b.cf->reqTok != 0))
        return a.cf->reqTok != 0;
      {
        bool aVal = false, bVal = false;
        for (u32 i = 0; i < a.ranks.n && i < a.cf->params.n && i < b.cf->params.n; i++) {
          const CxxParam& pa = a.cf->params[i];
          const CxxParam& pb = b.cf->params[i];
          if (pa.isRef != pb.isRef) {
            if (!pa.isRef && pb.isConst)
              aVal = true;
            else if (!pb.isRef && pa.isConst)
              bVal = true;
          }
        }
        if (aVal && !bVal)
          return true;
        if (bVal && !aVal)
          return false;
      }
      if (a.cf->owner && b.cf->owner && a.cf->owner != b.cf->owner && isBaseOf(b.cf->owner, a.cf->owner))
        return true;
      return false;
    };
    u32 best = 0;
    for (u32 i = 1; i < viable.n; i++)
      if (better(viable[i], viable[best]))
        best = i;
    for (u32 i = 0; i < viable.n; i++)
      if (i != best && viable[i].cf->fn != viable[best].cf->fn && !better(viable[best], viable[i])) {
        if (allowFail)
          return nullptr;
        cError(l, "call to '%s' is ambiguous", name);
      }
    return viable[best].cf;
  }
  bool cxxHasConvOp(CStruct* from, Type* to, bool allowExplicit) const {
    to = to->plain();
    for (CxxFunc* op : from->convOps) {
      if (op->isExplicit && !allowExplicit)
        continue;
      Type* rt = op->retTy->plain();
      if (rt == to)
        return true;
      if (isScalar(rt) && isScalar(to) && !(rt->isFloat() && isPtr(to)) && !(isPtr(rt) && to->isFloat()))
        return true;
    }
    for (const CStruct::BaseSub& bs : from->cxxBases)
      if (cxxHasConvOp(bs.base, to, allowExplicit))
        return true;
    return false;
  }
  bool inUserConvRank = false;
  bool cxxHasConvCtor(CStruct* to, Expr* arg, bool argLval, bool argConst, bool allowExplicit) {
    if (inUserConvRank || arg->ty->plain() == to->ty)
      return false;
    if (to->deferredBodyTok && !to->instantiating)
      needComplete(to->ty, arg->loc);
    else if (to->tmpl && !complete(to->ty) && !to->instantiating)
      instantiateClassTmpl(to->tmpl, to->tmplArgs, arg->loc, false);
    int bestRank = 999;
    CxxFunc* bestCtor = nullptr;
    for (CxxFunc* ctor : to->ctors) {
      if (ctor->isExplicit && !allowExplicit)
        continue;
      if (!ctor->params.n)
        continue;
      if (ctor->params.n > 1 && !ctor->params[1].defStart)
        continue;
      if (ctor->params[0].ty->plain() == to->ty)
        continue;
      // Avoid recursive user-defined conversions
      Type* pt = ctor->params[0].ty->plain();
      Type* ft = arg->ty->plain();
      if (ft->kind == Type::Array && !(ctor->params[0].isRef && pt->kind == Type::Array))
        ft = types.ptr(ft->elem);
      if (pt->kind == Type::Struct && ft->kind != Type::Struct)
        continue;
      bool prevUcr = inUserConvRank;
      inUserConvRank = true;
      int rk = cxxRankArg(arg, argLval, argConst, ctor->params[0]);
      inUserConvRank = prevUcr;
      if (rk >= 0 && rk < bestRank) {
        bestRank = rk;
        bestCtor = ctor;
      }
    }
    if (bestCtor && (!bestCtor->isDeleted || bestRank == 0))
      return !bestCtor->isDeleted;
    if (to->ctorTmpls.n) {
      Vec<Expr*> one;
      one.push(arg);
      Vec<CxxTmplArg> noExpl;
      for (CxxFuncTmpl* ct : to->ctorTmpls) {
        bool hasPlainExpl = false, hasCondExpl = false;
        if (!allowExplicit) {
          for (u32 ti = ct->declTok; ti < ct->paramStartTok; ti++)
            if (toks[ti].k == T_IDENT && toks[ti].s < kw.n && kw[toks[ti].s] == K_explicit) {
              if (ti + 1 < ct->paramStartTok && toks[ti + 1].k == T_LPAREN)
                hasCondExpl = true;
              else
                hasPlainExpl = true;
            }
          if (hasPlainExpl)
            continue;
        }
        Vec<CxxTmplArg> deduced;
        if (cxxDeduceFuncTmpl(ct, noExpl, one, deduced)) {
          (void)hasCondExpl;
          CxxFunc* inst = instantiateFuncTmpl(ct, deduced, arg->loc, true, true);
          if (!inst || inst->isDeleted || (!allowExplicit && inst->isExplicit))
            continue;
          if (!inst->params.n || (inst->params.n > 1 && !inst->params[1].defStart))
            continue;
          bool prevUcr = inUserConvRank;
          inUserConvRank = true;
          int rk = cxxRankArg(arg, argLval, argConst, inst->params[0]);
          inUserConvRank = prevUcr;
          if (rk < 0)
            continue;
          if (bestCtor && bestCtor->isDeleted && rk >= bestRank)
            continue;
          return true;
        }
      }
    }
    if (bestCtor)
      return !bestCtor->isDeleted;
    return false;
  }
  CxxFunc* cxxFindConvOp(CStruct* from, Type* to, bool allowExplicit) const {
    CxxFunc* best = nullptr;
    for (CxxFunc* op : from->convOps) {
      if (op->isExplicit && !allowExplicit)
        continue;
      Type* rt = op->retTy->plain();
      if (rt == to)
        return op;
      if (!best && isScalar(rt) && isScalar(to) && !(rt->isFloat() && isPtr(to)) && !(isPtr(rt) && to->isFloat()))
        best = op;
    }
    for (const CStruct::BaseSub& bs : from->cxxBases) {
      if (CxxFunc* sub = cxxFindConvOp(bs.base, to, allowExplicit)) {
        if (sub->retTy->plain() == to)
          return sub;
        if (!best)
          best = sub;
      }
    }
    return best;
  }
  CxxFunc* tryInstConvOp(CxxFuncTmpl* ft, Type* to, const Loc& l) {
    Vec<CxxTmplArg> targs;
    CxxTmplArg ta;
    ta.isType = true;
    ta.ty = to;
    targs.push(ta);
    jmp_buf jb;
    jmp_buf* prevJmp = cSfinaeJmp;
    TokPos savedP = savePos();
    CxxScope* savedNs = curNs;
    CStruct* savedCls = curClass;
    u32 savedDepth = depth;
    u32 savedUndo = undo.n;
    u32 savedUneval = unevalDepth;
    cSfinaeJmp = &jb;
    CxxFunc* inst = nullptr;
    if (setjmp(jb) == 0) {
      for (u32 pi = 1; pi < ft->params.n; pi++) {
        if (!ft->params[pi].defStart) {
          cSfinaeJmp = prevJmp;
          unevalDepth = savedUneval;
          return nullptr;
        }
        targs.push(cxxEvalTmplDefault(ft->params[pi], ft->params, targs, ft->scope));
      }
      if (targs.n == ft->params.n)
        inst = instantiateFuncTmpl(ft, targs, l);
    } else {
      depth = savedDepth;
      leave(savedUndo);
      curNs = savedNs;
      curClass = savedCls;
      restorePos(savedP);
      inst = nullptr;
    }
    cSfinaeJmp = prevJmp;
    unevalDepth = savedUneval;
    return inst;
  }
  Expr* cxxTryConvOp(Expr* e, Type* to, bool allowExplicit, const Loc& l) {
    to = to->plain();
    CStruct* from = (CStruct*)e->ty->plain()->sd;
    needComplete(from->ty, l);
    CxxFunc* best = cxxFindConvOp(from, to, allowExplicit);
    if (!best && from->convOpTmpls.n) {
      for (u32 ci = 0; ci < from->convOpTmpls.n; ci++) {
        CxxFuncTmpl* ft = from->convOpTmpls[ci];
        if (!ft->params.n || !ft->params[0].isType)
          continue;
        CxxFunc* inst = tryInstConvOp(ft, to, l);
        if (inst && (!inst->isExplicit || allowExplicit)) {
          best = inst;
          break;
        }
      }
    }
    if (!best)
      return nullptr;
    Vec<Stmt*> pre;
    Expr* thisPtr = isLval(e) ? addrOf(e, types.ptr(from->ty)) : cxxBindRef(e, from->ty, true, pre, l);
    Vec<Expr*> none;
    Expr* res = cxxCallFunc(best, thisPtr, none, l);
    if (res->k == EK::Int && !from->fields.n)
      return res->ty->plain() == to ? res : cast(res, to);
    if (res->ty->plain() != to)
      res = cast(rv(res), to);
    return pre.n ? seq(pre, res) : res;
  }
  CStruct* inConvCtorFor = nullptr;
  Expr* cxxTryConvCtor(Expr* e, CStruct* to, bool allowExplicit, const Loc& l) {
    if (inConvCtorFor == to || e->ty->plain() == to->ty)
      return nullptr;
    needComplete(to->ty, l);
    CStruct* prevConv = inConvCtorFor;
    inConvCtorFor = to;
    bool lv = isLval(e), cs = (bool)e->cConst;
    bool ok = cxxHasConvCtor(to, e, lv, cs, allowExplicit);
    inConvCtorFor = prevConv;
    if (!ok)
      return nullptr;
    Vec<Expr*> args;
    args.push(e);
    return cxxTempConstruct(to, args, l);
  }
  Expr* cxxBindRef(Expr* arg, Type* targetTy, bool isConstRef, Vec<Stmt*>& pre, const Loc& l, bool isRvalRef = false,
                   bool extendLife = false) {
    targetTy = targetTy->plain();
    Type* from = arg->ty->plain();
    if (isRvalRef && arg->cXval) {
      Expr* ptr = arg->k == EK::Deref ? arg->a : (arg->k == EK::Name || arg->k == EK::Field || arg->k == EK::Index ? addrOf(arg, types.ptr(from)) : nullptr);
      if (ptr) {
        if (from == targetTy)
          return ptr;
        if (from->kind == Type::Struct && targetTy->kind == Type::Struct) {
          u64 off = 0;
          if (baseOffset((CStruct*)from->sd, (CStruct*)targetTy->sd, off))
            return cxxPtrAdjust(ptr, types.ptr(targetTy), (i64)off, l);
        }
      }
    }
    if (arg->k == EK::Name && arg->fn &&
        ((targetTy->kind == Type::Fn && from == types.ptr(targetTy)) ||
         (from == targetTy && !isRvalRef && !isConstRef)))
      return arg;
    if (isLval(arg)) {
      if (from == targetTy) {
        if (isRvalRef)
          cError(l, "cannot bind rvalue reference to lvalue");
        if (!isConstRef && arg->cConst)
          cError(l, "cannot bind non-const reference to const object");
        return addrOf(arg, types.ptr(targetTy));
      }
      if (from->kind == Type::Struct && targetTy->kind == Type::Struct) {
        u64 off = 0;
        if (baseOffset((CStruct*)from->sd, (CStruct*)targetTy->sd, off)) {
          if (isRvalRef)
            cError(l, "cannot bind rvalue reference to lvalue");
          if (!isConstRef && arg->cConst)
            cError(l, "cannot bind non-const reference to const object");
          return cxxPtrAdjust(addrOf(arg, types.ptr(from)), types.ptr(targetTy), (i64)off, l);
        }
      }
    }
    if (!isConstRef && !isRvalRef)
      cError(l, "cannot bind non-const reference to rvalue");
    Expr* val = convert(arg, targetTy, "reference binding");
    if (!extendLife && targetTy->kind == Type::Struct && ((CStruct*)targetTy->sd)->dtorFn) {
      cxxEnsureFuncDefined(((CStruct*)targetTy->sd)->dtorFn);
      return addrOf(val, types.ptr(targetTy));
    }
    Var* tmp = newVar(strtab.internf("__reftmp_%u", statics++), targetTy, l);
    tmp->mem = true;
    CStruct* rcs = targetTy->kind == Type::Struct ? (CStruct*)targetTy->sd : nullptr;
    if (extendLife && rcs &&
        ((rcs->moveCtor && !rcs->moveCtor->isDeleted) || (rcs->copyCtor && !rcs->copyCtor->isDeleted))) {
      pre.push(let(tmp, nullptr, l));
      Expr* src = deref(addrOf(val, types.ptr(targetTy)), l);
      src->cXval = true;
      Vec<Expr*> ca;
      ca.push(src);
      cxxConstruct(rcs, addrOf(nameOf(tmp, l), types.ptr(targetTy)), ca, l, pre);
    } else {
      pre.push(let(tmp, val, l));
    }
    if (extendLife && targetTy->kind == Type::Struct && ((CStruct*)targetTy->sd)->dtorFn) {
      Stmt* def = mkS(SK::Defer, l);
      def->then_ = cxxDestruct((CStruct*)targetTy->sd, addrOf(nameOf(tmp, l), types.ptr(targetTy)), l, false);
      pre.push(def);
    }
    return addrOf(nameOf(tmp, l), types.ptr(targetTy));
  }
  Expr* cxxEvalDefaultArg(const CxxParam& p, CxxFunc* cf = nullptr, const Loc& callLoc = {}) {
    u32 saved = at;
    CStruct* savedCls = curClass;
    CxxScope* savedNs = curNs;
    Loc savedSite = srcLocSite;
    if (!srcLocSite.line && callLoc.line)
      srcLocSite = callLoc;
    u32 mark = enter();
    if (cf) {
      if (cf->owner || cf->friendClass)
        curClass = cf->owner ? cf->owner : cf->friendClass;
      if (cf->scope)
        curNs = cf->scope;
      if (cf->owner && cf->owner->tmplBindings.n)
        for (const auto& b : cf->owner->tmplBindings)
          cxxBindTmplArg(b.first, b.second, cf->owner->loc);
      if (cf->tmplBindings.n)
        for (const auto& b : cf->tmplBindings)
          cxxBindTmplArg(b.first, b.second, cf->loc);
    }
    at = p.defStart;
    Expr* e = k() == T_LBRACE ? cxxBracedExpr(p.ty, loc()) : assignment();
    leave(mark);
    at = saved;
    curClass = savedCls;
    curNs = savedNs;
    srcLocSite = savedSite;
    return e;
  }
  bool cxxEvalConstCore(Func* f, const Vec<Expr*>* args, const Expr* topExpr, i64& out) const {
    if (f && (!f->body || !args || f->params.n != args->n))
      return false;
    struct CVal {
      i64 i = 0;
      const Expr* arr = nullptr;
      i64 off = 0;
      i32 obj = -1;
      bool valid = true;
    };
    struct State {
      Vec<Pair<u32, Pair<u64, CVal>>> fields;
      u32 nextObj = 1;
      u32 steps = 0;
      u32 callDepth = 0;
      i32 newObj() { return (i32)nextObj++; }
      void setField(u32 obj, u64 off, CVal v) {
        for (u32 i = 0; i < fields.n; i++)
          if (fields[i].first == obj && fields[i].second.first == off) {
            fields[i].second.second = v;
            return;
          }
        fields.push(makePair(obj, makePair(off, v)));
      }
      CVal getField(u32 obj, u64 off) const {
        for (u32 i = 0; i < fields.n; i++)
          if (fields[i].first == obj && fields[i].second.first == off)
            return fields[i].second.second;
        return CVal{};
      }
    };
    struct Frame {
      Vec<Pair<Var*, CVal>> env;
      u8 flow = 0;  // 0=normal, 1=return, 2=break, 3=continue
      CVal ret;
      i32 sretObj = -1;
    };
    State st;
    auto getVar = [](Frame& fr, Var* v, CVal& val) -> bool {
      for (u32 i = fr.env.n; i-- > 0;)
        if (fr.env[i].first == v) {
          if (!fr.env[i].second.valid)
            return false;
          val = fr.env[i].second;
          return true;
        }
      if (v && v->global && v->value) {
        if (v->value->k == EK::Int || v->value->k == EK::Bool) {
          val = CVal{(i64)v->value->ival, nullptr, 0};
          return true;
        }
        if (v->value->k == EK::Str || v->value->k == EK::ArrayLit) {
          val = CVal{0, v->value, 0};
          return true;
        }
      }
      return false;
    };
    auto setVar = [](Frame& fr, Var* v, CVal val) -> bool {
      for (u32 i = fr.env.n; i-- > 0;)
        if (fr.env[i].first == v) {
          fr.env[i].second = val;
          return true;
        }
      return false;
    };
    auto readElem = [&](const Expr* arr, i64 idx, Type* ety, CVal& val) -> bool {
      if (!arr || idx < 0)
        return false;
      if (arr->k == EK::Str) {
        u32 len = strtab.len(arr->sym);
        if ((u64)idx > len)
          return false;
        u8 ch = (u64)idx < len ? (u8)S(arr->sym)[idx] : 0;
        val = CVal{ety && ety->sign ? (i64)(i8)ch : (i64)ch, nullptr, 0};
        return true;
      }
      if (arr->k == EK::ArrayLit && (u64)idx < arr->args.n) {
        Expr* el = arr->args[(u32)idx];
        if (el->k == EK::Int || el->k == EK::Bool) {
          val = CVal{(i64)el->ival, nullptr, 0};
          return true;
        }
        if (el->k == EK::StructLit || el->k == EK::ArrayLit || el->k == EK::Str) {
          val = CVal{0, el, 0};
          return true;
        }
      }
      return false;
    };
    auto evalE = [&](auto& selfE, auto& selfS, Frame& fr, const Expr* e, CVal& val) -> bool {
      if (!e || ++st.steps > 100000)
        return false;
      switch (e->k) {
      case EK::Int:
      case EK::Bool: val = CVal{(i64)e->ival, nullptr, 0}; return true;
      case EK::Null: val = CVal{0, nullptr, 0}; return true;
      case EK::Str:
      case EK::ArrayLit: val = CVal{0, e, 0}; return true;
      case EK::Name: return getVar(fr, e->var, val);
      case EK::AddrOf:
        if (e->a && (e->a->k == EK::Str || e->a->k == EK::ArrayLit)) {
          val = CVal{0, e->a, 0};
          return true;
        }
        if (e->a && e->a->k == EK::Name) {
          if (!getVar(fr, e->a->var, val))
            return false;
          if (!val.arr && val.obj < 0) {
            i32 oid = st.newObj();
            st.setField((u32)oid, 0, val);
            val = CVal{0, nullptr, 0, oid};
          }
          return true;
        }
        if (e->a && e->a->k == EK::Index) {
          CVal b, idx;
          if (!selfE(selfE, selfS, fr, e->a->a, b) || !selfE(selfE, selfS, fr, e->a->b, idx))
            return false;
          val = CVal{0, b.arr, b.off + idx.i, b.obj};
          return true;
        }
        if (e->a && e->a->k == EK::Field) {
          CVal b;
          if (!selfE(selfE, selfS, fr, e->a->a, b) || b.obj < 0)
            return false;
          val = CVal{0, nullptr, b.off + (i64)e->a->ival, b.obj};
          return true;
        }
        return false;
      case EK::Deref: {
        CVal p;
        if (!selfE(selfE, selfS, fr, e->a, p))
          return false;
        if (e->ty->plain()->kind == Type::Array || e->ty->plain()->kind == Type::Struct) {
          val = p;
          return true;
        }
        if (!p.arr && p.obj >= 0) {
          val = st.getField((u32)p.obj, (u64)p.off);
          return true;
        }
        return readElem(p.arr, p.off, e->ty->plain(), val);
      }
      case EK::Index: {
        CVal b, idx;
        if (!selfE(selfE, selfS, fr, e->a, b) || !selfE(selfE, selfS, fr, e->b, idx))
          return false;
        return readElem(b.arr, b.off + idx.i, e->ty->plain(), val);
      }
      case EK::Field: {
        CVal b;
        if (!selfE(selfE, selfS, fr, e->a, b))
          return false;
        if (b.obj >= 0) {
          val = st.getField((u32)b.obj, (u64)(b.off + (i64)e->ival));
          return true;
        }
        if (!b.arr || b.arr->k != EK::StructLit)
          return false;
        Type* st_ = e->a->ty->plain();
        if (st_->kind == Type::Ptr)
          st_ = st_->elem->plain();
        if (st_->kind != Type::Struct)
          return false;
        const StructDecl* sd = st_->sd;
        for (u32 fi = 0; fi < sd->fields.n && fi < b.arr->args.n; fi++)
          if (sd->fields[fi].off == e->ival)
            return selfE(selfE, selfS, fr, b.arr->args[fi], val);
        return false;
      }
      case EK::Call: {
        if (e->builtin == BI_SRET_ADDR) {
          if (fr.sretObj < 0)
            fr.sretObj = st.newObj();
          val = CVal{0, nullptr, 0, fr.sretObj};
          return true;
        }
        if (e->fn &&
            (std::string_view(S(e->fn->name)) == "strlen" ||
             std::string_view(S(e->fn->name)) == "__builtin_strlen" ||
             std::string_view(S(e->fn->name)) == "wcslen" ||
             std::string_view(S(e->fn->name)) == "__builtin_wcslen") &&
            e->args.n == 1) {
          CVal a0;
          if (!selfE(selfE, selfS, fr, e->args[0], a0) || !a0.arr)
            return false;
          if (a0.arr->k == EK::Str) {
            i64 len = (i64)strtab.len(a0.arr->sym) - a0.off;
            val = CVal{len >= 0 ? len : 0, nullptr, 0};
            return true;
          }
          if (a0.arr->k == EK::ArrayLit) {
            i64 len = 0;
            for (u32 wi = (u32)(a0.off >= 0 ? a0.off : 0); wi < a0.arr->args.n; wi++, len++)
              if (a0.arr->args[wi]->k == EK::Int && a0.arr->args[wi]->ival == 0)
                break;
            val = CVal{len, nullptr, 0};
            return true;
          }
          return false;
        }
        if (!e->fn || !e->fn->body || e->fn->params.n != e->args.n || st.callDepth >= 64)
          return false;
        Frame child;
        if (e->ty->plain()->kind == Type::Struct)
          child.sretObj = st.newObj();
        for (u32 i = 0; i < e->args.n; i++) {
          CVal av;
          if (!selfE(selfE, selfS, fr, e->args[i], av))
            av.valid = false;
          child.env.push(makePair(e->fn->params[i].var, av));
        }
        st.callDepth++;
        bool ok = selfS(selfS, selfE, child, e->fn->body, nullptr);
        st.callDepth--;
        if (!ok)
          return false;
        if (e->ty->plain()->kind == Type::Void) {
          val = CVal{};
          return true;
        }
        if (child.flow != 1)
          return false;
        val = child.ret;
        return true;
      }
      case EK::Cast: {
        CVal a;
        if (!selfE(selfE, selfS, fr, e->a, a))
          return false;
        if (e->ty->plain()->kind == Type::Bool) {
          val = CVal{(a.arr || a.obj >= 0 || a.i != 0) ? 1 : 0, nullptr, 0};
          return true;
        }
        if (a.arr || a.obj >= 0) {
          val = a;
          return true;
        }
        val = CVal{(i64)wrap((u64)a.i, e->ty->plain()), nullptr, 0};
        return true;
      }
      case EK::Unary: {
        CVal a;
        if (!selfE(selfE, selfS, fr, e->a, a))
          return false;
        Type* ty = e->ty->plain();
        if (e->op == T_MINUS)
          val = CVal{(i64)wrap((u64)-a.i, ty), nullptr, 0};
        else if (e->op == T_TILDE)
          val = CVal{(i64)wrap(~(u64)a.i, ty), nullptr, 0};
        else if (e->op == T_BANG)
          val = CVal{(!a.arr && a.obj < 0 && a.i == 0) ? 1 : 0, nullptr, 0};
        else if (e->op == T_PLUS)
          val = a;
        else
          return false;
        return true;
      }
      case EK::Binary: {
        CVal a;
        if (!selfE(selfE, selfS, fr, e->a, a))
          return false;
        if (e->op == T_ANDAND) {
          if (!a.i) {
            val = CVal{0, nullptr, 0};
            return true;
          }
          CVal b;
          if (!selfE(selfE, selfS, fr, e->b, b))
            return false;
          val = CVal{b.i != 0 ? 1 : 0, nullptr, 0};
          return true;
        }
        if (e->op == T_OROR) {
          if (a.i) {
            val = CVal{1, nullptr, 0};
            return true;
          }
          CVal b;
          if (!selfE(selfE, selfS, fr, e->b, b))
            return false;
          val = CVal{b.i != 0 ? 1 : 0, nullptr, 0};
          return true;
        }
        CVal b;
        if (!selfE(selfE, selfS, fr, e->b, b))
          return false;
        Type* at = e->a->ty->plain();
        Type* ty = e->ty->plain();
        bool sg = at->sign;
        u64 ua = (u64)a.i, ub = (u64)b.i, r = 0;
        switch (e->op) {
        case T_PLUS:
          if (a.arr) {
            val = CVal{0, a.arr, a.off + b.i};
            return true;
          }
          r = ua + ub;
          break;
        case T_MINUS: r = ua - ub; break;
        case T_STAR: r = ua * ub; break;
        case T_SLASH:
          if (!ub)
            return false;
          r = sg ? (u64)(a.i / b.i) : ua / ub;
          break;
        case T_PERCENT:
          if (!ub)
            return false;
          r = sg ? (u64)(a.i % b.i) : ua % ub;
          break;
        case T_AMP: r = ua & ub; break;
        case T_PIPE: r = ua | ub; break;
        case T_CARET: r = ua ^ ub; break;
        case T_SHL: r = ua << (ub & 63); break;
        case T_SHR: r = sg ? (u64)(a.i >> (ub & 63)) : (ua >> (ub & 63)); break;
        case T_EQ: {
          bool eq = (a.arr || b.arr)             ? (a.arr == b.arr && a.off == b.off)
                    : (a.obj >= 0 || b.obj >= 0) ? (a.obj == b.obj && a.off == b.off)
                                                 : (a.i == b.i);
          val = CVal{eq ? 1 : 0, nullptr, 0};
          return true;
        }
        case T_NE: {
          bool eq = (a.arr || b.arr)             ? (a.arr == b.arr && a.off == b.off)
                    : (a.obj >= 0 || b.obj >= 0) ? (a.obj == b.obj && a.off == b.off)
                                                 : (a.i == b.i);
          val = CVal{!eq ? 1 : 0, nullptr, 0};
          return true;
        }
        case T_LT: val = CVal{(sg ? a.i < b.i : ua < ub) ? 1 : 0, nullptr, 0}; return true;
        case T_LE: val = CVal{(sg ? a.i <= b.i : ua <= ub) ? 1 : 0, nullptr, 0}; return true;
        case T_GT: val = CVal{(sg ? a.i > b.i : ua > ub) ? 1 : 0, nullptr, 0}; return true;
        case T_GE: val = CVal{(sg ? a.i >= b.i : ua >= ub) ? 1 : 0, nullptr, 0}; return true;
        default: return false;
        }
        val = CVal{(i64)wrap(r, ty), nullptr, 0};
        return true;
      }
      case EK::Block:
      case EK::If: {
        if (!e->st)
          return false;
        return selfS(selfS, selfE, fr, e->st, &val);
      }
      default: return false;
      }
    };
    auto evalS = [&](auto& selfS, auto& selfE, Frame& fr, const Stmt* s, CVal* tailOut) -> bool {
      if (!s || ++st.steps > 100000)
        return false;
      switch (s->k) {
      case SK::Defer: return true;
      case SK::Assign: {
        if (!s->lhs)
          return false;
        CVal b;
        if (!selfE(selfE, selfS, fr, s->e, b))
          return false;
        if (s->lhs->k == EK::Name)
          return setVar(fr, s->lhs->var, b);
        if (s->lhs->k == EK::Field) {
          CVal base;
          if (!selfE(selfE, selfS, fr, s->lhs->a, base) || base.obj < 0)
            return false;
          st.setField((u32)base.obj, (u64)(base.off + (i64)s->lhs->ival), b);
          return true;
        }
        return false;
      }
      case SK::Block: {
        u32 mark = fr.env.n;
        for (u32 i = 0; i < s->body.n; i++) {
          CVal tv;
          bool isTail = tailOut && i + 1 == s->body.n;
          if (!selfS(selfS, selfE, fr, s->body[i], isTail ? tailOut : &tv))
            return false;
          if (fr.flow)
            break;
        }
        fr.env.n = mark;
        return true;
      }
      case SK::Let: {
        CVal v;
        if (s->e) {
          if (!selfE(selfE, selfS, fr, s->e, v))
            return false;
        } else if (s->var && s->var->ty->plain()->kind == Type::Struct) {
          v.obj = st.newObj();
        }
        fr.env.push(makePair(s->var, v));
        return true;
      }
      case SK::Expr: {
        CVal v;
        if (!selfE(selfE, selfS, fr, s->e, v))
          return false;
        if (tailOut && s->tail)
          *tailOut = v;
        return true;
      }
      case SK::Return: {
        CVal v;
        if (s->e && !selfE(selfE, selfS, fr, s->e, v))
          return false;
        fr.ret = v;
        fr.flow = 1;
        return true;
      }
      case SK::Break: fr.flow = 2; return true;
      case SK::Continue: fr.flow = 3; return true;
      case SK::If: {
        CVal c;
        if (!selfE(selfE, selfS, fr, s->e, c))
          return false;
        if (c.arr || c.obj >= 0 || c.i)
          return selfS(selfS, selfE, fr, s->then_, tailOut);
        if (s->else_)
          return selfS(selfS, selfE, fr, s->else_, tailOut);
        return true;
      }
      case SK::While: {
        for (;;) {
          CVal c;
          if (!selfE(selfE, selfS, fr, s->e, c))
            return false;
          if (!c.i)
            break;
          if (!selfS(selfS, selfE, fr, s->then_, nullptr))
            return false;
          if (fr.flow == 1)
            return true;
          if (fr.flow == 2) {
            fr.flow = 0;
            break;
          }
          if (fr.flow == 3)
            fr.flow = 0;
          if (s->else_ && !selfS(selfS, selfE, fr, s->else_, nullptr))
            return false;
        }
        return true;
      }
      default: return false;
      }
    };
    Frame fr;
    if (f) {
      for (u32 i = 0; i < args->n; i++) {
        CVal av;
        if (!evalE(evalE, evalS, fr, (*args)[i], av))
          av.valid = false;
        fr.env.push(makePair(f->params[i].var, av));
      }
      if (!evalS(evalS, evalE, fr, f->body, nullptr) || fr.flow != 1)
        return false;
      out = fr.ret.i;
      return true;
    }
    CVal res;
    if (!evalE(evalE, evalS, fr, topExpr, res) || res.arr || res.obj >= 0)
      return false;
    out = res.i;
    return true;
  }
  bool cxxEvalConstFunc(Func* f, const Vec<Expr*>& args, i64& out) const {
    return cxxEvalConstCore(f, &args, nullptr, out);
  }
  bool cxxEvalConstExpr(const Expr* e, i64& out) const { return cxxEvalConstCore(nullptr, nullptr, e, out); }
  void cxxEnsureFuncDefined(CxxFunc* cf) {
    if (!cf)
      return;
    if (!unevalDepth || cf->autoRet) {
      if (!cf->defined && cf->isDefaulted && (cf->owner || cf->friendClass))
        cxxEmitDefaultedFn(cf->owner ? cf->owner : cf->friendClass, cf);
      else if (!cf->defined && (cf->bodyTok || cf->initListTok) && cf->isTmplInst)
        cxxDefineTmplFuncBody(cf);
      else if (!cf->defined && (cf->bodyTok || cf->initListTok) &&
               (cf->owner || cf->friendClass || cf->autoRet))
        cxxInstantiateClassTmplMethod(cf);
    }
    if (cf->fn)
      addFunc(cf->fn);
  }
  Expr* cxxCallFunc(CxxFunc* cf, Expr* thisPtr, const Vec<Expr*>& rawArgs, const Loc& l, bool nonVirtual = false) {
    if (cf->isDeleted)
      cError(l, "use of deleted function '%s'", S(cf->name));
    if (!unevalDepth || cf->autoRet) {
      if (!cf->defined && cf->isDefaulted && (cf->owner || cf->friendClass))
        cxxEmitDefaultedFn(cf->owner ? cf->owner : cf->friendClass, cf);
      else if (!cf->defined && (cf->bodyTok || cf->initListTok) && cf->isTmplInst)
        cxxDefineTmplFuncBody(cf);
      else if (!cf->defined && (cf->bodyTok || cf->initListTok) &&
               (cf->owner || cf->friendClass || cf->autoRet))
        cxxInstantiateClassTmplMethod(cf);
    }
    if (!cf->retRef && !cf->isVirtual && cf->defined && cf->fn && cf->fn->body &&
        cf->fn->body->k == SK::Block && cf->fn->body->body.n >= 1 && cf->fn->body->body[0]->k == SK::Return &&
        cf->fn->body->body[0]->e &&
        (!rawArgs.n || std::string_view(S(cf->name)) == "__is_complete_or_unbounded")) {
      Expr* re = fold(cf->fn->body->body[0]->e);
      if (re->k == EK::Int) {
        Expr* r = num(re->ival, cf->retTy->plain(), l);
        r->cRank = cf->retRank;
        return r;
      }
    }
    Vec<Stmt*> pre;
    Vec<Stmt*> post;
    Vec<Expr*> av;
    Vec<Type*> ts;
    Expr* recvPtr = nullptr;
    if (cf->owner && cf->member != MK_STATIC) {
      Type* wantPtr = types.ptr(cf->owner->ty);
      Expr* tp = thisPtr;
      if (tp->ty->plain() != wantPtr) {
        u64 off = 0;
        if (tp->ty->plain()->kind == Type::Ptr && tp->ty->plain()->elem->plain()->kind == Type::Struct &&
            baseOffset((CStruct*)tp->ty->plain()->elem->plain()->sd, cf->owner, off))
          tp = cxxPtrAdjust(tp, wantPtr, (i64)off, l);
        else
          tp = retype(tp, wantPtr);
      }
      if (cf->isVirtual && !nonVirtual) {
        Var* pv = newVar(strtab.internf("__vthis_%u", statics++), wantPtr, l);
        pre.push(let(pv, tp, l));
        recvPtr = nameOf(pv, l);
        av.push(nameOf(pv, l));
      } else {
        av.push(tp);
      }
      ts.push(wantPtr);
    }
    u32 np = cf->params.n;
    u32 totalArgs = rawArgs.n < np ? np : rawArgs.n;
    for (u32 i = 0; i < totalArgs; i++) {
      Expr* a = i < rawArgs.n ? rawArgs[i] : cxxEvalDefaultArg(cf->params[i], cf, l);
      if (i < np) {
        const CxxParam& p = cf->params[i];
        if (a->k == EK::Block && !a->st && a->ty->kind == Type::Void) {
          TokPos sv = savePos();
          at = (u32)a->ival;
          a = cxxBracedExpr(p.ty, a->loc);
          restorePos(sv);
        }
        if (a->k == EK::Name && a->ty->kind == Type::Void) {
          if (Ent* ts = getExprTmplSet(a)) {
            if (CxxFunc* rf = cxxResolveTmplFnPtr(ts, p.ty, a->loc)) {
              addFunc(rf->fn);
              if (rf->fn->pub) {
                Extern* g = ext(rf->fn->name);
                if (!g->used)
                  g->useLoc = a->loc;
                g->used = true;
              }
              Expr* fe = mk(EK::Name, rf->fn->ty, a->loc);
              fe->fn = rf->fn;
              a = fe;
            }
          }
        }
        if (p.isRef) {
          a = cxxBindRef(a, p.ty, p.isConst, pre, l, p.isRvalRef);
          ts.push(types.ptr(p.ty->plain()));
        } else if (cxxIsNonTrivialByVal(p.ty)) {
          CStruct* pcs = (CStruct*)p.ty->plain()->sd;
          Var* atmp = newVar(strtab.internf("__arg_%u", statics++), pcs->ty, l);
          atmp->mem = true;
          pre.push(let(atmp, nullptr, l));
          Expr* aAddr = addrOf(nameOf(atmp, l), types.ptr(pcs->ty));
          bool noCopyMove =
              (!pcs->copyCtor || pcs->copyCtor->isDeleted) && (!pcs->moveCtor || pcs->moveCtor->isDeleted);
          if (a->ty->plain() == pcs->ty && noCopyMove && (!isLval(a) || a->cXval || a->k == EK::Block)) {
            pre.push(store(deref(aAddr, l), rv(a)));
          } else {
            Vec<Expr*> cargs;
            cargs.push(a);
            cxxConstruct(pcs, aAddr, cargs, l, pre);
          }
          if (pcs->dtorFn) {
            cxxEnsureFuncDefined(pcs->dtorFn);
            post.push(cxxDestruct(pcs, addrOf(nameOf(atmp, l), types.ptr(pcs->ty)), l, false));
          }
          a = addrOf(nameOf(atmp, l), types.ptr(pcs->ty));
          ts.push(types.ptr(pcs->ty));
        } else {
          a = convert(a, p.ty, "argument");
          ts.push(p.ty->plain());
        }
      } else {
        a = promote(a);
        if (a->ty->plain() == types.tf32)
          a = cast(a, types.tf64);
        ts.push(a->ty->plain());
      }
      av.push(a);
    }
    Type* astRet = cf->retRef ? types.ptr(cf->retTy->plain()) : cf->retTy->plain();
    if (!cf->isVariadic && cf->fn && cf->fn->ty && cf->fn->ty->params.n == ts.n) {
      bool needRefresh = false;
      for (u32 ti = 0; ti < ts.n; ti++)
        if (ts[ti]->kind == Type::Ptr && cf->fn->ty->params[ti]->kind == Type::Struct)
          needRefresh = true;
      if (needRefresh)
        cf->fn->ty = types.fn(cf->fn->ret, ts);
    }
    if (astRet->kind != Type::Void)
      needComplete(astRet, l);
    if (!cf->retRef && astRet->kind == Type::Struct && ((CStruct*)astRet->sd)->dtorFn)
      cxxEnsureFuncDefined(((CStruct*)astRet->sd)->dtorFn);
    if (!(cf->isVirtual && !nonVirtual && recvPtr)) {
      addFunc(cf->fn);
      if (cf->fn->pub) {
        Extern* g = ext(cf->fn->name);
        if (!g->used)
          g->useLoc = l;
        g->used = true;
      }
    }
    // Constant-evaluate constexpr function calls at compile time
    if (cf->isConstexpr && cf->fn && cf->fn->body && !pre.n && !cf->retRef &&
        (astRet->isInt() || astRet->kind == Type::Bool)) {
      i64 cval = 0;
      if (cxxEvalConstFunc(cf->fn, av, cval))
        return num((u64)cval, astRet, l);
    }
    Expr* e = mk(EK::Call, astRet, l);
    if (cf->isVirtual && !nonVirtual && recvPtr) {
      // Load vptr at cf->owner->vptrOff, index cf->vslot, cast to function pointer
      Type* pu8 = types.ptr(types.tu8);
      Type* vtblPtrTy = types.ptr(pu8);
      Expr* vpLoc = recvPtr;
      if (cf->owner->vptrOff) {
        Expr* rBase = av[0];
        if (rBase->k != EK::Name) {
          Var* rtmp = newVar(strtab.internf("__vrec_%u", statics++), rBase->ty, l);
          pre.push(let(rtmp, rBase, l));
          rBase = nameOf(rtmp, l);
        }
        vpLoc = advance(retype(rBase, pu8), num(cf->owner->vptrOff, tintptr(), l), false, l);
        av[0] = retype(vpLoc, ts[0]);
      }
      Expr* vp = deref(retype(vpLoc, types.ptr(vtblPtrTy)), l);
      vp->ro = true;
      Expr* slot = index(vp, num(cf->vslot, types.ti64, l), l);
      slot->ro = true;
      Type* callFnTy = types.fn(astRet, ts);
      e->a = retype(slot, callFnTy);
    } else if (cf->isVariadic) {
      varArgs(av, ts, np + (cf->owner && cf->member != MK_STATIC ? 1u : 0u), l);
      Type* callFnTy = types.fn(astRet, ts);
      if (!cf->fn->checked && cf->fn->pub)
        e->fn = variant(cf->fn, callFnTy);
      else {
        Expr* fnExpr = mk(EK::Name, cf->fn->ty, l);
        fnExpr->fn = cf->fn;
        e->a = retype(fnExpr, callFnTy);
      }
    } else {
      e->fn = cf->fn;
    }
    e->args = A.slice(av);
    Expr* res = cf->retRef ? deref(e, l) : e;
    if (cf->retRank)
      res->cRank = cf->retRank;
    if (cf->retPtrConst)
      res->cPtrConst = true;
    if (cf->retEnumScope)
      setExprEnum(res, cf->retEnumScope->name);
    if (cf->retRef) {
      if (cf->retConst)
        res->cConst = true;
      if (cf->retRvalRef)
        res->cXval = true;
    }
    if (pre.n || post.n) {
      if (cf->retRef) {
        // Keep reference lvalue by storing pointer in temp before dereferencing outside seq
        Var* rp = newVar(strtab.internf("__retref_%u", statics++), astRet, l);
        pre.push(let(rp, e, l));
        for (u32 pi = post.n; pi-- > 0;)
          pre.push(post[pi]);
        Expr* blk = seq(pre, nameOf(rp, l));
        Expr* d = deref(blk, l);
        d->cConst = cf->retConst;
        d->cXval = cf->retRvalRef;
        if (cf->retRank)
          d->cRank = cf->retRank;
        if (cf->retEnumScope)
          setExprEnum(d, cf->retEnumScope->name);
        return d;
      }
      if (post.n) {
        if (astRet->kind == Type::Void) {
          pre.push(effect(e));
          for (u32 pi = post.n; pi-- > 0;)
            pre.push(post[pi]);
          Stmt* b = mkS(SK::Block, l);
          b->body = A.slice(pre);
          Expr* be = mk(EK::Block, types.tvoid, l);
          be->st = b;
          return be;
        }
        Var* rvTmp = newVar(strtab.internf("__callres_%u", statics++), astRet, l);
        if (astRet->kind == Type::Struct)
          rvTmp->mem = true;
        pre.push(let(rvTmp, e, l));
        for (u32 pi = post.n; pi-- > 0;)
          pre.push(post[pi]);
        Expr* rvRef = nameOf(rvTmp, l);
        if (cf->retRank)
          rvRef->cRank = cf->retRank;
        if (cf->retPtrConst)
          rvRef->cPtrConst = true;
        if (cf->retEnumScope)
          setExprEnum(rvRef, cf->retEnumScope->name);
        return seq(pre, rvRef);
      }
      Expr* sr = seq(pre, res);
      if (cf->retEnumScope)
        setExprEnum(sr, cf->retEnumScope->name);
      return sr;
    }
    return res;
  }
  struct CxxMemInit {
    static constexpr bool relocatable = true;
    Sym name = 0;
    bool isBase = false;
    bool braced = false;
    Vec<Expr*> args;
    Loc loc;
  };
  void cxxDefineFunc(CxxFunc* cf, bool hasInitList = false) {
    Func* f = cf->fn;
    Extern* x = f->pub ? ext(f->name) : nullptr;
    if (cf->defined || f->checked || (x && x->defined))
      cError(cf->loc, "redefinition of '%s'", S(cf->name));
    cf->defined = true;
    if (x)
      x->defined = true;
    Type* ft = f->ty;
    if (cf->isVariadic) {
      if (T.cc != CC_SYSV_X64 && T.cc != CC_AAPCS64)
        cError(cf->loc, "definitions of functions with '...' are not supported yet");
      f->variadic = true;
      Vec<Type*> fixed;
      for (u32 k = 0; k + 1 < ft->params.n; k++)
        fixed.push(ft->params[k]);
      ft = types.fn(ft->elem, fixed);
      f->ty = ft;
    }
    f->checked = true;
    addFunc(f);
    addHooks(f, cf->hooks, cf->loc);
    SavedFnState sv(*this, false, true);

    fn = f;
    curCxxFn = cf;
    curClass = cf->owner ? cf->owner : cf->friendClass;
    thisVar = nullptr;
    thisConst = cf->isConstMethod;
    if (cf->scope) {
      CxxScope* ns = cf->scope;
      while (ns && ns->isClass)
        ns = ns->parent;
      if (ns)
        curNs = ns;
    }

    u32 mark = enter();
    fnBaseDepth = depth;
    Vec<Param> ps;
    if (cf->owner && cf->member != MK_STATIC) {
      Type* thisTy = types.ptr(cf->owner->ty);
      Var* tv = newVar(strtab.intern("this"), thisTy, cf->loc);
      tv->param = true;
      tv->mut = false;
      thisVar = tv;
      Param q;
      q.name = tv->name;
      q.loc = cf->loc;
      q.var = tv;
      ps.push(q);
    }
    bool refreshFnTy = false;
    for (const CxxParam& cp : cf->params) {
      bool byPtr = cxxByHiddenPtr(cp);
      if (byPtr && !cp.isRef)
        refreshFnTy = true;
      Type* pty = byPtr ? types.ptr(cp.ty->plain()) : cp.ty->plain();
      needComplete(pty, cp.loc);
      noLongDouble(pty, cp.loc);
      Var* v = newVar(cp.name, pty, cp.loc);
      v->param = true;
      v->mut = byPtr ? false : !cp.isConst;
      Param q;
      q.name = cp.name;
      q.loc = cp.loc;
      q.var = v;
      ps.push(q);
      if (cp.name) {
        Ent* e = bind(cp.name, Ent::Var_, cp.ty, cp.loc);
        e->var = v;
        e->isRef = byPtr;
        e->isRvalRef = cp.isRvalRef;
        e->cnst = cp.isConst;
        e->ptrConst = cp.ptrConst;
        e->rank = cp.rank;
        e->enumScope = cp.enumScope;
        if (cp.packName) {
          Ent* vp = get(names, cp.packName);
          if (!vp || vp->k != Ent::ValPack || vp->depth != depth) {
            vp = bind(cp.packName, Ent::ValPack, types.tvoid, cp.loc);
            vp->valPack = A.make<Vec<Ent*>>();
          }
          vp->valPack->push(e);
        }
      }
    }
    for (Sym ep : cf->emptyPacks) {
      Ent* vp = bind(ep, Ent::ValPack, types.tvoid, cf->loc);
      vp->valPack = A.make<Vec<Ent*>>();
    }
    f->params = A.slice(ps);
    if (refreshFnTy && f->ty) {
      Vec<Type*> fpt;
      for (const Param& q : ps)
        fpt.push(q.var->ty);
      if (cf->isVariadic)
        fpt.push(tdots);
      f->ty = types.fn(f->ret, fpt);
    }

    Vec<Stmt*> prologue;
    if (cf->member == MK_CTOR && cf->owner) {
      // Parse optional member initializer list: : Base(args), m1(v1), ...
      Vec<CxxMemInit> minits;
      if (hasInitList && accept(T_COLON)) {
        do {
          CxxMemInit mi;
          mi.loc = loc();
          accept(C_DCOLON);
          mi.name = ident("member or base class name");
          if (k() == T_LT)
            at = skipAngleBrackets(at);
          while (accept(C_DCOLON)) {
            mi.name = ident("member or base class name");
            if (k() == T_LT)
              at = skipAngleBrackets(at);
          }
          for (const CStruct::BaseSub& bs : cf->owner->cxxBases)
            if (mi.name == bs.base->name) {
              mi.isBase = true;
              break;
            }
          if (!mi.isBase) {
            if (Ent* te = cxxLookupName(mi.name);
                te && te->k == Ent::Typedef && te->ty && te->ty->plain()->kind == Type::Struct) {
              CStruct* resolved = (CStruct*)te->ty->plain()->sd;
              for (const CStruct::BaseSub& bs : cf->owner->cxxBases)
                if (bs.base == resolved) {
                  mi.name = bs.base->name;
                  mi.isBase = true;
                  break;
                }
            }
          }
          bool braced = accept(T_LBRACE);
          if (!braced)
            expect(T_LPAREN);
          mi.braced = braced;
          u16 endTok = braced ? T_RBRACE : T_RPAREN;
          cxxParseArgList(mi.args, nullptr, nullptr, endTok);
          expect(endTok);
          minits.push(std::move(mi));
        } while (accept(T_COMMA));
      }
      // Check for C++11 delegating constructor: : ClassName(args)
      bool isDelegating = false;
      if (minits.n == 1 && !minits[0].isBase) {
        Sym dname = minits[0].name;
        if (dname == cf->owner->name || (cf->owner->tmpl && dname == cf->owner->tmpl->name))
          isDelegating = true;
        else if (Ent* te = cxxLookupName(dname);
                 te && te->k == Ent::Typedef && te->ty && te->ty->plain()->kind == Type::Struct &&
                 (CStruct*)te->ty->plain()->sd == cf->owner)
          isDelegating = true;
      }
      if (isDelegating) {
        cxxConstruct(cf->owner, nameOf(thisVar, cf->loc), minits[0].args, minits[0].loc, prologue, false,
                     minits[0].braced);
      } else {
        // 1. Construct base class subobjects
        for (const CStruct::BaseSub& bs : cf->owner->cxxBases) {
          CStruct* base = bs.base;
          Expr* basePtr = cxxPtrAdjust(nameOf(thisVar, cf->loc), types.ptr(base->ty), (i64)bs.off, cf->loc);
          Vec<Expr*> bargs;
          bool foundBase = false;
          bool baseBraced = false;
          for (const CxxMemInit& mi : minits)
            if (mi.isBase && mi.name == base->name) {
              for (Expr* a : mi.args)
                bargs.push(a);
              foundBase = true;
              baseBraced = mi.braced;
              break;
            }
          if (foundBase || base->defCtor || base->ctorTmpls.n || base->hasVptr)
            cxxConstruct(base, basePtr, bargs, cf->loc, prologue, true, baseBraced);
        }
        // 2. Initialize vtable pointers
        cxxInitVptrs(cf->owner, thisVar, prologue, cf->loc);
        // 3. Initialize members in declaration order
        for (const Member_& mb : cf->owner->members) {
          if (!mb.name) {
            if (mb.ty->plain()->kind == Type::Struct) {
              CStruct* anon = (CStruct*)mb.ty->plain()->sd;
              for (const Member_& sub : anon->members) {
                const CxxMemInit* sfound = nullptr;
                for (const CxxMemInit& mi : minits)
                  if (!mi.isBase && mi.name == sub.name) {
                    sfound = &mi;
                    break;
                  }
                if (!sub.name && sub.isBit)
                  continue;
                Expr* sfld = sub.isBit ? bitMember(field(nameOf(thisVar, cf->loc), mb.ty, mb.off, cf->loc), sub, false, cf->loc)
                                       : field(nameOf(thisVar, cf->loc), sub.ty, mb.off + sub.off, cf->loc);
                if (sfound) {
                  if (sub.ty->plain()->kind == Type::Struct) {
                    cxxConstruct((CStruct*)sub.ty->plain()->sd, addrOf(sfld, types.ptr(sub.ty->plain())),
                                 const_cast<Vec<Expr*>&>(sfound->args), sfound->loc, prologue, false, sfound->braced);
                  } else {
                    Expr* iv = sfound->args.n ? convert(sfound->args[0], sub.ty, "member initializer") : zero(sub.ty, sfound->loc);
                    prologue.push(store(sfld, iv));
                  }
                } else if (sub.defInitTok) {
                  cxxEmitMemberDefInit(sub, sfld, prologue, cf->loc);
                }
              }
            }
            continue;
          }
          if (isSynthMember(mb.name))
            continue;
          const CxxMemInit* found = nullptr;
          for (const CxxMemInit& mi : minits)
            if (!mi.isBase && mi.name == mb.name) {
              found = &mi;
              break;
            }
          Expr* fld = memberField(nameOf(thisVar, cf->loc), mb, cf->loc);
          if (found) {
            if (mb.isRef) {
              if (found->args.n != 1)
                cError(found->loc, "reference member '%s' requires one initializer", S(mb.name));
              Expr* rptr = cxxBindRef(found->args[0], mb.ty, mb.isConst, prologue, found->loc, mb.isRvalRef);
              prologue.push(store(fld, rptr));
            } else if (mb.ty->plain()->kind == Type::Struct) {
              cxxConstruct((CStruct*)mb.ty->plain()->sd, addrOf(fld, types.ptr(mb.ty->plain())), const_cast<Vec<Expr*>&>(found->args), found->loc, prologue, false, found->braced);
            } else if (mb.ty->plain()->kind == Type::Array) {
              Type* aty = mb.ty->plain();
              Type* ety = aty->elem->plain();
              for (u64 ai = 0; ai < aty->len; ai++) {
                Expr* ef = index(memberField(nameOf(thisVar, cf->loc), mb, cf->loc), num(ai, types.ti64, found->loc), found->loc);
                if (ai < found->args.n) {
                  Expr* a = found->args[(u32)ai];
                  if (a->k == EK::Block && !a->st && a->ty->kind == Type::Void) {
                    TokPos sv = savePos();
                    at = (u32)a->ival;
                    a = cxxBracedExpr(ety, a->loc);
                    restorePos(sv);
                    prologue.push(store(ef, a));
                  } else if (ety->kind == Type::Struct) {
                    Vec<Expr*> ea;
                    ea.push(a);
                    cxxConstruct((CStruct*)ety->sd, addrOf(ef, types.ptr(ety)), ea, found->loc, prologue);
                  } else {
                    prologue.push(store(ef, convert(a, ety, "member initializer")));
                  }
                } else {
                  prologue.push(store(ef, zero(ety, found->loc)));
                }
              }
            } else {
              Expr* iv = found->args.n ? convert(found->args[0], mb.ty, "member initializer") : zero(mb.ty, found->loc);
              prologue.push(store(fld, iv));
            }
          } else if (mb.defInitTok) {
            cxxEmitMemberDefInit(mb, fld, prologue, cf->loc);
          } else if (!cf->owner->isUnion && !mb.isRef &&
                     (mb.ty->plain()->kind == Type::Struct || mb.ty->plain()->kind == Type::Array)) {
            cxxConstructMember(mb.ty->plain(), fld, prologue, cf->loc);
          }
        }
      }
    } else if (cf->member == MK_DTOR && cf->owner) {
      // Defer base dtors first, then member dtors in declaration order (LIFO runs members reverse, then bases reverse)
      for (const CStruct::BaseSub& bs : cf->owner->cxxBases)
        if (bs.base->dtorFn) {
          Stmt* def = mkS(SK::Defer, cf->loc);
          def->then_ = cxxDestruct(bs.base, cxxPtrAdjust(nameOf(thisVar, cf->loc), types.ptr(bs.base->ty), (i64)bs.off, cf->loc), cf->loc, false);
          prologue.push(def);
        }
      if (!cf->owner->isUnion)
        for (const Member_& mb : cf->owner->members) {
          if (isSynthMember(mb.name) || mb.isRef)
            continue;
          if (cxxNeedsMemberDtor(mb.ty->plain())) {
            Expr* fld = field(nameOf(thisVar, cf->loc), mb.ty, mb.off, cf->loc);
            Stmt* def = mkS(SK::Defer, cf->loc);
            Vec<Stmt*> ds;
            cxxDestructMember(mb.ty->plain(), fld, ds, cf->loc);
            Stmt* db = mkS(SK::Block, cf->loc);
            db->body = A.slice(ds);
            def->then_ = db;
            prologue.push(def);
          }
        }
    }

    Stmt* body = block(false);
    leave(mark);
    Vec<Stmt*> ss;
    for (Stmt* h : hoisted)
      ss.push(h);
    for (Stmt* p : prologue)
      ss.push(p);
    for (Stmt* s : body->body)
      ss.push(s);
    if (f->ret->kind != Type::Void) {
      Stmt* r = mkS(SK::Return, body->end);
      r->e = std::string_view(S(f->name)) == "main" ? num(0, f->ret, body->end) : zero(f->ret, body->end);
      ss.push(r);
    }
    body->body = A.slice(ss);
    f->body = body;
    for (LabelRef& r : labels)
      if (!r.defined)
        cError(r.loc, "the label '%s' is not defined", S(r.name));
    if (jumps)
      for (Var* v : f->vars)
        v->mem = true;
  }

  void cxxCheckAbstract(Type* t, const Loc& l) const {
    if (!cxx || !t)
      return;
    t = t->plain();
    if (t->kind == Type::Struct && ((CStruct*)t->sd)->isAbstract)
      cError(l, "cannot instantiate abstract class '%s'", S(t->sd->name));
  }
  const Member_* cxxFindField(CStruct* d, Sym s, u64& outOff) const {
    for (const Member_& x : d->members) {
      if (x.name == s) {
        outOff = x.off;
        return &x;
      }
      if (!x.name && x.ty->plain()->kind == Type::Struct) {
        u64 subOff = 0;
        if (const Member_* sub = cxxFindField((CStruct*)x.ty->plain()->sd, s, subOff)) {
          outOff = x.off + subOff;
          return sub;
        }
      }
    }
    for (const CStruct::BaseSub& bs : d->cxxBases) {
      u64 subOff = 0;
      if (const Member_* sub = cxxFindField(bs.base, s, subOff)) {
        outOff = bs.off + subOff;
        return sub;
      }
    }
    return nullptr;
  }
  void cxxCollectMethods(CStruct* d, Sym s, Vec<CxxFunc*>& out, Vec<CxxFuncTmpl*>* outTmpls = nullptr) {
    if (d->deferredBodyTok && !d->instantiating)
      needComplete(d->ty, d->loc);
    else if (d->tmpl && d->state != 2 && !d->instantiating)
      instantiateClassTmpl(d->tmpl, d->tmplArgs, d->loc, false);
    if (d->scope) {
      if (Ent* e = d->scope->findEnt(s)) {
        if (e->k == Ent::Overload) {
          if (e->overloads)
            for (CxxFunc* cf : *e->overloads)
              out.push(cf);
          if (outTmpls && e->ftmpls)
            for (CxxFuncTmpl* ft : *e->ftmpls)
              outTmpls->push(ft);
          if ((e->overloads && e->overloads->n) || (e->ftmpls && e->ftmpls->n))
            return;  // derived name hides base overloads
        }
      }
    }
    for (const CStruct::BaseSub& bs : d->cxxBases)
      cxxCollectMethods(bs.base, s, out, outTmpls);
  }
  void cxxEmitMemberDefInit(const Member_& mb, Expr* fld, Vec<Stmt*>& out, const Loc& l) {
    TokPos saved = savePos();
    u32 bmark = 0;
    bool boundTmpl = false;
    if (curClass) {
      for (CxxScope* sc = curClass->scope; sc; sc = sc->parent)
        if (sc->isClass && sc->cls && sc->cls->tmplBindings.n) {
          boundTmpl = true;
          break;
        }
    }
    CxxScope* savedNs = curNs;
    if (boundTmpl) {
      bmark = enter();
      Vec<Sym> boundNames;
      for (CxxScope* sc = curClass->scope; sc; sc = sc->parent)
        if (sc->isClass && sc->cls && sc->cls->tmplBindings.n)
          for (const auto& b : sc->cls->tmplBindings) {
            bool dup = false;
            for (Sym ex : boundNames)
              if (ex == b.first) {
                dup = true;
                break;
              }
            if (!dup) {
              boundNames.push(b.first);
              cxxBindTmplArg(b.first, b.second, sc->cls->loc);
            }
          }
    }
    if (curClass && curClass->scope) {
      CxxScope* ns = curClass->scope->parent;
      while (ns && ns->isClass)
        ns = ns->parent;
      if (ns)
        curNs = ns;
    }
    at = mb.defInitTok;
    pendingGt = false;
    inTmplArg = false;
    if (accept(T_ASSIGN)) {
      if (mb.isRef) {
        out.push(store(fld, cxxBindRef(assignment(), mb.ty, mb.isConst, out, l, mb.isRvalRef)));
      } else if (k() == T_LBRACE) {
        if (mb.ty->plain()->kind == Type::Struct && ((CStruct*)mb.ty->plain()->sd)->hasUserCtor) {
          at++;
          Vec<Expr*> args;
          cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
          expect(T_RBRACE);
          cxxConstruct((CStruct*)mb.ty->plain()->sd, addrOf(fld, types.ptr(mb.ty->plain())), args, l, out, false, true);
        } else {
          Type* mty = mb.ty;
          Expr* lit = initializer(mty, l, &out);
          if (lit->k == EK::ArrayLit || lit->k == EK::StructLit) {
            Var* tmp = newVar(strtab.internf("__mi_%u", statics++), mty, l);
            tmp->mem = true;
            out.push(let(tmp, lit, l));
            out.push(store(fld, nameOf(tmp, l)));
          } else {
            out.push(store(fld, lit));
          }
        }
      } else if (mb.ty->plain()->kind == Type::Struct) {
        CStruct* ms = (CStruct*)mb.ty->plain()->sd;
        Expr* iv = assignment();
        if (iv->ty->plain() == ms->ty && !ms->copyCtor && !ms->moveCtor) {
          out.push(store(fld, rv(iv)));
        } else {
          Vec<Expr*> args;
          args.push(iv);
          cxxConstruct(ms, addrOf(fld, types.ptr(ms->ty)), args, l, out);
        }
      } else {
        out.push(store(fld, convert(assignment(), mb.ty, "member initializer")));
      }
    } else if (k() == T_LBRACE) {
      if (mb.ty->plain()->kind == Type::Struct && ((CStruct*)mb.ty->plain()->sd)->hasUserCtor) {
        at++;
        Vec<Expr*> args;
        cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
        expect(T_RBRACE);
        cxxConstruct((CStruct*)mb.ty->plain()->sd, addrOf(fld, types.ptr(mb.ty->plain())), args, l, out);
      } else {
        Type* mty = mb.ty;
        Expr* lit = initializer(mty, l, &out);
        if (lit->k == EK::ArrayLit || lit->k == EK::StructLit) {
          Var* tmp = newVar(strtab.internf("__mi_%u", statics++), mty, l);
          tmp->mem = true;
          out.push(let(tmp, lit, l));
          out.push(store(fld, nameOf(tmp, l)));
        } else {
          out.push(store(fld, lit));
        }
      }
    }
    curNs = savedNs;
    if (boundTmpl)
      leave(bmark);
    restorePos(saved);
  }
  void cxxEmitSynthCtorBody(CStruct* d, CxxFunc* cf) {
    Func* f = cf->fn;
    f->checked = true;
    cf->defined = true;
    if (f->pub) {
      Extern* x = ext(f->name);
      x->fn = f;
      x->defined = true;
    }
    addFunc(f);
    Func* savedFn = fn;
    CStruct* savedCls = curClass;
    Var* savedThis = thisVar;
    fn = f;
    curClass = d;
    Var* tv = newVar(strtab.intern("this"), types.ptr(d->ty), d->loc);
    tv->param = true;
    tv->mut = false;
    thisVar = tv;
    Vec<Param> fps;
    Param q;
    q.name = tv->name;
    q.loc = d->loc;
    q.var = tv;
    fps.push(q);
    f->params = A.slice(fps);
    Vec<Stmt*> ss;
    for (const CStruct::BaseSub& bs : d->cxxBases)
      if (bs.base->defCtor || bs.base->ctorTmpls.n || bs.base->hasVptr) {
        Vec<Expr*> none;
        cxxConstruct(bs.base, cxxPtrAdjust(nameOf(tv, d->loc), types.ptr(bs.base->ty), (i64)bs.off, d->loc), none, d->loc, ss, true);
      }
    cxxInitVptrs(d, tv, ss, d->loc);
    for (const Member_& mb : d->members) {
      if (!mb.name) {
        if (mb.ty->plain()->kind == Type::Struct) {
          CStruct* anon = (CStruct*)mb.ty->plain()->sd;
          for (const Member_& sub : anon->members)
            if (sub.defInitTok) {
              Expr* sfld = sub.isBit ? bitMember(field(nameOf(tv, d->loc), mb.ty, mb.off, d->loc), sub, false, d->loc)
                                     : field(nameOf(tv, d->loc), sub.ty, mb.off + sub.off, d->loc);
              cxxEmitMemberDefInit(sub, sfld, ss, d->loc);
            }
        }
        continue;
      }
      if (isSynthMember(mb.name))
        continue;
      if (mb.defInitTok) {
        Expr* fld = memberField(nameOf(tv, d->loc), mb, d->loc);
        cxxEmitMemberDefInit(mb, fld, ss, d->loc);
      } else if (!d->isUnion && !mb.isRef && (mb.ty->plain()->kind == Type::Struct || mb.ty->plain()->kind == Type::Array)) {
        Expr* fld = field(nameOf(tv, d->loc), mb.ty, mb.off, d->loc);
        cxxConstructMember(mb.ty->plain(), fld, ss, d->loc);
      }
    }
    Stmt* b = mkS(SK::Block, d->loc);
    b->body = A.slice(ss);
    f->body = b;
    thisVar = savedThis;
    curClass = savedCls;
    fn = savedFn;
  }
  void cxxEmitDefaultedFn(CStruct* d, CxxFunc* cf) {
    if (cf->member == MK_CTOR && !cf->params.n) {
      cxxEmitSynthCtorBody(d, cf);
      return;
    }
    Func* f = cf->fn;
    f->checked = true;
    cf->defined = true;
    if (f->pub) {
      Extern* x = ext(f->name);
      x->fn = f;
      x->defined = true;
    }
    addFunc(f);
    Func* savedFn = fn;
    fn = f;
    Vec<Param> fps;
    Var* tv = nullptr;
    if (cf->owner) {
      tv = newVar(strtab.intern("this"), types.ptr(d->ty), cf->loc);
      tv->param = true;
      tv->mut = false;
      Param q;
      q.name = tv->name;
      q.loc = cf->loc;
      q.var = tv;
      fps.push(q);
    }
    Var* other = nullptr;
    Var* p0 = nullptr;
    Var* p1 = nullptr;
    for (const CxxParam& cp : cf->params) {
      Type* pty = cxxByHiddenPtr(cp) ? types.ptr(cp.ty->plain()) : cp.ty->plain();
      Var* v = newVar(cp.name ? cp.name : strtab.internf("__o%u", fps.n), pty, cp.loc);
      v->param = true;
      v->mut = false;
      Param pq;
      pq.name = v->name;
      pq.loc = cp.loc;
      pq.var = v;
      fps.push(pq);
      if (!other)
        other = v;
      if (!p0)
        p0 = v;
      else if (!p1)
        p1 = v;
    }
    f->params = A.slice(fps);
    Vec<Stmt*> ss;
    if (cf->name == strtab.intern("operator==") && ((cf->owner && other) || (!cf->owner && p0 && p1))) {
      Var* lhsV = cf->owner ? tv : p0;
      Var* rhsV = cf->owner ? other : p1;
      Expr* eq = num(1, types.tbool, cf->loc);
      Expr* lhsPtr = lhsV->ty->kind == Type::Ptr ? nameOf(lhsV, cf->loc) : addrOf(nameOf(lhsV, cf->loc), types.ptr(d->ty));
      Expr* rhsPtr = rhsV->ty->kind == Type::Ptr ? nameOf(rhsV, cf->loc) : addrOf(nameOf(rhsV, cf->loc), types.ptr(d->ty));
      for (const CStruct::BaseSub& bs : d->cxxBases) {
        if (bs.base->isEmptyClass)
          continue;
        Expr* lb = deref(cxxPtrAdjust(lhsPtr, types.ptr(bs.base->ty), (i64)bs.off, cf->loc), cf->loc);
        Expr* rb = deref(cxxPtrAdjust(rhsPtr, types.ptr(bs.base->ty), (i64)bs.off, cf->loc), cf->loc);
        Expr* cmp = binary(T_EQ, lb, rb, cf->loc);
        eq = binary(T_ANDAND, eq, cmp, cf->loc);
      }
      for (const Member_& mb : d->members) {
        if (isSynthMember(mb.name) || mb.isRef)
          continue;
        Expr* lf = field(nameOf(lhsV, cf->loc), mb.ty, mb.off, cf->loc);
        Expr* rf = field(nameOf(rhsV, cf->loc), mb.ty, mb.off, cf->loc);
        Expr* cmp = binary(T_EQ, lf, rf, cf->loc);
        eq = binary(T_ANDAND, eq, cmp, cf->loc);
      }
      Stmt* rs = mkS(SK::Return, cf->loc);
      rs->e = eq;
      ss.push(rs);
    } else if (cf->member == MK_DTOR) {
      if (!d->isUnion)
        for (u32 i = d->members.n; i-- > 0;) {
          const Member_& mb = d->members[i];
          if (isSynthMember(mb.name) || mb.isRef)
            continue;
          if (cxxNeedsMemberDtor(mb.ty->plain())) {
            Expr* fld = field(nameOf(tv, cf->loc), mb.ty, mb.off, cf->loc);
            cxxDestructMember(mb.ty->plain(), fld, ss, cf->loc);
          }
        }
      for (u32 i = d->cxxBases.n; i-- > 0;) {
        const CStruct::BaseSub& bs = d->cxxBases[i];
        if (bs.base->dtorFn)
          ss.push(cxxDestruct(bs.base, cxxPtrAdjust(nameOf(tv, cf->loc), types.ptr(bs.base->ty), (i64)bs.off, cf->loc), cf->loc, false));
      }
    } else if (other && (cf->member == MK_CTOR || cf->name == strtab.intern("operator="))) {
      bool isAssign = cf->name == strtab.intern("operator=");
      bool isMove = cf->params.n >= 1 && cf->params[0].isRvalRef;
      cxxEmitCopyOrMoveMembers(d, tv, other, isMove, isAssign, ss, cf->loc);
      if (isAssign) {
        Stmt* rs = mkS(SK::Return, cf->loc);
        rs->e = nameOf(tv, cf->loc);
        ss.push(rs);
      }
    }
    Stmt* b = mkS(SK::Block, cf->loc);
    b->body = A.slice(ss);
    f->body = b;
    fn = savedFn;
  }
  bool cxxNeedsMemberMoveCtor(Type* t) const {
    if (t->kind == Type::Array)
      return cxxNeedsMemberMoveCtor(t->elem->plain());
    if (t->kind == Type::Struct) {
      CStruct* cs = (CStruct*)t->sd;
      return cs->moveCtor != nullptr || cs->copyCtor != nullptr;
    }
    return false;
  }
  bool cxxNeedsMemberMoveAssign(Type* t) const {
    if (t->kind == Type::Array)
      return cxxNeedsMemberMoveAssign(t->elem->plain());
    if (t->kind == Type::Struct) {
      CStruct* cs = (CStruct*)t->sd;
      return cs->moveAssign != nullptr || cs->copyAssign != nullptr;
    }
    return false;
  }
  static bool cxxNeedsMemberCopyCtor(Type* t) {
    while (t->kind == Type::Array)
      t = t->elem->plain();
    if (t->kind != Type::Struct)
      return false;
    CStruct* cs = (CStruct*)t->sd;
    return cs->copyCtor != nullptr && !cs->copyCtor->isDeleted;
  }
  static bool cxxHasDeletedCopyCtor(Type* t) {
    while (t->kind == Type::Array)
      t = t->elem->plain();
    if (t->kind != Type::Struct)
      return false;
    CStruct* cs = (CStruct*)t->sd;
    return (cs->copyCtor && cs->copyCtor->isDeleted) || ((cs->moveCtor || cs->moveAssign) && !cs->copyCtor);
  }
  static bool cxxNeedsMemberCopyAssign(Type* t) {
    while (t->kind == Type::Array)
      t = t->elem->plain();
    if (t->kind != Type::Struct)
      return false;
    CStruct* cs = (CStruct*)t->sd;
    return cs->copyAssign != nullptr && !cs->copyAssign->isDeleted;
  }
  static bool cxxHasDeletedCopyAssign(Type* t) {
    while (t->kind == Type::Array)
      t = t->elem->plain();
    if (t->kind != Type::Struct)
      return false;
    CStruct* cs = (CStruct*)t->sd;
    return (cs->copyAssign && cs->copyAssign->isDeleted) || ((cs->moveCtor || cs->moveAssign) && !cs->copyAssign);
  }
  static bool cxxHasDeletedMoveCtor(Type* t) {
    while (t->kind == Type::Array)
      t = t->elem->plain();
    if (t->kind != Type::Struct)
      return false;
    CStruct* cs = (CStruct*)t->sd;
    if (cs->moveCtor)
      return cs->moveCtor->isDeleted;
    return cs->copyCtor && cs->copyCtor->isDeleted;
  }
  static bool cxxHasDeletedMoveAssign(Type* t) {
    while (t->kind == Type::Array)
      t = t->elem->plain();
    if (t->kind != Type::Struct)
      return false;
    CStruct* cs = (CStruct*)t->sd;
    if (cs->moveAssign)
      return cs->moveAssign->isDeleted;
    return cs->copyAssign && cs->copyAssign->isDeleted;
  }
  void cxxEmitCopyOrMoveOne(Type* t, Expr* dst, Expr* src, bool isMove, bool isAssign, Vec<Stmt*>& ss, const Loc& l) {
    if (t->kind == Type::Array) {
      if (cxxIsTriviallyCopyable(t)) {
        ss.push(store(dst, src));
        return;
      }
      Type* et = t->elem->plain();
      if (t->len <= 8) {
        for (u64 i = 0; i < t->len; i++)
          cxxEmitCopyOrMoveOne(et, index(dst, num(i, tuintptr(), l), l), index(src, num(i, tuintptr(), l), l), isMove,
                               isAssign, ss, l);
      } else {
        Var* iv = newVar(strtab.internf("__ci_%u", statics++), tuintptr(), l);
        ss.push(let(iv, num(0, tuintptr(), l), l));
        Vec<Stmt*> body;
        cxxEmitCopyOrMoveOne(et, index(dst, nameOf(iv, l), l), index(src, nameOf(iv, l), l), isMove, isAssign, body,
                             l);
        body.push(store(nameOf(iv, l), mkBin(T_PLUS, nameOf(iv, l), num(1, tuintptr(), l), tuintptr(), l)));
        Stmt* b = mkS(SK::Block, l);
        b->body = A.slice(body);
        Stmt* wh = mkS(SK::While, l);
        wh->e = mkBin(T_LT, nameOf(iv, l), num(t->len, tuintptr(), l), types.tbool, l);
        wh->then_ = b;
        ss.push(wh);
      }
      return;
    }
    if (t->kind == Type::Struct) {
      CStruct* ms = (CStruct*)t->sd;
      if (ms->isEmptyClass)
        return;
      CxxFunc* op = nullptr;
      if (isAssign)
        op = (isMove && ms->moveAssign && !ms->moveAssign->isDeleted) ? ms->moveAssign
             : (ms->copyAssign && !ms->copyAssign->isDeleted)         ? ms->copyAssign
                                                                      : nullptr;
      else
        op = (isMove && ms->moveCtor && !ms->moveCtor->isDeleted) ? ms->moveCtor
             : (ms->copyCtor && !ms->copyCtor->isDeleted)         ? ms->copyCtor
                                                                  : nullptr;
      if (op) {
        if (isMove)
          src->cXval = true;
        Vec<Expr*> args;
        args.push(src);
        ss.push(effect(cxxCallFunc(op, addrOf(dst, types.ptr(ms->ty)), args, l, true)));
        return;
      }
    }
    ss.push(store(dst, rv(src)));
  }
  void cxxEmitCopyOrMoveMembers(CStruct* d, Var* tv, Var* other, bool isMove, bool isAssign, Vec<Stmt*>& ss, const Loc& l) {
    if (d->isUnion) {
      if (!d->isEmptyClass)
        ss.push(store(deref(nameOf(tv, l), l), rv(deref(nameOf(other, l), l))));
      return;
    }
    for (const CStruct::BaseSub& bs : d->cxxBases) {
      Expr* db = deref(cxxPtrAdjust(nameOf(tv, l), types.ptr(bs.base->ty), (i64)bs.off, l), l);
      Expr* sb = deref(cxxPtrAdjust(nameOf(other, l), types.ptr(bs.base->ty), (i64)bs.off, l), l);
      cxxEmitCopyOrMoveOne(bs.base->ty, db, sb, isMove, isAssign, ss, l);
    }
    for (const Member_& mb : d->members) {
      if (mb.name ? S(mb.name)[0] == '.' : mb.isBit)
        continue;
      if (mb.isRef) {
        if (!isAssign) {
          Type* pt = types.ptr(mb.ty->plain());
          ss.push(store(field(nameOf(tv, l), pt, mb.off, l), rv(field(nameOf(other, l), pt, mb.off, l))));
        }
        continue;
      }
      Expr* df = memberField(nameOf(tv, l), mb, l);
      Expr* sf = memberField(nameOf(other, l), mb, l);
      cxxEmitCopyOrMoveOne(mb.ty->plain(), df, sf, isMove, isAssign, ss, l);
    }
    if (!isAssign)
      cxxInitVptrs(d, tv, ss, l);
  }
  void cxxEmitSynthCopyOrMove(CStruct* d, bool isMove, bool isAssign, bool isDeleted = false) {
    CxxFunc* cf = A.make<CxxFunc>();
    cf->name = isAssign ? strtab.intern("operator=") : d->name;
    cf->scope = d->scope;
    cf->owner = d;
    cf->member = isAssign ? MK_METHOD : MK_CTOR;
    cf->retTy = isAssign ? d->ty : types.tvoid;
    cf->retRef = isAssign;
    cf->isImplicit = true;
    cf->isDeleted = isDeleted;
    cf->loc = d->loc;
    CxxParam p;
    p.name = strtab.intern("__o");
    p.ty = d->ty;
    p.isRef = true;
    p.isRvalRef = isMove;
    p.isConst = !isMove;
    cf->params.push(p);
    cf->mangled = mangleFunc(cf);
    Vec<Type*> ps;
    ps.push(types.ptr(d->ty));
    ps.push(types.ptr(d->ty));
    Type* astRet = isAssign ? types.ptr(d->ty) : types.tvoid;
    Func* f = A.make<Func>();
    f->name = cf->mangled;
    f->loc = d->loc;
    f->pub = !isInAnonNs(d->scope);
    f->weak = f->pub;
    f->ty = types.fn(astRet, ps);
    f->ret = astRet;
    cf->fn = f;
    if (isAssign) {
      if (isMove)
        d->moveAssign = cf;
      else
        d->copyAssign = cf;
      d->methods.push(cf);
      if (d->scope) {
        Ent* oe = d->scope->findEnt(cf->name);
        if (!oe) {
          oe = A.make<Ent>();
          oe->k = Ent::Overload;
          oe->loc = d->loc;
          oe->overloads = A.make<Vec<CxxFunc*>>();
          d->scope->setEnt(cf->name, oe);
        }
        if (!oe->overloads)
          oe->overloads = A.make<Vec<CxxFunc*>>();
        oe->overloads->push(cf);
      }
    } else {
      if (isMove)
        d->moveCtor = cf;
      else
        d->copyCtor = cf;
      d->ctors.push(cf);
    }
    if (!isDeleted)
      cf->isDefaulted = true;
  }
  void cxxSynthesizeSpecialMembers(CStruct* d) {
    if (d->isUnion)
      return;
    bool hadUserCopy = d->copyCtor || d->copyAssign;
    bool hadUserMove = d->moveCtor || d->moveAssign;
    bool hadUserDtor = d->dtorFn && !d->dtorFn->isImplicit;
    bool anyConstOrRef = false;
    bool needMoveCtor = false, delMoveCtor = false;
    bool needMoveAssign = false, delMoveAssign = false;
    bool needCopyCtor = false, delCopyCtor = false;
    bool needCopyAssign = false, delCopyAssign = false;
    auto scan = [&](Type* ty) {
      if (cxxNeedsMemberMoveCtor(ty))
        needMoveCtor = true;
      if (cxxHasDeletedMoveCtor(ty))
        delMoveCtor = true;
      if (cxxNeedsMemberMoveAssign(ty))
        needMoveAssign = true;
      if (cxxHasDeletedMoveAssign(ty))
        delMoveAssign = true;
      if (cxxNeedsMemberCopyCtor(ty))
        needCopyCtor = true;
      if (cxxHasDeletedCopyCtor(ty))
        delCopyCtor = true;
      if (cxxNeedsMemberCopyAssign(ty))
        needCopyAssign = true;
      if (cxxHasDeletedCopyAssign(ty))
        delCopyAssign = true;
    };
    for (const CStruct::BaseSub& bs : d->cxxBases)
      scan(bs.base->ty);
    for (const Member_& mb : d->members) {
      if (isSynthMember(mb.name))
        continue;
      if (mb.isRef) {
        anyConstOrRef = true;
        continue;
      }
      if (mb.isConst)
        anyConstOrRef = true;
      scan(mb.ty->plain());
    }
    if (!hadUserCopy && !hadUserMove && !hadUserDtor) {
      if (needMoveCtor && !delMoveCtor)
        cxxEmitSynthCopyOrMove(d, true, false, false);
      if (needMoveAssign && !delMoveAssign && !anyConstOrRef)
        cxxEmitSynthCopyOrMove(d, true, true, false);
    }
    if (!d->copyCtor && !hadUserMove) {
      if (delCopyCtor)
        cxxEmitSynthCopyOrMove(d, false, false, true);
      else if (needCopyCtor)
        cxxEmitSynthCopyOrMove(d, false, false, false);
    }
    if (!d->copyAssign && !hadUserMove) {
      if (delCopyAssign || (needCopyAssign && anyConstOrRef))
        cxxEmitSynthCopyOrMove(d, false, true, true);
      else if (needCopyAssign)
        cxxEmitSynthCopyOrMove(d, false, true, false);
    }
  }
  void cxxEmitSynthCtor(CStruct* d) {
    CxxFunc* cf = A.make<CxxFunc>();
    cf->name = d->name;
    cf->scope = d->scope;
    cf->owner = d;
    cf->member = MK_CTOR;
    cf->retTy = types.tvoid;
    cf->isImplicit = true;
    cf->loc = d->loc;
    cf->mangled = mangleFunc(cf);
    Vec<Type*> ps;
    ps.push(types.ptr(d->ty));
    Func* f = A.make<Func>();
    f->name = cf->mangled;
    f->loc = d->loc;
    f->pub = !isInAnonNs(d->scope);
    f->weak = f->pub;
    f->ty = types.fn(types.tvoid, ps);
    f->ret = types.tvoid;
    cf->fn = f;
    cxxEmitSynthCtorBody(d, cf);
    d->defCtor = cf;
    d->ctors.push(cf);
  }
  Func* cxxEmitVtableThunk(CStruct* d, CxxFunc* s, i64 delta) {
    Func* f = A.make<Func>();
    f->name = strtab.internf("_ZThn%lld_%s_%u", (long long)(delta < 0 ? -delta : delta), S(s->fn->name), statics++);
    f->loc = d->loc;
    f->pub = false;
    f->ty = s->fn->ty;
    f->ret = s->fn->ret;
    f->checked = true;
    addFunc(f);
    addFunc(s->fn);
    if (s->fn->pub) {
      Extern* g = ext(s->fn->name);
      if (!g->used)
        g->useLoc = d->loc;
      g->used = true;
    }
    Func* savedFn = fn;
    fn = f;
    Vec<Param> fps;
    Vec<Expr*> callArgs;
    Type* pu8 = types.ptr(types.tu8);
    for (u32 i = 0; i < f->ty->params.n; i++) {
      Var* pv = newVar(strtab.internf("__p%u", i), f->ty->params[i], d->loc);
      pv->param = true;
      Param q;
      q.name = pv->name;
      q.loc = d->loc;
      q.var = pv;
      fps.push(q);
      if (i == 0) {
        Expr* adj = advance(retype(nameOf(pv, d->loc), pu8), num((u64)delta, tintptr(), d->loc), false, d->loc);
        callArgs.push(retype(adj, s->fn->ty->params[0]));
      } else {
        callArgs.push(nameOf(pv, d->loc));
      }
    }
    f->params = A.slice(fps);
    Expr* call = mk(EK::Call, s->fn->ret, d->loc);
    call->fn = s->fn;
    call->args = A.slice(callArgs);
    Vec<Stmt*> ss;
    if (s->fn->ret->kind == Type::Void) {
      ss.push(effect(call));
    } else {
      Stmt* rs = mkS(SK::Return, d->loc);
      rs->e = call;
      ss.push(rs);
    }
    Stmt* b = mkS(SK::Block, d->loc);
    b->body = A.slice(ss);
    f->body = b;
    fn = savedFn;
    return f;
  }
  void cxxInitVptrs(CStruct* d, Var* tv, Vec<Stmt*>& ss, const Loc& l) {
    Type* pu8 = types.ptr(types.tu8);
    Type* vtblPtrTy = types.ptr(pu8);
    if (d->hasVptr && d->cxxVtable) {
      Expr* vpLoc = d->vptrOff ? advance(retype(nameOf(tv, l), pu8), num(d->vptrOff, tintptr(), l), false, l) : nameOf(tv, l);
      Expr* vaddr = mk(EK::Addr, vtblPtrTy, l);
      vaddr->var = d->cxxVtable;
      vaddr = advance(vaddr, num(2, tintptr(), l), false, l);
      ss.push(store(deref(retype(vpLoc, types.ptr(vtblPtrTy)), l), vaddr));
    }
    for (const CStruct::SecVtable& sv : d->secVtables) {
      if (!sv.vtable)
        continue;
      Expr* vpLoc = sv.off ? advance(retype(nameOf(tv, l), pu8), num(sv.off, tintptr(), l), false, l) : nameOf(tv, l);
      Expr* vaddr = mk(EK::Addr, vtblPtrTy, l);
      vaddr->var = sv.vtable;
      vaddr = advance(vaddr, num(2, tintptr(), l), false, l);
      ss.push(store(deref(retype(vpLoc, types.ptr(vtblPtrTy)), l), vaddr));
    }
  }
  void cxxAssignVslots(CStruct* d) {
    for (const CStruct::BaseSub& bs : d->cxxBases)
      if (!bs.isVirtual && bs.base->hasVptr) {
        d->vptrBase = bs.base;
        break;
      }
    if (d->vptrBase) {
      d->isPolymorphic = true;
      d->hasVptr = true;
      for (CxxFunc* s : d->vptrBase->vslots)
        d->vslots.push(s);
    }
    for (const CStruct::BaseSub& bs : d->cxxBases) {
      if (bs.base != d->vptrBase && bs.base->hasVptr) {
        CStruct::SecVtable sv;
        sv.base = bs.base;
        for (CxxFunc* s : bs.base->vslots)
          sv.vslots.push(s);
        d->secVtables.push(std::move(sv));
      }
      for (const CStruct::SecVtable& bsv : bs.base->secVtables) {
        CStruct::SecVtable sv;
        sv.base = bsv.base;
        for (CxxFunc* s : bsv.vslots)
          sv.vslots.push(s);
        d->secVtables.push(std::move(sv));
      }
    }
    auto processMethod = [&](CxxFunc* cf) {
      if (cf->member == MK_STATIC || cf->member == MK_CTOR)
        return;
      bool over = false;
      for (u32 k = 0; k < d->vslots.n; k++) {
        CxxFunc* b = d->vslots[k];
        bool match = (cf->member == MK_DTOR && b->member == MK_DTOR) ||
                     (cf->member == MK_METHOD && b->member == MK_METHOD && b->name == cf->name && cxxSameSig(b, cf));
        if (match) {
          cf->isVirtual = true;
          cf->vslot = k;
          d->vslots[k] = cf;
          if (cf->member == MK_DTOR && k + 1 < d->vslots.n && d->vslots[k + 1]->member == MK_DTOR)
            d->vslots[k + 1] = cf;
          over = true;
          break;
        }
      }
      for (CStruct::SecVtable& sv : d->secVtables) {
        for (u32 k = 0; k < sv.vslots.n; k++) {
          CxxFunc* b = sv.vslots[k];
          bool match = (cf->member == MK_DTOR && b->member == MK_DTOR) ||
                       (cf->member == MK_METHOD && b->member == MK_METHOD && b->name == cf->name && cxxSameSig(b, cf));
          if (match) {
            cf->isVirtual = true;
            sv.vslots[k] = cf;
            if (cf->member == MK_DTOR && k + 1 < sv.vslots.n && sv.vslots[k + 1]->member == MK_DTOR)
              sv.vslots[k + 1] = cf;
            break;
          }
        }
      }
      if (!over && cf->isVirtual) {
        cf->vslot = d->vslots.n;
        d->vslots.push(cf);
        if (cf->member == MK_DTOR)
          d->vslots.push(cf);  // Itanium ABI: D1 (complete) + D0 (deleting) dtor slots
      }
      if (cf->isVirtual)
        d->isPolymorphic = true;
    };
    bool dtorDone = !d->dtorFn;
    for (CxxFunc* cf : d->methods) {
      if (!dtorDone && !d->dtorFn->isImplicit && d->dtorFn->loc.file == cf->loc.file &&
          (d->dtorFn->loc.line < cf->loc.line ||
           (d->dtorFn->loc.line == cf->loc.line && d->dtorFn->loc.col < cf->loc.col))) {
        processMethod(d->dtorFn);
        dtorDone = true;
      }
      processMethod(cf);
    }
    if (!dtorDone)
      processMethod(d->dtorFn);
    if (!d->isPolymorphic)
      return;
    d->hasVptr = true;
    d->ownsVptr = d->vptrBase == nullptr;
    for (CxxFunc* s : d->vslots)
      if (s->isPure)
        d->isAbstract = true;
    for (const CStruct::SecVtable& sv : d->secVtables)
      for (CxxFunc* s : sv.vslots)
        if (s->isPure)
          d->isAbstract = true;
  }
  Vec<Pair<Sym, Var*>> cxxTypeInfos;
  Vec<Pair<Sym, Var*>> cxxExtGlobals;
  bool cxxHasRtti() {
    if (m.emitEhFrame)
      return true;
    CxxScope* stdSc = cxxLookupScopeIn(globalNs, strtab.intern("std"));
    if (stdSc && cxxLookupInScope(stdSc, strtab.intern("type_info"), true))
      return true;
    return false;
  }
  Var* cxxExtGlobal(const char* nm, Type* ty, const Loc& l) {
    Sym s = strtab.intern(nm);
    for (auto& p : cxxExtGlobals)
      if (p.first == s)
        return p.second;
    Var* v = global(s, ty, l);
    v->pub = true;
    v->mut = false;
    Extern* x = ext(s);
    x->var = v;
    x->used = true;
    x->useLoc = l;
    cxxExtGlobals.push(makePair(s, v));
    return v;
  }
  Func* cxxEhFn(const char* nm, Type* ret, std::initializer_list<Type*> ps, const Loc& l) {
    Sym s = strtab.intern(nm);
    Extern* x = ext(s);
    if (x->fn) {
      x->used = true;
      addFunc(x->fn);
      return x->fn;
    }
    Vec<Type*> params;
    for (Type* p : ps)
      params.push(p);
    Type* ft = types.fn(ret, params);
    Func* f = A.make<Func>();
    f->name = s;
    f->loc = l;
    f->pub = true;
    f->ty = ft;
    f->ret = ret;
    x->fn = f;
    x->used = true;
    x->useLoc = l;
    addFunc(f);
    return f;
  }
  void cxxEnableEh() {
    if (m.emitEhFrame)
      return;
    if (std::string_view(T.name) == "x86-64")
      m.emitEhFrame = true;
    Loc l = loc();
    if (!m.fnCxaBeginCatch)
      m.fnCxaBeginCatch = cxxEhFn("__cxa_begin_catch", types.ptr(types.tvoid), {types.ptr(types.tvoid)}, l);
    if (!m.fnUnwindResume)
      m.fnUnwindResume = cxxEhFn("_Unwind_Resume", types.tvoid, {types.ptr(types.tvoid)}, l);
  }
  Expr* cxxCallDirectFn(Func* f, Vec<Expr*>& args, const Loc& l) {
    Expr* fnE = mk(EK::Name, f->ty, l);
    fnE->fn = f;
    Expr* c = mk(EK::Call, f->ret, l);
    c->a = fnE;
    c->fn = f;
    c->args = A.slice(args);
    return c;
  }
  static bool cxxHasExternalKeyFn(CStruct* cs) {
    if (!cs || !cs->isPolymorphic)
      return false;
    bool inStd = false;
    for (CxxScope* sc = cs->scope; sc; sc = sc->parent) {
      std::string_view sn = sc->name ? S(sc->name) : "";
      if (sn == "std" || sn == "__gnu_cxx") {
        inStd = true;
        break;
      }
    }
    if (!inStd)
      return false;
    for (CxxFunc* m : cs->methods)
      if (m->isVirtual && !m->isPure && !m->defined && !m->bodyTok && !m->isDefaulted)
        return true;
    if (cs->dtorFn && cs->dtorFn->isVirtual && !cs->dtorFn->isPure && !cs->dtorFn->defined && !cs->dtorFn->bodyTok &&
        !cs->dtorFn->isDefaulted && !cs->dtorFn->isImplicit)
      return true;
    return false;
  }
  Var* cxxTypeInfoGlobal(Type* t, bool isConst, bool ptrConst, u8 rank, CxxScope* enumScope, const Loc& l) {
    t = t->plain();
    StrBuf mb;
    mangleType(mb, t, false, isConst, ptrConst, rank, false, enumScope, nullptr);
    Sym ztiSym = strtab.internf("_ZTI%s", mb.c_str());
    for (auto& p : cxxTypeInfos)
      if (p.first == ztiSym)
        return p.second;
    Type* pu8 = types.ptr(types.tu8);
    // Fundamental types, pointers to fundamental types, and polymorphic classes with external key function live in libstdc++
    bool isExt = false;
    if (t->kind != Type::Struct && t->kind != Type::Ptr) {
      isExt = true;
    } else if (t->kind == Type::Ptr && t->elem->plain()->kind != Type::Struct) {
      isExt = true;
    } else if (t->kind == Type::Struct) {
      CStruct* cs = (CStruct*)t->sd;
      if (cxxHasExternalKeyFn(cs))
        isExt = true;
    }
    if (isExt) {
      Var* v = cxxExtGlobal(S(ztiSym), types.array(pu8, 2), l);
      cxxTypeInfos.push(makePair(ztiSym, v));
      return v;
    }
    // Emit weak _ZTS<mangled>
    std::string_view msv = mb.c_str();
    Sym ztsSym = strtab.internf("_ZTS%s", mb.c_str());
    u64 slen = (u64)msv.size() + 1;
    Type* sty = types.array(types.tu8, slen);
    Var* zts = global(ztsSym, sty, l);
    zts->mut = false;
    zts->pub = true;
    zts->weak = true;
    Vec<Expr*> chs;
    for (u64 i = 0; i < (u64)msv.size(); i++)
      chs.push(num((u8)msv[i], types.tu8, l));
    chs.push(num(0, types.tu8, l));
    Expr* slit = mk(EK::ArrayLit, sty, l);
    slit->args = A.slice(chs);
    addGlobal(zts, slit);
    auto vtvAddr = [&](const char* vtvName) -> Expr* {
      Var* vtv = cxxExtGlobal(vtvName, types.array(pu8, 4), l);
      Expr* a = mk(EK::Addr, pu8, l);
      a->var = vtv;
      a->ival = 2 * types.ptrBytes;
      return a;
    };
    Expr* ztsAddr = mk(EK::Addr, pu8, l);
    ztsAddr->var = zts;
    Vec<Expr*> elems;
    if (t->kind == Type::Ptr) {
      elems.push(vtvAddr("_ZTVN10__cxxabiv119__pointer_type_infoE"));
      elems.push(ztsAddr);
      elems.push(num(ptrConst ? 1u : 0u, pu8, l));
      Var* pti = cxxTypeInfoGlobal(t->elem->plain(), false, false, 0, nullptr, l);
      Expr* pa = mk(EK::Addr, pu8, l);
      pa->var = pti;
      elems.push(pa);
    } else {
      CStruct* cs = (CStruct*)t->sd;
      bool singlePub0 = cs->cxxBases.n == 1 && !cs->cxxBases[0].isVirtual && cs->cxxBases[0].access == 0 && cs->cxxBases[0].off == 0;
      if (cs->cxxBases.n == 0) {
        elems.push(vtvAddr("_ZTVN10__cxxabiv117__class_type_infoE"));
        elems.push(ztsAddr);
      } else if (singlePub0) {
        elems.push(vtvAddr("_ZTVN10__cxxabiv120__si_class_type_infoE"));
        elems.push(ztsAddr);
        Var* bti = cxxTypeInfoGlobal(cs->cxxBases[0].base->ty, false, false, 0, nullptr, l);
        Expr* ba = mk(EK::Addr, pu8, l);
        ba->var = bti;
        elems.push(ba);
      } else {
        elems.push(vtvAddr("_ZTVN10__cxxabiv121__vmi_class_type_infoE"));
        elems.push(ztsAddr);
        // flags (u32) + base_count (u32) packed into one 64-bit word (or 2 words on 32-bit)
        if (types.ptrBytes == 8) {
          elems.push(num(((u64)cs->cxxBases.n << 32), pu8, l));
        } else {
          elems.push(num(0, pu8, l));
          elems.push(num(cs->cxxBases.n, pu8, l));
        }
        for (const CStruct::BaseSub& bs : cs->cxxBases) {
          Var* bti = cxxTypeInfoGlobal(bs.base->ty, false, false, 0, nullptr, l);
          Expr* ba = mk(EK::Addr, pu8, l);
          ba->var = bti;
          elems.push(ba);
          u64 bflags = (bs.access == 0 ? 2u : 0u) | (bs.isVirtual ? 1u : 0u);
          elems.push(num(((u64)bs.off << 8) | bflags, pu8, l));
        }
      }
    }
    Type* zty = types.array(pu8, elems.n);
    Var* zti = global(ztiSym, zty, l);
    zti->mut = false;
    zti->pub = true;
    zti->weak = true;
    Expr* zlit = mk(EK::ArrayLit, zty, l);
    zlit->args = A.slice(elems);
    addGlobal(zti, zlit);
    cxxTypeInfos.push(makePair(ztiSym, zti));
    return zti;
  }
  Expr* cxxThrowExpr(const Loc& l) {
    cxxEnableEh();
    if (k() == T_SEMI || k() == T_RPAREN || k() == T_COMMA || k() == T_COLON || k() == T_RBRACE) {
      Func* rth = cxxEhFn("__cxa_rethrow", types.tvoid, {}, l);
      Vec<Expr*> none;
      return cxxCallDirectFn(rth, none, l);
    }
    Expr* e = assignment();
    Type* et = e->ty->plain();
    bool ptrC = e->cPtrConst;
    u8 rk = e->cRank;
    if (et->kind == Type::Array) {
      ptrC = e->cConst;
      e = rv(e);
      et = e->ty->plain();
    } else if (et->kind == Type::Fn) {
      e = rv(e);
      et = e->ty->plain();
    }
    Type* pvoid = types.ptr(types.tvoid);
    Func* allocFn = cxxEhFn("__cxa_allocate_exception", pvoid, {tuintptr()}, l);
    Func* throwFn = cxxEhFn("__cxa_throw", types.tvoid, {pvoid, pvoid, pvoid}, l);
    Vec<Stmt*> ss;
    Var* pv = newVar(strtab.internf("__ex_%u", statics++), pvoid, l);
    Vec<Expr*> aargs;
    aargs.push(num(et->size() ? et->size() : 1, tuintptr(), l));
    ss.push(let(pv, cxxCallDirectFn(allocFn, aargs, l), l));
    if (et->kind == Type::Struct) {
      CStruct* cs = (CStruct*)et->sd;
      Vec<Expr*> cargs;
      cargs.push(e);
      cxxConstruct(cs, retype(nameOf(pv, l), types.ptr(et)), cargs, l, ss);
    } else {
      ss.push(store(deref(retype(nameOf(pv, l), types.ptr(et)), l), rv(e)));
    }
    Var* zti = cxxTypeInfoGlobal(et, false, ptrC, rk, nullptr, l);
    Expr* ztiAddr = mk(EK::Addr, pvoid, l);
    ztiAddr->var = zti;
    Expr* dtorArg = mk(EK::Null, pvoid, l);
    if (et->kind == Type::Struct && ((CStruct*)et->sd)->dtorFn) {
      CxxFunc* df = ((CStruct*)et->sd)->dtorFn;
      cxxEnsureFuncDefined(df);
      Expr* da = mk(EK::Addr, pvoid, l);
      da->fn = df->fn;
      dtorArg = da;
    }
    Vec<Expr*> targs;
    targs.push(nameOf(pv, l));
    targs.push(ztiAddr);
    targs.push(dtorArg);
    return seq(ss, cxxCallDirectFn(throwFn, targs, l));
  }
  void cxxTryStmt(const Loc& l, Vec<Stmt*>& out) {
    at++;  // consume 'try'
    cxxEnableEh();
    Stmt* tryBody = block();
    Func* endCatchFn = cxxEhFn("__cxa_end_catch", types.tvoid, {}, l);
    Vec<CatchClause> catches;
    while (acceptKey(K_catch)) {
      expect(T_LPAREN);
      CatchClause cc;
      cc.loc = loc();
      Vec<Stmt*> cbStmts;
      // Defer __cxa_end_catch() so it always runs on normal exit, return, break, continue, or throw
      Vec<Expr*> noArgs;
      Stmt* endDef = mkS(SK::Defer, cc.loc);
      endDef->then_ = exprStmt(cxxCallDirectFn(endCatchFn, noArgs, cc.loc));
      cbStmts.push(endDef);
      u32 mark = enter();
      if (accept(T_ELLIPSIS)) {
        expect(T_RPAREN);
        cc.typeInfo = nullptr;
        cc.ptrVar = nullptr;
      } else {
        Spec sp;
        specifiers(sp);
        Declor d;
        paramDeclarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
        expect(T_RPAREN);
        Type* ct = d.ty->plain();
        if (ct->kind == Type::Array)
          ct = types.ptr(ct->elem);
        cc.typeInfo = cxxTypeInfoGlobal(ct, false, d.ptrConst, sp.rank, sp.enumScope, cc.loc);
        Var* pv = newVar(strtab.internf("__ehp_%u", statics++), types.ptr(types.tvoid), cc.loc);
        pv->mem = true;
        cc.ptrVar = pv;
        if (d.name) {
          if (d.isRef) {
            Var* rv_ = newVar(d.name, types.ptr(ct), d.loc);
            rv_->mem = true;
            cbStmts.push(let(rv_, retype(nameOf(pv, cc.loc), types.ptr(ct)), d.loc));
            Ent* e = bind(d.name, Ent::Var_, ct, d.loc);
            e->var = rv_;
            e->isRef = true;
            e->cnst = d.cnst;
            e->ptrConst = d.ptrConst;
            e->rank = sp.rank;
            e->enumScope = sp.enumScope;
          } else if (ct->kind == Type::Ptr) {
            // Itanium ABI: for catch (T* p), __cxa_begin_catch returns the T* value directly
            Var* lv = newVar(d.name, ct, d.loc);
            lv->mem = true;
            cbStmts.push(let(lv, retype(nameOf(pv, cc.loc), ct), d.loc));
            Ent* e = bind(d.name, Ent::Var_, ct, d.loc);
            e->var = lv;
            e->cnst = d.cnst;
            e->ptrConst = d.ptrConst;
            e->rank = sp.rank;
          } else if (ct->kind == Type::Struct) {
            CStruct* cs = (CStruct*)ct->sd;
            Var* lv = newVar(d.name, ct, d.loc);
            lv->mem = true;
            cbStmts.push(let(lv, nullptr, d.loc));
            Vec<Expr*> cargs;
            cargs.push(deref(retype(nameOf(pv, cc.loc), types.ptr(ct)), cc.loc));
            cxxConstruct(cs, addrOf(nameOf(lv, d.loc), types.ptr(ct)), cargs, d.loc, cbStmts);
            if (cs->dtorFn) {
              Stmt* dd = mkS(SK::Defer, d.loc);
              dd->then_ = cxxDestruct(cs, addrOf(nameOf(lv, d.loc), types.ptr(ct)), d.loc, false);
              cbStmts.push(dd);
            }
            Ent* e = bind(d.name, Ent::Var_, ct, d.loc);
            e->var = lv;
            e->cnst = d.cnst;
          } else {
            Var* lv = newVar(d.name, ct, d.loc);
            lv->mem = true;
            cbStmts.push(let(lv, deref(retype(nameOf(pv, cc.loc), types.ptr(ct)), cc.loc), d.loc));
            Ent* e = bind(d.name, Ent::Var_, ct, d.loc);
            e->var = lv;
            e->cnst = d.cnst;
            e->rank = sp.rank;
            e->enumScope = sp.enumScope;
          }
        }
      }
      cbStmts.push(block());
      leave(mark);
      Stmt* cb = mkS(SK::Block, cc.loc);
      cb->body = A.slice(cbStmts);
      cc.body = cb;
      catches.push(cc);
    }
    if (!catches.n)
      cError(l, "expected 'catch' after 'try' block");
    Stmt* ts = mkS(SK::Try, l);
    ts->then_ = tryBody;
    ts->catches = A.slice(catches);
    out.push(ts);
  }
  Expr* cxxTypeidExpr(const Loc& l) {
    cxxEnableEh();
    at++;  // consume 'typeid'
    expect(T_LPAREN);
    Type* tiTy = nullptr;
    if (CxxScope* stdSc = cxxLookupScopeIn(globalNs, strtab.intern("std")))
      if (Ent* te = cxxLookupInScope(stdSc, strtab.intern("type_info"), true))
        tiTy = te->ty;
    if (!tiTy)
      tiTy = types.tvoid;
    Expr* tiPtr = nullptr;
    if (isType()) {
      bool isRef = false, isConst = false, isRval = false, ptrC = false;
      u8 rk = 0;
      CxxScope* esc = nullptr;
      Type* t = typeName_(&rk, &isRef, &isConst, &isRval, &ptrC, &esc);
      Var* zti = cxxTypeInfoGlobal(t, false, ptrC, rk, esc, l);
      tiPtr = mk(EK::Addr, types.ptr(tiTy), l);
      tiPtr->var = zti;
    } else {
      unevalDepth++;
      Expr* e = expr();
      unevalDepth--;
      Type* et = e->ty->plain();
      if (et->kind == Type::Struct && ((CStruct*)et->sd)->hasVptr && isLval(e)) {
        Expr* vp = deref(retype(addrOf(e, types.ptr(et)), types.ptr(types.ptr(types.ptr(tiTy)))), l);
        tiPtr = deref(advance(vp, num((u64)(i64)-1, tintptr(), l), false, l), l);
      } else {
        Var* zti = cxxTypeInfoGlobal(et, false, e->cPtrConst, e->cRank, nullptr, l);
        tiPtr = mk(EK::Addr, types.ptr(tiTy), l);
        tiPtr->var = zti;
      }
    }
    expect(T_RPAREN);
    Expr* r = deref(tiPtr, l);
    r->cConst = true;
    return r;
  }
  Var* cxxEmitOneVtable(CStruct* d, Sym name, const Vec<CxxFunc*>& slots, u64 vpOff) {
    Type* pu8 = types.ptr(types.tu8);
    Type* vty = types.array(pu8, slots.n + 2);
    Var* gv = global(name, vty, d->loc);
    gv->mut = false;
    gv->pub = !isInAnonNs(d->scope);
    Vec<Expr*> elems;
    elems.push(num((u64)(-(i64)vpOff), pu8, d->loc));
    if (cxxHasRtti()) {
      Var* zti = cxxTypeInfoGlobal(d->ty, false, false, 0, nullptr, d->loc);
      Expr* ta = mk(EK::Addr, pu8, d->loc);
      ta->var = zti;
      elems.push(ta);
    } else {
      elems.push(num(0, pu8, d->loc));
    }
    for (CxxFunc* s : slots) {
      if (s->isPure) {
        elems.push(num(0, pu8, d->loc));
      } else {
        u64 ownerOff = 0;
        baseOffset(d, s->owner, ownerOff);
        i64 delta = (i64)ownerOff - (i64)vpOff;
        Func* target = delta ? cxxEmitVtableThunk(d, s, delta) : s->fn;
        addFunc(target);
        if (target->pub) {
          Extern* g = ext(target->name);
          if (!g->used)
            g->useLoc = d->loc;
          g->used = true;
        }
        Expr* a = mk(EK::Addr, pu8, d->loc);
        a->fn = target;
        elems.push(a);
      }
    }
    Expr* lit = mk(EK::ArrayLit, vty, d->loc);
    lit->args = A.slice(elems);
    gv->weak = gv->pub;
    addGlobal(gv, lit);
    return gv;
  }
  void cxxEmitVtable(CStruct* d) {
    if (!d->isPolymorphic)
      return;
    StrBuf vb;
    vb.put("_ZTV");
    if (d->scope && d->scope->parent && d->scope->parent != globalNs) {
      vb.put('N');
      mangleScopeChain(vb, d->scope);
      vb.put('E');
    } else {
      mangleNamePart(vb, S(d->name));
      if (d->tmplArgsMangled)
        vb.put(S(d->tmplArgsMangled));
    }
    Sym baseName = vb.intern();
    d->cxxVtable = cxxEmitOneVtable(d, baseName, d->vslots, d->vptrOff);
    for (u32 i = 0; i < d->secVtables.n; i++) {
      CStruct::SecVtable& sv = d->secVtables[i];
      u64 boff = 0;
      baseOffset(d, sv.base, boff);
      sv.off = boff + sv.base->vptrOff;
      Sym secName = strtab.internf("%s_sec%u", S(baseName), i);
      sv.vtable = cxxEmitOneVtable(d, secName, sv.vslots, sv.off);
    }
  }
  void cxxClassBody(CStruct* d, bool structPacked) {
    d->state = 1;
    if (!d->scope) {
      d->scope = A.make<CxxScope>();
      d->scope->name = d->name;
      d->scope->isClass = true;
      d->scope->cls = d;
      d->scope->parent = curClass ? curClass->scope : curNs;
    }
    CStruct* savedCls = curClass;
    curClass = d;
    u8 curAccess = d->isClass ? 2 : 0;  // 0=public, 1=protected, 2=private
    expect(T_LBRACE);

    // Pass 1: collect fields, nested types, static members, and method/ctor/dtor declarations
    Vec<Member_> dataMembers;
    Vec<CxxFunc*> deferredBodies;
    Vec<CxxFunc*> defaultedFns;
    Vec<u32> deferredAsserts;
    while (!accept(T_RBRACE)) {
      if (at >= toks.n)
        cError(d->loc, "'{' without '}' in class '%s'", S(d->name));
      Spec asp;
      attributes(&asp);
      if (accept(T_SEMI))
        continue;
      if (key() == K_static_assert || key() == K__Static_assert) {
        deferredAsserts.push(at);
        at++;
        if (k() == T_LPAREN)
          skipParens();
        expect(T_SEMI);
        continue;
      }
      if (key() == K_template) {
        cxxParseTemplateDecl(true, curAccess);
        continue;
      }
      if (key() == K_using) {
        cxxUsing(nullptr);
        continue;
      }
      if ((key() == K_public || key() == K_protected || key() == K_private) && k(1) == T_COLON) {
        curAccess = key() == K_public ? 0 : key() == K_protected ? 1
                                                                 : 2;
        at += 2;
        continue;
      }
      bool hasFriend = key() == K_friend;
      if (!hasFriend && (key() == K_constexpr || key() == K_consteval || key() == K_inline)) {
        u32 fs = at;
        while (fs < toks.n && toks[fs].k == T_IDENT && toks[fs].s < kw.n &&
               (kw[toks[fs].s] == K_constexpr || kw[toks[fs].s] == K_consteval || kw[toks[fs].s] == K_inline))
          fs++;
        if (fs < toks.n && toks[fs].k == T_IDENT && toks[fs].s < kw.n && kw[toks[fs].s] == K_friend)
          hasFriend = true;
      }
      if (hasFriend) {
        if (key() == K_friend)
          at++;
        // Check if this is a friend function declaration/definition (not class/struct/union/template)
        bool isInlineFn = false, isDeclFn = false;
        if (key() != K_class && key() != K_struct && key() != K_union && key() != K_template) {
          u32 s = at;
          bool sawPar = false, sawColBeforePar = false;
          while (s < toks.n && toks[s].k != T_SEMI && toks[s].k != T_LBRACE) {
            if (toks[s].k == T_LPAREN)
              sawPar = true;
            if (toks[s].k == C_DCOLON && !sawPar)
              sawColBeforePar = true;
            s++;
          }
          isInlineFn = sawPar && s < toks.n && toks[s].k == T_LBRACE;
          isDeclFn = sawPar && !sawColBeforePar && s < toks.n && toks[s].k == T_SEMI;
        }
        if (isInlineFn || isDeclFn) {
          Spec fsp;
          specifiers(fsp);
          if (isInlineFn)
            fsp.inl = true;
          Declor fdc;
          declarator(fsp.ty, fsp.cnst, fdc, fsp.isRef, fsp.isRvalRef);
          if (isFnType(fdc.ty) && fdc.name) {
            CxxFunc* cf = cxxDeclareFunc(fdc, fsp, curNs, nullptr, MK_NONE, 0);
            cf->friendClass = d;
            if (k() == T_LBRACE) {
              if (cf->fn && cf->fn->pub)
                cf->fn->weak = true;
              cf->bodyTok = at;
              skipBraces();
              deferredBodies.push(cf);
            } else if (k() == T_ASSIGN && (key(1) == K_default || key(1) == K_delete)) {
              bool isDel = key(1) == K_delete;
              at += 2;
              expect(T_SEMI);
              if (isDel)
                cf->isDeleted = true;
              else {
                cf->isDefaulted = true;
                if (cf->fn && cf->fn->pub)
                  cf->fn->weak = true;
              }
            } else {
              accept(T_SEMI);
            }
            continue;
          }
        }
        while (at < toks.n && k() != T_SEMI && k() != T_LBRACE)
          at++;
        if (k() == T_LBRACE)
          skipBraces();
        else
          accept(T_SEMI);
        continue;
      }
      // Check for destructor: [virtual] ~Cls()
      bool dtorVirtual = false;
      u32 save = at;
      while (key() == K_virtual || key() == K_inline || key() == K_constexpr) {
        dtorVirtual |= key() == K_virtual;
        at++;
      }
      if (k() == T_TILDE && k(1) == T_IDENT && peek(1).s == d->name) {
        Loc dl = loc();
        at += 2;
        Declor dc;
        dc.name = d->name;
        dc.loc = dl;
        dc.isDtor = true;
        dc.ty = suffix(types.tvoid, &dc.params, false, false, false, &dc);
        Spec dsp = asp;
        attributes(&dsp);
        dsp.isVirtual = dtorVirtual;
        CxxFunc* cf = cxxDeclareFunc(dc, dsp, d->scope, d, MK_DTOR, curAccess);
        if (k() == T_ASSIGN && (key(1) == K_default || key(1) == K_delete)) {
          bool isDel = key(1) == K_delete;
          at += 2;
          expect(T_SEMI);
          if (isDel)
            cf->isDeleted = true;
          else {
            cf->isDefaulted = true;
            defaultedFns.push(cf);
          }
        } else if (k() == T_LBRACE) {
          cf->bodyTok = at;
          skipBraces();
          deferredBodies.push(cf);
        } else {
          expect(T_SEMI);
        }
        continue;
      }
      // Check for constructor: [explicit] [inline] [constexpr] Cls(...)
      at = save;
      bool ctorExplicit = false, ctorInline = false, ctorVirtual = false;
      while (key() == K_explicit || key() == K_inline || key() == K_constexpr || key() == K_consteval ||
             key() == K_virtual || key() == K___attribute__ || (k() == T_LBRACK && k(1) == T_LBRACK)) {
        if (key() == K___attribute__ || (k() == T_LBRACK && k(1) == T_LBRACK)) {
          attributes();
          continue;
        }
        if (key() == K_explicit) {
          ctorExplicit = true;
          at++;
          if (k() == T_LPAREN) {
            at++;
            i64 ev = 1;
            Expr* ee = expr();
            evalInt(ee, ev);
            ctorExplicit = ev != 0;
            expect(T_RPAREN);
          }
          continue;
        }
        ctorInline |= key() == K_inline || key() == K_constexpr || key() == K_consteval;
        ctorVirtual |= key() == K_virtual;
        at++;
      }
      // Check for conversion operator: [explicit] [inline] [constexpr] [virtual] operator Type() [const]
      if (key() == K_operator) {
        Loc ol = loc();
        at++;
        Spec tsp;
        specifiers(tsp);
        Type* convTy = tsp.ty;
        bool isCnst = tsp.cnst, isRef = tsp.isRef, isRval = tsp.isRvalRef;
        for (;;) {
          if (accept(T_STAR)) {
            convTy = ptrTo(convTy);
            isCnst = false;
            isRef = false;
            isRval = false;
            while (key() == K_const || key() == K_volatile || key() == K_restrict) {
              if (key() == K_const)
                isCnst = true;
              at++;
            }
          } else if (accept(T_ANDAND)) {
            if (!isRef) {
              isRef = true;
              isRval = true;
            }
          } else if (accept(T_AMP)) {
            isRef = true;
            isRval = false;
          } else {
            break;
          }
        }
        Declor dc;
        dc.name = strtab.internf("operator %s", typeName(convTy->plain()));
        dc.loc = ol;
        dc.isOp = true;
        dc.isRef = isRef;
        dc.isRvalRef = isRval;
        dc.cnst = isCnst;
        dc.ty = suffix(convTy, &dc.params, isCnst, false, isRef, &dc);
        Spec osp = asp;
        attributes(&osp);
        osp.isExplicit = ctorExplicit;
        osp.inl = ctorInline;
        osp.isVirtual = ctorVirtual;
        CxxFunc* cf = cxxDeclareFunc(dc, osp, d->scope, d, MK_METHOD, curAccess);
        cf->isConvOp = true;
        d->convOps.push(cf);
        if (k() == T_ASSIGN && (key(1) == K_default || key(1) == K_delete)) {
          bool isDel = key(1) == K_delete;
          at += 2;
          expect(T_SEMI);
          if (isDel)
            cf->isDeleted = true;
        } else if (k() == T_LBRACE) {
          cf->bodyTok = at;
          skipBraces();
          deferredBodies.push(cf);
        } else {
          expect(T_SEMI);
        }
        continue;
      }
      if (k() == T_IDENT && peek().s == d->name && k(1) == T_LPAREN) {
        // Check for C++20 abbreviated constructor template: Cls([Concept<...>] auto x, ...)
        u32 abAutoCnt = 0;
        {
          u32 ps = at + 2, p2 = 0, a2 = 0;
          while (ps < toks.n && (p2 || toks[ps].k != T_RPAREN)) {
            u16 tk = toks[ps].k;
            if (tk == T_LPAREN || tk == T_LBRACK)
              p2++;
            else if ((tk == T_RPAREN || tk == T_RBRACK) && p2)
              p2--;
            else if (!p2) {
              if (tk == T_LT)
                a2++;
              else if (tk == T_GT && a2)
                a2--;
              else if (tk == T_SHR && a2)
                a2 = a2 >= 2 ? a2 - 2 : 0;
              else if (!a2 && tk == T_IDENT && toks[ps].s < kw.n && kw[toks[ps].s] == K_auto)
                abAutoCnt++;
            }
            ps++;
          }
        }
        if (abAutoCnt) {
          Loc cl = loc();
          CxxFuncTmpl* ft = A.make<CxxFuncTmpl>();
          ft->name = d->name;
          ft->scope = d->scope;
          ft->owner = d;
          ft->access = curAccess;
          ft->isAbbrevTmpl = true;
          ft->declTok = save;
          ft->paramStartTok = at + 2;
          at++;
          skipParens();
          ft->paramEndTok = at - 1;
          while (key() == K_noexcept || key() == K_requires) {
            if (key() == K_noexcept) {
              at++;
              if (k() == T_LPAREN)
                skipParens();
            } else {
              ft->reqTok = at + 1;
              cxxSkipRequiresClause();
            }
          }
          cxxSkipDeclOrBody();
          ft->endTok = at;
          ft->loc = cl;
          for (u32 ai = 0; ai < abAutoCnt; ai++) {
            CxxTmplParam tp;
            tp.isType = true;
            tp.name = strtab.internf("__ab%u", ai);
            tp.loc = cl;
            ft->params.push(tp);
          }
          d->ctorTmpls.push(ft);
          d->hasUserCtor = true;
          continue;
        }
        Loc cl = loc();
        at++;
        Declor dc;
        dc.name = d->name;
        dc.loc = cl;
        dc.ty = suffix(types.tvoid, &dc.params, false, false, false, &dc);
        Spec csp = asp;
        attributes(&csp);
        csp.isExplicit = ctorExplicit;
        csp.inl = ctorInline;
        CxxFunc* cf = cxxDeclareFunc(dc, csp, d->scope, d, MK_CTOR, curAccess);
        if (k() == T_ASSIGN && (key(1) == K_default || key(1) == K_delete)) {
          bool isDel = key(1) == K_delete;
          at += 2;
          expect(T_SEMI);
          if (isDel)
            cf->isDeleted = true;
          else {
            cf->isDefaulted = true;
            defaultedFns.push(cf);
          }
        } else if (k() == T_COLON || k() == T_LBRACE) {
          if (k() == T_COLON) {
            cf->initListTok = at;
            while (at < toks.n) {
              if (k() == T_LPAREN) {
                skipParens();
              } else if (k() == T_LBRACE) {
                u32 bSave = at;
                skipBraces();
                if (k() == T_COMMA || k() == T_LBRACE)
                  continue;
                at = bSave;
                break;
              } else {
                at++;
              }
            }
          }
          cf->bodyTok = at;
          skipBraces();
          deferredBodies.push(cf);
        } else {
          expect(T_SEMI);
        }
        continue;
      }
      at = save;
      Spec sp = asp;
      specifiers(sp);
      if (accept(T_SEMI)) {
        // Anonymous struct or union member: union { ... };
        if (sp.ty && sp.ty->kind == Type::Struct && std::string_view(S(((CStruct*)sp.ty->sd)->name)) == "anonymous") {
          Member_ mb;
          mb.name = 0;
          mb.loc = loc();
          mb.ty = sp.ty;
          mb.access = curAccess;
          dataMembers.push(mb);
        }
        continue;
      }
      if (sp.store == K_typedef) {
        do {
          Declor dc;
          declarator(sp.ty, sp.cnst, dc, sp.isRef, sp.isRvalRef);
          if (dc.ty->plain() == sp.ty->plain() && dc.ty->plain()->kind == Type::Struct) {
            CStruct* cs = (CStruct*)dc.ty->plain()->sd;
            if (std::string_view(S(cs->name)) == "anonymous") {
              cs->name = dc.name;
              if (cs->scope)
                cs->scope->name = dc.name;
            }
          }
          Ent* td = A.make<Ent>();
          td->k = Ent::Typedef;
          td->ty = dc.ty;
          td->cnst = dc.cnst;
          td->rank = (dc.ty == sp.ty || ((dc.ty->kind == Type::Ptr || dc.ty->kind == Type::Array) && sp.ty &&
                                         dc.ty->elem->plain() == sp.ty->plain()))
                         ? sp.rank
                         : 0;
          td->isRef = dc.isRef;
          td->isRvalRef = dc.isRvalRef;
          td->ptrConst = dc.ptrConst || (sp.ptrConst && dc.ty == sp.ty);
          td->enumScope = dc.ty == sp.ty ? sp.enumScope : nullptr;
          td->loc = dc.loc;
          d->scope->setEnt(dc.name, td);
        } while (accept(T_COMMA));
        expect(T_SEMI);
        continue;
      }
      bool first = true;
      for (;; first = false) {
        Declor dc;
        if (k() != T_COLON)
          declarator(sp.ty, sp.cnst, dc, sp.isRef, sp.isRvalRef);
        else
          dc.ty = sp.ty, dc.loc = loc();
        if (isFnType(dc.ty)) {
          u8 mk = sp.store == K_static ? MK_STATIC : MK_METHOD;
          Spec fsp = sp;
          attributes(&fsp);
          CxxFunc* cf = cxxDeclareFunc(dc, fsp, d->scope, d, mk, curAccess);
          if (first && k() == T_ASSIGN && (key(1) == K_default || key(1) == K_delete)) {
            bool isDel = key(1) == K_delete;
            at += 2;
            expect(T_SEMI);
            if (isDel)
              cf->isDeleted = true;
            else {
              cf->isDefaulted = true;
              defaultedFns.push(cf);
            }
            break;
          }
          if (first && k() == T_LBRACE) {
            if (cf->fn && cf->fn->pub)
              cf->fn->weak = true;
            cf->bodyTok = at;
            skipBraces();
            deferredBodies.push(cf);
            break;
          }
          if (!accept(T_COMMA)) {
            expect(T_SEMI);
            break;
          }
          continue;
        }
        if (sp.store == K_static) {
          // Static data member
          Sym link = mangleGlobal(dc.name, d->scope);
          Var* gv = global(link, dc.ty, dc.loc);
          gv->pub = !isInAnonNs(d->scope);
          gv->weak = gv->pub && (sp.inl || sp.isConstexpr || (dc.cnst && k() == T_ASSIGN) || d->tmpl != nullptr);
          gv->mut = !dc.cnst || dc.ty->anyVol();
          Extern* x = gv->pub ? ext(link) : nullptr;
          if (x && !x->var)
            x->var = gv;
          Ent* e = A.make<Ent>();
          e->k = Ent::Var_;
          e->ty = dc.ty;
          e->cnst = dc.cnst;
          e->var = gv;
          e->loc = dc.loc;
          e->enumScope = sp.enumScope;
          if (sp.enumScope)
            e->enumName = sp.enumScope->name;
          d->scope->setEnt(dc.name, e);
          if (accept(T_ASSIGN) || k() == T_LBRACE) {
            Expr* raw = sp.isAuto ? rv(assignment()) : initializer(dc.ty, dc.loc);
            if (sp.isAuto) {
              dc.ty = raw->ty->plain();
              if (!e->enumName) {
                e->enumName = getExprEnum(raw);
                if (!e->enumName && raw->k == EK::Int && raw->sym)
                  e->enumName = raw->sym;
              }
            }
            gv->ty = e->ty = dc.ty;
            Expr* iv = tryConstant(raw);
            if (iv) {
              if ((dc.cnst || sp.isConstexpr) && iv->k == EK::Int) {
                gv->value = iv;
                e->k = Ent::Enum;
                e->val = (i64)iv->ival;
              }
              if (x) {
                x->init = iv;
                x->defined = true;
                x->tentative = true;
              } else {
                addGlobal(gv, iv);
              }
            } else {
              gv->mut = true;
              if (x)
                x->tentative = true;
              else
                addGlobal(gv, nullptr);
              cxxGlobalInits.push(effect(assign(nameOf(gv, dc.loc), raw, dc.loc)));
            }
          } else if (sp.inl) {
            if (x)
              x->tentative = true;
            else
              addGlobal(gv, nullptr);
          }
          if (!accept(T_COMMA)) {
            expect(T_SEMI);
            break;
          }
          continue;
        }
        // Non-static data member
        Member_ mb;
        mb.name = dc.name;
        mb.loc = dc.loc;
        mb.ty = dc.ty;
        mb.isRef = dc.isRef;
        mb.isConst = dc.cnst;
        mb.ptrConst = dc.ptrConst;
        mb.isMutable = sp.isMutable;
        mb.access = curAccess;
        mb.rank = dc.ty == sp.ty ? sp.rank : 0;
        mb.enumScope = (dc.ty == sp.ty ||
                        ((dc.ty->kind == Type::Ptr || dc.ty->kind == Type::Array) &&
                         dc.ty->elem->plain() == sp.ty->plain()))
                           ? sp.enumScope
                           : nullptr;
        if (accept(T_COLON)) {
          i64 w = constInt("a bit-field's width");
          mb.isBit = true;
          mb.bits = (u32)w;
        } else if (!mb.isRef) {
          if (!(mb.ty->plain()->kind == Type::Array && mb.ty->plain()->len == 0))
            needComplete(mb.ty, dc.loc);
          cxxCheckAbstract(mb.ty, dc.loc);
        }
        Spec msp = sp;
        attributes(&msp);
        mb.align = msp.align;
        mb.packed = msp.packed;
        mb.isRvalRef = dc.isRvalRef;
        if (k() == T_ASSIGN || k() == T_LBRACE) {
          mb.defInitTok = at;
          if (k() == T_LBRACE) {
            skipBraces();
          } else {
            at++;
            u32 nest = 0;
            while (at < toks.n && (nest || (k() != T_COMMA && k() != T_SEMI))) {
              if (!nest && k() == T_LT && at > 0 && toks[at - 1].k == T_IDENT) {
                u32 endGt = skipAngleBrackets(at);
                if (endGt > at && endGt < toks.n &&
                    (toks[endGt].k == T_LPAREN || toks[endGt].k == T_LBRACE || toks[endGt].k == C_DCOLON)) {
                  at = endGt;
                  continue;
                }
              }
              if (k() == T_LPAREN || k() == T_LBRACK || k() == T_LBRACE)
                nest++;
              else if (k() == T_RPAREN || k() == T_RBRACK || k() == T_RBRACE)
                nest--;
              at++;
            }
          }
        }
        dataMembers.push(mb);
        if (!accept(T_COMMA)) {
          expect(T_SEMI);
          break;
        }
      }
    }

    // Check if implicit destructor is needed (before vtable, so virtual dtor slot is updated)
    bool needSynthDtor = false;
    bool baseVirtDtor = false;
    for (const CStruct::BaseSub& bs : d->cxxBases) {
      if (bs.base->dtorFn) {
        needSynthDtor = true;
        if (bs.base->dtorFn->isVirtual)
          baseVirtDtor = true;
      }
    }
    if (!needSynthDtor)
      for (const Member_& mb : dataMembers)
        if (!mb.isRef && cxxNeedsMemberDtor(mb.ty->plain()))
          needSynthDtor = true;

    // Build vtable first (determines isPolymorphic, ownsVptr, isAbstract, cxxVtable)
    // Temporarily populate d->members with dataMembers for synth dtor if needed later
    if (!d->dtorFn && (needSynthDtor || baseVirtDtor)) {
      // Reserve dtorFn placeholder so vtable gets the slot; emit body after layout
      CxxFunc* cf = A.make<CxxFunc>();
      cf->name = d->name;
      cf->scope = d->scope;
      cf->owner = d;
      cf->member = MK_DTOR;
      cf->retTy = types.tvoid;
      cf->isImplicit = true;
      cf->isVirtual = baseVirtDtor;
      cf->loc = d->loc;
      cf->mangled = mangleFunc(cf);
      Vec<Type*> ps;
      ps.push(types.ptr(d->ty));
      Func* f = A.make<Func>();
      f->name = cf->mangled;
      f->loc = d->loc;
      f->pub = !isInAnonNs(d->scope);
      f->weak = f->pub;
      f->ty = types.fn(types.tvoid, ps);
      f->ret = types.tvoid;
      cf->fn = f;
      d->dtorFn = cf;
      d->dtor = f;
    }

    cxxAssignVslots(d);
    bool hasVirtBase = false;
    for (const CStruct::BaseSub& bs : d->cxxBases)
      if (bs.isVirtual)
        hasVirtBase = true;
    if (hasVirtBase && !d->vptrBase) {
      d->ownsVptr = true;
      d->hasVptr = true;
      d->isPolymorphic = true;
    }

    d->isEmptyClass = !d->isUnion && !d->isPolymorphic && !d->ownsVptr && dataMembers.n == 0;
    if (d->isEmptyClass)
      for (const CStruct::BaseSub& bs : d->cxxBases)
        if (bs.isVirtual || !bs.base->isEmptyClass) {
          d->isEmptyClass = false;
          break;
        }

    // Assemble final member list: non-virtual bases, .vptr (if ownsVptr), dataMembers, virtual bases
    d->members.clear();
    Vec<u32> baseMemIdx;
    baseMemIdx.resize(d->cxxBases.n);
    for (u32 i = 0; i < d->cxxBases.n; i++) {
      if (d->cxxBases[i].isVirtual)
        continue;
      baseMemIdx[i] = d->members.n;
      Member_ bm;
      bm.name = i == 0 ? strtab.intern(".base") : strtab.internf(".base%u", i);
      bm.loc = d->loc;
      bm.ty = d->cxxBases[i].base->ty;
      if (d->cxxBases[i].base->isEmptyClass) {
        bool dup = false;
        for (u32 j = 0; j < i; j++)
          if (!d->cxxBases[j].isVirtual && d->cxxBases[j].base == d->cxxBases[i].base)
            dup = true;
        if (!dup)
          bm.isEmptyBase = true;
      }
      d->members.push(bm);
    }
    if (d->ownsVptr) {
      Member_ vm;
      vm.name = strtab.intern(".vptr");
      vm.loc = d->loc;
      vm.ty = types.ptr(types.ptr(types.tu8));
      d->members.push(vm);
    }
    for (const Member_& mb : dataMembers)
      d->members.push(mb);
    for (u32 i = 0; i < d->cxxBases.n; i++) {
      if (!d->cxxBases[i].isVirtual)
        continue;
      baseMemIdx[i] = d->members.n;
      Member_ bm;
      bm.name = i == 0 ? strtab.intern(".base") : strtab.internf(".base%u", i);
      bm.loc = d->loc;
      bm.ty = d->cxxBases[i].base->ty;
      d->members.push(bm);
    }

    // Layout struct (for reference members, storage type is ptr(mb.ty))
    Vec<Type*> origRefTys;
    for (Member_& mb : d->members) {
      origRefTys.push(mb.ty);
      if (mb.isRef)
        mb.ty = types.ptr(mb.ty->plain());
    }
    layoutStruct(d, structPacked);
    for (u32 i = 0; i < d->members.n; i++)
      d->members[i].ty = origRefTys[i];
    for (u32 i = 0; i < d->cxxBases.n; i++)
      d->cxxBases[i].off = d->members[baseMemIdx[i]].off;
    if (!d->isUnion && d->size == 0)
      d->size = 1;
    if (d->ownsVptr) {
      Sym svp = strtab.intern(".vptr");
      for (const Member_& mb : d->members)
        if (mb.name == svp) {
          d->vptrOff = mb.off;
          break;
        }
    } else if (d->vptrBase) {
      for (const CStruct::BaseSub& bs : d->cxxBases)
        if (bs.base == d->vptrBase) {
          d->vptrOff = bs.off + bs.base->vptrOff;
          break;
        }
    }
    cxxEmitVtable(d);
    d->state = 2;
    if (deferredAsserts.n) {
      u32 savedAt = at;
      for (u32 ap : deferredAsserts) {
        at = ap;
        staticAssert();
      }
      at = savedAt;
    }

    // Now emit implicit dtor body if we created a placeholder
    if (d->dtorFn && d->dtorFn->isImplicit && !d->dtorFn->defined) {
      CxxFunc* cf = d->dtorFn;
      Func* f = cf->fn;
      f->checked = true;
      cf->defined = true;
      if (f->pub) {
        Extern* x = ext(f->name);
        x->fn = f;
        x->defined = true;
      }
      addFunc(f);
      Func* savedFn = fn;
      fn = f;
      Var* tv = newVar(strtab.intern("this"), types.ptr(d->ty), d->loc);
      tv->param = true;
      tv->mut = false;
      Vec<Param> fps;
      Param q;
      q.name = tv->name;
      q.loc = d->loc;
      q.var = tv;
      fps.push(q);
      f->params = A.slice(fps);
      Vec<Stmt*> ss;
      for (u32 i = d->members.n; i-- > 0;) {
        const Member_& mb = d->members[i];
        if (isSynthMember(mb.name) || mb.isRef)
          continue;
        if (cxxNeedsMemberDtor(mb.ty->plain())) {
          Expr* fld = field(nameOf(tv, d->loc), mb.ty, mb.off, d->loc);
          cxxDestructMember(mb.ty->plain(), fld, ss, d->loc);
        }
      }
      for (u32 i = d->cxxBases.n; i-- > 0;) {
        const CStruct::BaseSub& bs = d->cxxBases[i];
        if (bs.base->dtorFn)
          ss.push(cxxDestruct(bs.base, cxxPtrAdjust(nameOf(tv, d->loc), types.ptr(bs.base->ty), (i64)bs.off, d->loc), d->loc, false));
      }
      Stmt* b = mkS(SK::Block, d->loc);
      b->body = A.slice(ss);
      f->body = b;
      fn = savedFn;
    }

    // Emit implicit default ctor if needed
    bool anyBaseDefCtor = false;
    for (const CStruct::BaseSub& bs : d->cxxBases)
      if (bs.base->defCtor)
        anyBaseDefCtor = true;
    bool needSynthCtor = !d->hasUserCtor && (d->hasVptr || anyBaseDefCtor);
    if (!needSynthCtor && !d->hasUserCtor)
      for (const Member_& mb : dataMembers) {
        if (mb.defInitTok || (!mb.isRef && cxxNeedsMemberCtor(mb.ty->plain())))
          needSynthCtor = true;
        if (!mb.name && mb.ty->plain()->kind == Type::Struct)
          for (const Member_& sub : ((CStruct*)mb.ty->plain()->sd)->members)
            if (sub.defInitTok)
              needSynthCtor = true;
      }
    if (d->dtorFn && d->dtorFn->isDeleted)
      d->dtor = nullptr;
    if (needSynthCtor)
      cxxEmitSynthCtor(d);
    cxxSynthesizeSpecialMembers(d);
    if ((d->dtorFn && (d->dtorFn->isVirtual || (!d->dtorFn->isDefaulted && !d->dtorFn->isImplicit))) ||
        (d->copyCtor && !d->copyCtor->isDefaulted && !d->copyCtor->isImplicit) ||
        (d->moveCtor && !d->moveCtor->isDefaulted && !d->moveCtor->isImplicit))
      d->nonTrivial = true;
    for (const CStruct::BaseSub& bs : d->cxxBases)
      if (bs.base->nonTrivial)
        d->nonTrivial = true;
    for (const Member_& mb : dataMembers)
      if (!mb.isRef && mb.ty->plain()->kind == Type::Struct && mb.ty->plain()->sd->nonTrivial)
        d->nonTrivial = true;
    for (CxxFunc* cf : deferredBodies)
      if (cf->fn && cf->fn->pub)
        cf->fn->weak = true;
    for (CxxFunc* df : defaultedFns) {
      if (df->fn && df->fn->pub)
        df->fn->weak = true;
      if (df->isVirtual)
        cxxEmitDefaultedFn(d, df);
    }

    // Pass 2: parse deferred inline method/ctor/dtor bodies
    // For nested classes, defer until the outermost enclosing class is complete.
    // For class template instances, lazily instantiate non-virtual methods on first use (C++ [temp.inst]/2)
    if (savedCls && savedCls->state != 2) {
      for (CxxFunc* cf : deferredBodies) {
        if (cf->defined || (d->tmpl && !cf->isVirtual) ||
            (!cf->isVirtual && !cf->isConstexpr && !cf->autoRet && cf->member == MK_METHOD && cf->fn && cf->fn->weak))
          continue;
        cxxPendingBodies.push(cf);
      }
    } else {
      u32 savedAt = at;
      for (CxxFunc* cf : deferredBodies) {
        if (cf->defined || (d->tmpl && !cf->isVirtual) ||
            (!cf->isVirtual && !cf->isConstexpr && !cf->autoRet && cf->member == MK_METHOD && cf->fn && cf->fn->weak))
          continue;
        at = cf->initListTok ? cf->initListTok : cf->bodyTok;
        u32 savedUneval = unevalDepth;
        if (cf->autoRet)
          unevalDepth = 0;
        cxxDefineFunc(cf, cf->initListTok != 0);
        unevalDepth = savedUneval;
      }
      while (cxxPendingBodies.n) {
        Vec<CxxFunc*> batch = std::move(cxxPendingBodies);
        cxxPendingBodies.clear();
        Vec<CxxFunc*> stillPending;
        u32 done = 0;
        for (CxxFunc* cf : batch) {
          if (cf->defined)
            continue;
          bool ready = true;
          for (CxxScope* sc = cf->owner->scope; sc; sc = sc->parent)
            if (sc->isClass && sc->cls && sc->cls->state != 2) {
              ready = false;
              break;
            }
          if (!ready) {
            stillPending.push(cf);
            continue;
          }
          curClass = cf->owner ? cf->owner : cf->friendClass;
          at = cf->initListTok ? cf->initListTok : cf->bodyTok;
          u32 savedUneval = unevalDepth;
          if (cf->autoRet)
            unevalDepth = 0;
          cxxDefineFunc(cf, cf->initListTok != 0);
          unevalDepth = savedUneval;
          done++;
        }
        for (CxxFunc* cf : stillPending)
          cxxPendingBodies.push(cf);
        if (!done)
          break;
      }
      at = savedAt;
    }
    curClass = savedCls;
  }
  void cxxInstantiateClassTmplMethod(CxxFunc* cf) {
    CStruct* cls = cf->owner ? cf->owner : cf->friendClass;
    TokPos savedPos = savePos();
    CxxScope* savedNs = curNs;
    if (cls && cls->tmpl)
      curNs = cls->tmpl->scope;
    u32 mark = enter();
    if (cls) {
      Vec<Sym> boundNames;
      for (CxxScope* sc = cls->scope; sc; sc = sc->parent)
        if (sc->isClass && sc->cls && sc->cls->tmplBindings.n)
          for (const auto& b : sc->cls->tmplBindings) {
            bool dup = false;
            for (Sym ex : boundNames)
              if (ex == b.first) {
                dup = true;
                break;
              }
            if (!dup) {
              boundNames.push(b.first);
              cxxBindTmplArg(b.first, b.second, sc->cls->loc);
            }
          }
    }
    at = cf->initListTok ? cf->initListTok : cf->bodyTok;
    pendingGt = false;
    inTmplArg = false;
    u32 savedUneval = unevalDepth;
    if (cf->autoRet)
      unevalDepth = 0;
    cxxDefineFunc(cf, cf->initListTok != 0);
    unevalDepth = savedUneval;
    leave(mark);
    curNs = savedNs;
    restorePos(savedPos);
  }
  void cxxConstruct(CStruct* d, Expr* objPtr, Vec<Expr*>& args, const Loc& l, Vec<Stmt*>& out,
                    bool isBaseSubobj = false, bool fromBraced = false) {
    if (d->deferredBodyTok && !d->instantiating)
      needComplete(d->ty, l);
    else if (d->tmpl && !complete(d->ty) && !d->instantiating)
      instantiateClassTmpl(d->tmpl, d->tmplArgs, l, false);
    if (!isBaseSubobj)
      cxxCheckAbstract(d->ty, l);
    if (fromBraced && d->ctors.n) {
      // Check for a constructor taking std::initializer_list<E>
      for (CxxFunc* ctor : d->ctors) {
        if (ctor->params.n >= 1 && (ctor->params.n == 1 || ctor->params[1].defStart)) {
          Type* pt = ctor->params[0].ty->plain();
          if (pt->kind == Type::Struct && std::string_view(S(((CStruct*)pt->sd)->name)) == "initializer_list") {
            CStruct* il = (CStruct*)pt->sd;
            if (il->tmplArgs.n == 1 && il->tmplArgs[0].isType) {
              Type* ety = il->tmplArgs[0].ty->plain();
              CxxParam ep;
              ep.ty = ety;
              bool allConv = true;
              for (Expr* a : args)
                if (!(a->k == EK::Block && !a->st && a->ty->kind == Type::Void) &&
                    cxxRankArg(a, isLval(a), (bool)a->cConst, ep) < 0) {
                  allConv = false;
                  break;
                }
              if (!allConv)
                continue;
              Expr* arrPtr = nullptr;
              Var* arr = nullptr;
              Type* aty = nullptr;
              if (args.n) {
                aty = types.array(ety, args.n);
                arr = newVar(strtab.internf("__ilist_%u", statics++), aty, l);
                arr->mem = true;
                out.push(let(arr, nullptr, l));
                for (u32 ai = 0; ai < args.n; ai++) {
                  Expr* el = index(nameOf(arr, l), num(ai, types.ti64, l), l);
                  Expr* a = args[ai];
                  if (ety->kind == Type::Struct) {
                    CStruct* ecs = (CStruct*)ety->sd;
                    if (a->k == EK::Block && !a->st && a->ty->kind == Type::Void) {
                      TokPos sv = savePos();
                      at = (u32)a->ival;
                      expect(T_LBRACE);
                      Vec<Expr*> bargs;
                      cxxParseArgList(bargs, nullptr, nullptr, T_RBRACE);
                      expect(T_RBRACE);
                      restorePos(sv);
                      cxxConstruct(ecs, addrOf(el, types.ptr(ety)), bargs, a->loc, out, false, true);
                    } else {
                      Vec<Expr*> ea;
                      ea.push(a);
                      cxxConstruct(ecs, addrOf(el, types.ptr(ety)), ea, l, out);
                    }
                  } else {
                    if (a->k == EK::Block && !a->st && a->ty->kind == Type::Void) {
                      TokPos sv = savePos();
                      at = (u32)a->ival;
                      a = cxxBracedExpr(ety, a->loc);
                      restorePos(sv);
                    }
                    out.push(store(el, convert(a, ety, "initializer_list element")));
                  }
                }
                arrPtr = addrOf(nameOf(arr, l), types.ptr(ety));
              } else {
                arrPtr = mk(EK::Null, types.ptr(ety), l);
              }
              Vec<Expr*> ilArgs;
              ilArgs.push(arrPtr);
              ilArgs.push(num(args.n, tuintptr(), l));
              Expr* ilVal = cxxTempConstruct(il, ilArgs, l);
              Vec<Expr*> cargs;
              cargs.push(ilVal);
              out.push(exprStmt(cxxCallFunc(ctor, objPtr, cargs, l, true)));
              if (arr && aty && cxxNeedsMemberDtor(aty))
                cxxDestructMember(aty, nameOf(arr, l), out, l);
              return;
            }
          }
        }
      }
    }
    if (!args.n) {
      if (d->defCtor) {
        Vec<Expr*> none;
        out.push(exprStmt(cxxCallFunc(d->defCtor, objPtr, none, l, true)));
        return;
      }
      if (d->ctorTmpls.n) {
        Vec<bool> nl, nc;
        Vec<CxxTmplArg> noExpl;
        if (CxxFunc* ctor = cxxResolveCall(d->ctors, d->ctorTmpls, noExpl, false, args, nl, nc, l, S(d->name), true)) {
          out.push(exprStmt(cxxCallFunc(ctor, objPtr, args, l, true)));
          return;
        }
      }
      return;
    }
    if (d->ctors.n || d->ctorTmpls.n) {
      Vec<bool> lv, cs;
      for (Expr* a : args) {
        lv.push(isLval(a));
        cs.push((bool)a->cConst);
      }
      Vec<CxxTmplArg> noExpl;
      CxxFunc* ctor = cxxResolveCall(d->ctors, d->ctorTmpls, noExpl, false, args, lv, cs, l, S(d->name), true);
      if (ctor) {
        out.push(exprStmt(cxxCallFunc(ctor, objPtr, args, l, true)));
        return;
      }
    }
    // Fallback: single-arg copy construction of same class (or derived) when no user copy ctor
    if (args.n == 1 && !d->copyCtor && !d->moveCtor) {
      Type* at = args[0]->ty->plain();
      if (at == d->ty) {
        out.push(store(deref(objPtr, l), rv(args[0])));
        return;
      }
      u64 baseOff = 0;
      if (at->kind == Type::Struct && baseOffset((CStruct*)at->sd, d, baseOff)) {
        Expr* srcPtr = cxxPtrAdjust(addrOf(args[0], types.ptr(at)), types.ptr(d->ty), (i64)baseOff, l);
        out.push(store(deref(objPtr, l), deref(srcPtr, l)));
        return;
      }
    }
    if (args.n == 1 && args[0]->ty->plain()->kind == Type::Struct) {
      if (Expr* cv = cxxTryConvOp(args[0], d->ty, true, l)) {
        Vec<Expr*> one;
        one.push(cv);
        cxxConstruct(d, objPtr, one, l, out, isBaseSubobj, fromBraced);
        return;
      }
    }
    // Aggregate braced initialization of a struct/base without user constructors
    if (fromBraced && !d->hasUserCtor && !d->base) {
      if (d->fields.n == 1 && d->fields[0].ty->kind == Type::Array && args.n <= d->fields[0].ty->len) {
        Type* aty = d->fields[0].ty;
        Type* ety = aty->elem->plain();
        Expr* afp = field(deref(objPtr, l), aty, d->fields[0].off, l);
        for (u64 i = 0; i < aty->len; i++) {
          Expr* ef = index(afp, num(i, tuintptr(), l), l);
          if (ety->kind == Type::Struct) {
            Vec<Expr*> ea;
            if (i < args.n)
              ea.push(args[i]);
            cxxConstruct((CStruct*)ety->sd, addrOf(ef, types.ptr(ety)), ea, l, out);
          } else {
            Expr* iv = i < args.n ? convert(args[i], ety, "initializer") : zero(ety, l);
            out.push(store(ef, iv));
          }
        }
        return;
      }
      if (args.n <= d->fields.n) {
        for (u32 i = 0; i < args.n; i++) {
          Type* fty = d->fields[i].ty->plain();
          Expr* fp = field(deref(objPtr, l), d->fields[i].ty, d->fields[i].off, l);
          if (i < d->members.n && d->members[i].isRef) {
            const Member_& mb = d->members[i];
            out.push(store(fp, cxxBindRef(args[i], mb.ty, mb.isConst, out, l, mb.isRvalRef)));
          } else if (fty->kind == Type::Struct) {
            Vec<Expr*> fa;
            fa.push(args[i]);
            cxxConstruct((CStruct*)fty->sd, addrOf(fp, types.ptr(fty)), fa, l, out);
          } else {
            out.push(store(fp, convert(args[i], d->fields[i].ty, "initializer")));
          }
        }
        for (u32 i = args.n; i < d->fields.n; i++) {
          Type* fty = d->fields[i].ty->plain();
          Expr* fp = field(deref(objPtr, l), d->fields[i].ty, d->fields[i].off, l);
          if (i < d->members.n && d->members[i].defInitTok) {
            cxxEmitMemberDefInit(d->members[i], fp, out, l);
          } else if (fty->kind == Type::Struct) {
            Vec<Expr*> none;
            cxxConstruct((CStruct*)fty->sd, addrOf(fp, types.ptr(fty)), none, l, out, false, true);
          } else {
            out.push(store(fp, zero(d->fields[i].ty, l)));
          }
        }
        return;
      }
    }
    cError(l, "no matching constructor for '%s'", S(d->name));
  }
  Stmt* cxxDestruct(CStruct* d, Expr* objPtr, const Loc& l, bool virt) {
    if (!d->dtorFn)
      return effect(objPtr);
    Vec<Expr*> none;
    return exprStmt(cxxCallFunc(d->dtorFn, objPtr, none, l, !virt));
  }
  static bool cxxNeedsMemberCtor(Type* t) {
    while (t->kind == Type::Array)
      t = t->elem->plain();
    if (t->kind != Type::Struct)
      return false;
    CStruct* ms = (CStruct*)t->sd;
    return ms->defCtor || ms->ctorTmpls.n || ms->hasVptr;
  }
  static bool cxxNeedsMemberDtor(Type* t) {
    while (t->kind == Type::Array)
      t = t->elem->plain();
    return t->kind == Type::Struct && ((CStruct*)t->sd)->dtorFn != nullptr;
  }
  void cxxConstructMember(Type* t, Expr* fld, Vec<Stmt*>& ss, const Loc& l) {
    if (t->kind == Type::Struct) {
      CStruct* ms = (CStruct*)t->sd;
      if (ms->defCtor || ms->ctorTmpls.n || ms->hasVptr) {
        Vec<Expr*> none;
        cxxConstruct(ms, addrOf(fld, types.ptr(ms->ty)), none, l, ss);
      }
      return;
    }
    if (t->kind == Type::Array && cxxNeedsMemberCtor(t)) {
      Type* et = t->elem->plain();
      if (t->len <= 8) {
        for (u64 i = 0; i < t->len; i++)
          cxxConstructMember(et, index(fld, num(i, tuintptr(), l), l), ss, l);
      } else {
        Var* iv = newVar(strtab.internf("__mi_%u", statics++), tuintptr(), l);
        ss.push(let(iv, num(0, tuintptr(), l), l));
        Vec<Stmt*> body;
        cxxConstructMember(et, index(fld, nameOf(iv, l), l), body, l);
        body.push(store(nameOf(iv, l), mkBin(T_PLUS, nameOf(iv, l), num(1, tuintptr(), l), tuintptr(), l)));
        Stmt* b = mkS(SK::Block, l);
        b->body = A.slice(body);
        Stmt* wh = mkS(SK::While, l);
        wh->e = mkBin(T_LT, nameOf(iv, l), num(t->len, tuintptr(), l), types.tbool, l);
        wh->then_ = b;
        ss.push(wh);
      }
    }
  }
  void cxxDestructMember(Type* t, Expr* fld, Vec<Stmt*>& ss, const Loc& l) {
    if (t->kind == Type::Struct) {
      CStruct* ms = (CStruct*)t->sd;
      if (ms->dtorFn)
        ss.push(cxxDestruct(ms, addrOf(fld, types.ptr(ms->ty)), l, false));
      return;
    }
    if (t->kind == Type::Array && cxxNeedsMemberDtor(t)) {
      Type* et = t->elem->plain();
      if (t->len <= 8) {
        for (u64 i = t->len; i-- > 0;)
          cxxDestructMember(et, index(fld, num(i, tuintptr(), l), l), ss, l);
      } else {
        Var* iv = newVar(strtab.internf("__mdi_%u", statics++), tuintptr(), l);
        ss.push(let(iv, num(t->len, tuintptr(), l), l));
        Vec<Stmt*> body;
        body.push(store(nameOf(iv, l), mkBin(T_MINUS, nameOf(iv, l), num(1, tuintptr(), l), tuintptr(), l)));
        cxxDestructMember(et, index(fld, nameOf(iv, l), l), body, l);
        Stmt* b = mkS(SK::Block, l);
        b->body = A.slice(body);
        Stmt* wh = mkS(SK::While, l);
        wh->e = mkBin(T_GT, nameOf(iv, l), num(0, tuintptr(), l), types.tbool, l);
        wh->then_ = b;
        ss.push(wh);
      }
    }
  }
  void cxxStructuredBinding(const Vec<Sym>& bnames, Expr* ie, bool sbRef, bool sbConst, const Loc& sbl,
                            Vec<Stmt*>& out) {
    Type* ity = ie->ty->plain();
    Expr* baseObj = nullptr;
    if (sbRef && isLval(ie)) {
      Var* pv = newVar(strtab.internf("__sb_%u", statics++), types.ptr(ity), sbl);
      out.push(let(pv, addrOf(ie, types.ptr(ity)), sbl));
      baseObj = deref(nameOf(pv, sbl), sbl);
    } else {
      Var* bv = newVar(strtab.internf("__sb_%u", statics++), ity, sbl);
      bv->mem = true;
      if (ity->kind == Type::Struct) {
        CStruct* cs = (CStruct*)ity->sd;
        bool noCopyMove = (!cs->copyCtor || cs->copyCtor->isDeleted) && (!cs->moveCtor || cs->moveCtor->isDeleted);
        if ((cs->copyCtor || cs->moveCtor) && !(noCopyMove && !isLval(ie) && ie->k != EK::Deref)) {
          out.push(let(bv, nullptr, sbl));
          Vec<Expr*> args;
          args.push(ie);
          cxxConstruct(cs, addrOf(nameOf(bv, sbl), types.ptr(ity)), args, sbl, out);
        } else {
          out.push(let(bv, rv(ie), sbl));
        }
        if (cs->dtorFn) {
          Stmt* def = mkS(SK::Defer, sbl);
          def->then_ = cxxDestruct(cs, addrOf(nameOf(bv, sbl), types.ptr(ity)), sbl, false);
          out.push(def);
        }
      } else if (ity->kind == Type::Array) {
        out.push(let(bv, ie, sbl));
        if (cxxNeedsMemberDtor(ity)) {
          Vec<Stmt*> ds;
          cxxDestructMember(ity, nameOf(bv, sbl), ds, sbl);
          Stmt* db = mkS(SK::Block, sbl);
          db->body = A.slice(ds);
          Stmt* def = mkS(SK::Defer, sbl);
          def->then_ = db;
          out.push(def);
        }
      } else {
        out.push(let(bv, rv(ie), sbl));
      }
      baseObj = nameOf(bv, sbl);
    }
    if (ity->kind == Type::Array) {
      if (bnames.n != ity->len)
        cError(sbl, "structured binding count does not match array length");
      for (u32 bi = 0; bi < bnames.n; bi++) {
        Expr* el = index(baseObj, num(bi, types.ti64, sbl), sbl);
        Var* rv_ = newVar(bnames[bi], types.ptr(ity->elem->plain()), sbl);
        rv_->mut = false;
        out.push(let(rv_, addrOf(el, types.ptr(ity->elem->plain())), sbl));
        Ent* be = bind(bnames[bi], Ent::Var_, ity->elem->plain(), sbl);
        be->var = rv_;
        be->isRef = true;
        be->cnst = sbConst;
      }
    } else if (ity->kind == Type::Struct) {
      CStruct* cs = (CStruct*)ity->sd;
      Vec<const Member_*> flds;
      for (const Member_& mb : cs->members)
        if (!isSynthMember(mb.name))
          flds.push(&mb);
      if (bnames.n != flds.n) {
        // C++17 [dcl.struct.bind]: tuple-like protocol via member or ADL get<I>(e)
        Sym getSym = strtab.intern("get");
        Vec<CxxFunc*> mcands, fcands;
        Vec<CxxFuncTmpl*> mftmpls, fftmpls;
        cxxCollectMethods(cs, getSym, mcands, &mftmpls);
        cxxCollectFreeOps(getSym, ity, nullptr, fcands, &fftmpls);
        if (mcands.n || mftmpls.n || fcands.n || fftmpls.n) {
          Expr* bptr = addrOf(baseObj, types.ptr(ity));
          for (u32 bi = 0; bi < bnames.n; bi++) {
            Vec<CxxTmplArg> expl;
            CxxTmplArg ia;
            ia.isType = false;
            ia.val = bi;
            ia.valTy = tuintptr();
            expl.push(ia);
            CxxFunc* gf = nullptr;
            bool isMem = false;
            if (mcands.n || mftmpls.n) {
              Vec<Expr*> margs;
              Vec<bool> lv, cs_;
              gf = cxxResolveCall(mcands, mftmpls, expl, true, margs, lv, cs_, sbl, "get", true, sbConst);
              isMem = gf != nullptr;
            }
            if (!gf && (fcands.n || fftmpls.n)) {
              Vec<Expr*> fargs;
              fargs.push(baseObj);
              Vec<bool> lv, cs_;
              lv.push(true);
              cs_.push(sbConst);
              gf = cxxResolveCall(fcands, fftmpls, expl, true, fargs, lv, cs_, sbl, "get", true);
            }
            if (!gf)
              cError(sbl, "structured binding count does not match member count of '%s'", S(cs->name));
            Expr* ge = nullptr;
            if (isMem) {
              Vec<Expr*> margs;
              ge = cxxCallFunc(gf, bptr, margs, sbl);
            } else {
              Vec<Expr*> fargs;
              fargs.push(baseObj);
              ge = cxxCallFunc(gf, nullptr, fargs, sbl);
            }
            Type* ety = ge->ty->plain();
            if (gf->retRef) {
              Var* rv_ = newVar(bnames[bi], types.ptr(ety), sbl);
              rv_->mut = false;
              out.push(let(rv_, addrOf(ge, types.ptr(ety)), sbl));
              Ent* be = bind(bnames[bi], Ent::Var_, ety, sbl);
              be->var = rv_;
              be->isRef = true;
              be->cnst = sbConst || gf->retConst;
            } else {
              Var* bv_ = newVar(bnames[bi], ety, sbl);
              bv_->mut = true;
              out.push(let(bv_, rv(ge), sbl));
              Ent* be = bind(bnames[bi], Ent::Var_, ety, sbl);
              be->var = bv_;
              be->cnst = sbConst;
            }
          }
          return;
        }
        cError(sbl, "structured binding count does not match member count of '%s'", S(cs->name));
      }
      Expr* bptr = addrOf(baseObj, types.ptr(ity));
      for (u32 bi = 0; bi < bnames.n; bi++) {
        const Member_* mb = flds[bi];
        Type* fty = mb->ty->plain();
        Expr* fl = field(bptr, mb->isRef ? types.ptr(fty) : fty, mb->off, sbl);
        Expr* fptr = mb->isRef ? rv(fl) : addrOf(fl, types.ptr(fty));
        Var* rv_ = newVar(bnames[bi], types.ptr(fty), sbl);
        rv_->mut = false;
        out.push(let(rv_, fptr, sbl));
        Ent* be = bind(bnames[bi], Ent::Var_, fty, sbl);
        be->var = rv_;
        be->isRef = true;
        be->cnst = sbConst || mb->isConst;
      }
    } else {
      cError(sbl, "cannot decompose type %s in structured binding", tn(ity));
    }
  }
  void cxxAggregateInit(CStruct* cs, Expr* dst, const Loc& l, Vec<Stmt*>& out) {
    at++;  // consume '{'
    u32 mi = 0;
    if (k() != T_RBRACE) {
      do {
        if (k() == T_RBRACE)
          break;
        while (mi < cs->members.n && isSynthMember(cs->members[mi].name))
          mi++;
        if (mi >= cs->members.n)
          cError(loc(), "excess elements in struct initializer");
        const Member_& mb = cs->members[mi++];
        Type* mt = mb.ty->plain();
        if (mb.isRef) {
          Expr* iv = assignment();
          Expr* refFld = field(dst, types.ptr(mt), mb.off, l);
          out.push(store(refFld, cxxBindRef(iv, mb.ty, mb.isConst, out, l, mb.isRvalRef)));
        } else {
          Expr* fld = memberField(dst, mb, l);
          if (k() == T_LBRACE) {
            if (mt->kind == Type::Struct && k(1) == T_RBRACE && cxxNeedsMemberCtor(mt)) {
              at += 2;
              cxxConstructMember(mt, fld, out, l);
            } else {
              Type* mty = mb.ty;
              Expr* lit = initializer(mty, l, &out);
              out.push(store(fld, lit));
            }
          } else {
            Expr* iv = assignment();
            if (mt->kind == Type::Struct &&
                (((CStruct*)mt->sd)->moveCtor || ((CStruct*)mt->sd)->copyCtor || ((CStruct*)mt->sd)->hasUserCtor)) {
              Vec<Expr*> margs;
              margs.push(iv);
              cxxConstruct((CStruct*)mt->sd, addrOf(fld, types.ptr(mt)), margs, l, out);
            } else {
              out.push(store(fld, convert(iv, mb.ty, "initializer")));
            }
          }
        }
      } while (accept(T_COMMA));
    }
    expect(T_RBRACE);
    for (; mi < cs->members.n; mi++) {
      const Member_& mb = cs->members[mi];
      if (!mb.name) {
        if (!mb.isBit && mb.ty->plain()->kind == Type::Struct) {
          CStruct* anon = (CStruct*)mb.ty->plain()->sd;
          if (anon->isUnion) {
            bool anyDef = false;
            for (const Member_& sub : anon->members)
              if (sub.defInitTok) {
                anyDef = true;
                Expr* sfld = sub.isBit ? bitMember(field(dst, mb.ty, mb.off, l), sub, false, l)
                                       : field(dst, sub.ty, mb.off + sub.off, l);
                cxxEmitMemberDefInit(sub, sfld, out, l);
                break;
              }
            if (!anyDef)
              out.push(store(field(dst, mb.ty, mb.off, l), zero(mb.ty, l)));
          } else {
            for (const Member_& sub : anon->members) {
              if (!sub.name && sub.isBit)
                continue;
              Expr* sfld = sub.isBit ? bitMember(field(dst, mb.ty, mb.off, l), sub, false, l)
                                     : field(dst, sub.ty, mb.off + sub.off, l);
              if (sub.defInitTok)
                cxxEmitMemberDefInit(sub, sfld, out, l);
              else if (!sub.isRef && cxxNeedsMemberCtor(sub.ty->plain()))
                cxxConstructMember(sub.ty->plain(), sfld, out, l);
              else
                out.push(store(sfld, zero(sub.ty, l)));
            }
          }
        }
        continue;
      }
      if (isSynthMember(mb.name))
        continue;
      Expr* fld = memberField(dst, mb, l);
      if (mb.defInitTok)
        cxxEmitMemberDefInit(mb, fld, out, l);
      else if (!mb.isRef && cxxNeedsMemberCtor(mb.ty->plain()))
        cxxConstructMember(mb.ty->plain(), fld, out, l);
      else
        out.push(store(fld, zero(mb.ty, l)));
    }
  }
  Expr* cxxTempConstruct(CStruct* d, Vec<Expr*>& args, const Loc& l, bool fromBraced = false) {
    cxxCheckAbstract(d->ty, l);
    if (!args.n && !d->fields.n && !d->isPolymorphic && !d->cxxBases.n && !d->dtorFn) {
      bool trivDef = !d->hasUserCtor;
      if (!trivDef)
        for (CxxFunc* c : d->ctors)
          if (!c->params.n && c->isDefaulted)
            trivDef = true;
      if (trivDef)
        return zero(d->ty, l);
    }
    if (d->dtorFn)
      cxxEnsureFuncDefined(d->dtorFn);
    Vec<Stmt*> ss;
    Var* tmp = newVar(strtab.internf("__tmp_%u", statics++), d->ty, l);
    tmp->mem = true;
    ss.push(let(tmp, !args.n && !d->hasUserCtor ? zero(d->ty, l) : nullptr, l));
    cxxConstruct(d, addrOf(nameOf(tmp, l), types.ptr(d->ty)), args, l, ss, false, fromBraced);
    Expr* res = seq(ss, nameOf(tmp, l));
    res->cXval = true;
    return res;
  }

  // --- C++ Tier 2 Templates ---
  void mangleTmplArgOne(StrBuf& b, const CxxTmplArg& a, MangleSubs* subs = nullptr) const {
    if (a.isPack) {
      b.put('J');
      if (a.packElems)
        for (const CxxTmplArg& e : *a.packElems)
          mangleTmplArgOne(b, e, subs);
      b.put('E');
    } else if (a.isType) {
      if (a.tmplEnt) {
        Sym tn = a.tmplEnt->k == Ent::AliasTmpl ? a.tmplEnt->atmpl->name : a.tmplEnt->ctmpl->name;
        b.put('T');
        mangleNamePart(b, S(tn));
        return;
      }
      u8 rk = a.rank;
      if (!rk && a.ty->plain()->kind == Type::Int && a.ty->plain()->bits == 64 && types.ptrBytes == 8 && !T.pe)
        rk = 1;
      mangleType(b, a.ty, a.isRef, a.cnst, a.ptrConst, rk, a.isRvalRef, a.enumScope, subs);
    } else {
      b.put('L');
      Type* vt = a.valTy ? a.valTy : types.ti32;
      u8 rk = a.rank;
      if (!rk && vt->plain()->kind == Type::Int && vt->plain()->bits == 64 && types.ptrBytes == 8 && !T.pe)
        rk = 1;
      mangleType(b, vt, false, false, false, rk, false, a.enumScope);
      if (a.val < 0)
        b.put('n').putU64((u64)(-a.val));
      else
        b.putU64((u64)a.val);
      b.put('E');
    }
  }
  Sym mangleTmplArgs(const Vec<CxxTmplArg>& args) const {
    StrBuf b;
    b.put('I');
    for (const CxxTmplArg& a : args)
      mangleTmplArgOne(b, a);
    b.put('E');
    return b.intern();
  }
  void parseTemplateParams(Vec<CxxTmplParam>& params) {
    expect(T_LT);
    if (atTemplateGt()) {
      consumeTemplateGt();
      return;
    }
    for (;;) {
      CxxTmplParam p;
      p.loc = loc();
      if (acceptKey(K_template)) {
        Vec<CxxTmplParam> sub;
        parseTemplateParams(sub);
        if (!acceptKey(K_class) && !acceptKey(K_typename))
          cError(loc(), "expected 'class' or 'typename'");
        p.isType = true;
        p.isTmplTmpl = true;
        if (accept(T_ELLIPSIS))
          p.isPack = true;
        if (!pendingGt && k() == T_IDENT && !key())
          p.name = toks[at++].s;
      } else if (key() == K_typename &&
                 !(k(1) == T_ELLIPSIS || k(1) == T_COMMA || k(1) == T_ASSIGN || k(1) == T_GT || k(1) == T_SHR ||
                   (k(1) == T_IDENT && !key(1) && k(2) != T_LT && k(2) != C_DCOLON))) {
        // Dependent non-type template parameter: template <..., typename enable_if<...>::type = true>
        p.depTypeStart = at;
        at++;
        p.isType = false;
        p.valTy = types.tbool;
        u32 ang = 0, par = 0;
        while (at < toks.n) {
          u16 tk = k();
          if (tk == T_LPAREN || tk == T_LBRACK)
            par++;
          else if ((tk == T_RPAREN || tk == T_RBRACK) && par > 0)
            par--;
          else if (par == 0) {
            if (tk == T_LT)
              ang++;
            else if (tk == T_GT) {
              if (ang == 0)
                break;
              ang--;
            } else if (tk == T_SHR) {
              if (ang == 0)
                break;
              if (ang == 1) {
                pendingGt = true;
                at++;
                break;
              }
              ang -= 2;
            } else if ((tk == T_COMMA || tk == T_ASSIGN) && ang == 0) {
              break;
            }
          }
          at++;
        }
      } else if (acceptKey(K_typename) || acceptKey(K_class)) {
        p.isType = true;
        if (accept(T_ELLIPSIS))
          p.isPack = true;
        if (!pendingGt && k() == T_IDENT && !key())
          p.name = toks[at++].s;
      } else if (cxx && [&]() -> bool {
                   // C++20 type-constraint template parameter: template <[::] [ns::] Concept [<args>] [...] Name>
                   TokPos sv = savePos();
                   CxxScope* csc = nullptr;
                   u32 nextOff = 0;
                   if (peekScopePrefix(0, csc, nextOff))
                     at += nextOff;
                   if (k() == T_IDENT && !key()) {
                     Ent* ce = csc ? cxxLookupInScope(csc, peek().s, false) : cxxLookupName(peek().s);
                     if (ce && ce->k == Ent::VarTmpl && ce->vtmpl && ce->vtmpl->typeTok == 0) {
                       p.conceptTmpl = ce->vtmpl;
                       at++;
                       if (k() == T_LT) {
                         p.conceptArgsStart = at;
                         at = skipAngleBrackets(at);
                       }
                       return true;
                     }
                   }
                   restorePos(sv);
                   return false;
                 }()) {
        p.isType = true;
        if (accept(T_ELLIPSIS))
          p.isPack = true;
        if (!pendingGt && k() == T_IDENT && !key())
          p.name = toks[at++].s;
      } else {
        p.isType = false;
        // Dependent non-type template parameter whose type is an earlier type param: template <typename T, T V>
        bool isDep = false;
        if (k() == T_IDENT && !key()) {
          for (const CxxTmplParam& prev : params)
            if (prev.isType && prev.name && prev.name == peek().s) {
              p.depTyParam = prev.name;
              at++;
              isDep = true;
              break;
            }
        }
        if (!isDep) {
          bool isDepQual = k() == T_IDENT && !key() && k(1) == T_LT;
          if (!isDepQual && k() == T_IDENT && !key() && k(1) == C_DCOLON) {
            u32 q = 0;
            while (k(q) == T_IDENT && k(q + 1) == C_DCOLON)
              q += 2;
            isDepQual = (k(q) == T_IDENT && k(q + 1) == T_LT) || !cxxLookupTypeAt(0);
          }
          if (isDepQual) {
            // Dependent template-id non-type parameter: e.g. __enable_if_t<..., bool> = true
            p.depTypeStart = at;
            p.valTy = types.tbool;
            u32 ang = 0, par = 0;
            while (at < toks.n) {
              u16 tk = k();
              if (tk == T_LPAREN || tk == T_LBRACK)
                par++;
              else if ((tk == T_RPAREN || tk == T_RBRACK) && par > 0)
                par--;
              else if (par == 0) {
                if (tk == T_LT)
                  ang++;
                else if (tk == T_GT) {
                  if (ang == 0)
                    break;
                  ang--;
                } else if (tk == T_SHR) {
                  if (ang == 0)
                    break;
                  if (ang == 1) {
                    pendingGt = true;
                    at++;
                    break;
                  }
                  ang -= 2;
                } else if ((tk == T_COMMA || tk == T_ASSIGN) && ang == 0) {
                  break;
                }
              }
              at++;
            }
          } else {
            Spec sp;
            specifiers(sp);
            p.valTy = sp.ty;
            p.valEnumScope = sp.enumScope;
            p.valRank = sp.rank;
            while (accept(T_STAR) || accept(T_AMP)) {
              p.valTy = ptrTo(p.valTy);
              while (key() == K_const || key() == K_volatile)
                at++;
            }
            if (k() == T_IDENT && !key() && k(1) == C_DCOLON && k(2) == T_STAR) {
              at += 3;
              p.valTy = tuintptr();
            }
          }
        }
        if (accept(T_ELLIPSIS))
          p.isPack = true;
        if (!pendingGt && k() == T_IDENT && !key())
          p.name = toks[at++].s;
      }
      bool closedByShr = false;
      if (accept(T_ASSIGN)) {
        p.defStart = at;
        u32 ang = 0, par = 0;
        while (at < toks.n) {
          u16 tk = k();
          if (tk == T_LPAREN || tk == T_LBRACK)
            par++;
          else if ((tk == T_RPAREN || tk == T_RBRACK) && par > 0)
            par--;
          else if (par == 0) {
            if (tk == T_LT)
              ang++;
            else if (tk == T_GT) {
              if (ang == 0)
                break;
              ang--;
            } else if (tk == T_SHR) {
              if (ang == 0)
                break;
              if (ang == 1) {
                at++;
                closedByShr = true;
                break;
              }
              ang -= 2;
            } else if (tk == T_COMMA && ang == 0) {
              break;
            }
          }
          at++;
        }
        p.defEnd = at;
      }
      params.push(p);
      if (closedByShr)
        break;
      if (!pendingGt && accept(T_COMMA))
        continue;
      consumeTemplateGt();
      break;
    }
  }
  void parseTemplateArgs(Vec<CxxTmplArg>& args, const Vec<CxxTmplParam>* expectedParams = nullptr) {
    expect(T_LT);
    if (atTemplateGt()) {
      consumeTemplateGt();
      return;
    }
    auto paramIsType = [&](u32 i) -> bool {
      if (!expectedParams || !expectedParams->n)
        return isType();
      for (u32 j = 0; j < expectedParams->n && j <= i; j++)
        if ((*expectedParams)[j].isPack)
          return (*expectedParams)[j].isType;
      return i < expectedParams->n ? (*expectedParams)[i].isType : isType();
    };
    for (u32 idx = 0;; idx++) {
      // Check for pack expansion: <pattern>...
      {
        u32 scan = at, ang = 0, par = 0;
        u32 ellPos = 0;
        while (scan < toks.n) {
          u16 tk = toks[scan].k;
          if (tk == T_LPAREN || tk == T_LBRACK)
            par++;
          else if ((tk == T_RPAREN || tk == T_RBRACK) && par > 0)
            par--;
          else if (par == 0) {
            if (tk == T_LT)
              ang++;
            else if (tk == T_GT) {
              if (ang == 0)
                break;
              ang--;
            } else if (tk == T_SHR) {
              if (ang == 0)
                break;
              if (ang == 1)
                break;
              ang -= 2;
            } else if (tk == T_COMMA && ang == 0) {
              break;
            }
          }
          scan++;
        }
        if (ang == 0 && scan > at && toks[scan - 1].k == T_ELLIPSIS)
          ellPos = scan - 1;
        if (ellPos) {
          if (toks[at].k == T_IDENT && std::string_view(S(toks[at].s)) == "__integer_pack" &&
              at + 1 < ellPos && toks[at + 1].k == T_LPAREN) {
            at += 2;
            i64 n = constInt("__integer_pack");
            expect(T_RPAREN);
            expect(T_ELLIPSIS);
            Type* it = nullptr;
            if (expectedParams && expectedParams->n) {
              const CxxTmplParam& ep = (*expectedParams)[expectedParams->n - 1];
              if (ep.valTy)
                it = ep.valTy;
              else if (ep.depTyParam)
                if (Ent* te = cxxLookupName(ep.depTyParam))
                  it = te->ty;
            }
            if (!it)
              it = tuintptr();
            for (i64 ii = 0; ii < n; ii++) {
              CxxTmplArg a;
              a.isType = false;
              a.val = ii;
              a.valTy = it;
              args.push(a);
            }
            if (!accept(T_COMMA)) {
              consumeTemplateGt();
              return;
            }
            continue;
          }
          Vec<Pair<Sym, Ent*>> packs;
          u32 packLen = 0;
          bool foundPack = false;
          for (u32 p = at; p < ellPos; p++) {
            if (toks[p].k == T_IDENT && !(toks[p].s < kw.n && kw[toks[p].s])) {
              Ent* pe = cxxLookupName(toks[p].s);
              if (pe && pe->k == Ent::Pack) {
                bool dup = false;
                for (const auto& x : packs)
                  if (x.first == toks[p].s) {
                    dup = true;
                    break;
                  }
                if (!dup) {
                  packs.push(makePair(toks[p].s, pe));
                  if (!foundPack) {
                    packLen = pe->packElems ? pe->packElems->n : 0;
                    foundPack = true;
                  }
                }
              }
            }
          }
          if (foundPack) {
            u32 patStart = at;
            for (u32 pi = 0; pi < packLen; pi++) {
              TokPos saved = savePos();
              u32 mark = enter();
              for (const auto& pk : packs)
                if (pk.second->packElems && pi < pk.second->packElems->n)
                  cxxBindTmplArg(pk.first, (*pk.second->packElems)[pi], toks[patStart].loc);
              at = patStart;
              pendingGt = false;
              CxxTmplArg a;
              u32 aidx = args.n;
              bool wantType = paramIsType(aidx);
              if (wantType) {
                a.isType = true;
                bool savedInTmpl = inTmplArg;
                inTmplArg = false;
                bool isRef = false, isConst = false, isRvalRef = false;
                u8 rk = 0;
                a.ty = typeName_(&rk, &isRef, &isConst, &isRvalRef, &a.ptrConst, &a.enumScope);
                a.cnst = isConst;
                a.isRef = isRef;
                a.isRvalRef = isRvalRef;
                a.rank = rk;
                inTmplArg = savedInTmpl;
              } else {
                a.isType = false;
                bool savedInTmpl = inTmplArg;
                inTmplArg = true;
                Expr* e = fold(assignment());
                inTmplArg = savedInTmpl;
                if (e->k != EK::Int && isInt(e->ty)) {
                  i64 cv = 0;
                  if (cxxEvalConstExpr(e, cv))
                    e = num((u64)cv, e->ty->plain(), e->loc);
                }
                if (e->k != EK::Int)
                  cError(e->loc, "non-type template argument must be an integer constant");
                a.val = (i64)e->ival;
                a.valTy = e->ty;
              }
              leave(mark);
              restorePos(saved);
              args.push(a);
            }
            at = ellPos + 1;
            if (!pendingGt && accept(T_COMMA))
              continue;
            consumeTemplateGt();
            break;
          }
        }
      }
      CxxTmplArg a;
      bool wantType = paramIsType(idx);
      if (wantType) {
        a.isType = true;
        // Template-template argument: bare alias/class template name when parameter expects a template-template arg (or not a type)
        {
          bool wantTmpl = (expectedParams && idx < expectedParams->n)
                              ? (*expectedParams)[idx].isTmplTmpl
                              : (!expectedParams && !cxxLookupTypeAt(0));
          CxxScope* qsc = nullptr;
          u32 nextOff = 0;
          bool hasQ = peekScopePrefix(0, qsc, nextOff);
          u32 nmOff = hasQ ? nextOff : 0;
          if (wantTmpl && k(nmOff) == T_IDENT && !key(nmOff) && k(nmOff + 1) != T_LT) {
            Ent* te = hasQ ? cxxLookupInScope(qsc, peek(nmOff).s, false) : cxxLookupName(peek(nmOff).s);
            if (te && (te->k == Ent::AliasTmpl || te->k == Ent::ClassTmpl)) {
              at += nmOff + 1;
              a.tmplEnt = te;
              args.push(a);
              if (!pendingGt && accept(T_COMMA))
                continue;
              consumeTemplateGt();
              break;
            }
          }
        }
        bool savedInTmpl = inTmplArg;
        inTmplArg = false;
        bool isRef = false, isConst = false, isRvalRef = false;
        u8 rk = 0;
        a.ty = typeName_(&rk, &isRef, &isConst, &isRvalRef, &a.ptrConst, &a.enumScope);
        a.cnst = isConst;
        a.isRef = isRef;
        a.isRvalRef = isRvalRef;
        a.rank = rk;
        inTmplArg = savedInTmpl;
      } else {
        a.isType = false;
        bool savedInTmpl = inTmplArg;
        inTmplArg = true;
        Expr* e = fold(assignment());
        inTmplArg = savedInTmpl;
        if (e->k != EK::Int && e->ty->plain()->kind == Type::Struct) {
          Type* want = (expectedParams && idx < expectedParams->n && (*expectedParams)[idx].valTy)
                           ? (*expectedParams)[idx].valTy
                           : types.tbool;
          if (Expr* cv = cxxTryConvOp(e, want, false, e->loc))
            e = fold(cv);
        }
        if (e->k != EK::Int && isInt(e->ty)) {
          i64 cv = 0;
          if (cxxEvalConstExpr(e, cv))
            e = num((u64)cv, e->ty->plain(), e->loc);
        }
        if (e->k != EK::Int)
          cError(e->loc, "non-type template argument must be an integer constant");
        a.val = (i64)e->ival;
        Type* vty = e->ty;
        a.rank = e->cRank;
        if (expectedParams && idx < expectedParams->n) {
          if ((*expectedParams)[idx].valTy) {
            vty = (*expectedParams)[idx].valTy;
            a.enumScope = (*expectedParams)[idx].valEnumScope;
            a.rank = (*expectedParams)[idx].valRank;
          } else if ((*expectedParams)[idx].depTyParam) {
            for (u32 j = 0; j < idx && j < args.n; j++)
              if ((*expectedParams)[j].name == (*expectedParams)[idx].depTyParam && args[j].isType) {
                vty = args[j].ty;
                a.enumScope = args[j].enumScope;
                a.rank = args[j].rank;
                break;
              }
          }
        }
        a.valTy = vty;
      }
      args.push(a);
      if (!pendingGt && accept(T_COMMA))
        continue;
      consumeTemplateGt();
      break;
    }
  }
  void cxxBindTmplArg(Sym name, const CxxTmplArg& arg, const Loc& l) {
    if (!name)
      return;
    if (arg.isPack) {
      Ent* e = bind(name, Ent::Pack, types.tvoid, l);
      e->packElems = arg.packElems;
      e->isTmplParam = true;
    } else if (arg.tmplEnt) {
      Ent* e = bind(name, arg.tmplEnt->k, types.tvoid, l);
      e->atmpl = arg.tmplEnt->atmpl;
      e->ctmpl = arg.tmplEnt->ctmpl;
      e->isTmplParam = true;
    } else if (arg.isType) {
      Ent* e = bind(name, Ent::Typedef, arg.ty, l);
      e->cnst = arg.cnst;
      e->ptrConst = arg.ptrConst;
      e->isRef = arg.isRef;
      e->isRvalRef = arg.isRvalRef;
      e->rank = arg.rank;
      e->enumScope = arg.enumScope;
      e->isTmplParam = true;
    } else {
      Ent* e = bind(name, Ent::Enum, arg.valTy ? arg.valTy : types.ti32, l);
      e->val = arg.val;
      e->enumScope = arg.enumScope;
      e->isTmplParam = true;
    }
  }
  CxxTmplArg cxxEvalTmplDefault(const CxxTmplParam& p, const Vec<CxxTmplParam>& prevParams, const Vec<CxxTmplArg>& prevArgs, CxxScope* sc, CStruct* owner = nullptr) {
    TokPos savedPos = savePos();
    CxxScope* savedNs = curNs;
    CStruct* savedCls = curClass;
    curClass = owner;
    curNs = sc;
    u32 mark = enter();
    if (owner && owner->tmplBindings.n)
      for (const auto& b : owner->tmplBindings)
        cxxBindTmplArg(b.first, b.second, owner->loc);
    for (u32 i = 0; i < prevArgs.n && i < prevParams.n; i++)
      cxxBindTmplArg(prevParams[i].name, prevArgs[i], prevParams[i].loc);
    at = p.defStart;
    pendingGt = false;
    CxxTmplArg a;
    if (p.isType) {
      a.isType = true;
      inTmplArg = false;
      bool isRef = false, isConst = false, isRvalRef = false;
      u8 rk = 0;
      a.ty = typeName_(&rk, &isRef, &isConst, &isRvalRef, &a.ptrConst, &a.enumScope);
      a.cnst = isConst;
      a.isRef = isRef;
      a.isRvalRef = isRvalRef;
      a.rank = rk;
    } else {
      a.isType = false;
      inTmplArg = true;
      Expr* e = fold(assignment());
      if (e->k != EK::Int && isInt(e->ty)) {
        i64 cv = 0;
        if (cxxEvalConstExpr(e, cv))
          e = num((u64)cv, e->ty->plain(), e->loc);
      }
      if (e->k != EK::Int)
        cError(p.loc, "default non-type template argument must be an integer constant");
      a.val = (i64)e->ival;
      a.valTy = p.valTy ? p.valTy : e->ty;
      a.rank = p.valTy ? p.valRank : e->cRank;
      a.enumScope = p.valEnumScope;
    }
    leave(mark);
    curClass = savedCls;
    curNs = savedNs;
    restorePos(savedPos);
    return a;
  }
  static bool cxxTmplArgEq(const CxxTmplArg& a, const CxxTmplArg& b) {
    if (a.isType != b.isType)
      return false;
    if (a.isType) {
      if (a.tmplEnt || b.tmplEnt)
        return a.tmplEnt == b.tmplEnt;
      return a.ty->plain() == b.ty->plain() && a.isRef == b.isRef && a.isRvalRef == b.isRvalRef && a.cnst == b.cnst;
    }
    return a.val == b.val;
  }
  Type* parseTypeAtNoThrow(u32 tokPos, CxxScope* scope, bool* isRefOut, bool* isConstOut, bool* isRvalRefOut) {
    at = tokPos;
    pendingGt = false;
    inTmplArg = false;
    curNs = scope;
    return typeName_(nullptr, isRefOut, isConstOut, isRvalRefOut);
  }
  bool sfinaeTypeName(u32 tokPos, CxxScope* scope, Type** outTy, bool* isRefOut = nullptr, bool* isConstOut = nullptr,
                      bool* isRvalRefOut = nullptr) {
    SavedFnState sv(*this, true, false);
    u32 savedParseDepth = parseDepth;
    u32 savedDepth = depth;
    u32 savedBlockUsedNs = blockUsedNs.n;
    u32 instMark = sfinaeInsts.n;
    u32 savedUneval = unevalDepth;
    u32 mark = enter();
    jmp_buf jb;
    jmp_buf* prevJmp = cSfinaeJmp;
    cSfinaeJmp = &jb;
    volatile bool ok = false;
    if (setjmp(jb) == 0) {
      *outTy = parseTypeAtNoThrow(tokPos, scope, isRefOut, isConstOut, isRvalRefOut);
      ok = true;
    }
    cSfinaeJmp = prevJmp;
    unevalDepth = savedUneval;
    parseDepth = savedParseDepth;
    if (!ok)
      rollbackSfinaeInsts(instMark);
    else
      sfinaeInsts.resize(instMark);
    leave(mark);
    depth = savedDepth;
    blockUsedNs.resize(savedBlockUsedNs);
    return ok;
  }
  void cxxSplitAngleArgs(u32 ltPos, Vec<Pair<u32, u32>>& out) const {
    if (ltPos >= toks.n || toks[ltPos].k != T_LT)
      return;
    u32 i = ltPos + 1;
    u32 start = i;
    u32 ang = 1, par = 0;
    while (i < toks.n && ang > 0) {
      u16 tk = toks[i].k;
      if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
        par++;
      else if ((tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE) && par > 0)
        par--;
      else if (par == 0) {
        if (tk == T_LT)
          ang++;
        else if (tk == T_GT) {
          ang--;
          if (ang == 0) {
            if (i > start)
              out.push(makePair(start, i));
            return;
          }
        } else if (tk == T_SHR) {
          if (ang <= 2) {
            if (i > start)
              out.push(makePair(start, i));
            return;
          }
          ang -= 2;
        } else if (tk == T_COMMA && ang == 1) {
          out.push(makePair(start, i));
          start = i + 1;
        }
      }
      i++;
    }
  }
  i32 cxxFindTmplParam(Sym s, const Vec<CxxTmplParam>& tparams) const {
    for (u32 i = 0; i < tparams.n; i++)
      if (tparams[i].name == s)
        return (i32)i;
    return -1;
  }
  bool tryEvalNonTypePattern(u32 s, CxxScope* scope, i64& outVal) {
    TokPos saved = savePos();
    CxxScope* savedNs = curNs;
    CStruct* savedCls = curClass;
    u32 savedParseDepth = parseDepth;
    u32 savedBlockUsedNs = blockUsedNs.n;
    u32 instMark = sfinaeInsts.n;
    u32 smark = enter();
    u32 savedUneval = unevalDepth;
    u32 enterDepth = depth;
    jmp_buf jb;
    jmp_buf* prevJmp = cSfinaeJmp;
    cSfinaeJmp = &jb;
    volatile bool ok = false;
    volatile i64 val = 0;
    if (setjmp(jb) == 0) {
      curNs = scope;
      at = s;
      pendingGt = false;
      inTmplArg = true;
      Expr* ce = fold(assignment());
      if (ce->k == EK::Int) {
        val = (i64)ce->ival;
        ok = true;
      }
    }
    cSfinaeJmp = prevJmp;
    unevalDepth = savedUneval;
    parseDepth = savedParseDepth;
    if (!ok) {
      rollbackSfinaeInsts(instMark);
      blockUsedNs.resize(savedBlockUsedNs);
      depth = enterDepth;
    }
    leave(smark);
    curNs = savedNs;
    curClass = savedCls;
    restorePos(saved);
    if (ok)
      outVal = val;
    return ok;
  }
  bool cxxMatchPattern(u32 pStart, u32 pEnd, CxxTmplArg actual, const Vec<CxxTmplParam>& tparams,
                       Vec<bool>& bound, Vec<CxxTmplArg>& deduced, CxxScope* scope, bool isFuncParam) {
    CxxTmplArg origActual = actual;
    u32 s = pStart, e = pEnd;
    if (s >= e)
      return false;
    // Strip '= default' for function parameters
    if (isFuncParam) {
      u32 par = 0, ang = 0;
      for (u32 i = s; i < e; i++) {
        u16 tk = toks[i].k;
        if (tk == T_LPAREN || tk == T_LBRACK)
          par++;
        else if ((tk == T_RPAREN || tk == T_RBRACK) && par > 0)
          par--;
        else if (par == 0) {
          if (tk == T_LT)
            ang++;
          else if (tk == T_GT && ang > 0)
            ang--;
          else if (tk == T_ASSIGN && ang == 0) {
            e = i;
            break;
          }
        }
      }
    }
    if (s >= e)
      return false;

    // Non-type argument matching
    if (!actual.isType) {
      if (e - s == 1 && toks[s].k == T_IDENT) {
        i32 idx = cxxFindTmplParam(toks[s].s, tparams);
        if (idx >= 0 && !tparams[idx].isType) {
          if (bound[idx])
            return deduced[idx].val == actual.val;
          bound[idx] = true;
          deduced[idx] = actual;
          if (tparams[idx].valTy) {
            deduced[idx].valTy = tparams[idx].valTy;
            deduced[idx].rank = tparams[idx].valRank;
          }
          return true;
        }
      }
      i64 pv = 0;
      return tryEvalNonTypePattern(s, scope, pv) && pv == actual.val;
    }

    // Strip leading cv/typename qualifiers
    auto kwAt = [&](u32 idx) -> u8 {
      if (idx >= toks.n || toks[idx].k != T_IDENT || toks[idx].s >= kw.n)
        return K_NONE;
      return kw[toks[idx].s];
    };
    bool patConst = false, patVol = false;
    while (s < e && (kwAt(s) == K_const || kwAt(s) == K_volatile || kwAt(s) == K_typename)) {
      if (kwAt(s) == K_const)
        patConst = true;
      else if (kwAt(s) == K_volatile)
        patVol = true;
      s++;
    }
    if (s >= e)
      return false;

    // Check function type / function pointer pattern: <ret> ( * [name] ) ( <params> ) or <ret> ( <params> )
    if (e >= s + 3 && toks[e - 1].k == T_RPAREN) {
      Type* fpt = actual.ty->plain();
      bool isFnPtr = (fpt->kind == Type::Ptr || fpt->kind == Type::Void) && fpt->elem && fpt->elem->plain()->kind == Type::Fn;
      if (isFnPtr)
        fpt = fpt->elem->plain();
      if (fpt->kind == Type::Fn) {
        // Find matching '(' for the trailing parameter list '(...)'
        u32 par = 0, pOpen = e;
        for (u32 i = e; i-- > s;) {
          if (toks[i].k == T_RPAREN)
            par++;
          else if (toks[i].k == T_LPAREN) {
            if (--par == 0) {
              pOpen = i;
              break;
            }
          }
        }
        u32 retEnd = 0;
        if (isFuncParam && pOpen > s + 2 && toks[pOpen - 1].k == T_RPAREN) {
          u32 ptrOpen = pOpen - 1;
          while (ptrOpen > s && toks[ptrOpen].k != T_LPAREN)
            ptrOpen--;
          if (ptrOpen > s && toks[ptrOpen + 1].k == T_STAR)
            retEnd = ptrOpen;
        } else if (!isFuncParam && pOpen > s && pOpen < e) {
          retEnd = pOpen;
        }
        if (retEnd > s) {
          CxxTmplArg retArg;
          retArg.isType = true;
          retArg.ty = fpt->elem;
          if (!cxxMatchPattern(s, retEnd, retArg, tparams, bound, deduced, scope, true))
            return false;
          // Split parameter patterns inside (pOpen + 1, e - 1)
          Vec<Pair<u32, u32>> ppats;
          u32 ps = pOpen + 1, pdepth = 0, ang = 0;
          for (u32 i = ps; i < e - 1; i++) {
            u16 tk = toks[i].k;
            if (tk == T_LPAREN || tk == T_LBRACK)
              pdepth++;
            else if ((tk == T_RPAREN || tk == T_RBRACK) && pdepth)
              pdepth--;
            else if (!pdepth && tk == T_LT)
              ang++;
            else if (!pdepth && tk == T_GT && ang)
              ang--;
            else if (!pdepth && !ang && tk == T_COMMA) {
              ppats.push(makePair(ps, i));
              ps = i + 1;
            }
          }
          if (ps < e - 1)
            ppats.push(makePair(ps, e - 1));
          bool hasPackParam = ppats.n && toks[ppats.back().second - 1].k == T_ELLIPSIS;
          u32 fixedN = hasPackParam ? ppats.n - 1 : ppats.n;
          if (fpt->params.n < fixedN || (!hasPackParam && fpt->params.n != fixedN))
            return false;
          for (u32 j = 0; j < fixedN; j++) {
            CxxTmplArg parg;
            parg.isType = true;
            parg.ty = fpt->params[j];
            if (!cxxMatchPattern(ppats[j].first, ppats[j].second, parg, tparams, bound, deduced, scope, true))
              return false;
          }
          if (hasPackParam) {
            u32 ps0 = ppats.back().first, pe0 = ppats.back().second - 1;
            if (pe0 > ps0 && toks[ps0].k == T_IDENT) {
              i32 pidx = cxxFindTmplParam(toks[ps0].s, tparams);
              if (pidx >= 0 && tparams[pidx].isPack) {
                CxxTmplArg pk;
                pk.isType = true;
                pk.isPack = true;
                pk.packElems = A.make<Vec<CxxTmplArg>>();
                for (u32 j = fixedN; j < fpt->params.n; j++) {
                  CxxTmplArg ea;
                  ea.isType = true;
                  ea.ty = fpt->params[j];
                  pk.packElems->push(ea);
                }
                bound[pidx] = true;
                deduced[pidx] = pk;
              }
            }
          }
          return true;
        }
      }
    }

    // Check array reference pattern: <elem> ( & [name] ) [ <N> ]
    if (isFuncParam && e >= s + 6 && toks[e - 1].k == T_RBRACK) {
      u32 lb = e - 1;
      while (lb > s && toks[lb].k != T_LBRACK)
        lb--;
      if (lb > s + 2 && toks[lb - 1].k == T_RPAREN) {
        u32 lp = lb - 1;
        while (lp > s && toks[lp].k != T_LPAREN)
          lp--;
        if (lp > s && toks[lp + 1].k == T_AMP) {
          Type* aty = actual.ty->plain();
          if (aty->kind != Type::Array)
            return false;
          CxxTmplArg elemArg;
          elemArg.isType = true;
          elemArg.ty = aty->elem;
          elemArg.cnst = actual.cnst;
          elemArg.rank = actual.rank;
          bool elemMentions = false;
          for (u32 ti = s; ti < lp; ti++)
            if (toks[ti].k == T_IDENT && cxxFindTmplParam(toks[ti].s, tparams) >= 0)
              elemMentions = true;
          if (elemMentions && !cxxMatchPattern(s, lp, elemArg, tparams, bound, deduced, scope, false))
            return false;
          CxxTmplArg lenArg;
          lenArg.isType = false;
          lenArg.val = (i64)aty->len;
          lenArg.valTy = tuintptr();
          return cxxMatchPattern(lb + 1, e - 1, lenArg, tparams, bound, deduced, scope, false);
        }
      }
    }

    // Check array pattern: <elem> [ <N> ] or <elem> [ ]
    if (!isFuncParam && e >= s + 3 && toks[e - 1].k == T_RBRACK) {
      u32 lb = e - 1;
      while (lb > s && toks[lb].k != T_LBRACK)
        lb--;
      if (lb > s && toks[lb].k == T_LBRACK) {
        Type* aty = actual.ty->plain();
        if (aty->kind != Type::Array || actual.isRef)
          return false;
        if (lb + 1 == e - 1) {
          if (aty->len != 0)
            return false;
        } else {
          if (aty->len == 0)
            return false;
          CxxTmplArg lenArg;
          lenArg.isType = false;
          lenArg.val = (i64)aty->len;
          lenArg.valTy = tuintptr();
          if (!cxxMatchPattern(lb + 1, e - 1, lenArg, tparams, bound, deduced, scope, false))
            return false;
        }
        CxxTmplArg elemArg;
        elemArg.isType = true;
        elemArg.ty = aty->elem;
        elemArg.cnst = actual.cnst;
        elemArg.rank = actual.rank;
        return cxxMatchPattern(s, lb, elemArg, tparams, bound, deduced, scope, false);
      }
    }

    // Pointer-to-member pattern: <T> <C> :: *
    if (!isFuncParam && e >= s + 4 && toks[e - 1].k == T_STAR && toks[e - 2].k == C_DCOLON) {
      const MemberPtrInfo* mi = findMemberPtr(actual.ty);
      if (!mi || !mi->cls)
        return false;
      CxxTmplArg elemArg;
      elemArg.isType = true;
      elemArg.ty = mi->elem;
      CxxTmplArg clsArg;
      clsArg.isType = true;
      clsArg.ty = mi->cls->ty;
      return cxxMatchPattern(s, e - 3, elemArg, tparams, bound, deduced, scope, false) &&
             cxxMatchPattern(e - 3, e - 2, clsArg, tparams, bound, deduced, scope, false);
    }

    // Strip trailing parameter name (for function parameters)
    if (isFuncParam && e > s + 1 && toks[e - 1].k == T_IDENT) {
      u8 kwk = toks[e - 1].s < kw.n ? kw[toks[e - 1].s] : (u8)K_NONE;
      if (kwk == K_NONE)
        e--;
    }

    // Check trailing '&' or '&&' (reference) — only when angle brackets in [s, e) are balanced
    auto hasUnclosedAngle = [&](u32 a, u32 b) -> bool {
      u32 ang = 0;
      for (u32 k = a; k < b; k++)
        if (toks[k].k == T_LT)
          ang++;
        else if (toks[k].k == T_GT && ang)
          ang--;
        else if (toks[k].k == T_SHR && ang)
          ang = ang >= 2 ? ang - 2 : 0;
      return ang > 0;
    };
    bool isRef = false, isRvalRef = false;
    if (!hasUnclosedAngle(s, e)) {
      while (e > s) {
        if (toks[e - 1].k == T_ANDAND) {
          isRef = true;
          isRvalRef = true;
          e--;
        } else if (toks[e - 1].k == T_AMP) {
          isRef = true;
          isRvalRef = false;
          e--;
        } else if (toks[e - 1].k == T_IDENT && toks[e - 1].s < kw.n && (kw[toks[e - 1].s] == K_const || kw[toks[e - 1].s] == K_volatile)) {
          if (kw[toks[e - 1].s] == K_const)
            patConst = true;
          else
            patVol = true;
          e--;
        } else {
          break;
        }
      }
    }
    if (s >= e)
      return false;

    if (!isFuncParam) {
      if (isRef) {
        if (!actual.isRef || actual.isRvalRef != isRvalRef)
          return false;
        actual.isRef = false;
        actual.isRvalRef = false;
      } else if (actual.isRef) {
        // Pattern without '&' can still match a bare template type parameter T (binding T to U&/U&&)
        if (!(e - s == 1 && toks[s].k == T_IDENT && cxxFindTmplParam(toks[s].s, tparams) >= 0))
          return false;
      }
    }

    // Decay array argument for non-reference function parameters
    if (isFuncParam && !isRef && actual.ty->plain()->kind == Type::Array) {
      actual.ty = types.ptr(actual.ty->plain()->elem);
      actual.ptrConst = actual.cnst;
      actual.cnst = false;
    }

    // Peel trailing '*' pointers
    u32 ptrs = 0;
    if (!hasUnclosedAngle(s, e)) {
      while (e > s) {
        if (toks[e - 1].k == T_STAR) {
          ptrs++;
          e--;
        } else if (toks[e - 1].k == T_IDENT && toks[e - 1].s < kw.n && (kw[toks[e - 1].s] == K_const || kw[toks[e - 1].s] == K_volatile)) {
          e--;
        } else {
          break;
        }
      }
    }
    for (u32 i = 0; i < ptrs; i++) {
      Type* pt = actual.ty->plain();
      if (pt->kind != Type::Ptr)
        return false;
      actual.ty = pt->elem;
      if (i + 1 < ptrs)
        actual.rank = 0;
    }
    // Strip trailing const again (e.g. `const T*`)
    while (e > s && toks[e - 1].k == T_IDENT && toks[e - 1].s < kw.n &&
           (kw[toks[e - 1].s] == K_const || kw[toks[e - 1].s] == K_volatile)) {
      if (kw[toks[e - 1].s] == K_const)
        patConst = true;
      else if (kw[toks[e - 1].s] == K_volatile)
        patVol = true;
      e--;
    }
    if (s >= e)
      return false;

    if (ptrs == 1) {
      if (patConst) {
        if (!isFuncParam && !actual.ptrConst)
          return false;
        actual.cnst = false;
      } else {
        actual.cnst = actual.ptrConst;
      }
      actual.ptrConst = false;
    }

    if (!isFuncParam && patConst && !ptrs && !isRef) {
      if (!actual.cnst)
        return false;
      actual.cnst = false;
    }
    if (!isFuncParam && patVol && !ptrs && !isRef) {
      if (!actual.ty->vol)
        return false;
      actual.ty = actual.ty->plain();
    }

    // Single identifier: template type param or concrete type
    if (e - s == 1 && toks[s].k == T_IDENT) {
      i32 idx = cxxFindTmplParam(toks[s].s, tparams);
      if (idx >= 0 && tparams[idx].isType) {
        CxxTmplArg cand = actual;
        if (isFuncParam) {
          if (isRvalRef && !patConst && !ptrs && actual.isRef) {
            // Forwarding reference U&& with lvalue argument -> deduce U = T& (preserving const)
            cand.isRef = true;
            cand.isRvalRef = false;
          } else {
            cand.isRef = false;
            cand.isRvalRef = false;
            if ((!isRef && !ptrs) || patConst)
              cand.cnst = false;
          }
        }
        if (bound[idx]) {
          if (!cxxTmplArgEq(deduced[idx], cand))
            return false;
          if (!deduced[idx].rank && cand.rank)
            deduced[idx].rank = cand.rank;
          return true;
        }
        bound[idx] = true;
        deduced[idx] = cand;
        return true;
      }
    }

    // Class template pattern: [::] [ns::]* ClsTmpl < A1, A2, ... >
    {
      u32 i = s;
      CxxScope* qsc = nullptr;
      if (i < e && toks[i].k == C_DCOLON) {
        qsc = globalNs;
        i++;
      }
      while (i + 1 < e && toks[i].k == T_IDENT && toks[i + 1].k == C_DCOLON) {
        if (qsc) {
          qsc = cxxLookupScopeIn(qsc, toks[i].s);
        } else {
          for (CxxScope* sc = scope; sc && !qsc; sc = sc->parent)
            qsc = cxxLookupScopeIn(sc, toks[i].s);
          if (!qsc)
            qsc = cxxLookupScope(toks[i].s);
        }
        if (!qsc)
          break;
        i += 2;
      }
      if (i + 1 < e && toks[i].k == T_IDENT && toks[i + 1].k == T_LT) {
        u32 afterAng = skipAngleBrackets(i + 1);
        if (afterAng == e || (e < toks.n && toks[e].k == T_SHR && afterAng == e + 1)) {
          CxxClassTmpl* ct = nullptr;
          i32 tmplParamIdx = -1;
          if (!qsc) {
            i32 pi = cxxFindTmplParam(toks[i].s, tparams);
            if (pi >= 0 && tparams[pi].isTmplTmpl)
              tmplParamIdx = pi;
          }
          Ent* ae = nullptr;
          if (tmplParamIdx < 0) {
            if (qsc) {
              Ent* qe = cxxLookupInScope(qsc, toks[i].s, false);
              if (qe && qe->k == Ent::AliasTmpl)
                ae = qe;
              else
                ct = cxxLookupClassTmpl(qsc, toks[i].s);
            } else {
              for (CxxScope* sc = scope; sc && !ct && !ae; sc = sc->parent)
                if (Ent* se = cxxLookupInScope(sc, toks[i].s, false); se && se->k == Ent::AliasTmpl)
                  ae = se;
                else
                  ct = cxxLookupClassTmpl(sc, toks[i].s);
              if (!ct && !ae) {
                ct = cxxLookupClassTmpl(nullptr, toks[i].s);
                if (!ct)
                  ae = cxxLookupName(toks[i].s);
              }
            }
          }
          // Alias template pattern: Alias<A1, ...> where Alias = ClsTmpl<...>
          if (!ct && tmplParamIdx < 0) {
            if (ae && ae->k == Ent::AliasTmpl && ae->atmpl && actual.ty->plain()->kind == Type::Struct) {
              CxxAliasTmpl* atm = ae->atmpl;
              CStruct* cs = (CStruct*)actual.ty->plain()->sd;
              u32 r = atm->rhsTok;
              CxxScope* rqsc = nullptr;
              if (r < toks.n && toks[r].k == C_DCOLON) {
                rqsc = globalNs;
                r++;
              }
              while (r + 1 < toks.n && toks[r].k == T_IDENT && toks[r + 1].k == C_DCOLON) {
                rqsc = rqsc ? cxxLookupScopeIn(rqsc, toks[r].s)
                            : ([&]() {
                                CxxScope* f = nullptr;
                                for (CxxScope* sc = atm->scope; sc && !f; sc = sc->parent)
                                  f = cxxLookupScopeIn(sc, toks[r].s);
                                return f ? f : cxxLookupScope(toks[r].s);
                              })();
                if (!rqsc)
                  break;
                r += 2;
              }
              if (r + 1 < toks.n && toks[r].k == T_IDENT && toks[r + 1].k == T_LT) {
                CxxClassTmpl* rct = rqsc ? cxxLookupClassTmpl(rqsc, toks[r].s) : nullptr;
                if (!rct && !rqsc) {
                  for (CxxScope* sc = atm->scope; sc && !rct; sc = sc->parent)
                    rct = cxxLookupClassTmpl(sc, toks[r].s);
                  if (!rct)
                    rct = cxxLookupClassTmpl(nullptr, toks[r].s);
                }
                if (rct && cs->tmpl == rct) {
                  Vec<Pair<u32, u32>> callArgs, rhsArgs;
                  cxxSplitAngleArgs(i + 1, callArgs);
                  cxxSplitAngleArgs(r + 1, rhsArgs);
                  if (rhsArgs.n <= cs->tmplArgs.n) {
                    bool ok = true;
                    for (u32 rk = 0; rk < rhsArgs.n && ok; rk++) {
                      u32 rs = rhsArgs[rk].first, re = rhsArgs[rk].second;
                      if (re == rs + 1 && toks[rs].k == T_IDENT) {
                        i32 ap = cxxFindTmplParam(toks[rs].s, atm->params);
                        if (ap >= 0 && (u32)ap < callArgs.n) {
                          if (!cxxMatchPattern(callArgs[ap].first, callArgs[ap].second, cs->tmplArgs[rk], tparams,
                                               bound, deduced, scope, false))
                            ok = false;
                        }
                      }
                    }
                    if (ok)
                      return true;
                  }
                }
              }
            }
          }
          if (ct || tmplParamIdx >= 0) {
            Type* aty = actual.ty->plain();
            if (isFuncParam && aty->kind == Type::Void)
              return true;
            if (aty->kind != Type::Struct)
              return false;
            CStruct* cs = (CStruct*)aty->sd;
            Vec<Pair<u32, u32>> patArgs;
            cxxSplitAngleArgs(i + 1, patArgs);
            bool hasPatPack = patArgs.n && patArgs.back().second > patArgs.back().first &&
                              toks[patArgs.back().second - 1].k == T_ELLIPSIS;
            u32 fixedN = hasPatPack ? patArgs.n - 1 : patArgs.n;
            auto tryMatchCS = [&](CStruct* cand) -> bool {
              if (!cand || (tmplParamIdx < 0 && cand->tmpl != ct))
                return false;
              if (hasPatPack ? (cand->tmplArgs.n < fixedN) : (patArgs.n > cand->tmplArgs.n))
                return false;
              Vec<bool> sb;
              Vec<CxxTmplArg> sd;
              for (u32 k = 0; k < bound.n; k++) {
                sb.push(bound[k]);
                sd.push(deduced[k]);
              }
              for (u32 k = 0; k < fixedN; k++)
                if (!cxxMatchPattern(patArgs[k].first, patArgs[k].second, cand->tmplArgs[k], tparams, bound, deduced, scope, false)) {
                  for (u32 j = 0; j < sb.n; j++) {
                    bound[j] = sb[j];
                    deduced[j] = sd[j];
                  }
                  return false;
                }
              if (hasPatPack) {
                u32 ps = patArgs.back().first, pe = patArgs.back().second - 1;
                i32 pidx = (pe == ps + 1 && toks[ps].k == T_IDENT) ? cxxFindTmplParam(toks[ps].s, tparams) : -1;
                if (pidx < 0 || !tparams[pidx].isPack) {
                  for (u32 j = 0; j < sb.n; j++) {
                    bound[j] = sb[j];
                    deduced[j] = sd[j];
                  }
                  return false;
                }
                CxxTmplArg pk;
                pk.isType = tparams[pidx].isType;
                pk.isPack = true;
                pk.packElems = A.make<Vec<CxxTmplArg>>();
                for (u32 j = fixedN; j < cand->tmplArgs.n; j++)
                  pk.packElems->push(cand->tmplArgs[j]);
                bound[pidx] = true;
                deduced[pidx] = pk;
              }
              return true;
            };
            if (tmplParamIdx >= 0) {
              if (!cs->tmpl)
                return false;
              Ent* te = A.make<Ent>();
              te->k = Ent::ClassTmpl;
              te->ctmpl = cs->tmpl;
              CxxTmplArg targ;
              targ.isType = true;
              targ.tmplEnt = te;
              if (bound[tmplParamIdx] && !cxxTmplArgEq(deduced[tmplParamIdx], targ))
                return false;
              bound[tmplParamIdx] = true;
              deduced[tmplParamIdx] = targ;
              if (!tryMatchCS(cs))
                return false;
            } else {
              Vec<CStruct*> cands;
              if (cs->tmpl == ct)
                cands.push(cs);
              if (isFuncParam) {
                auto collectBases = [&](auto&& self, CStruct* cur) -> void {
                  for (const CStruct::BaseSub& bs : cur->cxxBases) {
                    if (bs.base->tmpl == ct)
                      cands.push(bs.base);
                    self(self, bs.base);
                  }
                };
                collectBases(collectBases, cs);
              }
              bool matched = false;
              for (CStruct* cand : cands)
                if (tryMatchCS(cand)) {
                  matched = true;
                  break;
                }
              if (!matched)
                return false;
            }
            return true;
          }
        }
      }
    }

    // Non-dependent type: for function params, let overload ranking check convertibility
    if (isFuncParam)
      return true;
    // C++ [temp.deduct.type]/5.1: qualified name depending on an unbound template param (T::member) is non-deduced
    for (u32 qi = s; qi + 1 < e; qi++)
      if (toks[qi].k == T_IDENT && toks[qi + 1].k == C_DCOLON) {
        i32 pidx = cxxFindTmplParam(toks[qi].s, tparams);
        if (pidx >= 0 && !bound[pidx])
          return true;
      }
    for (u32 qi = s; qi < e; qi++)
      if (toks[qi].k == T_IDENT) {
        i32 pidx = cxxFindTmplParam(toks[qi].s, tparams);
        if (pidx >= 0 && !bound[pidx])
          return false;
      }
    // For partial specialization, evaluate concrete or SFINAE-dependent type with already-deduced params bound
    u32 mark = enter();
    for (u32 j = 0; j < tparams.n; j++)
      if (bound[j])
        cxxBindTmplArg(tparams[j].name, deduced[j], tparams[j].loc);
    Type* cty = nullptr;
    bool cRef = false, cConst = false, cRval = false;
    bool ok = sfinaeTypeName(pStart, scope, &cty, &cRef, &cConst, &cRval);
    leave(mark);
    if (!ok || !cty)
      return false;
    return cty->plain() == origActual.ty->plain() && cRef == origActual.isRef && cRval == origActual.isRvalRef &&
           cConst == origActual.cnst;
  }
  static bool cxxIsTriviallyDestructible(Type* t) {
    t = t->plain();
    if (t->kind == Type::Array)
      return cxxIsTriviallyDestructible(t->elem);
    if (t->kind != Type::Struct)
      return true;
    CStruct* cs = (CStruct*)t->sd;
    return cs->dtorFn == nullptr;
  }
  static bool cxxIsTriviallyCopyable(Type* t) {
    t = t->plain();
    if (t->kind == Type::Array)
      return cxxIsTriviallyCopyable(t->elem);
    if (t->kind != Type::Struct)
      return true;
    CStruct* cs = (CStruct*)t->sd;
    if (cs->isPolymorphic || cs->dtorFn || cs->copyCtor || cs->moveCtor || cs->copyAssign || cs->moveAssign)
      return false;
    for (const CStruct::BaseSub& bs : cs->cxxBases)
      if (!cxxIsTriviallyCopyable(bs.base->ty))
        return false;
    for (const Member_& mb : cs->members) {
      if (isSynthMember(mb.name))
        continue;
      if (!mb.isRef && !cxxIsTriviallyCopyable(mb.ty))
        return false;
    }
    return true;
  }
  static bool cxxIsTriviallyConstructible(Type* t) {
    t = t->plain();
    if (t->kind == Type::Array)
      return cxxIsTriviallyConstructible(t->elem);
    if (t->kind != Type::Struct)
      return true;
    CStruct* cs = (CStruct*)t->sd;
    if (cs->isPolymorphic || cs->hasUserCtor || cs->defCtor)
      return false;
    for (const CStruct::BaseSub& bs : cs->cxxBases)
      if (!cxxIsTriviallyConstructible(bs.base->ty))
        return false;
    for (const Member_& mb : cs->members) {
      if (isSynthMember(mb.name))
        continue;
      if (mb.defInitTok)
        return false;
      if (!mb.isRef && !cxxIsTriviallyConstructible(mb.ty))
        return false;
    }
    return true;
  }
  static bool cxxIsTypeTraitName(std::string_view tr) {
    if (tr.size() < 8 || tr[0] != '_' || tr[1] != '_')
      return false;
    static const char* const ts[] = {
        "__is_same",
        "__is_same_as",
        "__is_base_of",
        "__is_class",
        "__is_enum",
        "__is_union",
        "__is_empty",
        "__is_polymorphic",
        "__is_abstract",
        "__is_final",
        "__is_pod",
        "__is_trivial",
        "__is_standard_layout",
        "__is_literal_type",
        "__is_aggregate",
        "__is_trivially_copyable",
        "__is_trivially_destructible",
        "__is_trivially_constructible",
        "__is_trivially_assignable",
        "__has_trivial_constructor",
        "__has_trivial_copy",
        "__has_trivial_assign",
        "__has_trivial_destructor",
        "__has_virtual_destructor",
        "__has_unique_object_representations",
        "__is_constructible",
        "__is_assignable",
        "__is_nothrow_constructible",
        "__is_nothrow_assignable",
        "__is_convertible",
    };
    for (const char* x : ts)
      if (tr == x)
        return true;
    return false;
  }
  Expr* cxxEvalTypeTrait(std::string_view tr, const Loc& l) {
    at++;  // consume trait name
    expect(T_LPAREN);
    bool isRef = false, isConst = false, isRval = false, ptrConst1 = false, isRef2 = false, isConst2 = false,
         isRval2 = false, ptrConst2 = false;
    u8 rk1 = 0, rk2 = 0;
    CxxScope* esc1 = nullptr;
    Type* ty = typeName_(&rk1, &isRef, &isConst, &isRval, &ptrConst1, &esc1, true);
    accept(T_ELLIPSIS);
    Type* ty2 = nullptr;
    CxxScope* esc2 = nullptr;
    Vec<CxxTmplArg> allTraitArgs;
    auto skipOrParseTraitArg = [&](Type*& outTy, u8* rk, bool* ir, bool* ic, bool* irv, bool* ipc, CxxScope** esc) {
      if (k() == T_IDENT && !key() && k(1) == T_ELLIPSIS) {
        Ent* pe = cxxLookupName(peek().s);
        if (pe && pe->k == Ent::Pack) {
          at += 2;
          if (pe->packElems) {
            for (const CxxTmplArg& ea : *pe->packElems)
              if (ea.isType)
                allTraitArgs.push(ea);
            if (pe->packElems->n && (*pe->packElems)[0].isType) {
              outTy = (*pe->packElems)[0].ty;
              if (rk)
                *rk = (*pe->packElems)[0].rank;
              if (ir)
                *ir = (*pe->packElems)[0].isRef;
              if (ic)
                *ic = (*pe->packElems)[0].cnst;
              if (irv)
                *irv = (*pe->packElems)[0].isRvalRef;
              if (ipc)
                *ipc = (*pe->packElems)[0].ptrConst;
              if (esc)
                *esc = (*pe->packElems)[0].enumScope;
            }
          }
          return;
        }
      }
      u8 lrk = 0;
      bool lir = false, lic = false, lirv = false, lipc = false;
      CxxScope* lesc = nullptr;
      outTy = typeName_(&lrk, &lir, &lic, &lirv, &lipc, &lesc, true);
      accept(T_ELLIPSIS);
      if (rk)
        *rk = lrk;
      if (ir)
        *ir = lir;
      if (ic)
        *ic = lic;
      if (irv)
        *irv = lirv;
      if (ipc)
        *ipc = lipc;
      if (esc)
        *esc = lesc;
      CxxTmplArg ta;
      ta.isType = true;
      ta.ty = outTy;
      ta.rank = lrk;
      ta.isRef = lir;
      ta.cnst = lic;
      ta.isRvalRef = lirv;
      ta.ptrConst = lipc;
      ta.enumScope = lesc;
      allTraitArgs.push(ta);
    };
    if (accept(T_COMMA)) {
      skipOrParseTraitArg(ty2, &rk2, &isRef2, &isConst2, &isRval2, &ptrConst2, &esc2);
      while (accept(T_COMMA)) {
        Type* dummy = nullptr;
        skipOrParseTraitArg(dummy, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
      }
    }
    u32 extraArgs = allTraitArgs.n > 1 ? allTraitArgs.n - 1 : 0;
    expect(T_RPAREN);
    Type* p = ty->plain();
    CStruct* cs = p->kind == Type::Struct ? (CStruct*)p->sd : nullptr;
    auto normRank = [&](Type* t, u8 rk) -> u8 {
      if (!rk && t->kind == Type::Int && t->bits == 64 && types.ptrBytes == 8 && !T.pe)
        return 1;
      return rk;
    };
    bool res = false;
    if (tr == "__is_same" || tr == "__is_same_as")
      res = ty2 && p == ty2->plain() && isRef == isRef2 && isConst == isConst2 && isRval == isRval2 &&
            ptrConst1 == ptrConst2 &&
            (p->kind != Type::Int || (normRank(p, rk1) == normRank(ty2->plain(), rk2) && esc1 == esc2)) &&
            (p->kind != Type::Ptr || normRank(p->elem->plain(), rk1) == normRank(ty2->plain()->elem->plain(), rk2));
    else if (tr == "__is_base_of") {
      if (!isRef && !isRef2 && cs && ty2 && ty2->plain()->kind == Type::Struct) {
        auto tryComplete = [&](CStruct* s) {
          if (s->state == 2 || s->instantiating)
            return;
          if (s->deferredBodyTok)
            needComplete(s->ty, l);
          else if (s->tmpl && (s->tmpl->hasBody || s->tmpl->specs.n)) {
            Vec<CxxTmplArg> ta;
            for (const CxxTmplArg& a : s->tmplArgs)
              ta.push(a);
            instantiateClassTmpl(s->tmpl, ta, l);
          }
        };
        tryComplete(cs);
        tryComplete((CStruct*)ty2->plain()->sd);
        res = isBaseOf(cs, (CStruct*)ty2->plain()->sd);
      }
    } else if (tr == "__is_class")
      res = !isRef && cs && !cs->isUnion;
    else if (tr == "__is_union")
      res = !isRef && cs && cs->isUnion;
    else if (tr == "__is_enum")
      res = !isRef && (p->ed != nullptr || esc1 != nullptr);
    else if (tr == "__is_empty")
      res = !isRef && cs && !cs->isUnion && !cs->isPolymorphic && !cs->fields.n;
    else if (tr == "__is_polymorphic")
      res = !isRef && cs && cs->isPolymorphic;
    else if (tr == "__is_abstract")
      res = !isRef && cs && cs->isAbstract;
    else if (tr == "__is_final")
      res = !isRef && cs && cs->isFinal;
    else if (tr == "__has_virtual_destructor")
      res = !isRef && cs && cs->dtorFn && cs->dtorFn->isVirtual;
    else if (tr == "__is_trivially_copyable" || tr == "__has_trivial_copy")
      res = !isRef && cxxIsTriviallyCopyable(ty);
    else if (tr == "__is_trivially_destructible" || tr == "__has_trivial_destructor")
      res = isRef || cxxIsTriviallyDestructible(ty);
    else if (tr == "__is_trivially_constructible" || tr == "__has_trivial_constructor")
      res = !isRef && cxxIsTriviallyConstructible(ty);
    else if (tr == "__is_trivially_assignable" || tr == "__has_trivial_assign")
      res = !isRef && cxxIsTriviallyCopyable(ty);
    else if (tr == "__is_trivial" || tr == "__is_pod" || tr == "__is_literal_type")
      res = !isRef && cxxIsTriviallyCopyable(ty) && cxxIsTriviallyConstructible(ty);
    else if (tr == "__is_standard_layout")
      res = !isRef && (!cs || !cs->isPolymorphic);
    else if (tr == "__is_aggregate")
      res = !isRef && (p->kind == Type::Array || (cs && !cs->hasUserCtor && !cs->isPolymorphic));
    else if (tr == "__has_unique_object_representations")
      res = !isRef && (p->kind == Type::Int || p->kind == Type::Bool || p->kind == Type::Ptr);
    else if (tr == "__is_constructible" || tr == "__is_nothrow_constructible") {
      if (cs && cs->state != 2 && cs->tmpl && (cs->tmpl->hasBody || cs->tmpl->specs.n) && !cs->instantiating)
        needComplete(ty, l);
      if (isRef) {
        if (!ty2)
          res = false;
        else if (!isRval)
          res = isConst || (isRef2 && !isRval2 && !isConst2);
        else
          res = (!isRef2 || isRval2) && (isConst || !isConst2);
      } else {
        res = !cs || !cs->isAbstract;
        if (res && cs && !ty2) {
          if (cs->defCtor)
            res = !cs->defCtor->isDeleted;
          else if (cs->hasUserCtor) {
            res = false;
            for (CxxFunc* c : cs->ctors)
              if ((!c->params.n || c->params[0].defStart) && !c->isDeleted) {
                res = true;
                break;
              }
          }
        } else if (res && cs && ty2 && !extraArgs && ty2->plain() != p) {
          Type* p2 = ty2->plain();
          Expr* dummy = mk(EK::Name, p2, l);
          dummy->cRank = rk2;
          dummy->cConst = isConst2;
          dummy->cPtrConst = ptrConst2;
          bool ok = cxxHasConvCtor(cs, dummy, isRef2 && !isRval2, isConst2, true);
          if (!ok && p2->kind == Type::Struct)
            ok = cxxHasConvOp((CStruct*)p2->sd, p, true);
          res = ok;
        } else if (res && cs && allTraitArgs.n >= 2) {
          Vec<Expr*> synArgs;
          Vec<bool> lv, csv;
          for (const CxxTmplArg& ta : allTraitArgs) {
            Expr* da = mk(EK::Name, ta.ty->plain(), l);
            da->cRank = ta.rank;
            da->cConst = ta.cnst;
            da->cPtrConst = ta.ptrConst;
            if (ta.enumScope)
              setExprEnum(da, ta.enumScope->name);
            synArgs.push(da);
            lv.push(ta.isRef && !ta.isRvalRef);
            csv.push(ta.cnst);
          }
          Vec<CxxTmplArg> noExpl;
          CxxFunc* cf = cxxResolveCall(cs->ctors, cs->ctorTmpls, noExpl, false, synArgs, lv, csv, l, S(cs->name), true);
          res = cf && !cf->isDeleted;
        } else if (res && !cs && ty2 && !extraArgs && ty2->plain()->kind == Type::Struct) {
          res = cxxHasConvOp((CStruct*)ty2->plain()->sd, p, p->kind == Type::Bool);
        }
      }
    } else if (tr == "__is_assignable" || tr == "__is_nothrow_assignable") {
      res = isRef && !isConst;
      if (res && cs && ty2) {
        if (cs->state != 2 && cs->tmpl && (cs->tmpl->hasBody || cs->tmpl->specs.n) && !cs->instantiating)
          needComplete(ty, l);
        Type* p2 = ty2->plain();
        Vec<CxxFunc*> mcands;
        Vec<CxxFuncTmpl*> mftmpls;
        cxxCollectMethods(cs, strtab.intern("operator="), mcands, &mftmpls);
        if (mcands.n || mftmpls.n) {
          Expr* dummy = mk(EK::Name, p2, l);
          dummy->cRank = rk2;
          dummy->cConst = isConst2;
          dummy->cPtrConst = ptrConst2;
          Vec<Expr*> margs;
          margs.push(dummy);
          Vec<bool> lv, csv;
          lv.push(isRef2 && !isRval2);
          csv.push(isConst2);
          Vec<CxxTmplArg> noExpl;
          CxxFunc* cf = cxxResolveCall(mcands, mftmpls, noExpl, false, margs, lv, csv, l, "operator=", true);
          res = cf && !cf->isDeleted;
        } else if (p2 != p) {
          res = false;
        } else {
          for (const Member_& mb : cs->members)
            if (!isSynthMember(mb.name) && (mb.isConst || mb.isRef)) {
              res = false;
              break;
            }
        }
      } else if (res && !cs && ty2 && ty2->plain()->kind == Type::Struct) {
        res = cxxHasConvOp((CStruct*)ty2->plain()->sd, p, false);
      }
    } else if (tr == "__is_convertible") {
      Type* p2 = ty2 ? ty2->plain() : nullptr;
      bool convCtor = false;
      if (p2 && p2->kind == Type::Struct && p != p2) {
        Expr* dummy = mk(EK::Name, p, l);
        dummy->cRank = rk1;
        dummy->cConst = isConst;
        convCtor = cxxHasConvCtor((CStruct*)p2->sd, dummy, isRef && !isRval, isConst, false);
      }
      if (!convCtor && p2 && p->kind == Type::Struct && p != p2)
        convCtor = cxxHasConvOp((CStruct*)p->sd, p2, false);
      res = p2 && (p == p2 || ((p->isNum() || p->kind == Type::Bool) && (p2->isNum() || p2->kind == Type::Bool)) ||
                   (p->kind == Type::Ptr && p2->kind == Type::Bool) ||
                   (p->kind == Type::Ptr && p2->kind == Type::Ptr &&
                    (p2->elem->plain()->kind == Type::Void || p->elem->plain()->kind == Type::Void)) ||
                   (p->kind == Type::Array && p2->kind == Type::Ptr &&
                    (p->elem->plain() == p2->elem->plain() || p2->elem->plain()->kind == Type::Void)) ||
                   (p->kind == Type::Struct && p2->kind == Type::Struct && isBaseOf((CStruct*)p2->sd, (CStruct*)p->sd)) ||
                   (p->kind == Type::Ptr && p2->kind == Type::Ptr && p->elem->plain()->kind == Type::Struct &&
                    p2->elem->plain()->kind == Type::Struct &&
                    isBaseOf((CStruct*)p2->elem->plain()->sd, (CStruct*)p->elem->plain()->sd)) ||
                   (p->kind == Type::Struct && cxxHasConvOp((CStruct*)p->sd, p2, false)) || convCtor);
    }
    return num(res ? 1 : 0, types.tbool, l);
  }
  Ent* instantiateAliasTmpl(CxxAliasTmpl* at_, Vec<CxxTmplArg>& args, const Loc& l) {
    bool hasPack = at_->params.n && at_->params[at_->params.n - 1].isPack;
    if (!hasPack && args.n > at_->params.n)
      cError(l, "too many template arguments for alias template '%s'", S(at_->name));
    while (args.n < at_->params.n && !at_->params[args.n].isPack) {
      const CxxTmplParam& p = at_->params[args.n];
      if (!p.defStart)
        cError(l, "too few template arguments for alias template '%s'", S(at_->name));
      args.push(cxxEvalTmplDefault(p, at_->params, args, at_->scope));
    }
    TokPos savedPos = savePos();
    CxxScope* savedNs = curNs;
    CStruct* savedCls = curClass;
    curNs = at_->scope;
    curClass = at_->scope && at_->scope->isClass ? at_->scope->cls : nullptr;
    u32 mark = enter();
    for (u32 i = 0; i < at_->params.n; i++) {
      if (at_->params[i].isPack) {
        CxxTmplArg pk;
        pk.isType = at_->params[i].isType;
        pk.isPack = true;
        pk.packElems = A.make<Vec<CxxTmplArg>>();
        for (u32 j = i; j < args.n; j++)
          pk.packElems->push(args[j]);
        cxxBindTmplArg(at_->params[i].name, pk, at_->loc);
      } else {
        cxxBindTmplArg(at_->params[i].name, args[i], at_->loc);
      }
    }
    if (at_->reqTok && !cxxEvalRequiresClause(at_->reqTok, at_->scope, nullptr, nullptr, at_->loc)) {
      leave(mark);
      curClass = savedCls;
      curNs = savedNs;
      restorePos(savedPos);
      cError(l, "constraints not satisfied for alias template '%s'", S(at_->name));
    }
    at = at_->rhsTok;
    pendingGt = false;
    inTmplArg = false;
    u8 rk = 0;
    bool isRef = false, isCnst = false, isRval = false, ptrCnst = false;
    CxxScope* esc = nullptr;
    Type* ty = typeName_(&rk, &isRef, &isCnst, &isRval, &ptrCnst, &esc);
    leave(mark);
    curClass = savedCls;
    curNs = savedNs;
    restorePos(savedPos);
    Ent* e = A.make<Ent>();
    e->k = Ent::Typedef;
    e->ty = ty;
    e->cnst = isCnst;
    e->ptrConst = ptrCnst;
    e->isRef = isRef;
    e->isRvalRef = isRval;
    e->rank = rk;
    e->enumScope = esc;
    e->loc = l;
    return e;
  }
  bool cxxCheckParamConcepts(const Vec<CxxTmplParam>& params, const Vec<CxxTmplArg>& deduced, CxxScope* scope,
                             const Loc& l, CStruct* ownerCls = nullptr) {
    bool any = false;
    for (u32 i = 0; i < params.n && i < deduced.n; i++)
      if (params[i].conceptTmpl)
        any = true;
    if (!any)
      return true;
    TokPos sv = savePos();
    CxxScope* savedNs = curNs;
    CStruct* savedCls = curClass;
    curNs = scope;
    curClass = ownerCls ? ownerCls : (scope && scope->isClass ? scope->cls : nullptr);
    u32 mark = enter();
    if (curClass && curClass->tmplBindings.n)
      for (const auto& b : curClass->tmplBindings)
        cxxBindTmplArg(b.first, b.second, curClass->loc);
    for (u32 i = 0; i < params.n && i < deduced.n; i++)
      cxxBindTmplArg(params[i].name, deduced[i], l);
    bool ok = true;
    auto checkOne = [&](const CxxTmplParam& tp, const CxxTmplArg& arg) -> bool {
      Vec<CxxTmplArg> cargs;
      cargs.push(arg);
      if (tp.conceptArgsStart) {
        at = tp.conceptArgsStart;
        pendingGt = false;
        Vec<CxxTmplArg> extra;
        parseTemplateArgs(extra, &tp.conceptTmpl->params);
        for (const CxxTmplArg& x : extra)
          cargs.push(x);
      }
      Ent* cr = instantiateVarTmpl(tp.conceptTmpl, cargs, l);
      return cr && cr->k == Ent::Enum && cr->val != 0;
    };
    for (u32 i = 0; i < params.n && i < deduced.n && ok; i++) {
      if (!params[i].conceptTmpl)
        continue;
      if (deduced[i].isPack) {
        if (deduced[i].packElems)
          for (const CxxTmplArg& pe : *deduced[i].packElems)
            if (!checkOne(params[i], pe)) {
              ok = false;
              break;
            }
      } else if (!checkOne(params[i], deduced[i])) {
        ok = false;
      }
    }
    leave(mark);
    curNs = savedNs;
    curClass = savedCls;
    restorePos(sv);
    return ok;
  }
  Ent* instantiateVarTmpl(CxxVarTmpl* vt, Vec<CxxTmplArg>& args, const Loc& l) {
    bool hasPack = vt->params.n && vt->params[vt->params.n - 1].isPack;
    if (!hasPack && args.n > vt->params.n)
      cError(l, "too many template arguments for variable template '%s'", S(vt->name));
    while (args.n < vt->params.n && !vt->params[args.n].isPack) {
      const CxxTmplParam& p = vt->params[args.n];
      if (!p.defStart)
        cError(l, "too few template arguments for variable template '%s'", S(vt->name));
      args.push(cxxEvalTmplDefault(p, vt->params, args, vt->scope));
    }
    Sym key = mangleTmplArgs(args);
    for (const auto& inst : vt->instances)
      if (inst.first == key)
        return inst.second;
    for (const auto& act : activeVarTmpls)
      if (act.first == vt && act.second == key) {
        Ent* e = A.make<Ent>();
        e->k = Ent::Enum;
        e->ty = types.tbool;
        e->val = 0;
        e->loc = l;
        return e;
      }
    activeVarTmpls.push(makePair(vt, key));
    struct VarTmplGuard {
      Vec<Pair<CxxVarTmpl*, Sym>>& v;
      ~VarTmplGuard() { v.pop(); }
    } vtGuard{activeVarTmpls};
    TokPos savedPos = savePos();
    CxxScope* savedNs = curNs;
    CStruct* savedCls = curClass;
    curNs = vt->scope;
    curClass = vt->scope && vt->scope->isClass ? vt->scope->cls : nullptr;
    // Match partial specializations of variable templates
    CxxVarSpec* chosenSpec = nullptr;
    Vec<Pair<Sym, CxxTmplArg>> chosenBindings;
    for (CxxVarSpec* vsp : vt->specs) {
      Vec<Pair<u32, u32>> patArgs;
      cxxSplitAngleArgs(vsp->specArgsStart, patArgs);
      if (patArgs.n != args.n)
        continue;
      Vec<bool> bound;
      Vec<CxxTmplArg> deduced;
      bound.resize(vsp->params.n);
      deduced.resize(vsp->params.n);
      bool matched = true;
      for (u32 i = 0; i < patArgs.n; i++)
        if (!cxxMatchPattern(patArgs[i].first, patArgs[i].second, args[i], vsp->params, bound, deduced, vt->scope, false)) {
          matched = false;
          break;
        }
      if (!matched)
        continue;
      for (u32 i = 0; i < vsp->params.n; i++)
        if (!bound[i]) {
          matched = false;
          break;
        }
      if (matched && !cxxCheckParamConcepts(vsp->params, deduced, vt->scope, l))
        matched = false;
      if (matched) {
        chosenSpec = vsp;
        chosenBindings.clear();
        for (u32 i = 0; i < vsp->params.n; i++)
          chosenBindings.push(makePair(vsp->params[i].name, deduced[i]));
        break;
      }
    }
    u32 mark = enter();
    if (curClass && curClass->tmplBindings.n)
      for (const auto& b : curClass->tmplBindings)
        cxxBindTmplArg(b.first, b.second, curClass->loc);
    if (chosenSpec) {
      for (const auto& b : chosenBindings)
        cxxBindTmplArg(b.first, b.second, chosenSpec->loc);
    } else {
      u32 fixedN = hasPack ? vt->params.n - 1 : vt->params.n;
      for (u32 i = 0; i < fixedN; i++)
        cxxBindTmplArg(vt->params[i].name, args[i], vt->loc);
      if (hasPack) {
        CxxTmplArg pk;
        pk.isPack = true;
        pk.packElems = A.make<Vec<CxxTmplArg>>();
        for (u32 i = fixedN; i < args.n; i++)
          pk.packElems->push(args[i]);
        cxxBindTmplArg(vt->params[fixedN].name, pk, vt->loc);
      }
    }
    Spec sp;
    if (vt->typeTok) {
      at = vt->typeTok;
      pendingGt = false;
      inTmplArg = false;
      specifiers(sp);
    } else {
      sp.ty = types.tbool;
      sp.isConstexpr = true;
      sp.cnst = true;
    }
    u32 itok = chosenSpec ? chosenSpec->initTok : vt->initTok;
    Expr* iv = nullptr;
    if (itok) {
      at = itok;
      pendingGt = false;
      inTmplArg = false;
      if (!vt->typeTok) {
        // C++20 concept: substitution failure evaluates to false
        u32 savedParseDepth = parseDepth;
        u32 savedDepth = depth;
        u32 savedBlockUsedNs = blockUsedNs.n;
        u32 instMark = sfinaeInsts.n;
        u32 savedUneval = unevalDepth;
        u32 smark = enter();
        jmp_buf jb;
        jmp_buf* prevJmp = cSfinaeJmp;
        cSfinaeJmp = &jb;
        volatile bool ok = false;
        if (setjmp(jb) == 0) {
          iv = fold(assignment());
          ok = true;
        }
        cSfinaeJmp = prevJmp;
        unevalDepth = savedUneval;
        parseDepth = savedParseDepth;
        if (!ok) {
          rollbackSfinaeInsts(instMark);
          iv = num(0, types.tbool, l);
        } else {
          sfinaeInsts.resize(instMark);
        }
        leave(smark);
        depth = savedDepth;
        blockUsedNs.resize(savedBlockUsedNs);
      } else if (accept(T_LBRACE)) {
        iv = k() == T_RBRACE ? zero(sp.ty, l) : fold(assignment());
        expect(T_RBRACE);
      } else {
        iv = fold(assignment());
      }
    } else {
      iv = zero(sp.ty, l);
    }
    leave(mark);
    curClass = savedCls;
    curNs = savedNs;
    restorePos(savedPos);
    Ent* e = A.make<Ent>();
    if ((sp.cnst || sp.isConstexpr) && iv->k == EK::Int) {
      e->k = Ent::Enum;
      e->ty = sp.ty;
      e->val = (i64)iv->ival;
      e->loc = l;
    } else {
      StrBuf nm;
      nm.put("_Z");
      if (vt->scope && vt->scope != globalNs) {
        nm.put('N');
        mangleScopeChain(nm, vt->scope);
        mangleNamePart(nm, S(vt->name));
        nm.put(S(key)).put('E');
      } else {
        mangleNamePart(nm, S(vt->name));
        nm.put(S(key));
      }
      Var* gv = global(nm.intern(), sp.ty, l);
      gv->pub = false;
      gv->mut = !(sp.cnst || sp.isConstexpr);
      Expr* civ = constant(iv);
      if ((sp.cnst || sp.isConstexpr) &&
          (civ->k == EK::Int || civ->k == EK::Float || civ->k == EK::StructLit || civ->k == EK::ArrayLit))
        gv->value = civ;
      addGlobal(gv, civ);
      e->k = Ent::Var_;
      e->ty = sp.ty;
      e->cnst = sp.cnst || sp.isConstexpr;
      e->var = gv;
      e->loc = l;
    }
    vt->instances.push(makePair(key, e));
    return e;
  }
  bool inOutOfLineReplay = false;
  CStruct* replayClass = nullptr;
  void cxxReplayOutOfLineMember(CxxOutOfLineMember* om, CStruct* inst) {
    if (om->isPartialSpec != inst->isTmplSpec)
      return;
    Vec<CxxTmplArg> boundArgs;
    if (om->isPartialSpec) {
      Vec<Pair<u32, u32>> patArgs;
      cxxSplitAngleArgs(om->specArgsStart, patArgs);
      if (patArgs.n != inst->tmplArgs.n)
        return;
      Vec<bool> bound;
      bound.resize(om->params.n);
      for (u32 i = 0; i < bound.n; i++)
        bound[i] = false;
      boundArgs.resize(om->params.n);
      for (u32 i = 0; i < patArgs.n; i++)
        if (!cxxMatchPattern(patArgs[i].first, patArgs[i].second, inst->tmplArgs[i], om->params, bound, boundArgs,
                             om->scope, false))
          return;
      for (u32 i = 0; i < bound.n; i++)
        if (!bound[i])
          return;
    } else {
      if (om->params.n != inst->tmplArgs.n)
        return;
      for (u32 i = 0; i < inst->tmplArgs.n; i++)
        boundArgs.push(inst->tmplArgs[i]);
    }
    SavedFnState sv(*this, true, true);
    bool savedReplay = inOutOfLineReplay;
    CStruct* savedReplayClass = replayClass;
    inOutOfLineReplay = true;
    replayClass = inst;
    curNs = om->scope;

    u32 mark = enter();
    for (u32 i = 0; i < om->params.n && i < boundArgs.n; i++)
      cxxBindTmplArg(om->params[i].name, boundArgs[i], om->params[i].loc);
    at = om->startTok;
    declaration(nullptr);
    leave(mark);
    inOutOfLineReplay = savedReplay;
    replayClass = savedReplayClass;
  }
  bool cxxEvalRequiresClause(u32 reqTok, CxxScope* sc, const Vec<CxxTmplParam>* params,
                             const Vec<CxxTmplArg>* args, const Loc& l) {
    TokPos savedP = savePos();
    CxxScope* savedNs = curNs;
    CStruct* savedCls = curClass;
    Func* savedFn = fn;
    CxxFunc* savedCxxFn = curCxxFn;
    Var* savedThis = thisVar;
    bool savedThisConst = thisConst;
    u32 savedFnBaseDepth = fnBaseDepth;
    curNs = sc;
    u32 savedParseDepth = parseDepth;
    u32 savedBlockUsedNs = blockUsedNs.n;
    u32 savedUneval = unevalDepth;
    u32 instMark = sfinaeInsts.n;
    u32 smark = enter();
    u32 enterDepth = depth;
    if (params && args)
      for (u32 i = 0; i < params->n && i < args->n; i++)
        cxxBindTmplArg((*params)[i].name, (*args)[i], l);
    jmp_buf jb;
    jmp_buf* prevJmp = cSfinaeJmp;
    cSfinaeJmp = &jb;
    volatile bool reqOk = false;
    if (setjmp(jb) == 0) {
      at = reqTok;
      pendingGt = false;
      inTmplArg = false;
      reqOk = constInt("requires clause") != 0;
    }
    cSfinaeJmp = prevJmp;
    curClass = savedCls;
    fn = savedFn;
    curCxxFn = savedCxxFn;
    thisVar = savedThis;
    thisConst = savedThisConst;
    fnBaseDepth = savedFnBaseDepth;
    unevalDepth = savedUneval;
    parseDepth = savedParseDepth;
    if (!reqOk) {
      rollbackSfinaeInsts(instMark);
      depth = enterDepth;
      blockUsedNs.resize(savedBlockUsedNs);
    } else {
      sfinaeInsts.resize(instMark);
    }
    leave(smark);
    curNs = savedNs;
    restorePos(savedP);
    return reqOk;
  }
  CStruct* instantiateClassTmpl(CxxClassTmpl* ct, Vec<CxxTmplArg>& args, const Loc& l, bool fwdOnly = false) {
    bool hasPack = ct->params.n && ct->params[ct->params.n - 1].isPack;
    if (!hasPack && args.n > ct->params.n)
      cError(l, "too many template arguments for class template '%s'", S(ct->name));
    while (args.n < ct->params.n && !ct->params[args.n].isPack) {
      const CxxTmplParam& p = ct->params[args.n];
      if (!p.defStart)
        cError(l, "too few template arguments for class template '%s'", S(ct->name));
      args.push(cxxEvalTmplDefault(p, ct->params, args, ct->scope));
    }
    Sym key = mangleTmplArgs(args);
    CStruct* existing = nullptr;
    for (const auto& inst : ct->instances)
      if (inst.first == key) {
        if (fwdOnly || complete(inst.second->ty) || inst.second->instantiating)
          return inst.second;
        existing = inst.second;
        break;
      }

    // Match specializations: full specializations first, then partial specializations
    CxxClassSpec* chosenSpec = nullptr;
    Vec<Pair<Sym, CxxTmplArg>> chosenBindings;
    for (CxxClassSpec* sp : ct->specs) {
      if (sp->params.n != 0)
        continue;
      TokPos saved = savePos();
      CxxScope* savedNs = curNs;
      curNs = ct->scope;
      at = sp->specArgsStart;
      pendingGt = false;
      Vec<CxxTmplArg> spArgs;
      parseTemplateArgs(spArgs, &ct->params);
      curNs = savedNs;
      restorePos(saved);
      while (spArgs.n < ct->params.n && ct->params[spArgs.n].defStart)
        spArgs.push(cxxEvalTmplDefault(ct->params[spArgs.n], ct->params, spArgs, ct->scope));
      if (mangleTmplArgs(spArgs) == key) {
        chosenSpec = sp;
        break;
      }
    }
    if (!chosenSpec) {
      i32 bestScore = -1;
      for (CxxClassSpec* sp : ct->specs) {
        if (sp->params.n == 0)
          continue;
        Vec<Pair<u32, u32>> patArgs;
        cxxSplitAngleArgs(sp->specArgsStart, patArgs);
        bool hasPatPack = false;
        if (patArgs.n && patArgs.back().second > patArgs.back().first &&
            toks[patArgs.back().second - 1].k == T_ELLIPSIS) {
          u32 ang = 0;
          for (u32 ti = patArgs.back().first; ti + 1 < patArgs.back().second; ti++)
            if (toks[ti].k == T_LT)
              ang++;
            else if (toks[ti].k == T_GT && ang)
              ang--;
            else if (toks[ti].k == T_SHR && ang)
              ang = ang >= 2 ? ang - 2 : 0;
          hasPatPack = ang == 0;
        }
        u32 fixedN = hasPatPack ? patArgs.n - 1 : patArgs.n;
        if (hasPatPack) {
          if (args.n < fixedN)
            continue;
        } else {
          if (patArgs.n > args.n)
            continue;
          bool defOk = true;
          for (u32 i = patArgs.n; i < args.n; i++)
            if (i >= ct->params.n || !ct->params[i].defStart)
              defOk = false;
          if (!defOk)
            continue;
        }
        Vec<bool> bound;
        Vec<CxxTmplArg> deduced;
        bound.resize(sp->params.n);
        deduced.resize(sp->params.n);
        bool ok = true;
        for (u32 i = 0; i < fixedN; i++) {
          if (!cxxMatchPattern(patArgs[i].first, patArgs[i].second, args[i], sp->params, bound, deduced, ct->scope, false)) {
            ok = false;
            break;
          }
        }
        if (ok && hasPatPack) {
          u32 ps = patArgs.back().first, pe = patArgs.back().second - 1;
          i32 pidx = (pe == ps + 1 && toks[ps].k == T_IDENT) ? cxxFindTmplParam(toks[ps].s, sp->params) : -1;
          if (pidx >= 0 && sp->params[pidx].isPack) {
            CxxTmplArg pk;
            pk.isType = sp->params[pidx].isType;
            pk.isPack = true;
            pk.packElems = A.make<Vec<CxxTmplArg>>();
            for (u32 j = fixedN; j < args.n; j++)
              pk.packElems->push(args[j]);
            bound[pidx] = true;
            deduced[pidx] = pk;
          } else {
            ok = false;
          }
        }
        if (ok) {
          for (u32 i = 0; i < sp->params.n; i++)
            if (!bound[i]) {
              ok = false;
              break;
            }
        }
        if (ok && sp->reqTok)
          ok = cxxEvalRequiresClause(sp->reqTok, ct->scope, &sp->params, &deduced, sp->loc);
        if (ok && !cxxCheckParamConcepts(sp->params, deduced, ct->scope, sp->loc))
          ok = false;
        if (ok) {
          bool hasConcept = false;
          for (const CxxTmplParam& tp : sp->params)
            if (tp.conceptTmpl)
              hasConcept = true;
          // Specificity score: non-pack beats pack; concrete/structured pattern args beat bare template params
          i32 score = (hasPatPack ? 0 : 100) + ((sp->reqTok || hasConcept) ? 50 : 0);
          for (u32 i = 0; i < fixedN; i++) {
            u32 ps = patArgs[i].first, pe = patArgs[i].second;
            if (pe - ps > 1 || toks[ps].k != T_IDENT || cxxFindTmplParam(toks[ps].s, sp->params) < 0)
              score += 10;
          }
          if (score > bestScore) {
            bestScore = score;
            chosenSpec = sp;
            chosenBindings.clear();
            for (u32 i = 0; i < sp->params.n; i++)
              chosenBindings.push(makePair(sp->params[i].name, deduced[i]));
          }
        }
      }
    }
    if (!chosenSpec)
      for (u32 i = 0; i < ct->params.n; i++) {
        if (ct->params[i].isPack) {
          CxxTmplArg pk;
          pk.isType = ct->params[i].isType;
          pk.isPack = true;
          pk.packElems = A.make<Vec<CxxTmplArg>>();
          for (u32 j = i; j < args.n; j++)
            pk.packElems->push(args[j]);
          chosenBindings.push(makePair(ct->params[i].name, pk));
        } else {
          chosenBindings.push(makePair(ct->params[i].name, args[i]));
        }
      }

    if (!existing) {
      for (const auto& inst : ct->instances)
        if (inst.first == key) {
          if (fwdOnly || complete(inst.second->ty) || inst.second->instantiating)
            return inst.second;
          existing = inst.second;
          break;
        }
    }
    if (!chosenSpec && !ct->hasBody && existing)
      return existing;
    CStruct* d = existing ? existing : A.make<CStruct>();
    d->instantiating = true;
    d->name = ct->name;
    d->tmplArgsMangled = key;
    d->tmpl = ct;
    d->isTmplSpec = chosenSpec != nullptr;
    if (!existing)
      for (const CxxTmplArg& a : args)
        d->tmplArgs.push(a);
    d->tmplBindings.clear();
    {
      Vec<CStruct*> enc;
      for (CxxScope* esc = ct->scope; esc && esc->isClass && esc->cls; esc = esc->parent)
        enc.push(esc->cls);
      for (i32 ei = (i32)enc.n - 1; ei >= 0; ei--)
        for (const auto& b : enc[(u32)ei]->tmplBindings)
          d->tmplBindings.push(b);
    }
    for (const auto& b : chosenBindings)
      d->tmplBindings.push(b);
    d->loc = chosenSpec ? chosenSpec->loc : ct->loc;
    d->isUnion = (chosenSpec ? chosenSpec->what : ct->what) == K_union;
    d->isClass = chosenSpec ? chosenSpec->isClass : ct->isClass;
    d->isFinal = chosenSpec ? chosenSpec->isFinal : ct->isFinal;

    if (!existing) {
      Type* t = types.A.make<Type>();
      t->kind = Type::Struct;
      t->sd = d;
      d->ty = t;

      d->scope = A.make<CxxScope>();
      d->scope->name = d->name;
      d->scope->isClass = true;
      d->scope->cls = d;
      d->scope->parent = ct->scope;

      Ent* se = A.make<Ent>();
      se->k = Ent::Tag;
      se->ty = t;
      se->tag = d->isUnion ? K_union : (d->isClass ? K_class : K_struct);
      se->loc = d->loc;
      d->selfEnt = se;
      // Injected-class-name inside class scope
      d->scope->setTag(d->name, se);

      // Cache before parsing body so self-references resolve to this instance
      ct->instances.push(makePair(key, d));
    }

    u32 bodyTok = chosenSpec ? chosenSpec->bodyTok : (ct->hasBody ? ct->defTok : 0);
    if (!bodyTok || fwdOnly) {
      d->instantiating = false;
      return d;
    }

    bool trackedSfinae = !existing && cSfinaeJmp != nullptr;
    if (trackedSfinae)
      sfinaeInsts.push(makePair(ct, d));

    SavedFnState sv(*this, true, true);
    curNs = ct->scope;

    u32 mark = enter();
    for (const auto& b : d->tmplBindings)
      cxxBindTmplArg(b.first, b.second, d->loc);

    at = bodyTok;
    if (accept(T_COLON))
      cxxParseBaseList(d);
    cxxClassBody(d, false);

    leave(mark);

    // Replay out-of-line member definitions for template instances (primary and partial specializations)
    {
      u32 nOut = ct->outMembers.n;
      for (u32 omi = 0; omi < nOut; omi++)
        cxxReplayOutOfLineMember(ct->outMembers[omi], d);
    }

    if (trackedSfinae && sfinaeInsts.n && sfinaeInsts.back().first == ct && sfinaeInsts.back().second == d)
      sfinaeInsts.pop();
    d->instantiating = false;
    return d;
  }
  CxxFunc* cxxMakeTmplFunc(Declor& d, const Spec& sp, CxxScope* sc, CStruct* owner, u8 member, u8 access, Sym tmplKey) {
    Type* ft = d.ty->elem;
    CxxFunc* cf = A.make<CxxFunc>();
    cf->name = d.name;
    cf->scope = sc ? sc : curNs;
    cf->owner = owner;
    cf->member = member;
    cf->access = access;
    cf->isVirtual = sp.isVirtual;
    cf->isPure = d.isPure;
    cf->isConstMethod = d.isConstMethod;
    cf->refQual = d.refQual;
    cf->isConstexpr = sp.isConstexpr;
    cf->isExplicit = sp.isExplicit;
    cf->isExternC = false;
    cf->isVariadic = variadic(ft);
    cf->retRef = d.isRef;
    cf->retRvalRef = d.isRvalRef;
    cf->retConst = d.cnst;
    cf->retTy = d.isRef ? ft->elem->elem : ft->elem;
    cf->retPtrConst = d.ptrConst || (sp.ptrConst && sp.ty && cf->retTy->plain() == sp.ty->plain());
    if (d.retRank)
      cf->retRank = d.retRank;
    else if (sp.ty && (cf->retTy->plain() == sp.ty->plain() ||
                       (cf->retTy->plain()->kind == Type::Ptr && cf->retTy->plain()->elem->plain() == sp.ty->plain())))
      cf->retRank = sp.rank;
    cf->retEnumScope = d.retEnumScope ? d.retEnumScope : (sp.ty && cf->retTy->plain() == sp.ty->plain() ? sp.enumScope : nullptr);
    cf->isTmplInst = true;
    cf->tmplArgsMangled = tmplKey;
    cf->loc = d.loc;
    for (Sym ep : d.emptyPacks)
      cf->emptyPacks.push(ep);
    for (const Param_& p : d.params) {
      CxxParam cp;
      cp.name = p.name;
      cp.packName = p.packName;
      cp.ty = p.ty;
      cp.isRef = p.isRef;
      cp.isRvalRef = p.isRvalRef;
      cp.isConst = p.isConst;
      cp.ptrConst = p.ptrConst;
      cp.rank = p.rank;
      cp.defStart = p.defStart;
      cp.defEnd = p.defEnd;
      cp.enumScope = p.enumScope;
      cp.loc = p.loc;
      cf->params.push(cp);
    }
    cf->mangled = mangleFunc(cf);
    bool isStat = sp.store == K_static || isInAnonNs(cf->scope);
    if (owner && member == MK_STATIC)
      isStat = isInAnonNs(owner->scope);
    Vec<Type*> astParams;
    if (owner && member != MK_STATIC)
      astParams.push(types.ptr(owner->ty));
    for (const CxxParam& cp : cf->params)
      astParams.push(cxxByHiddenPtr(cp) ? types.ptr(cp.ty->plain()) : cp.ty->plain());
    if (cf->isVariadic)
      astParams.push(tdots);
    Type* astRet = cf->retRef ? types.ptr(cf->retTy->plain()) : cf->retTy->plain();
    Type* astFt = types.fn(astRet, astParams);
    Extern* x = isStat ? nullptr : ext(cf->mangled);
    Func* f = nullptr;
    if (x && x->fn) {
      f = x->fn;
    } else {
      f = A.make<Func>();
      f->name = cf->mangled;
      f->loc = d.loc;
      f->pub = !isStat;
      f->weak = !isStat;
      f->ty = astFt;
      f->ret = astRet;
      f->inlineHint = sp.inl || sp.alwaysInline;
      if (x)
        x->fn = f;
    }
    fnAttrs(f, sp);
    cf->hooks = (sp.ctor ? 1 : 0) | (sp.dtor ? 2 : 0);
    cf->fn = f;
    return cf;
  }
  bool cxxDeduceFuncTmpl(CxxFuncTmpl* ft, const Vec<CxxTmplArg>& explicitArgs, const Vec<Expr*>& args,
                         Vec<CxxTmplArg>& outDeduced) {
    if (ft->isGenericLambda && !ft->lamExplTParams) {
      if (args.n != ft->params.n)
        return false;
      outDeduced.clear();
      for (u32 k = 0; k < args.n; k++) {
        CxxTmplArg a;
        a.isType = true;
        a.ty = args[k]->ty->plain();
        a.rank = args[k]->cRank;
        a.isRef = isLval(args[k]);
        a.cnst = (bool)args[k]->cConst;
        outDeduced.push(a);
      }
      return true;
    }
    i32 packIdx = -1;
    for (u32 i = 0; i < ft->params.n; i++)
      if (ft->params[i].isPack)
        packIdx = (i32)i;
    if (packIdx < 0 && explicitArgs.n > ft->params.n)
      return false;
    Vec<bool> bound;
    outDeduced.clear();
    bound.resize(ft->params.n);
    outDeduced.resize(ft->params.n);
    for (u32 i = 0; i < explicitArgs.n && i < ft->params.n; i++) {
      if (ft->params[i].isPack) {
        bound[i] = true;
        outDeduced[i].isPack = true;
        outDeduced[i].packElems = A.make<Vec<CxxTmplArg>>();
        for (u32 j = i; j < explicitArgs.n; j++)
          outDeduced[i].packElems->push(explicitArgs[j]);
        break;
      }
      bound[i] = true;
      outDeduced[i] = explicitArgs[i];
    }
    // Split ft's parameter list into top-level comma-separated token ranges
    Vec<Pair<u32, u32>> paramRanges;
    bool isVar = false;
    u32 i = ft->paramStartTok;
    u32 start = i;
    u32 par = 0, ang = 0;
    while (i < ft->paramEndTok) {
      u16 tk = toks[i].k;
      if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
        par++;
      else if ((tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE) && par > 0)
        par--;
      else if (par == 0) {
        if (tk == T_LT)
          ang++;
        else if (tk == T_GT && ang > 0)
          ang--;
        else if (tk == T_SHR && ang > 0)
          ang = ang >= 2 ? ang - 2 : 0;
        else if (tk == T_COMMA && ang == 0) {
          if (i > start)
            paramRanges.push(makePair(start, i));
          start = i + 1;
        }
      }
      i++;
    }
    if (i > start) {
      if (i - start == 1 && toks[start].k == T_ELLIPSIS)
        isVar = true;
      else if (!(i - start == 1 && toks[start].k == T_IDENT && toks[start].s < kw.n && kw[toks[start].s] == K_void))
        paramRanges.push(makePair(start, i));
    }
    // Check if last parameter range is a pack expansion (contains top-level '...')
    bool hasPackParam = false;
    u32 packEllipsisPos = 0;
    if (packIdx >= 0 && paramRanges.n) {
      auto& last = paramRanges.back();
      u32 lp = 0, la = 0;
      for (u32 j = last.first; j < last.second; j++) {
        u16 tk = toks[j].k;
        if (tk == T_LPAREN || tk == T_LBRACK)
          lp++;
        else if ((tk == T_RPAREN || tk == T_RBRACK) && lp)
          lp--;
        else if (!lp && tk == T_LT)
          la++;
        else if (!lp && tk == T_GT && la)
          la--;
        else if (!lp && tk == T_SHR && la)
          la = la >= 2 ? la - 2 : 0;
        else if (!lp && !la && tk == T_ELLIPSIS) {
          hasPackParam = true;
          packEllipsisPos = j;
          break;
        }
      }
    }
    // Count required parameters (those without '=' and not a pack param)
    u32 fixedParamCount = hasPackParam ? paramRanges.n - 1 : paramRanges.n;
    Vec<Pair<u32, u32>> declParamRanges;
    if (ft->declParamStart && ft->declParamStart < ft->declParamEnd) {
      u32 ps = ft->declParamStart, p = 0, a = 0;
      for (u32 j = ft->declParamStart; j < ft->declParamEnd; j++) {
        u16 tk = toks[j].k;
        if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
          p++;
        else if ((tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE) && p > 0)
          p--;
        else if (p == 0) {
          if (tk == T_LT)
            a++;
          else if (tk == T_GT && a > 0)
            a--;
          else if (tk == T_SHR && a > 0)
            a = a >= 2 ? a - 2 : 0;
          else if (tk == T_COMMA && a == 0) {
            declParamRanges.push(makePair(ps, j));
            ps = j + 1;
          }
        }
      }
      if (ps < ft->declParamEnd)
        declParamRanges.push(makePair(ps, ft->declParamEnd));
    }
    auto rangeHasDef = [&](u32 s, u32 e) -> bool {
      u32 p2 = 0, a2 = 0;
      for (u32 j = s; j < e; j++) {
        u16 tk = toks[j].k;
        if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
          p2++;
        else if ((tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE) && p2 > 0)
          p2--;
        else if (p2 == 0) {
          if (tk == T_LT)
            a2++;
          else if (tk == T_GT && a2 > 0)
            a2--;
          else if (tk == T_ASSIGN && a2 == 0)
            return true;
        }
      }
      return false;
    };
    u32 minParams = 0;
    for (u32 k = 0; k < fixedParamCount; k++) {
      bool hasDef = rangeHasDef(paramRanges[k].first, paramRanges[k].second);
      if (!hasDef && k < declParamRanges.n)
        hasDef = rangeHasDef(declParamRanges[k].first, declParamRanges[k].second);
      if (!hasDef)
        minParams = k + 1;
    }
    if (args.n < minParams || (args.n > fixedParamCount && !isVar && !hasPackParam))
      return false;
    Vec<bool> explBound;
    explBound.resize(ft->params.n);
    for (u32 i = 0; i < ft->params.n; i++)
      explBound[i] = bound[i];
    bool allExplicit = true;
    for (u32 k = 0; k < ft->params.n; k++)
      if (!bound[k])
        allExplicit = false;
    u32 nmatch = args.n < fixedParamCount ? args.n : fixedParamCount;
    if (!allExplicit) {
      u32 ownerMark = 0;
      CStruct* ownerCls = ft->owner ? ft->owner : ft->friendClass;
      CStruct* savedCls = curClass;
      if (ownerCls)
        curClass = ownerCls;
      bool hasOwnerB = ownerCls && ownerCls->tmplBindings.n;
      if (hasOwnerB) {
        ownerMark = enter();
        for (const auto& b : ownerCls->tmplBindings)
          cxxBindTmplArg(b.first, b.second, ownerCls->loc);
      }
      bool okMatch = true;
      u32 abAutoIdx = 0;
      for (u32 k = 0; k < nmatch; k++) {
        if (ft->isAbbrevTmpl) {
          bool hasAuto = false;
          for (u32 ti = paramRanges[k].first; ti < paramRanges[k].second; ti++)
            if (toks[ti].k == T_IDENT && toks[ti].s < kw.n && kw[toks[ti].s] == K_auto)
              hasAuto = true;
          if (hasAuto && abAutoIdx < ft->params.n) {
            CxxTmplArg actual;
            actual.isType = true;
            actual.ty = args[k]->ty->plain();
            actual.rank = args[k]->cRank;
            actual.cnst = args[k]->cConst;
            actual.ptrConst = args[k]->cPtrConst;
            actual.isRef = isLval(args[k]);
            bound[abAutoIdx] = true;
            outDeduced[abAutoIdx] = actual;
            abAutoIdx++;
            continue;
          }
        }
        // C++ [temp.deduct.call]: non-dependent / non-deduced parameter types do not participate in deduction
        bool mentionsParam = false;
        for (u32 ti = paramRanges[k].first; ti < paramRanges[k].second && !mentionsParam; ti++) {
          if (toks[ti].k == T_IDENT && ti + 1 < paramRanges[k].second && toks[ti + 1].k == T_LT) {
            std::string_view sv = S(toks[ti].s);
            if (sv == "type_identity_t" || sv == "__type_identity_t") {
              ti = skipAngleBrackets(ti + 1) - 1;
              continue;
            }
          }
          if (toks[ti].k == T_IDENT)
            for (u32 pi = 0; pi < ft->params.n; pi++)
              if (!explBound[pi] && ft->params[pi].name && ft->params[pi].name == toks[ti].s) {
                mentionsParam = true;
                break;
              }
        }
        if (!mentionsParam)
          continue;
        if (args[k]->k == EK::Block && !args[k]->st && args[k]->ty->kind == Type::Void)
          continue;
        CxxTmplArg actual;
        actual.isType = true;
        actual.ty = args[k]->ty->plain();
        actual.rank = args[k]->cRank;
        actual.cnst = args[k]->cConst;
        actual.ptrConst = args[k]->cPtrConst;
        actual.isRef = isLval(args[k]);
        Sym es = getExprEnum(args[k]);
        if (!es && args[k]->k == EK::Int && args[k]->sym)
          es = args[k]->sym;
        if (es) {
          if (Ent* te = cxxLookupTag(es); te && te->enumScope)
            actual.enumScope = te->enumScope;
          else if (CxxScope* esc = cxxLookupScope(es))
            actual.enumScope = esc;
          if (!actual.enumScope) {
            for (CxxScope* sc = ft->scope; sc && !actual.enumScope; sc = sc->parent)
              if (Ent* te = cxxLookupInScope(sc, es, true); te && te->enumScope)
                actual.enumScope = te->enumScope;
              else if (CxxScope* esc = sc->findSubNs(es))
                actual.enumScope = esc;
          }
        }
        if (!cxxMatchPattern(paramRanges[k].first, paramRanges[k].second, actual, ft->params, bound, outDeduced, ft->scope, true)) {
          okMatch = false;
          break;
        }
      }
      if (hasOwnerB)
        leave(ownerMark);
      curClass = savedCls;
      if (!okMatch)
        return false;
    }
    if (hasPackParam && packIdx >= 0 && !bound[packIdx]) {
      bound[packIdx] = true;
      outDeduced[packIdx].isPack = true;
      outDeduced[packIdx].packElems = A.make<Vec<CxxTmplArg>>();
      u32 pStart = paramRanges.back().first;
      for (u32 k = fixedParamCount; k < args.n; k++) {
        CxxTmplArg actual;
        actual.isType = true;
        actual.ty = args[k]->ty->plain();
        actual.rank = args[k]->cRank;
        actual.cnst = args[k]->cConst;
        actual.ptrConst = args[k]->cPtrConst;
        actual.isRef = isLval(args[k]);
        Sym es = getExprEnum(args[k]);
        if (!es && args[k]->k == EK::Int && args[k]->sym)
          es = args[k]->sym;
        if (es) {
          if (Ent* te = cxxLookupTag(es); te && te->enumScope)
            actual.enumScope = te->enumScope;
          else if (CxxScope* esc = cxxLookupScope(es))
            actual.enumScope = esc;
          if (!actual.enumScope) {
            for (CxxScope* sc = ft->scope; sc && !actual.enumScope; sc = sc->parent)
              if (Ent* te = cxxLookupInScope(sc, es, true); te && te->enumScope)
                actual.enumScope = te->enumScope;
              else if (CxxScope* esc = sc->findSubNs(es))
                actual.enumScope = esc;
          }
        }
        Vec<bool> pb;
        Vec<CxxTmplArg> pd;
        pb.resize(ft->params.n);
        pd.resize(ft->params.n);
        if (!cxxMatchPattern(pStart, packEllipsisPos, actual, ft->params, pb, pd, ft->scope, true) || !pb[packIdx])
          return false;
        outDeduced[packIdx].packElems->push(pd[packIdx]);
      }
    }
    // Fill default template arguments for any remaining unbound parameters
    for (u32 k = 0; k < ft->params.n; k++) {
      if (!bound[k]) {
        if (ft->params[k].isPack) {
          bound[k] = true;
          outDeduced[k].isPack = true;
          outDeduced[k].packElems = A.make<Vec<CxxTmplArg>>();
          continue;
        }
        if (!ft->params[k].defStart)
          return false;
        Vec<CxxTmplParam> prevP;
        Vec<CxxTmplArg> prevA;
        for (u32 j = 0; j < k; j++) {
          prevP.push(ft->params[j]);
          prevA.push(outDeduced[j]);
        }
        {
          SavedFnState sv(*this, true, false);
          u32 savedParseDepth = parseDepth;
          u32 savedDepth = depth;
          u32 savedBlockUsedNs = blockUsedNs.n;
          u32 savedUneval = unevalDepth;
          u32 instMark = sfinaeInsts.n;
          u32 smark = enter();
          jmp_buf jb;
          jmp_buf* prevJmp = cSfinaeJmp;
          cSfinaeJmp = &jb;
          volatile bool ok = false;
          if (setjmp(jb) == 0) {
            if (ft->params[k].depTypeStart) {
              // SFINAE-check dependent non-type template parameter type (e.g. __enable_if_t<..., bool> = true)
              TokPos savedP = savePos();
              CxxScope* savedNs = curNs;
              CStruct* savedCls = curClass;
              curClass = ft->owner;
              curNs = ft->scope;
              u32 tmark = enter();
              if (ft->owner && ft->owner->tmplBindings.n)
                for (const auto& b : ft->owner->tmplBindings)
                  cxxBindTmplArg(b.first, b.second, ft->owner->loc);
              for (u32 j = 0; j < prevA.n; j++)
                cxxBindTmplArg(prevP[j].name, prevA[j], prevP[j].loc);
              at = ft->params[k].depTypeStart;
              pendingGt = false;
              inTmplArg = false;
              Spec dsp;
              specifiers(dsp);
              leave(tmark);
              curClass = savedCls;
              curNs = savedNs;
              restorePos(savedP);
            }
            outDeduced[k] = cxxEvalTmplDefault(ft->params[k], prevP, prevA, ft->scope, ft->owner);
            ok = true;
          }
          cSfinaeJmp = prevJmp;
          unevalDepth = savedUneval;
          parseDepth = savedParseDepth;
          if (!ok)
            rollbackSfinaeInsts(instMark);
          else
            sfinaeInsts.resize(instMark);
          leave(smark);
          depth = savedDepth;
          blockUsedNs.resize(savedBlockUsedNs);
          if (!ok)
            return false;
        }
        bound[k] = true;
      }
    }
    return true;
  }
  void cxxDefineTmplFuncBody(CxxFunc* cf) {
    if (!cf || cf->defined || (!cf->bodyTok && !cf->initListTok) || (unevalDepth && !cf->autoRet))
      return;
    SavedFnState sv(*this, true, true);
    CStruct* ownerCls = cf->owner ? cf->owner : cf->friendClass;
    curClass = ownerCls;
    curNs = cf->scope;
    u32 mark = enter();
    if (ownerCls && ownerCls->tmplBindings.n)
      for (const auto& b : ownerCls->tmplBindings)
        cxxBindTmplArg(b.first, b.second, ownerCls->loc);
    for (const auto& b : cf->tmplBindings)
      cxxBindTmplArg(b.first, b.second, cf->loc);
    at = cf->initListTok ? cf->initListTok : cf->bodyTok;
    u32 savedUneval = unevalDepth;
    if (cf->autoRet)
      unevalDepth = 0;
    cxxDefineFunc(cf, cf->initListTok != 0);
    unevalDepth = savedUneval;
    leave(mark);
  }
  CStruct* cxxCtadDeduce(CxxClassTmpl* ct, const Vec<Expr*>& args, const Loc& l) {
    Vec<CxxTmplArg> noExpl;
    for (volatile u32 gi = 0; gi < ct->guides.n; gi++) {
      CxxFuncTmpl* g = ct->guides[gi];
      Vec<CxxTmplArg> deduced;
      if (!cxxDeduceFuncTmpl(g, noExpl, args, deduced))
        continue;
      TokPos saved = savePos();
      CxxScope* savedNs = curNs;
      CStruct* savedCls = curClass;
      u32 savedParseDepth = parseDepth, savedDepth = depth, savedBlockUsedNs = blockUsedNs.n;
      u32 instMark = sfinaeInsts.n;
      u32 mark = enter();
      curNs = g->scope;
      curClass = g->scope && g->scope->isClass ? g->scope->cls : nullptr;
      for (u32 i = 0; i < g->params.n && i < deduced.n; i++)
        if (g->params[i].name)
          cxxBindTmplArg(g->params[i].name, deduced[i], l);
      at = g->declTok;
      u32 savedUneval = unevalDepth;
      pendingGt = false;
      jmp_buf jb;
      jmp_buf* prevJmp = cSfinaeJmp;
      cSfinaeJmp = &jb;
      Type* volatile retTy = nullptr;
      if (setjmp(jb) == 0)
        retTy = typeName_();
      cSfinaeJmp = prevJmp;
      unevalDepth = savedUneval;
      parseDepth = savedParseDepth;
      Type* rt = retTy;
      if (!rt || rt->plain()->kind != Type::Struct)
        rollbackSfinaeInsts(instMark);
      else
        sfinaeInsts.resize(instMark);
      leave(mark);
      depth = savedDepth;
      blockUsedNs.resize(savedBlockUsedNs);
      curNs = savedNs;
      curClass = savedCls;
      restorePos(saved);
      if (rt && rt->plain()->kind == Type::Struct)
        return (CStruct*)rt->plain()->sd;
    }
    // Implicit CTAD fallback when no explicit deduction guide matched (e.g. std::lock_guard g { mtx })
    if (args.n && ct->params.n) {
      u32 reqParams = 0;
      bool allTypes = true;
      for (const CxxTmplParam& tp : ct->params) {
        if (!tp.isType)
          allTypes = false;
        if (!tp.defStart && !tp.isPack)
          reqParams++;
      }
      if (allTypes && args.n >= reqParams && (args.n <= ct->params.n || ct->params.back().isPack)) {
        Vec<CxxTmplArg> ta;
        for (u32 i = 0; i < args.n; i++) {
          CxxTmplArg a;
          a.isType = true;
          a.ty = args[i]->ty->plain();
          a.rank = args[i]->cRank;
          a.ptrConst = args[i]->cPtrConst;
          ta.push(a);
        }
        return instantiateClassTmpl(ct, ta, l, false);
      }
      if (allTypes && reqParams == 1 && args.n > ct->params.n) {
        Vec<CxxTmplArg> ta;
        CxxTmplArg a;
        a.isType = true;
        a.ty = args[0]->ty->plain();
        a.rank = args[0]->cRank;
        a.ptrConst = args[0]->cPtrConst;
        ta.push(a);
        return instantiateClassTmpl(ct, ta, l, false);
      }
    }
    return nullptr;
  }
  CxxFunc* instantiateFuncTmpl(CxxFuncTmpl* ft, const Vec<CxxTmplArg>& args, const Loc& l, bool sfinaeSig = false,
                               bool deferBody = false) {
    bool uneval = unevalDepth != 0;
    Sym key = mangleTmplArgs(args);
    for (const auto& inst : ft->instances)
      if (inst.first == key) {
        if (!deferBody && !uneval && !inst.second->defined && (inst.second->bodyTok || inst.second->initListTok))
          cxxDefineTmplFuncBody(inst.second);
        if (deferBody || uneval || inst.second->defined)
          return inst.second;
      }

    SavedFnState sv(*this, true, true);
    CStruct* ownerCls = ft->owner ? ft->owner : ft->friendClass;
    curClass = ownerCls;
    curNs = ft->scope;

    u32 mark = enter();
    // If member or friend template of a class template instance, bind enclosing class's template args first
    if (ownerCls && ownerCls->tmplBindings.n)
      for (const auto& b : ownerCls->tmplBindings)
        cxxBindTmplArg(b.first, b.second, ownerCls->loc);
    for (u32 i = 0; i < ft->params.n && i < args.n; i++)
      cxxBindTmplArg(ft->params[i].name, args[i], ft->params[i].loc);

    if (!cxxCheckParamConcepts(ft->params, args, ft->scope, ft->loc, ownerCls)) {
      leave(mark);
      return nullptr;
    }
    if (ft->reqTok && !cxxEvalRequiresClause(ft->reqTok, ft->scope, nullptr, nullptr, ft->loc)) {
      leave(mark);
      return nullptr;
    }

    const Vec<CxxTmplArg>* savedAbArgs = abbrevAutoArgs;
    u32 savedAbIdx = abbrevAutoIdx;
    if (ft->isAbbrevTmpl) {
      abbrevAutoArgs = &args;
      abbrevAutoIdx = 0;
    }
    struct AbbrevGuard {
      CParser& p;
      const Vec<CxxTmplArg>* sa;
      u32 si;
      ~AbbrevGuard() {
        p.abbrevAutoArgs = sa;
        p.abbrevAutoIdx = si;
      }
    } abGuard{*this, savedAbArgs, savedAbIdx};
    at = ft->declTok;
    CxxFunc* cf = nullptr;
    if (ft->isGenericLambda) {
      at = ft->paramStartTok;
      Declor d;
      d.name = ft->name;
      d.loc = ft->loc;
      d.isConstMethod = !ft->lamMutable;
      d.isRef = ft->lamRetRef;
      d.cnst = ft->lamRetConst;
      Vec<Type*> ts;
      u32 pi = ft->lamExplTParams;
      if (at < ft->paramEndTok) {
        for (;;) {
          Spec psp;
          specifiers(psp);
          Type* pty = psp.isAuto && pi < args.n ? args[pi].ty : psp.ty;
          Declor pd;
          paramDeclarator(pty, psp.cnst, pd, psp.isRef, psp.isRvalRef);
          if (psp.isAuto && pi < args.n) {
            if (args[pi].isRef && pd.isRvalRef) {
              pd.isRvalRef = false;
              pd.isRef = true;
            }
            if (args[pi].cnst && pd.isRef)
              pd.cnst = true;
            if (args[pi].ptrConst)
              pd.ptrConst = true;
          }
          Type* pt = pd.ty;
          if (!pd.isRef)
            pt = pt->kind == Type::Array ? types.ptr(pt->elem) : isFnType(pt) ? pt->elem
                                                                              : pt;
          u8 prk = psp.isAuto && pi < args.n ? args[pi].rank : 0;
          d.params.push(Param_{pd.name, pt, pd.loc, 0, pd.isRef, pd.isRvalRef, pd.cnst, pd.ptrConst, prk, 0, 0});
          ts.push(pd.isRef ? types.ptr(pt->plain()) : pt->plain());
          if (psp.isAuto)
            pi++;
          if (!accept(T_COMMA))
            break;
        }
      }
      Type* retTy = ft->lamRetTy ? ft->lamRetTy : types.tvoid;
      Type* retAst = ft->lamRetRef ? types.ptr(retTy->plain()) : retTy->plain();
      d.ty = fnTypeOf(types.fn(retAst, ts));
      Spec sp;
      sp.inl = true;
      cf = cxxMakeTmplFunc(d, sp, ft->scope, ft->owner, MK_METHOD, ft->access, key);
      if (!ft->lamRetTy)
        cf->autoRet = true;
      ft->instances.push(makePair(key, cf));
      at = ft->declTok;
      cxxDefineFunc(cf, false);
    } else if (ft->isConvOp) {
      Spec sp;
      while (this->key() == K_explicit || this->key() == K_inline || this->key() == K_constexpr ||
             this->key() == K_consteval || this->key() == K_virtual) {
        sp.isExplicit |= this->key() == K_explicit;
        sp.inl |= this->key() == K_inline || this->key() == K_constexpr || this->key() == K_consteval;
        sp.isVirtual |= this->key() == K_virtual;
        at++;
      }
      Loc cl = loc();
      acceptKey(K_operator);
      bool rRef = false, rCnst = false, rRval = false;
      Type* convTy = typeName_(nullptr, &rRef, &rCnst, &rRval);
      Declor d;
      d.name = strtab.internf("operator %s", typeName(convTy->plain()));
      d.loc = cl;
      d.isOp = true;
      d.isRef = rRef;
      d.isRvalRef = rRval;
      d.cnst = rCnst;
      d.ty = suffix(convTy, &d.params, rCnst, false, rRef, &d, rRval);
      cf = cxxMakeTmplFunc(d, sp, ft->scope, ft->owner, MK_METHOD, ft->access, key);
      cf->isConvOp = true;
      ft->instances.push(makePair(key, cf));
      if (k() == T_LBRACE)
        cxxDefineFunc(cf, false);
    } else if (ft->owner && ft->name == ft->owner->name) {
      // Templated constructor
      Spec sp;
      Declor d;
      auto parseCtorSig = [&]() {
        attributes();
        while (this->key() == K_explicit || this->key() == K_inline || this->key() == K_constexpr ||
               this->key() == K_consteval) {
          if (this->key() == K_explicit) {
            sp.isExplicit = true;
            at++;
            if (k() == T_LPAREN) {
              at++;
              i64 ev = 1;
              Expr* ee = expr();
              evalInt(ee, ev);
              sp.isExplicit = ev != 0;
              expect(T_RPAREN);
            }
            attributes();
            continue;
          }
          sp.inl |= this->key() == K_inline || this->key() == K_constexpr || this->key() == K_consteval;
          at++;
          attributes();
        }
        CxxScope* qsc = nullptr;
        u32 qoff = 0;
        if (peekScopePrefix(0, qsc, qoff))
          at += qoff;
        Loc cl = loc();
        at++;  // consume class name
        d.name = ft->name;
        d.loc = cl;
        d.ty = suffix(types.tvoid, &d.params, false, false, false, &d);
      };
      if (sfinaeSig) {
        u32 savedParseDepth = parseDepth;
        u32 savedDepth = depth;
        u32 savedBlockUsedNs = blockUsedNs.n;
        u32 savedUneval = unevalDepth;
        u32 instMark = sfinaeInsts.n;
        u32 smark = enter();
        jmp_buf jb;
        jmp_buf* prevJmp = cSfinaeJmp;
        cSfinaeJmp = &jb;
        volatile bool ok = false;
        if (setjmp(jb) == 0) {
          parseCtorSig();
          ok = true;
        }
        cSfinaeJmp = prevJmp;
        unevalDepth = savedUneval;
        parseDepth = savedParseDepth;
        if (!ok) {
          rollbackSfinaeInsts(instMark);
          leave(smark);
          depth = savedDepth;
          blockUsedNs.resize(savedBlockUsedNs);
          leave(mark);
          return nullptr;
        }
        sfinaeInsts.resize(instMark);
        leave(smark);
      } else {
        parseCtorSig();
      }
      cf = cxxMakeTmplFunc(d, sp, ft->scope, ft->owner, MK_CTOR, ft->access, key);
      for (u32 i = 0; i < ft->params.n; i++) {
        if (ft->params[i].isPack) {
          if (i < args.n && args[i].isPack) {
            cf->tmplBindings.push(makePair(ft->params[i].name, args[i]));
            continue;
          }
          CxxTmplArg pk;
          pk.isType = ft->params[i].isType;
          pk.isPack = true;
          pk.packElems = A.make<Vec<CxxTmplArg>>();
          for (u32 j = i; j < args.n; j++)
            pk.packElems->push(args[j]);
          cf->tmplBindings.push(makePair(ft->params[i].name, pk));
          break;
        }
        if (i < args.n)
          cf->tmplBindings.push(makePair(ft->params[i].name, args[i]));
      }
      u32 specSc = 0;
      for (u32 ti = ft->paramStartTok; ti < ft->paramEndTok; ti++)
        if (toks[ti].k == T_LT || toks[ti].k == T_STAR || toks[ti].k == T_LBRACK)
          specSc++;
      u32 conSc = 0, nonPack = 0;
      for (const CxxTmplParam& tp : ft->params) {
        if (tp.conceptTmpl)
          conSc++;
        if (!tp.isPack)
          nonPack++;
      }
      cf->tmplSpecScore = conSc * 256 + specSc * 16 +
                          (ft->params.n && ft->params.back().isPack ? nonPack
                                                                    : (16 + (ft->params.n < 16 ? (16 - ft->params.n) : 0)));
      ft->instances.push(makePair(key, cf));
      if (this->key() == K_requires)
        cxxSkipRequiresClause();
      if (k() == T_ASSIGN && this->key(1) == K_delete) {
        cf->isDeleted = true;
      } else if (k() == T_COLON || k() == T_LBRACE) {
        if (k() == T_COLON)
          cf->initListTok = at;
        else
          cf->bodyTok = at;
        if (!deferBody && !uneval)
          cxxDefineFunc(cf, k() == T_COLON);
      }
    } else {
      Spec sp;
      Declor d;
      if (sfinaeSig) {
        u32 savedParseDepth = parseDepth;
        u32 savedDepth = depth;
        u32 savedBlockUsedNs = blockUsedNs.n;
        u32 savedUneval = unevalDepth;
        u32 instMark = sfinaeInsts.n;
        u32 smark = enter();
        jmp_buf jb;
        jmp_buf* prevJmp = cSfinaeJmp;
        cSfinaeJmp = &jb;
        volatile bool ok = false;
        if (setjmp(jb) == 0) {
          specifiers(sp);
          declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
          if (!isFnType(d.ty))
            cError(l, "expected function template definition for '%s'", S(ft->name));
          ok = true;
        }
        cSfinaeJmp = prevJmp;
        unevalDepth = savedUneval;
        parseDepth = savedParseDepth;
        if (!ok) {
          rollbackSfinaeInsts(instMark);
          leave(smark);
          depth = savedDepth;
          blockUsedNs.resize(savedBlockUsedNs);
          leave(mark);
          return nullptr;
        }
        sfinaeInsts.resize(instMark);
        leave(smark);
      } else {
        specifiers(sp);
        declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
        if (!isFnType(d.ty))
          cError(l, "expected function template definition for '%s'", S(ft->name));
      }
      u8 mk = ft->owner ? ((sp.store == K_static || ft->isStatic) ? MK_STATIC : MK_METHOD) : MK_NONE;
      cf = cxxMakeTmplFunc(d, sp, ft->scope, ft->owner, mk, ft->access, key);
      cf->friendClass = ft->friendClass;
      if (ft->declParamStart && ft->declParamStart < ft->declParamEnd) {
        u32 pi = 0, p2 = 0, a2 = 0;
        for (u32 j = ft->declParamStart; j < ft->declParamEnd && pi < cf->params.n; j++) {
          u16 tk = toks[j].k;
          if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
            p2++;
          else if ((tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE) && p2 > 0)
            p2--;
          else if (p2 == 0) {
            if (tk == T_LT)
              a2++;
            else if (tk == T_GT && a2 > 0)
              a2--;
            else if (tk == T_SHR && a2 > 0)
              a2 = a2 >= 2 ? a2 - 2 : 0;
            else if (tk == T_ASSIGN && a2 == 0 && !cf->params[pi].defStart)
              cf->params[pi].defStart = j + 1;
            else if (tk == T_COMMA && a2 == 0)
              pi++;
          }
        }
      }
      for (u32 i = 0; i < ft->params.n; i++) {
        if (ft->params[i].isPack) {
          if (i < args.n && args[i].isPack) {
            cf->tmplBindings.push(makePair(ft->params[i].name, args[i]));
            continue;
          }
          CxxTmplArg pk;
          pk.isType = ft->params[i].isType;
          pk.isPack = true;
          pk.packElems = A.make<Vec<CxxTmplArg>>();
          for (u32 j = i; j < args.n; j++)
            pk.packElems->push(args[j]);
          cf->tmplBindings.push(makePair(ft->params[i].name, pk));
          break;
        }
        if (i < args.n)
          cf->tmplBindings.push(makePair(ft->params[i].name, args[i]));
      }
      u32 specSc = 0;
      for (u32 ti = ft->paramStartTok; ti < ft->paramEndTok; ti++)
        if (toks[ti].k == T_LT || toks[ti].k == T_STAR || toks[ti].k == T_LBRACK)
          specSc++;
      u32 conSc = 0, nonPack = 0;
      for (const CxxTmplParam& tp : ft->params) {
        if (tp.conceptTmpl)
          conSc++;
        if (!tp.isPack)
          nonPack++;
      }
      cf->tmplSpecScore = conSc * 256 + specSc * 16 +
                          (ft->params.n && ft->params.back().isPack ? nonPack
                                                                    : (16 + (ft->params.n < 16 ? (16 - ft->params.n) : 0)));
      if (sp.isAuto && !d.hasTrailingRet && cf->retTy->plain() == types.tvoid)
        cf->autoRet = true;
      // Cache before compiling body so recursive template calls resolve to cf
      ft->instances.push(makePair(key, cf));
      if (k() == T_ASSIGN && this->key(1) == K_delete) {
        cf->isDeleted = true;
      } else if (k() == T_LBRACE) {
        cf->bodyTok = at;
        if (!deferBody && (!uneval || cf->autoRet))
          cxxDefineFunc(cf, false);
      }
    }

    leave(mark);
    return cf;
  }
  CxxFunc* cxxResolveCall(const Vec<CxxFunc*>& nonTmpls, const Vec<CxxFuncTmpl*>& ftmpls,
                          const Vec<CxxTmplArg>& explicitArgs, bool hasExplicitArgs,
                          const Vec<Expr*>& args, const Vec<bool>& lv, const Vec<bool>& cs,
                          const Loc& l, const char* name, bool allowFail = false, bool objConst = false,
                          bool objVol = false, bool objRval = false) {
    Vec<CxxFunc*> allCands;
    if (!hasExplicitArgs)
      for (CxxFunc* cf : nonTmpls)
        allCands.push(cf);
    bool sfinae = allowFail || (ftmpls.n + nonTmpls.n > 1) || cSfinaeJmp != nullptr;
    Vec<CxxFuncTmpl*> ftCopy;
    for (CxxFuncTmpl* ft : ftmpls)
      ftCopy.push(ft);
    for (CxxFuncTmpl* ft : ftCopy) {
      Vec<CxxTmplArg> deduced;
      if (cxxDeduceFuncTmpl(ft, explicitArgs, args, deduced)) {
        if (CxxFunc* inst = instantiateFuncTmpl(ft, deduced, l, sfinae, true))
          allCands.push(inst);
      }
    }
    CxxFunc* best = cxxResolveOverload(allCands, args, lv, cs, l, name, allowFail, objConst, objVol, objRval);
    if (best && best->isTmplInst && !best->defined && (best->bodyTok || best->initListTok))
      cxxDefineTmplFuncBody(best);
    return best;
  }
  void cxxSkipDeclOrBody() {
    while (at < toks.n && k() != T_SEMI && k() != T_LBRACE)
      if (key() == K_requires) {
        cxxSkipRequiresClause();
      } else if (k() == T_LPAREN) {
        skipParens();
      } else if (k() == T_COLON && k(1) != C_DCOLON) {
        // Skip constructor member initializer list (which may contain braced initializers)
        at++;
        while (at < toks.n && k() != T_SEMI) {
          if (k() == T_LPAREN) {
            skipParens();
            if (!accept(T_COMMA))
              break;
          } else if (k() == T_LBRACE) {
            skipBraces();
            if (!accept(T_COMMA))
              break;
          } else if (k() == T_LT) {
            at = skipAngleBrackets(at);
          } else {
            at++;
          }
        }
      } else {
        at++;
      }
    if (k() == T_LBRACE)
      skipBraces();
    else
      accept(T_SEMI);
  }
  Expr* cxxRequiresExpr(const Loc& l) {
    at++;  // consume 'requires'
    u32 bodyMark = enter();
    volatile bool ok = true;
    u32 savedParseDepth = parseDepth;
    u32 savedDepth = depth;
    u32 savedBlockUsedNs = blockUsedNs.n;
    u32 instMark = sfinaeInsts.n;
    unevalDepth++;
    if (accept(T_LPAREN)) {
      if (k() != T_RPAREN) {
        for (;;) {
          // Check for parameter pack: [const] Pack [*|&|&&] ... [name]
          u32 pkOff = 0;
          bool pkConst = false;
          while (key(pkOff) == K_const || key(pkOff) == K_volatile) {
            if (key(pkOff) == K_const)
              pkConst = true;
            pkOff++;
          }
          if (k(pkOff) == T_IDENT && !key(pkOff)) {
            Ent* pe = cxxLookupName(peek(pkOff).s);
            if (pe && pe->k == Ent::Pack && pe->packElems) {
              u32 after = pkOff + 1;
              bool pkPtr = false, pkRef = false, pkRval = false;
              while (k(after) == T_STAR || k(after) == T_AMP || k(after) == T_ANDAND ||
                     key(after) == K_const || key(after) == K_volatile) {
                if (k(after) == T_STAR)
                  pkPtr = true;
                else if (k(after) == T_AMP)
                  pkRef = true;
                else if (k(after) == T_ANDAND) {
                  pkRef = true;
                  pkRval = true;
                } else if (key(after) == K_const)
                  pkConst = true;
                after++;
              }
              if (k(after) == T_ELLIPSIS) {
                at += after + 1;
                Sym pName = (k() == T_IDENT && !key()) ? toks[at++].s : 0;
                Vec<Ent*>* vp = A.make<Vec<Ent*>>();
                for (u32 pi = 0; pi < pe->packElems->n; pi++) {
                  const CxxTmplArg& ea = (*pe->packElems)[pi];
                  if (!ea.isType)
                    continue;
                  Type* et = pkPtr ? types.ptr(ea.ty->plain()) : ea.ty->plain();
                  bool eRef = pkRef || ea.isRef;
                  bool eRval = pkRval && !ea.isRef ? true : (pkRef ? false : ea.isRvalRef);
                  bool eCnst = pkConst || ea.cnst;
                  Sym elemName = pName ? strtab.internf("%s_%u", S(pName), pi) : strtab.internf("__rpk_%u", pi);
                  Var* v = newVar(elemName, eRef ? types.ptr(et) : et, l);
                  Ent* ee = bind(elemName, Ent::Var_, et, l);
                  ee->var = v;
                  ee->isRef = eRef;
                  ee->isRvalRef = eRval;
                  ee->cnst = eCnst;
                  ee->ptrConst = ea.ptrConst;
                  ee->rank = ea.rank;
                  ee->enumScope = ea.enumScope;
                  vp->push(ee);
                }
                if (pName) {
                  Ent* vpe = bind(pName, Ent::ValPack, types.tvoid, l);
                  vpe->valPack = vp;
                }
                if (!accept(T_COMMA))
                  break;
                continue;
              }
            }
          }
          Spec psp;
          specifiers(psp);
          Declor pd;
          paramDeclarator(psp.ty, psp.cnst, pd, psp.isRef, psp.isRvalRef);
          if (pd.name) {
            Type* pt = pd.ty->plain();
            Var* v = newVar(pd.name, pd.isRef ? types.ptr(pt) : pt, pd.loc);
            Ent* e = bind(pd.name, Ent::Var_, pt, pd.loc);
            e->var = v;
            e->isRef = pd.isRef;
            e->isRvalRef = pd.isRvalRef;
            e->cnst = pd.cnst;
            e->ptrConst = pd.ptrConst || (psp.ptrConst && pd.ty == psp.ty);
            e->rank = (pd.ty == psp.ty || ((pd.ty->kind == Type::Ptr || pd.ty->kind == Type::Array) && psp.ty &&
                                           pd.ty->elem->plain() == psp.ty->plain()))
                          ? psp.rank
                          : 0;
          }
          if (!accept(T_COMMA))
            break;
        }
      }
      expect(T_RPAREN);
    }
    expect(T_LBRACE);
    u32 endBrace = at;
    {
      u32 d = 1;
      while (endBrace < toks.n && d > 0) {
        d += toks[endBrace].k == T_LBRACE;
        d -= toks[endBrace].k == T_RBRACE;
        endBrace++;
      }
    }
    u32 savedUneval = unevalDepth;
    jmp_buf jb;
    jmp_buf* prevJmp = cSfinaeJmp;
    cSfinaeJmp = &jb;
    if (setjmp(jb) == 0) {
      while (at < toks.n && k() != T_RBRACE) {
        if (acceptKey(K_typename)) {
          typeName_();
          expect(T_SEMI);
        } else if (acceptKey(K_requires)) {
          i64 cv = constInt("nested requirement");
          expect(T_SEMI);
          if (!cv)
            cError(l, "nested requirement not satisfied");
        } else if (accept(T_LBRACE)) {
          Expr* e = expr();
          expect(T_RBRACE);
          acceptKey(K_noexcept);
          if (accept(C_ARROW)) {
            CxxScope* qsc = nullptr;
            u32 nextOff = 0;
            if (peekScopePrefix(0, qsc, nextOff))
              at += nextOff;
            if (k() == T_IDENT && !key()) {
              Sym cnm = toks[at++].s;
              Ent* ce = qsc ? cxxLookupInScope(qsc, cnm, false) : cxxLookupName(cnm);
              Vec<CxxTmplArg> cargs;
              CxxTmplArg ea;
              ea.isType = true;
              ea.ty = e->ty->plain();
              ea.cnst = e->cConst;
              ea.ptrConst = e->cPtrConst;
              ea.rank = e->cRank;
              ea.isRef = isLval(e) || (e->cXval && e->k == EK::Deref);
              ea.isRvalRef = e->cXval && e->k == EK::Deref;
              cargs.push(ea);
              if (k() == T_LT) {
                Vec<CxxTmplArg> extra;
                parseTemplateArgs(extra, (ce && ce->k == Ent::VarTmpl) ? &ce->vtmpl->params : nullptr);
                for (const CxxTmplArg& x : extra)
                  cargs.push(x);
              }
              if (ce && ce->k == Ent::VarTmpl && ce->vtmpl && ce->vtmpl->typeTok == 0) {
                Ent* cr = instantiateVarTmpl(ce->vtmpl, cargs, l);
                if (!cr || cr->k != Ent::Enum || !cr->val)
                  cError(l, "compound requirement constraint not satisfied");
              }
            }
            while (at < toks.n && k() != T_SEMI) {
              if (k() == T_LT) {
                at = skipAngleBrackets(at);
                continue;
              }
              at++;
            }
          }
          expect(T_SEMI);
        } else {
          expr();
          expect(T_SEMI);
        }
      }
    } else {
      ok = false;
    }
    cSfinaeJmp = prevJmp;
    unevalDepth = savedUneval - 1;
    parseDepth = savedParseDepth;
    if (!ok) {
      rollbackSfinaeInsts(instMark);
      depth = savedDepth;
      blockUsedNs.resize(savedBlockUsedNs);
    }
    leave(bodyMark);
    at = endBrace;
    return num(ok ? 1 : 0, types.tbool, l);
  }
  void cxxSkipRequiresClause() {
    if (!acceptKey(K_requires))
      return;
    for (;;) {
      if (accept(T_LPAREN)) {
        u32 p = 1;
        while (at < toks.n && p > 0) {
          p += k() == T_LPAREN;
          p -= k() == T_RPAREN;
          at++;
        }
      } else if (key() == K_requires) {
        at++;
        if (k() == T_LPAREN)
          skipParens();
        if (k() == T_LBRACE)
          skipBraces();
      } else {
        accept(T_BANG);
        accept(C_DCOLON);
        while (at < toks.n) {
          if (k() == T_IDENT && (!key() || key() == K_true || key() == K_false)) {
            at++;
            if (k() == T_LT)
              at = skipAngleBrackets(at);
            if (k() == T_LPAREN)
              skipParens();
            if (accept(C_DCOLON))
              continue;
            break;
          }
          break;
        }
      }
      if (!accept(T_ANDAND) && !accept(T_OROR))
        break;
    }
  }
  void cxxParseTemplateDecl(bool inClass, u8 access) {
    Loc l = loc();
    at++;  // consume 'template'
    Vec<CxxTmplParam> params;
    parseTemplateParams(params);
    attributes();
    u32 reqTok = key() == K_requires ? at + 1 : 0;
    cxxSkipRequiresClause();
    CxxScope* sc = inClass ? curClass->scope : curNs;

    // 0. Friend class/function template inside class body
    CStruct* friendCls = nullptr;
    if (inClass && acceptKey(K_friend)) {
      if (key() == K_class || key() == K_struct || key() == K_union) {
        while (at < toks.n && k() != T_SEMI)
          at++;
        accept(T_SEMI);
        return;
      }
      friendCls = curClass;
      sc = curNs;
      inClass = false;
    }

    // 0a. C++20 concept: template <...> concept Name = constraint-expr;
    if (acceptKey(K_concept)) {
      Sym name = ident("concept name");
      expect(T_ASSIGN);
      CxxVarTmpl* vt = A.make<CxxVarTmpl>();
      vt->name = name;
      vt->scope = sc;
      vt->params = std::move(params);
      vt->typeTok = 0;
      vt->initTok = at;
      vt->loc = l;
      u32 nest = 0;
      while (at < toks.n && (nest || k() != T_SEMI)) {
        if (k() == T_LPAREN || k() == T_LBRACK || k() == T_LBRACE)
          nest++;
        else if ((k() == T_RPAREN || k() == T_RBRACK || k() == T_RBRACE) && nest > 0)
          nest--;
        at++;
      }
      expect(T_SEMI);
      Ent* e = A.make<Ent>();
      e->k = Ent::VarTmpl;
      e->vtmpl = vt;
      e->depth = depth;
      e->loc = l;
      sc->setEnt(name, e);
      if (!inClass && sc == globalNs) {
        if (names.n <= name)
          names.resize(name + 1);
        undo.push(Undo{name, false, names[name]});
        names[name] = e;
      }
      return;
    }

    // 0b. C++17 deduction guide: template <...> [explicit[(expr)]] ClassName(...) -> ClassName<...>;
    {
      u32 sv = at;
      if (key() == K_explicit) {
        at++;
        if (k() == T_LPAREN)
          skipParens();
      }
      if (k() == T_IDENT && !key() && k(1) == T_LPAREN) {
        if (Ent* ce = cxxLookupName(peek().s))
          if (CxxClassTmpl* gct = entAsClassTmpl(ce)) {
            u32 pStart = at + 2;
            at++;
            skipParens();
            u32 pEnd = at - 1;
            if (accept(C_ARROW)) {
              CxxFuncTmpl* g = A.make<CxxFuncTmpl>();
              g->name = gct->name;
              g->scope = sc;
              g->params = std::move(params);
              g->reqTok = reqTok;
              g->paramStartTok = pStart;
              g->paramEndTok = pEnd;
              g->declTok = at;  // target type after '->'
              g->loc = l;
              gct->guides.push(g);
              while (at < toks.n && k() != T_SEMI)
                at++;
              accept(T_SEMI);
              return;
            }
          }
      }
      at = sv;
    }
    // 0. Alias template: template <...> using Name = Type;
    if (key() == K_using) {
      at++;
      Sym name = ident("alias template name");
      attributes();
      expect(T_ASSIGN);
      CxxAliasTmpl* atm = A.make<CxxAliasTmpl>();
      atm->name = name;
      atm->scope = sc;
      atm->params = std::move(params);
      atm->rhsTok = at;
      atm->reqTok = reqTok;
      atm->loc = l;
      u32 par = 0, ang = 0;
      while (at < toks.n && (par || ang || k() != T_SEMI)) {
        u16 tk = k();
        if (tk == T_LPAREN || tk == T_LBRACK)
          par++;
        else if ((tk == T_RPAREN || tk == T_RBRACK) && par > 0)
          par--;
        else if (par == 0) {
          if (tk == T_LT)
            ang++;
          else if (tk == T_GT && ang > 0)
            ang--;
          else if (tk == T_SHR && ang > 0)
            ang = ang >= 2 ? ang - 2 : 0;
        }
        at++;
      }
      expect(T_SEMI);
      Ent* e = A.make<Ent>();
      e->k = Ent::AliasTmpl;
      e->atmpl = atm;
      e->depth = depth;
      e->loc = l;
      sc->setEnt(name, e);
      if (!inClass && sc == globalNs) {
        if (names.n <= name)
          names.resize(name + 1);
        undo.push(Undo{name, false, names[name]});
        names[name] = e;
      }
      return;
    }

    // 1. Class template (primary, explicit specialization, or partial specialization)
    if (key() == K_class || key() == K_struct || key() == K_union) {
      u32 clsStart = at;
      u8 what = key();
      at++;
      attributes();
      CxxScope* qsc = nullptr;
      u32 qoff = 0;
      if (k(1) != T_LT && peekScopePrefix(0, qsc, qoff)) {
        sc = qsc;
        at += qoff;
      }
      Sym name = ident("template class name");
      if (k() == T_LT) {
        u32 angStart = at;
        u32 afterAng = skipAngleBrackets(at);
        if (afterAng < toks.n && toks[afterAng].k == C_DCOLON) {
          // Out-of-line nested class definition: template <...> class Cls<T>::Nested { ... };
          CxxClassTmpl* ct = cxxLookupClassTmpl(sc, name);
          if (!ct)
            ct = cxxLookupClassTmpl(nullptr, name);
          CxxOutOfLineMember* om = A.make<CxxOutOfLineMember>();
          om->specArgsStart = angStart;
          Vec<Pair<u32, u32>> aargs;
          cxxSplitAngleArgs(angStart, aargs);
          if (aargs.n != params.n) {
            om->isPartialSpec = true;
          } else {
            for (u32 ai = 0; ai < aargs.n; ai++) {
              u32 as = aargs[ai].first, ae = aargs[ai].second;
              if (ae > as && toks[ae - 1].k == T_ELLIPSIS)
                ae--;
              if (ae != as + 1 || toks[as].k != T_IDENT || toks[as].s != params[ai].name) {
                om->isPartialSpec = true;
                break;
              }
            }
          }
          om->params = std::move(params);
          om->scope = sc;
          om->startTok = clsStart;
          om->loc = l;
          at = clsStart;
          cxxSkipDeclOrBody();
          om->endTok = at;
          if (ct) {
            ct->outMembers.push(om);
            for (u32 ii = 0; ii < ct->instances.n; ii++)
              if (ct->instances[ii].second->state == 2)
                cxxReplayOutOfLineMember(om, ct->instances[ii].second);
          }
          return;
        }
        // Explicit or partial specialization: template <...> class Name<...> { ... };
        CxxClassTmpl* ct = cxxLookupClassTmpl(sc, name);
        if (!ct)
          cError(l, "no class template '%s' to specialize", S(name));
        CxxClassSpec* sp = A.make<CxxClassSpec>();
        sp->params = std::move(params);
        sp->specArgsStart = at;
        at = skipAngleBrackets(at);
        sp->specArgsEnd = at;
        sp->reqTok = reqTok;
        sp->what = what;
        sp->isClass = what == K_class;
        sp->loc = l;
        if (isCtxKey("final")) {
          sp->isFinal = true;
          at++;
        }
        if (accept(T_SEMI))
          return;
        sp->bodyTok = at;
        while (at < toks.n && k() != T_LBRACE && k() != T_SEMI) {
          if (key() == K_requires) {
            at++;
            if (k() == T_LPAREN)
              skipParens();
            if (k() == T_LBRACE)
              skipBraces();
            continue;
          }
          if (k() == T_LPAREN) {
            skipParens();
            continue;
          }
          at++;
        }
        if (k() == T_LBRACE)
          skipBraces();
        sp->endTok = at;
        accept(T_SEMI);
        ct->specs.push(sp);
        return;
      }
      // Primary class template
      bool isFinal = false;
      if (isCtxKey("final")) {
        isFinal = true;
        at++;
      }
      CxxClassTmpl* ct = cxxLookupClassTmpl(sc, name);
      if (!ct) {
        ct = A.make<CxxClassTmpl>();
        ct->name = name;
        ct->scope = sc;
        ct->loc = l;
        Ent* e = A.make<Ent>();
        e->k = Ent::ClassTmpl;
        e->ctmpl = ct;
        e->depth = depth;
        e->loc = l;
        sc->setEnt(name, e);
        if (!inClass && sc == globalNs) {
          if (names.n <= name)
            names.resize(name + 1);
          undo.push(Undo{name, false, names[name]});
          names[name] = e;
        }
      }
      if (accept(T_SEMI)) {
        if (!ct->hasBody) {
          if (ct->params.n == params.n)
            for (u32 i = 0; i < params.n; i++)
              if (!params[i].defStart && ct->params[i].defStart) {
                params[i].defStart = ct->params[i].defStart;
                params[i].defEnd = ct->params[i].defEnd;
              }
          ct->params = std::move(params);
          ct->what = what;
          ct->isClass = what == K_class;
          ct->isFinal = isFinal;
        }
        return;
      }
      if (ct->params.n == params.n)
        for (u32 i = 0; i < params.n; i++)
          if (!params[i].defStart && ct->params[i].defStart) {
            params[i].defStart = ct->params[i].defStart;
            params[i].defEnd = ct->params[i].defEnd;
          }
      ct->params = std::move(params);
      ct->what = what;
      ct->isClass = what == K_class;
      ct->isFinal = isFinal;
      ct->defTok = at;
      u32 par = 0;
      while (at < toks.n && (par || (k() != T_LBRACE && k() != T_SEMI))) {
        if (k() == T_LPAREN)
          par++;
        else if (k() == T_RPAREN && par)
          par--;
        at++;
      }
      if (k() == T_LBRACE)
        skipBraces();
      ct->endTok = at;
      ct->hasBody = true;
      accept(T_SEMI);
      return;
    }

    // 2. Out-of-line member definition of a class template:
    //    template <typename T> [template <...>] [ret] [ns::]Cls<T>::member(...) { ... }
    if (!inClass && params.n > 0 && key() == K_template) {
      u32 innerTmplStart = at;
      at++;
      Vec<CxxTmplParam> innerParams;
      parseTemplateParams(innerParams);
      u32 scan = at;
      CxxClassTmpl* outCt = nullptr;
      u32 outAngStart = 0;
      while (scan < toks.n && toks[scan].k != T_LBRACE && toks[scan].k != T_SEMI && toks[scan].k != T_LPAREN) {
        if (toks[scan].k == T_IDENT && scan + 1 < toks.n && toks[scan + 1].k == T_LT) {
          CxxClassTmpl* cand = cxxLookupClassTmpl(nullptr, toks[scan].s);
          if (cand) {
            u32 afterAng = skipAngleBrackets(scan + 1);
            if (afterAng < toks.n && toks[afterAng].k == C_DCOLON) {
              outCt = cand;
              outAngStart = scan + 1;
              scan = afterAng + 1;
              continue;
            }
          }
        }
        scan++;
      }
      cxxSkipDeclOrBody();
      if (outCt) {
        CxxOutOfLineMember* om = A.make<CxxOutOfLineMember>();
        om->specArgsStart = outAngStart;
        if (outAngStart) {
          Vec<Pair<u32, u32>> aargs;
          cxxSplitAngleArgs(outAngStart, aargs);
          if (aargs.n != params.n) {
            om->isPartialSpec = true;
          } else {
            for (u32 ai = 0; ai < aargs.n; ai++) {
              u32 as = aargs[ai].first, ae = aargs[ai].second;
              if (ae > as && toks[ae - 1].k == T_ELLIPSIS)
                ae--;
              if (ae != as + 1 || toks[as].k != T_IDENT || toks[as].s != params[ai].name) {
                om->isPartialSpec = true;
                break;
              }
            }
          }
        }
        om->params = std::move(params);
        om->scope = sc;
        om->startTok = innerTmplStart;
        om->endTok = at;
        om->loc = l;
        outCt->outMembers.push(om);
        for (u32 ii = 0; ii < outCt->instances.n; ii++)
          if (outCt->instances[ii].second->state == 2)
            cxxReplayOutOfLineMember(om, outCt->instances[ii].second);
      }
      return;
    }
    if (!inClass && !inOutOfLineReplay && params.n > 0) {
      u32 scan = at;
      CxxClassTmpl* outCt = nullptr;
      u32 lastTmplEnd = 0;
      u32 lastAngStart = 0;
      u32 par = 0;
      while (scan < toks.n && toks[scan].k != T_LBRACE) {
        u16 tk = toks[scan].k;
        if ((tk == T_LPAREN || tk == T_ASSIGN || tk == T_SEMI) && par == 0) {
          // Check if the member name before '(' or '=' was preceded by ClsTmpl<...>::
          if (outCt && lastTmplEnd) {
            u32 j = lastTmplEnd;
            if (j < scan && toks[j].k == C_DCOLON) {
              j++;
              while (j + 1 < scan && toks[j].k == T_IDENT && toks[j + 1].k == C_DCOLON)
                j += 2;
              // Remaining tokens [j, scan) must be member name / ~Cls / operator...
              bool isMem = false;
              if (j < scan) {
                if (toks[j].k == T_TILDE && j + 2 == scan)
                  isMem = true;
                else if (toks[j].k == T_IDENT && toks[j].s < kw.n && kw[toks[j].s] == K_operator)
                  isMem = true;
                else if (toks[j].k == T_IDENT && j + 1 == scan)
                  isMem = true;
              }
              if (isMem) {
                CxxOutOfLineMember* om = A.make<CxxOutOfLineMember>();
                om->specArgsStart = lastAngStart;
                if (lastAngStart) {
                  Vec<Pair<u32, u32>> aargs;
                  cxxSplitAngleArgs(lastAngStart, aargs);
                  if (aargs.n != params.n) {
                    om->isPartialSpec = true;
                  } else {
                    for (u32 ai = 0; ai < aargs.n; ai++) {
                      u32 as = aargs[ai].first, ae = aargs[ai].second;
                      if (ae > as && toks[ae - 1].k == T_ELLIPSIS)
                        ae--;
                      if (ae != as + 1 || toks[as].k != T_IDENT || toks[as].s != params[ai].name) {
                        om->isPartialSpec = true;
                        break;
                      }
                    }
                  }
                }
                om->params = std::move(params);
                om->scope = sc;
                om->startTok = at;
                om->loc = l;
                cxxSkipDeclOrBody();
                om->endTok = at;
                outCt->outMembers.push(om);
                for (u32 ii = 0; ii < outCt->instances.n; ii++)
                  if (outCt->instances[ii].second->state == 2)
                    cxxReplayOutOfLineMember(om, outCt->instances[ii].second);
                return;
              }
            }
          }
          break;
        }
        if (tk == T_IDENT && scan + 1 < toks.n && toks[scan + 1].k == T_LT) {
          CxxClassTmpl* cand = cxxLookupClassTmpl(nullptr, toks[scan].s);
          if (cand) {
            u32 afterAng = skipAngleBrackets(scan + 1);
            if (afterAng < toks.n && toks[afterAng].k == C_DCOLON) {
              outCt = cand;
              lastAngStart = scan + 1;
              lastTmplEnd = afterAng;
              scan = afterAng + 1;
              continue;
            }
          }
        }
        scan++;
      }
    }

    // 2b. Variable template: template <...> [static] [constexpr] Type name = expr;
    if (params.n > 0) {
      u32 scan = at;
      u32 eqPos = 0;
      u32 par = 0, ang = 0;
      bool sawParen = false;
      while (scan < toks.n && toks[scan].k != T_LBRACE && toks[scan].k != T_SEMI) {
        u16 tk = toks[scan].k;
        if (tk == T_LPAREN) {
          if (par == 0 && ang == 0)
            sawParen = true;
          par++;
        } else if (tk == T_RPAREN && par > 0) {
          par--;
        } else if (par == 0) {
          if (tk == T_LT && !(scan > at && toks[scan - 1].k == T_IDENT && toks[scan - 1].s < kw.n && kw[toks[scan - 1].s] == K_operator))
            ang++;
          else if (tk == T_GT && ang > 0)
            ang--;
          else if (tk == T_SHR && ang > 0)
            ang = ang >= 2 ? ang - 2 : 0;
          else if (tk == T_ASSIGN && ang == 0) {
            eqPos = scan;
            break;
          }
        }
        scan++;
      }
      if (!sawParen && !eqPos && scan < toks.n && toks[scan].k == T_LBRACE && scan > at &&
          toks[scan - 1].k == T_IDENT) {
        Sym name = toks[scan - 1].s;
        CxxVarTmpl* vt = A.make<CxxVarTmpl>();
        vt->name = name;
        vt->scope = sc;
        vt->params = std::move(params);
        vt->typeTok = at;
        vt->initTok = 0;
        vt->loc = l;
        at = scan;
        skipBraces();
        accept(T_SEMI);
        Ent* e = A.make<Ent>();
        e->k = Ent::VarTmpl;
        e->vtmpl = vt;
        e->depth = depth;
        e->loc = l;
        sc->setEnt(name, e);
        if (!inClass && sc == globalNs) {
          if (names.n <= name)
            names.resize(name + 1);
          undo.push(Undo{name, false, names[name]});
          names[name] = e;
        }
        return;
      }
      if (eqPos && !sawParen && eqPos > at && (toks[eqPos - 1].k == T_GT || toks[eqPos - 1].k == T_SHR)) {
        // Partial specialization of variable template: template<...> Type name<pat...> = expr;
        u32 angEnd = eqPos - 1;
        u32 angStart = angEnd;
        u32 angD = toks[angEnd].k == T_SHR ? 2 : 1;
        while (angStart > at && angD > 0) {
          angStart--;
          if (toks[angStart].k == T_GT)
            angD++;
          else if (toks[angStart].k == T_SHR)
            angD += 2;
          else if (toks[angStart].k == T_LT)
            angD--;
        }
        CxxVarTmpl* vt = nullptr;
        if (angStart > at && toks[angStart - 1].k == T_IDENT) {
          Ent* ve = cxxLookupInScope(sc, toks[angStart - 1].s, false);
          if (!ve)
            ve = cxxLookupName(toks[angStart - 1].s);
          if (ve && ve->k == Ent::VarTmpl)
            vt = ve->vtmpl;
        }
        at = eqPos + 1;
        u32 vnest = 0;
        while (at < toks.n && (vnest || k() != T_SEMI)) {
          if (k() == T_LPAREN || k() == T_LBRACK || k() == T_LBRACE)
            vnest++;
          else if ((k() == T_RPAREN || k() == T_RBRACK || k() == T_RBRACE) && vnest > 0)
            vnest--;
          at++;
        }
        expect(T_SEMI);
        if (vt) {
          CxxVarSpec* vsp = A.make<CxxVarSpec>();
          vsp->params = std::move(params);
          vsp->specArgsStart = angStart;
          vsp->specArgsEnd = eqPos;
          vsp->initTok = eqPos + 1;
          vsp->loc = l;
          vt->specs.push(vsp);
        }
        return;
      }
      u32 nameEnd = eqPos ? eqPos : (!sawParen && scan < toks.n && toks[scan].k == T_SEMI ? scan : 0);
      if (nameEnd && !sawParen && nameEnd > at && toks[nameEnd - 1].k == T_IDENT &&
          !(toks[nameEnd - 1].s < kw.n && kw[toks[nameEnd - 1].s] == K_operator)) {
        Sym name = toks[nameEnd - 1].s;
        CxxVarTmpl* vt = A.make<CxxVarTmpl>();
        vt->name = name;
        vt->scope = sc;
        vt->params = std::move(params);
        vt->typeTok = at;
        vt->initTok = eqPos ? eqPos + 1 : 0;
        vt->loc = l;
        at = eqPos ? eqPos + 1 : nameEnd;
        if (eqPos) {
          u32 vnest = 0;
          while (at < toks.n && (vnest || k() != T_SEMI)) {
            if (k() == T_LPAREN || k() == T_LBRACK || k() == T_LBRACE)
              vnest++;
            else if ((k() == T_RPAREN || k() == T_RBRACK || k() == T_RBRACE) && vnest > 0)
              vnest--;
            at++;
          }
        }
        expect(T_SEMI);
        Ent* e = A.make<Ent>();
        e->k = Ent::VarTmpl;
        e->vtmpl = vt;
        e->depth = depth;
        e->loc = l;
        sc->setEnt(name, e);
        if (!inClass && sc == globalNs) {
          if (names.n <= name)
            names.resize(name + 1);
          undo.push(Undo{name, false, names[name]});
          names[name] = e;
        }
        return;
      }
    }

    // 3. Explicit function template specialization: template <> ret name<args>(params) { ... }
    if (params.n == 0) {
      // Explicit specialization of class template constructor/destructor: template<> Cls<T>::~Cls();
      {
        CxxScope* cdQsc = nullptr;
        u32 cdOff = 0;
        if (peekScopePrefix(0, cdQsc, cdOff) && cdQsc->isClass && cdQsc->cls) {
          CStruct* cls = cdQsc->cls;
          bool isDtorSpec = k(cdOff) == T_TILDE && k(cdOff + 1) == T_IDENT && peek(cdOff + 1).s == cls->name;
          bool isCtorSpec = !isDtorSpec && k(cdOff) == T_IDENT && peek(cdOff).s == cls->name && k(cdOff + 1) == T_LPAREN;
          if (isDtorSpec || isCtorSpec) {
            Loc cdl = loc();
            at += cdOff + (isDtorSpec ? 2 : 1);
            Declor dc;
            dc.name = cls->name;
            dc.loc = cdl;
            dc.isDtor = isDtorSpec;
            CStruct* savedCls = curClass;
            curClass = cls;
            dc.ty = suffix(types.tvoid, &dc.params, false, false, false, &dc);
            curClass = savedCls;
            Spec csp;
            CxxFunc* cf = isDtorSpec ? cls->dtorFn : cxxDeclareFunc(dc, csp, cls->scope, cls, MK_CTOR, 0);
            if (accept(T_SEMI))
              return;
            if (cf && k() == T_LBRACE) {
              cxxDefineFunc(cf, false);
              return;
            }
            cxxSkipDeclOrBody();
            return;
          }
        }
      }
      Spec sp;
      specifiers(sp);
      Type* retTy = sp.ty;
      bool retConst = sp.cnst, retRef = false, ptrConst = false;
      for (;;) {
        if (accept(T_STAR)) {
          ptrConst = retConst;
          retTy = ptrTo(retTy);
          retConst = false;
          while (key() == K_const || key() == K_volatile || key() == K_restrict) {
            if (key() == K_const)
              retConst = true;
            at++;
          }
          continue;
        }
        if (accept(T_AMP)) {
          retRef = true;
          continue;
        }
        break;
      }
      CxxScope* qsc = nullptr;
      u32 nextOff = 0;
      if (peekScopePrefix(0, qsc, nextOff))
        at += nextOff;
      CxxScope* fsc = qsc ? qsc : sc;
      CStruct* owner = (qsc && qsc->isClass) ? qsc->cls : (inClass ? curClass : nullptr);
      Loc nl = loc();
      Sym nm = key() == K_operator ? parseOperatorName() : ident("function template specialization name");
      if (Ent* specEnt = cxxLookupInScope(fsc, nm, false);
          specEnt && specEnt->k == Ent::VarTmpl && specEnt->vtmpl && k() == T_LT) {
        Vec<CxxTmplArg> vargs;
        parseTemplateArgs(vargs, &specEnt->vtmpl->params);
        if (accept(T_ASSIGN)) {
          Expr* iv = fold(assignment());
          expect(T_SEMI);
          Sym key = mangleTmplArgs(vargs);
          Ent* ve = A.make<Ent>();
          ve->k = Ent::Var_;
          ve->ty = retTy;
          ve->cnst = retConst;
          Var* v = newVar(strtab.internf("%s_%s", S(nm), S(key)), retTy, nl);
          v->global = true;
          v->value = iv;
          ve->var = v;
          specEnt->vtmpl->instances.push(makePair(key, ve));
          return;
        }
      }
      Vec<CxxTmplArg> explArgs;
      if (k() == T_LT)
        parseTemplateArgs(explArgs);
      Declor d;
      d.name = nm;
      d.loc = nl;
      d.qualScope = qsc;
      d.isRef = retRef;
      d.ptrConst = ptrConst;
      CStruct* savedCls = curClass;
      if (owner)
        curClass = owner;
      d.ty = suffix(retTy, &d.params, retConst, false, retRef, &d);
      curClass = savedCls;
      d.cnst = retConst;
      if (!isFnType(d.ty)) {
        Ent* ov = cxxLookupInScope(fsc, nm, false);
        if (ov && ov->k == Ent::VarTmpl && (k() == T_ASSIGN || k() == T_LBRACE)) {
          Expr* iv = nullptr;
          if (accept(T_ASSIGN)) {
            iv = fold(assignment());
          } else {
            expect(T_LBRACE);
            iv = k() != T_RBRACE ? fold(assignment()) : num(0, d.ty, nl);
            expect(T_RBRACE);
          }
          expect(T_SEMI);
          Sym key = mangleTmplArgs(explArgs);
          Ent* e = A.make<Ent>();
          if ((sp.cnst || sp.isConstexpr) && iv->k == EK::Int) {
            e->k = Ent::Enum;
            e->ty = d.ty;
            e->val = (i64)iv->ival;
            e->loc = nl;
          } else {
            e->k = Ent::Var_;
            e->ty = d.ty;
            e->cnst = sp.cnst || sp.isConstexpr;
            e->loc = nl;
          }
          ov->vtmpl->instances.push(makePair(key, e));
          return;
        }
        if (owner) {
          // Explicit specialization of a static data member of a class template
          if (accept(T_ASSIGN))
            cxxSkipDeclOrBody();
          else
            accept(T_SEMI);
          return;
        }
        cError(nl, "expected function specialization for '%s'", S(nm));
      }
      Ent* ov = cxxLookupInScope(fsc, nm, false);
      if (fsc && fsc->isClass && fsc->cls && (!ov || ov->k != Ent::Overload || !ov->ftmpls || !ov->ftmpls->n)) {
        // Explicit specialization of a member function of a class template:
        // template<> ret Cls<Args>::method(...) { ... }
        CxxFunc* cf = cxxDeclareFunc(d, sp, fsc, fsc->cls, sp.store == K_static ? MK_STATIC : MK_METHOD, 0);
        if (k() == T_LBRACE) {
          if (cf->defined) {
            cf->defined = false;
            cf->fn->checked = false;
            cf->fn->body = nullptr;
            if (Extern* x = cf->fn->pub ? ext(cf->fn->name) : nullptr)
              x->defined = false;
          }
          cxxDefineFunc(cf, false);
        } else {
          accept(T_SEMI);
        }
        return;
      }
      if (!ov || ov->k != Ent::Overload || !ov->ftmpls || !ov->ftmpls->n)
        cError(nl, "no function template '%s' to specialize", S(nm));
      CxxFuncTmpl* targetFt = (*ov->ftmpls)[0];
      for (CxxFuncTmpl* ft : *ov->ftmpls)
        if (ft->params.n == explArgs.n) {
          targetFt = ft;
          break;
        }
      Sym key = mangleTmplArgs(explArgs);
      u8 mk = owner ? (sp.store == K_static ? MK_STATIC : MK_METHOD) : MK_NONE;
      CxxFunc* cf = cxxMakeTmplFunc(d, sp, fsc, owner, mk, access, key);
      targetFt->instances.push(makePair(key, cf));
      if (k() == T_LBRACE)
        cxxDefineFunc(cf, false);
      else
        expect(T_SEMI);
      return;
    }

    // 4. Primary function template (free or member)
    u32 declTok = at;
    // Locate function name and parameter list '( ... )'
    u32 scan = at;
    Sym fnName = 0;
    u32 paramStart = 0, paramEnd = 0;
    while (scan < toks.n && toks[scan].k != T_LBRACE && toks[scan].k != T_SEMI) {
      if (toks[scan].k == T_IDENT && toks[scan].s < kw.n &&
          (kw[toks[scan].s] == K_explicit || kw[toks[scan].s] == K_decltype || kw[toks[scan].s] == K___decltype ||
           kw[toks[scan].s] == K___typeof__ || kw[toks[scan].s] == K_alignas || kw[toks[scan].s] == K___attribute__) &&
          scan + 1 < toks.n && toks[scan + 1].k == T_LPAREN) {
        u32 p = 1;
        scan += 2;
        while (scan < toks.n && p > 0) {
          p += toks[scan].k == T_LPAREN;
          p -= toks[scan].k == T_RPAREN;
          scan++;
        }
        continue;
      }
      if (toks[scan].k == T_LT &&
          !(scan > declTok && toks[scan - 1].k == T_IDENT && toks[scan - 1].s < kw.n && kw[toks[scan - 1].s] == K_operator)) {
        scan = skipAngleBrackets(scan);
        continue;
      }
      if (toks[scan].k == T_LPAREN) {
        // Check token(s) immediately before '(' (skipping any [[attr]] between name and '(')
        u32 nEnd = scan;
        while (nEnd > declTok + 1 && toks[nEnd - 1].k == T_RBRACK && toks[nEnd - 2].k == T_RBRACK) {
          u32 bd = 2;
          nEnd -= 2;
          while (nEnd > declTok && bd > 0) {
            nEnd--;
            if (toks[nEnd].k == T_RBRACK)
              bd++;
            else if (toks[nEnd].k == T_LBRACK)
              bd--;
          }
        }
        bool isConvOpTmpl = false;
        u32 opScan = declTok;
        while (opScan < nEnd && !(toks[opScan].k == T_IDENT && toks[opScan].s < kw.n && kw[toks[opScan].s] == K_operator))
          opScan++;
        if (opScan < nEnd) {
          u32 afterOp = opScan + 1;
          bool symOp = afterOp < toks.n &&
                       (toks[afterOp].k != T_IDENT ||
                        (toks[afterOp].s < kw.n && (kw[toks[afterOp].s] == K_new || kw[toks[afterOp].s] == K_delete)));
          if (symOp) {
            TokPos saved = savePos();
            at = opScan;
            fnName = parseOperatorName();
            attributes();
            if (at > scan && k() == T_LPAREN)
              scan = at;
            restorePos(saved);
          } else {
            isConvOpTmpl = true;
            fnName = strtab.intern("operator$");
          }
        } else if (nEnd > declTok && toks[nEnd - 1].k == T_IDENT) {
          fnName = toks[nEnd - 1].s;
        }
        (void)isConvOpTmpl;
        paramStart = scan + 1;
        u32 p = 1;
        u32 j = scan + 1;
        while (j < toks.n && p > 0) {
          p += toks[j].k == T_LPAREN;
          p -= toks[j].k == T_RPAREN;
          if (p == 0)
            break;
          j++;
        }
        paramEnd = j;
        break;
      }
      scan++;
    }
    if (!fnName || !paramStart) {
      if (scan < toks.n && toks[scan].k == T_SEMI) {
        at = scan + 1;
        return;
      }
      cError(l, "expected function template name and parameter list");
    }
    cxxSkipDeclOrBody();
    CxxFuncTmpl* ft = A.make<CxxFuncTmpl>();
    CxxScope* ftScope = sc;
    CStruct* ftOwner = inClass ? curClass : nullptr;
    if (!inClass && paramStart > declTok + 1) {
      // Check for out-of-line member function template: ret Cls::member(...)
      u32 qpos = paramStart - 2;
      if (qpos > declTok && toks[qpos - 1].k == C_DCOLON) {
        u32 qstart = qpos - 1;
        while (qstart > declTok && toks[qstart].k == C_DCOLON) {
          qstart--;
          if (toks[qstart].k == T_GT || toks[qstart].k == T_SHR) {
            u32 ang = toks[qstart].k == T_SHR ? 2 : 1;
            while (qstart > declTok && ang > 0) {
              qstart--;
              if (toks[qstart].k == T_GT)
                ang++;
              else if (toks[qstart].k == T_LT)
                ang--;
            }
            if (qstart > declTok)
              qstart--;
          }
          if (qstart > declTok && toks[qstart - 1].k == C_DCOLON)
            qstart--;
          else
            break;
        }
        TokPos sv = savePos();
        at = qstart;
        CxxScope* qsc = nullptr;
        u32 qoff = 0;
        if (peekScopePrefix(0, qsc, qoff) && qsc->isClass && qsc->cls) {
          ftScope = qsc;
          ftOwner = qsc->cls;
        } else if (inOutOfLineReplay && replayClass && toks[qstart].k == T_IDENT && toks[qstart].s == replayClass->name) {
          ftScope = replayClass->scope;
          ftOwner = replayClass;
        }
        restorePos(sv);
      }
    }
    bool ftHasBody = at > declTok && toks[at - 1].k == T_RBRACE;
    ft->name = fnName;
    ft->scope = ftScope;
    ft->owner = ftOwner;
    ft->friendClass = ftHasBody ? friendCls : nullptr;
    for (u32 ti = declTok; ti < paramStart; ti++)
      if (toks[ti].k == T_IDENT && toks[ti].s < kw.n && kw[toks[ti].s] == K_static)
        ft->isStatic = true;
    ft->access = access;
    ft->params = std::move(params);
    ft->declTok = declTok;
    ft->reqTok = reqTok;
    ft->paramStartTok = paramStart;
    ft->paramEndTok = paramEnd;
    ft->endTok = at;
    ft->loc = l;
    bool isCtorTmpl = ftOwner && fnName == ftOwner->name;
    if (isCtorTmpl && inClass) {
      ftOwner->ctorTmpls.push(ft);
      ftOwner->hasUserCtor = true;
      return;
    }
    if (inClass && curClass && std::string_view(S(fnName)) == "operator$") {
      ft->isConvOp = true;
      curClass->convOpTmpls.push(ft);
      return;
    }
    Vec<CxxFuncTmpl*>* targetList = nullptr;
    if (isCtorTmpl) {
      targetList = &ftOwner->ctorTmpls;
    } else {
      Ent* ov = cxxEnsureOverloadEnt(ftScope, fnName, l);
      if (!ov->ftmpls)
        ov->ftmpls = A.make<Vec<CxxFuncTmpl*>>();
      targetList = ov->ftmpls;
    }
    if (ftHasBody) {
      auto countTopCommas = [&](u32 s, u32 e) -> u32 {
        u32 c = 0, p = 0, ang = 0;
        for (u32 i = s; i < e; i++) {
          u16 tk = toks[i].k;
          if (tk == T_LPAREN)
            p++;
          else if (tk == T_RPAREN && p)
            p--;
          else if (tk == T_LT)
            ang++;
          else if (tk == T_GT && ang)
            ang--;
          else if (tk == T_COMMA && !p && !ang)
            c++;
        }
        return c;
      };
      auto lastTypeIdent = [&](u32 s, u32 e) -> Sym {
        u32 lastComma = s;
        u32 p = 0, ang = 0;
        for (u32 i = s; i < e; i++) {
          u16 tk = toks[i].k;
          if (tk == T_LPAREN)
            p++;
          else if (tk == T_RPAREN && p)
            p--;
          else if (tk == T_LT)
            ang++;
          else if (tk == T_GT && ang)
            ang--;
          else if (tk == T_COMMA && !p && !ang)
            lastComma = i + 1;
        }
        Sym id = 0;
        for (u32 i = lastComma; i < e; i++)
          if (toks[i].k == T_IDENT && !(toks[i].s < kw.n && kw[toks[i].s]))
            id = toks[i].s;
        return id;
      };
      u32 ftCommas = countTopCommas(ft->paramStartTok, ft->paramEndTok);
      Sym ftLastId = lastTypeIdent(ft->paramStartTok, ft->paramEndTok);
      for (CxxFuncTmpl* ex : *targetList) {
        bool exHasBody = ex->endTok > ex->declTok && toks[ex->endTok - 1].k == T_RBRACE;
        if (!exHasBody && ex->params.n == ft->params.n && ex->owner == ft->owner) {
          bool sameKinds = true;
          for (u32 i = 0; i < ft->params.n; i++)
            if (ex->params[i].isType != ft->params[i].isType)
              sameKinds = false;
          if (!sameKinds || countTopCommas(ex->paramStartTok, ex->paramEndTok) != ftCommas)
            continue;
          Sym exLastId = lastTypeIdent(ex->paramStartTok, ex->paramEndTok);
          if (exLastId && ftLastId && exLastId != ftLastId &&
              !(ftLastId == exLastId) &&
              std::string_view(S(exLastId)).find("_tag") != std::string_view::npos &&
              std::string_view(S(ftLastId)).find("_tag") != std::string_view::npos)
            continue;
          for (u32 i = 0; i < ft->params.n; i++)
            if (!ft->params[i].defStart && ex->params[i].defStart) {
              ft->params[i].defStart = ex->params[i].defStart;
              ft->params[i].defEnd = ex->params[i].defEnd;
            }
          if (!ex->declParamStart) {
            ex->declParamStart = ex->paramStartTok;
            ex->declParamEnd = ex->paramEndTok;
          }
          ex->params = std::move(ft->params);
          ex->declTok = ft->declTok;
          ex->paramStartTok = ft->paramStartTok;
          ex->paramEndTok = ft->paramEndTok;
          ex->endTok = ft->endTok;
          if (ex->instances.n) {
            u32 bpos = ex->paramEndTok + 1;
            u32 cpos = 0;
            u32 bpar = 0;
            while (bpos < ex->endTok && toks[bpos].k != T_LBRACE) {
              if (toks[bpos].k == T_LPAREN)
                bpar++;
              else if (toks[bpos].k == T_RPAREN && bpar)
                bpar--;
              else if (isCtorTmpl && !cpos && !bpar && toks[bpos].k == T_COLON)
                cpos = bpos;
              bpos++;
            }
            if (bpos < ex->endTok && toks[bpos].k == T_LBRACE) {
              for (auto& inst : ex->instances) {
                CxxFunc* icf = inst.second;
                if (!icf || icf->defined)
                  continue;
                for (u32 bi = 0; bi < ex->params.n && bi < icf->tmplBindings.n; bi++)
                  icf->tmplBindings[bi].first = ex->params[bi].name;
                // Copy parameter names from the out-of-line definition
                u32 pi = 0, pStart = ex->paramStartTok, pp = 0, pa = 0;
                for (u32 ti = ex->paramStartTok; ti <= ex->paramEndTok && pi < icf->params.n; ti++) {
                  bool atEnd = (ti == ex->paramEndTok) || (pp == 0 && pa == 0 && toks[ti].k == T_COMMA);
                  if (atEnd) {
                    Sym pnm = 0;
                    for (u32 j = pStart; j < ti; j++) {
                      if (toks[j].k == T_ASSIGN)
                        break;
                      if (toks[j].k == T_IDENT && !(toks[j].s < kw.n && kw[toks[j].s]))
                        pnm = toks[j].s;
                    }
                    if (pnm)
                      icf->params[pi].name = pnm;
                    pi++;
                    pStart = ti + 1;
                  } else {
                    u16 tk = toks[ti].k;
                    if (tk == T_LPAREN)
                      pp++;
                    else if (tk == T_RPAREN && pp)
                      pp--;
                    else if (tk == T_LT)
                      pa++;
                    else if (tk == T_GT && pa)
                      pa--;
                  }
                }
                icf->bodyTok = bpos;
                if (cpos)
                  icf->initListTok = cpos;
                if (icf->fn && (!icf->fn->pub || ext(icf->fn->name)->used))
                  cxxDefineTmplFuncBody(icf);
              }
            }
          }
          return;
        }
      }
    }
    targetList->push(ft);
    if (isCtorTmpl)
      return;
    for (CxxScope* psc = ftScope; psc && psc->isInline && psc->parent; psc = psc->parent) {
      Ent* existing = psc->parent->findEnt(ft->name);
      if (existing && existing->k != Ent::Overload && existing->k != Ent::Func_)
        continue;
      Ent* pov = cxxEnsureOverloadEnt(psc->parent, ft->name, l);
      if (!pov->ftmpls)
        pov->ftmpls = A.make<Vec<CxxFuncTmpl*>>();
      bool dup = false;
      for (CxxFuncTmpl* ex : *pov->ftmpls)
        if (ex == ft)
          dup = true;
      if (!dup)
        pov->ftmpls->push(ft);
    }
  }

  // --- C++ Operator Overloading ---
  static const char* tokToOpName(u16 op) {
    switch (op) {
    case T_PLUS: return "operator+";
    case T_MINUS: return "operator-";
    case T_STAR: return "operator*";
    case T_SLASH: return "operator/";
    case T_PERCENT: return "operator%";
    case T_EQ: return "operator==";
    case T_NE: return "operator!=";
    case T_LT: return "operator<";
    case T_LE: return "operator<=";
    case T_GT: return "operator>";
    case T_GE: return "operator>=";
    case (Tok)C_SPACESHIP: return "operator<=>";
    case T_SHL: return "operator<<";
    case T_SHR: return "operator>>";
    case T_AMP: return "operator&";
    case T_PIPE: return "operator|";
    case T_CARET: return "operator^";
    case T_PLUSEQ: return "operator+=";
    case T_MINUSEQ: return "operator-=";
    case T_STAREQ: return "operator*=";
    case T_SLASHEQ: return "operator/=";
    case T_PERCENTEQ: return "operator%=";
    case T_AMPEQ: return "operator&=";
    case T_PIPEEQ: return "operator|=";
    case T_CARETEQ: return "operator^=";
    case T_SHLEQ: return "operator<<=";
    case T_SHREQ: return "operator>>=";
    default: return nullptr;
    }
  }
  void cxxCollectFreeOps(Sym opSym, Type* t1, Type* t2, Vec<CxxFunc*>& out,
                         Vec<CxxFuncTmpl*>* outTmpls = nullptr) const {
    Vec<CStruct*> assocClasses;
    auto collectAssoc = [&](auto& self, Type* t) -> void {
      if (!t)
        return;
      t = t->plain();
      while (t->kind == Type::Ptr || t->kind == Type::Array)
        t = t->elem->plain();
      if (t->kind != Type::Struct)
        return;
      CStruct* cs = (CStruct*)t->sd;
      for (CStruct* ex : assocClasses)
        if (ex == cs)
          return;
      assocClasses.push(cs);
      if (cs->scope && cs->scope->parent && cs->scope->parent->isClass && cs->scope->parent->cls)
        self(self, cs->scope->parent->cls->ty);
      for (const auto& b : cs->cxxBases)
        if (b.base)
          self(self, b.base->ty);
      for (const CxxTmplArg& ta : cs->tmplArgs) {
        if (ta.isPack && ta.packElems) {
          for (const CxxTmplArg& pe : *ta.packElems)
            if (pe.isType && pe.ty)
              self(self, pe.ty);
        } else if (ta.isType && ta.ty) {
          self(self, ta.ty);
        }
      }
    };
    collectAssoc(collectAssoc, t1);
    collectAssoc(collectAssoc, t2);
    auto addFromScope = [&](CxxScope* sc) {
      if (!sc)
        return;
      Ent* e = cxxLookupInScope(sc, opSym, false);
      if (e && e->k == Ent::Overload) {
        if (e->overloads)
          for (CxxFunc* cf : *e->overloads) {
            bool dup = false;
            for (CxxFunc* ex : out)
              if (ex == cf)
                dup = true;
            if (!dup)
              out.push(cf);
          }
        if (outTmpls && e->ftmpls)
          for (CxxFuncTmpl* ft : *e->ftmpls) {
            if (ft->friendClass) {
              bool assoc = false;
              for (CStruct* ac : assocClasses)
                if (ac == ft->friendClass || (ac->tmpl && ac->tmpl == ft->friendClass->tmpl)) {
                  assoc = true;
                  break;
                }
              if (!assoc)
                continue;
            }
            bool dup = false;
            for (CxxFuncTmpl* ex : *outTmpls)
              if (ex == ft)
                dup = true;
            if (!dup)
              outTmpls->push(ft);
          }
      }
    };
    for (CxxScope* sc = curNs; sc; sc = sc->parent)
      addFromScope(sc);
    for (u32 i = blockUsedNs.n; i-- > 0;)
      addFromScope(blockUsedNs[i].second);
    // ADL: namespace of operand class types and their base classes
    auto addAssocCls = [&](auto& self, CStruct* cs) -> void {
      if (!cs)
        return;
      if (cs->scope)
        for (CxxScope* ns = cs->scope->parent; ns; ns = ns->parent)
          addFromScope(ns);
      for (const auto& b : cs->cxxBases)
        self(self, b.base);
    };
    for (Type* t : {t1, t2})
      if (t && t->plain()->kind == Type::Struct)
        addAssocCls(addAssocCls, (CStruct*)t->plain()->sd);
  }
  Expr* cxxTryBinaryOp(u16 op, Expr* a, Expr* b, const Loc& l) {
    if (!cxx)
      return nullptr;
    Type *ta = a->ty->plain(), *tb = b->ty->plain();
    bool isEnumOnly = ta->kind != Type::Struct && tb->kind != Type::Struct;
    if (isEnumOnly && !getExprEnum(a) && !getExprEnum(b) && !(a->k == EK::Int && a->sym) &&
        !(b->k == EK::Int && b->sym))
      return nullptr;
    const char* opName = tokToOpName(op);
    if (!opName)
      return nullptr;
    Sym opSym = strtab.intern(opName);
    if (ta->kind == Type::Struct)
      needComplete(ta, l);
    if (tb->kind == Type::Struct)
      needComplete(tb, l);
    // 1. Check member operator on lhs
    if (ta->kind == Type::Struct) {
      Vec<CxxFunc*> mcands;
      Vec<CxxFuncTmpl*> mftmpls;
      cxxCollectMethods((CStruct*)ta->sd, opSym, mcands, &mftmpls);
      if (mcands.n || mftmpls.n) {
        Vec<Expr*> margs;
        margs.push(b);
        Vec<bool> lv, cs;
        lv.push(isLval(b));
        cs.push((bool)b->cConst);
        Vec<CxxTmplArg> noExpl;
        if (CxxFunc* cf = cxxResolveCall(mcands, mftmpls, noExpl, false, margs, lv, cs, l, opName, true, a->cConst)) {
          Vec<Stmt*> pre;
          Expr* thisPtr = isLval(a) ? addrOf(a, types.ptr(ta)) : cxxBindRef(a, ta, true, pre, l);
          Expr* res = cxxCallFunc(cf, thisPtr, margs, l);
          return pre.n ? seq(pre, res) : res;
        }
      }
    }
    // 2. Check free operator(a, b)
    Vec<CxxFunc*> fcands;
    Vec<CxxFuncTmpl*> fftmpls;
    cxxCollectFreeOps(opSym, ta, tb, fcands, isEnumOnly ? nullptr : &fftmpls);
    if (isEnumOnly) {
      Vec<CxxFunc*> ecands;
      for (CxxFunc* cf : fcands) {
        bool hasEnumParam = false;
        for (const CxxParam& p : cf->params)
          if (p.enumScope)
            hasEnumParam = true;
        if (hasEnumParam)
          ecands.push(cf);
      }
      fcands = std::move(ecands);
    }
    if (fcands.n || fftmpls.n) {
      Vec<Expr*> fargs;
      fargs.push(a);
      fargs.push(b);
      Vec<bool> lv, cs;
      lv.push(isLval(a));
      lv.push(isLval(b));
      cs.push((bool)a->cConst);
      cs.push((bool)b->cConst);
      Vec<CxxTmplArg> noExpl;
      if (CxxFunc* cf = cxxResolveCall(fcands, fftmpls, noExpl, false, fargs, lv, cs, l, opName, true))
        return cxxCallFunc(cf, nullptr, fargs, l);
    }
    // C++20 [over.match.oper]: reversed candidate operator==(b, a)
    if (op == T_EQ) {
      if (tb->kind == Type::Struct) {
        Vec<CxxFunc*> mcands;
        Vec<CxxFuncTmpl*> mftmpls;
        cxxCollectMethods((CStruct*)tb->sd, opSym, mcands, &mftmpls);
        if (mcands.n || mftmpls.n) {
          Vec<Expr*> margs;
          margs.push(a);
          Vec<bool> lv, cs;
          lv.push(isLval(a));
          cs.push((bool)a->cConst);
          Vec<CxxTmplArg> noExpl;
          if (CxxFunc* cf =
                  cxxResolveCall(mcands, mftmpls, noExpl, false, margs, lv, cs, l, opName, true, b->cConst)) {
            Vec<Stmt*> pre;
            Expr* thisPtr = isLval(b) ? addrOf(b, types.ptr(tb)) : cxxBindRef(b, tb, true, pre, l);
            Expr* res = cxxCallFunc(cf, thisPtr, margs, l);
            return pre.n ? seq(pre, res) : res;
          }
        }
      }
      if (fcands.n || fftmpls.n) {
        Vec<Expr*> rargs;
        rargs.push(b);
        rargs.push(a);
        Vec<bool> lv, cs;
        lv.push(isLval(b));
        lv.push(isLval(a));
        cs.push((bool)b->cConst);
        cs.push((bool)a->cConst);
        Vec<CxxTmplArg> noExpl;
        if (CxxFunc* cf = cxxResolveCall(fcands, fftmpls, noExpl, false, rargs, lv, cs, l, opName, true))
          return cxxCallFunc(cf, nullptr, rargs, l);
      }
    }
    // C++20 [over.match.oper]: synthesize a != b as !(a == b), and a @ b as (a <=> b) @ 0
    if (op == T_NE) {
      if (Expr* eq = cxxTryBinaryOp(T_EQ, a, b, l))
        return unary(T_BANG, eq, l);
    }
    if (op == T_LT || op == T_LE || op == T_GT || op == T_GE) {
      if (Expr* cmp = cxxTryBinaryOp(C_SPACESHIP, a, b, l))
        return binary((Tok)op, cmp, num(0, types.ti32, l), l);
    }
    return nullptr;
  }
  Expr* cxxTryUnaryOp(const char* opName, Expr* a, bool postIncDec, const Loc& l) {
    if (!cxx)
      return nullptr;
    Type* ta = a->ty->plain();
    if (ta->kind != Type::Struct)
      return nullptr;
    Sym opSym = strtab.intern(opName);
    Vec<CxxFunc*> mcands;
    cxxCollectMethods((CStruct*)ta->sd, opSym, mcands);
    if (mcands.n) {
      Vec<Expr*> margs;
      Vec<bool> lv, cs;
      if (postIncDec) {
        margs.push(num(0, types.ti32, l));
        lv.push(false);
        cs.push(false);
      }
      if (CxxFunc* cf = cxxResolveOverload(mcands, margs, lv, cs, l, opName, true, a->cConst)) {
        Vec<Stmt*> pre;
        Expr* thisPtr = isLval(a) ? addrOf(a, types.ptr(ta)) : cxxBindRef(a, ta, true, pre, l);
        Expr* res = cxxCallFunc(cf, thisPtr, margs, l);
        return pre.n ? seq(pre, res) : res;
      }
    }
    Vec<CxxFunc*> fcands;
    cxxCollectFreeOps(opSym, ta, nullptr, fcands);
    if (fcands.n) {
      Vec<Expr*> fargs;
      fargs.push(a);
      Vec<bool> lv, cs;
      lv.push(isLval(a));
      cs.push((bool)a->cConst);
      if (postIncDec) {
        fargs.push(num(0, types.ti32, l));
        lv.push(false);
        cs.push(false);
      }
      if (CxxFunc* cf = cxxResolveOverload(fcands, fargs, lv, cs, l, opName, true))
        return cxxCallFunc(cf, nullptr, fargs, l);
    }
    return nullptr;
  }
  Expr* cxxTryAssignOp(Expr* a, Expr* b, const Loc& l) {
    if (!cxx || a->ty->plain()->kind != Type::Struct)
      return nullptr;
    Type* ta = a->ty->plain();
    needComplete(ta, l);
    CStruct* d = (CStruct*)ta->sd;
    Sym opSym = strtab.intern("operator=");
    Vec<CxxFunc*> mcands;
    Vec<CxxFuncTmpl*> mftmpls;
    cxxCollectMethods(d, opSym, mcands, &mftmpls);
    if (!mcands.n && !mftmpls.n)
      return nullptr;
    Vec<Expr*> margs;
    margs.push(b);
    Vec<bool> lv, cs;
    lv.push(isLval(b));
    cs.push((bool)b->cConst);
    Vec<CxxTmplArg> noExpl;
    if (CxxFunc* cf = cxxResolveCall(mcands, mftmpls, noExpl, false, margs, lv, cs, l, "operator=", true, a->cConst))
      return cxxCallFunc(cf, addrOf(a, types.ptr(ta)), margs, l);
    if (b->ty->plain() == ta && !d->copyAssign && !d->moveAssign && !d->moveCtor)
      return nullptr;
    cxxResolveCall(mcands, mftmpls, noExpl, false, margs, lv, cs, l, "operator=", false, a->cConst);
    return nullptr;
  }
  Expr* cxxTrySubscript(Expr* a, Expr* idx, const Loc& l) {
    if (!cxx || a->ty->plain()->kind != Type::Struct)
      return nullptr;
    Type* ta = a->ty->plain();
    Sym opSym = strtab.intern("operator[]");
    Vec<CxxFunc*> mcands;
    Vec<CxxFuncTmpl*> mftmpls;
    cxxCollectMethods((CStruct*)ta->sd, opSym, mcands, &mftmpls);
    if (!mcands.n && !mftmpls.n)
      return nullptr;
    Vec<Expr*> margs;
    margs.push(idx);
    Vec<bool> lv, cs;
    lv.push(isLval(idx));
    cs.push((bool)idx->cConst);
    Vec<CxxTmplArg> noExpl;
    CxxFunc* cf = cxxResolveCall(mcands, mftmpls, noExpl, false, margs, lv, cs, l, "operator[]", false, a->cConst);
    Vec<Stmt*> pre;
    Expr* thisPtr = isLval(a) ? addrOf(a, types.ptr(ta)) : cxxBindRef(a, ta, true, pre, l);
    Expr* res = cxxCallFunc(cf, thisPtr, margs, l);
    return pre.n ? seq(pre, res) : res;
  }
  Expr* cxxTryCallOp(Expr* a, Vec<Expr*>& args, const Loc& l) {
    Type* ta = a->ty->plain();
    needComplete(ta, l);
    Sym opSym = strtab.intern("operator()");
    Vec<CxxFunc*> mcands;
    Vec<CxxFuncTmpl*> mftmpls;
    cxxCollectMethods((CStruct*)ta->sd, opSym, mcands, &mftmpls);
    if (!mcands.n && !mftmpls.n)
      cError(l, "object of type '%s' is not callable", tn(ta));
    Vec<bool> lv, cs;
    for (Expr* x : args) {
      lv.push(isLval(x));
      cs.push((bool)x->cConst);
    }
    Vec<CxxTmplArg> noExpl;
    CxxFunc* cf = cxxResolveCall(mcands, mftmpls, noExpl, false, args, lv, cs, l, "operator()", false, a->cConst);
    if (cf->member == MK_STATIC)
      return cxxCallFunc(cf, nullptr, args, l, true);
    Vec<Stmt*> pre;
    Expr* thisPtr = isLval(a) ? addrOf(a, types.ptr(ta)) : cxxBindRef(a, ta, true, pre, l);
    Expr* res = cxxCallFunc(cf, thisPtr, args, l);
    return pre.n ? seq(pre, res) : res;
  }
  Expr* cxxTryArrowOp(Expr* a, const Loc& l) {
    if (!cxx || a->ty->plain()->kind != Type::Struct)
      return nullptr;
    Type* ta = a->ty->plain();
    Sym opSym = strtab.intern("operator->");
    Vec<CxxFunc*> mcands;
    cxxCollectMethods((CStruct*)ta->sd, opSym, mcands);
    if (!mcands.n)
      return nullptr;
    Vec<Expr*> none;
    Vec<bool> lv, cs;
    CxxFunc* cf = cxxResolveOverload(mcands, none, lv, cs, l, "operator->", false, a->cConst);
    Vec<Stmt*> pre;
    Expr* thisPtr = isLval(a) ? addrOf(a, types.ptr(ta)) : cxxBindRef(a, ta, true, pre, l);
    Expr* res = cxxCallFunc(cf, thisPtr, none, l);
    return pre.n ? seq(pre, res) : res;
  }

  // --- C++ new / delete ---
  Expr* cxxAllocCall(Expr* sz, bool isArray, const Loc& l) {
    // 1. Check user-declared operator new / operator new[]
    Sym opSym = strtab.intern(isArray ? "operator new[]" : "operator new");
    if (Ent* e = cxxLookupInScope(globalNs, opSym, false)) {
      if (e->k == Ent::Overload && e->overloads) {
        Vec<Expr*> args;
        args.push(sz);
        Vec<bool> lv, cs;
        lv.push(false);
        cs.push(false);
        if (CxxFunc* cf = cxxResolveOverload(*e->overloads, args, lv, cs, l, S(opSym), true))
          return cxxCallFunc(cf, nullptr, args, l);
      }
    }
    // 2. If rivr std.alloc's 'alloc' is linked and no 'malloc' is defined, call alloc(i64)
    Extern* xmalloc = ext(strtab.intern("malloc"));
    Extern* xalloc = ext(strtab.intern("alloc"));
    if (!xmalloc->defined && !xmalloc->fn && xalloc->defined && xalloc->fn) {
      addFunc(xalloc->fn);
      xalloc->used = true;
      Vec<Expr*> args;
      args.push(cast(sz, types.ti64));
      Expr* c = mk(EK::Call, xalloc->fn->ret, l);
      c->fn = xalloc->fn;
      c->args = A.slice(args);
      return retype(c, types.ptr(types.tvoid));
    }
    // 3. Call malloc(size_t)
    if (!xmalloc->fn) {
      Func* f = A.make<Func>();
      f->name = strtab.intern("malloc");
      f->loc = l;
      f->pub = true;
      Vec<Type*> ps;
      ps.push(tuintptr());
      f->ty = types.fn(types.ptr(types.tvoid), ps);
      f->ret = types.ptr(types.tvoid);
      xmalloc->fn = f;
    }
    addFunc(xmalloc->fn);
    if (!xmalloc->used)
      xmalloc->useLoc = l;
    xmalloc->used = true;
    Vec<Expr*> args;
    args.push(cast(sz, tuintptr()));
    Expr* c = mk(EK::Call, types.ptr(types.tvoid), l);
    c->fn = xmalloc->fn;
    c->args = A.slice(args);
    return c;
  }
  Stmt* cxxFreeCall(Expr* ptr, bool isArray, const Loc& l) {
    Sym opSym = strtab.intern(isArray ? "operator delete[]" : "operator delete");
    if (Ent* e = cxxLookupInScope(globalNs, opSym, false)) {
      if (e->k == Ent::Overload && e->overloads) {
        Vec<Expr*> args;
        args.push(retype(ptr, types.ptr(types.tvoid)));
        Vec<bool> lv, cs;
        lv.push(false);
        cs.push(false);
        if (CxxFunc* cf = cxxResolveOverload(*e->overloads, args, lv, cs, l, S(opSym), true))
          return exprStmt(cxxCallFunc(cf, nullptr, args, l));
      }
    }
    Extern* xfree = ext(strtab.intern("free"));
    if (!xfree->fn) {
      Func* f = A.make<Func>();
      f->name = strtab.intern("free");
      f->loc = l;
      f->pub = true;
      Vec<Type*> ps;
      ps.push(types.ptr(types.tvoid));
      f->ty = types.fn(types.tvoid, ps);
      f->ret = types.tvoid;
      xfree->fn = f;
    }
    addFunc(xfree->fn);
    if (!xfree->used)
      xfree->useLoc = l;
    xfree->used = true;
    Type* pty = xfree->fn->ty->params.n ? xfree->fn->ty->params[0] : types.ptr(types.tvoid);
    Vec<Expr*> args;
    args.push(retype(ptr, pty));
    Expr* c = mk(EK::Call, types.tvoid, l);
    c->fn = xfree->fn;
    c->args = A.slice(args);
    return exprStmt(c);
  }
  Expr* cxxNewExpr(const Loc& l) {
    if (k() == C_DCOLON)
      at++;
    at++;  // consume 'new'
    Vec<Expr*> placeArgs;
    if (k() == T_LPAREN && !isType(1)) {
      at++;
      if (k() != T_RPAREN)
        do {
          placeArgs.push(assignment());
        } while (accept(T_COMMA));
      expect(T_RPAREN);
    }
    Type* elemTy = nullptr;
    if (k() == T_LPAREN && isType(1)) {
      at++;
      elemTy = typeName_();
      expect(T_RPAREN);
    } else {
      Spec sp;
      specifiers(sp);
      elemTy = sp.ty;
      while (accept(T_STAR)) {
        elemTy = ptrTo(elemTy);
        while (key() == K_const || key() == K_volatile || key() == K_restrict)
          at++;
      }
    }
    needComplete(elemTy, l);
    cxxCheckAbstract(elemTy, l);
    // Array new[n]
    if (accept(T_LBRACK)) {
      Expr* countExpr = expr();
      expect(T_RBRACK);
      Vec<Stmt*> ss;
      Var* nv = newVar(strtab.internf("__new_n_%u", statics++), tuintptr(), l);
      ss.push(let(nv, cast(rv(countExpr), tuintptr()), l));
      bool needCookie = elemTy->plain()->kind == Type::Struct && ((CStruct*)elemTy->plain()->sd)->dtorFn != nullptr;
      u64 hdrSz = needCookie ? alignUp(types.ptrBytes, elemTy->align()) : 0;
      Expr* bytes = mkBin(T_STAR, nameOf(nv, l), num(elemTy->size(), tuintptr(), l), tuintptr(), l);
      if (hdrSz)
        bytes = mkBin(T_PLUS, bytes, num(hdrSz, tuintptr(), l), tuintptr(), l);
      Expr* raw = placeArgs.n ? retype(rv(placeArgs[0]), types.ptr(types.tvoid)) : cxxAllocCall(bytes, true, l);
      Var* rawV = newVar(strtab.internf("__new_raw_%u", statics++), types.ptr(types.tu8), l);
      ss.push(let(rawV, retype(raw, types.ptr(types.tu8)), l));
      Var* ptrV = newVar(strtab.internf("__new_p_%u", statics++), types.ptr(elemTy), l);
      if (needCookie && !placeArgs.n) {
        ss.push(store(deref(retype(nameOf(rawV, l), types.ptr(tuintptr())), l), nameOf(nv, l)));
        ss.push(let(ptrV, retype(advance(nameOf(rawV, l), num(hdrSz, tintptr(), l), false, l), types.ptr(elemTy)), l));
      } else {
        ss.push(let(ptrV, retype(nameOf(rawV, l), types.ptr(elemTy)), l));
      }
      if (elemTy->plain()->kind == Type::Struct && ((CStruct*)elemTy->plain()->sd)->defCtor) {
        CStruct* cs = (CStruct*)elemTy->plain()->sd;
        Var* iv = newVar(strtab.internf("__new_i_%u", statics++), tuintptr(), l);
        ss.push(let(iv, num(0, tuintptr(), l), l));
        Vec<Stmt*> lb;
        Expr* elemPtr = addrOf(index(nameOf(ptrV, l), nameOf(iv, l), l), types.ptr(elemTy));
        Vec<Expr*> none;
        cxxConstruct(cs, elemPtr, none, l, lb);
        lb.push(store(nameOf(iv, l), mkBin(T_PLUS, nameOf(iv, l), num(1, tuintptr(), l), tuintptr(), l)));
        Stmt* body = mkS(SK::Block, l);
        body->body = A.slice(lb);
        Stmt* loop = mkS(SK::While, l);
        loop->e = mkBin(T_LT, nameOf(iv, l), nameOf(nv, l), types.tbool, l);
        loop->then_ = body;
        ss.push(loop);
      }
      return seq(ss, nameOf(ptrV, l));
    }
    // Single object new T[(args)] or new T{args}
    Vec<Expr*> initArgs;
    bool hasParens = false, fromBraced = false, directAggBrace = false;
    if (accept(T_LPAREN)) {
      hasParens = true;
      cxxParseArgList(initArgs, nullptr, nullptr, T_RPAREN);
      expect(T_RPAREN);
    } else if (k() == T_LBRACE) {
      hasParens = true;
      fromBraced = true;
      if (elemTy->plain()->kind == Type::Struct && !((CStruct*)elemTy->plain()->sd)->hasUserCtor &&
          !((CStruct*)elemTy->plain()->sd)->hasVptr && k(1) != T_RBRACE) {
        directAggBrace = true;
      } else {
        at++;
        cxxParseArgList(initArgs, nullptr, nullptr, T_RBRACE);
        expect(T_RBRACE);
      }
    }
    Vec<Stmt*> ss;
    Expr* raw = placeArgs.n ? retype(rv(placeArgs[0]), types.ptr(types.tvoid))
                            : cxxAllocCall(num(elemTy->size(), tuintptr(), l), false, l);
    Var* ptrV = newVar(strtab.internf("__new_p_%u", statics++), types.ptr(elemTy), l);
    ss.push(let(ptrV, retype(raw, types.ptr(elemTy)), l));
    if (elemTy->plain()->kind == Type::Struct) {
      CStruct* cs = (CStruct*)elemTy->plain()->sd;
      if (directAggBrace) {
        bool hasNonTriv = false;
        if (!cs->isUnion)
          for (const Member_& mb : cs->members)
            if (!isSynthMember(mb.name) && !mb.isRef &&
                (cxxNeedsMemberMoveCtor(mb.ty->plain()) || cxxNeedsMemberCtor(mb.ty->plain())))
              hasNonTriv = true;
        if (!hasNonTriv) {
          Expr* init = initializer(elemTy, l, &ss);
          ss.push(store(deref(nameOf(ptrV, l), l), init));
        } else {
          cxxAggregateInit(cs, deref(nameOf(ptrV, l), l), l, ss);
        }
      } else if (hasParens && !initArgs.n && !cs->hasUserCtor) {
        ss.push(store(deref(nameOf(ptrV, l), l), zero(elemTy, l)));
        if (cs->defCtor || cs->ctorTmpls.n || cs->hasVptr)
          cxxConstruct(cs, nameOf(ptrV, l), initArgs, l, ss, false, fromBraced);
      } else
        cxxConstruct(cs, nameOf(ptrV, l), initArgs, l, ss, false, fromBraced);
    } else if (hasParens) {
      Expr* iv = initArgs.n ? convert(initArgs[0], elemTy, "new initializer") : zero(elemTy, l);
      ss.push(store(deref(nameOf(ptrV, l), l), iv));
    }
    return seq(ss, nameOf(ptrV, l));
  }
  Expr* cxxDeleteExpr(const Loc& l) {
    if (k() == C_DCOLON)
      at++;
    at++;  // consume 'delete'
    bool isArray = false;
    if (accept(T_LBRACK)) {
      expect(T_RBRACK);
      isArray = true;
    }
    Expr* p = rv(castExpr());
    if (p->k == EK::Null)
      return zero(types.tvoid, l);
    if (p->ty->plain()->kind != Type::Ptr) {
      if (p->ty->plain()->kind == Type::Struct && cxxHasConvOp((CStruct*)p->ty->plain()->sd, types.ptr(types.tvoid), false))
        p = convert(p, types.ptr(types.tvoid), "delete");
      else
        cError(l, "delete operand must be a pointer");
    }
    Type* elemTy = p->ty->plain()->elem->plain();
    Vec<Stmt*> ss;
    Var* pv = newVar(strtab.internf("__del_p_%u", statics++), p->ty->plain(), l);
    ss.push(let(pv, p, l));
    Vec<Stmt*> body;
    if (isArray) {
      bool hasDtor = elemTy->kind == Type::Struct && ((CStruct*)elemTy->sd)->dtorFn != nullptr;
      if (hasDtor) {
        CStruct* cs = (CStruct*)elemTy->sd;
        u64 hdrSz = alignUp(types.ptrBytes, elemTy->align());
        Var* rawV = newVar(strtab.internf("__del_raw_%u", statics++), types.ptr(types.tu8), l);
        body.push(let(rawV, advance(retype(nameOf(pv, l), types.ptr(types.tu8)), num(hdrSz, tintptr(), l), true, l), l));
        Var* nv = newVar(strtab.internf("__del_n_%u", statics++), tuintptr(), l);
        body.push(let(nv, deref(retype(nameOf(rawV, l), types.ptr(tuintptr())), l), l));
        Vec<Stmt*> lb;
        lb.push(store(nameOf(nv, l), mkBin(T_MINUS, nameOf(nv, l), num(1, tuintptr(), l), tuintptr(), l)));
        Expr* elemPtr = addrOf(index(nameOf(pv, l), nameOf(nv, l), l), types.ptr(elemTy));
        lb.push(cxxDestruct(cs, elemPtr, l, false));
        Stmt* lblk = mkS(SK::Block, l);
        lblk->body = A.slice(lb);
        Stmt* loop = mkS(SK::While, l);
        loop->e = mkBin(T_GT, nameOf(nv, l), num(0, tuintptr(), l), types.tbool, l);
        loop->then_ = lblk;
        body.push(loop);
        body.push(cxxFreeCall(nameOf(rawV, l), true, l));
      } else {
        body.push(cxxFreeCall(nameOf(pv, l), true, l));
      }
    } else {
      if (elemTy->kind == Type::Struct && ((CStruct*)elemTy->sd)->dtorFn) {
        CStruct* cs = (CStruct*)elemTy->sd;
        body.push(cxxDestruct(cs, nameOf(pv, l), l, cs->dtorFn->isVirtual));
      }
      body.push(cxxFreeCall(nameOf(pv, l), false, l));
    }
    Stmt* tb = mkS(SK::Block, l);
    tb->body = A.slice(body);
    Stmt* ifs = mkS(SK::If, noLoc);
    ifs->e = mkBin(T_NE, nameOf(pv, noLoc), mk(EK::Null, pv->ty, noLoc), types.tbool, noLoc);
    ifs->then_ = tb;
    ss.push(ifs);
    Stmt* outer = mkS(SK::Block, l);
    outer->body = A.slice(ss);
    Expr* e = mk(EK::Block, types.tvoid, l);
    e->st = outer;
    return e;
  }

  // --- C++ casts, namespace, using, extern "C", cond decl ---
  Expr* cxxCastExpr(u8 kind, const Loc& l) {
    at++;  // consume *_cast
    expect(T_LT);
    bool isRef = false, isConst = false, isRvalRef = false, ptrConst = false;
    u8 rk = 0;
    CxxScope* esc = nullptr;
    Type* t = typeName_(&rk, &isRef, &isConst, &isRvalRef, &ptrConst, &esc);
    consumeTemplateGt();
    expect(T_LPAREN);
    Expr* e = expr();
    expect(T_RPAREN);
    if (isRef) {
      Expr* p = nullptr;
      Vec<Stmt*> pre;
      if (e->cXval && e->k == EK::Deref)
        p = retype(e->a, types.ptr(t->plain()));
      else if (isLval(e))
        p = retype(addrOf(e, types.ptr(e->ty->plain())), types.ptr(t->plain()));
      else if (isRvalRef || isConst)
        p = cxxBindRef(e, t, isConst, pre, l, isRvalRef);
      else
        cError(l, "cast to reference requires an lvalue");
      if (pre.n)
        p = seq(pre, p);
      Expr* d = deref(p, l);
      d->cConst = isConst;
      d->cXval = isRvalRef;
      if (esc)
        setExprEnum(d, esc->name);
      return d;
    }
    e = rv(e);
    if (kind == K_reinterpret_cast) {
      Expr* r = (isPtr(t) && isPtr(e->ty)) ? retype(e, t->plain()) : cast(e, t);
      r->cPtrConst = ptrConst;
      return r;
    }
    if (kind == K_const_cast) {
      Expr* r = retype(e, t->plain());
      r->cPtrConst = ptrConst;
      return r;
    }
    if (kind == K_dynamic_cast) {
      cxxEnableEh();
      Type* tp = t->plain();
      Type* fp = e->ty->plain();
      if (tp->kind == Type::Ptr && fp->kind == Type::Ptr) {
        Type *te = tp->elem->plain(), *fe = fp->elem->plain();
        if (fe->kind == Type::Struct) {
          if (te->kind == Type::Void) {
            Vec<Stmt*> ss;
            Var* pv = newVar(strtab.internf("__dc_%u", statics++), fp, l);
            ss.push(let(pv, e, l));
            Expr* vptr = deref(retype(nameOf(pv, l), types.ptr(types.ptr(tintptr()))), l);
            Expr* off = deref(advance(vptr, num((u64)(i64)-2, tintptr(), l), false, l), l);
            Expr* adj = retype(advance(retype(nameOf(pv, l), types.ptr(types.tu8)), off, false, l), tp);
            Expr* res = select(isTrue(nameOf(pv, l)), adj, mk(EK::Null, tp, l), l);
            res->cPtrConst = ptrConst;
            return seq(ss, res);
          }
          if (te->kind == Type::Struct) {
            u64 off = 0;
            if (baseOffset((CStruct*)fe->sd, (CStruct*)te->sd, off)) {
              Expr* r = cxxPtrAdjust(e, tp, (i64)off, l, true);
              r->cPtrConst = ptrConst;
              return r;
            }
            Var* srcZti = cxxTypeInfoGlobal(fe, false, false, 0, nullptr, l);
            Var* dstZti = cxxTypeInfoGlobal(te, false, false, 0, nullptr, l);
            Func* dcFn = cxxEhFn("__dynamic_cast", types.ptr(types.tvoid),
                                 {types.ptr(types.tvoid), types.ptr(types.tvoid), types.ptr(types.tvoid), tintptr()}, l);
            Vec<Stmt*> ss;
            Var* pv = newVar(strtab.internf("__dc_%u", statics++), fp, l);
            ss.push(let(pv, e, l));
            Vec<Expr*> cargs;
            cargs.push(retype(nameOf(pv, l), types.ptr(types.tvoid)));
            Expr* sa = mk(EK::Addr, types.ptr(types.tvoid), l);
            sa->var = srcZti;
            cargs.push(sa);
            Expr* da = mk(EK::Addr, types.ptr(types.tvoid), l);
            da->var = dstZti;
            cargs.push(da);
            cargs.push(num((u64)(i64)-1, tintptr(), l));
            Expr* callE = cxxCallDirectFn(dcFn, cargs, l);
            Expr* res = select(isTrue(nameOf(pv, l)), retype(callE, tp), mk(EK::Null, tp, l), l);
            res->cPtrConst = ptrConst;
            return seq(ss, res);
          }
        }
      }
      Expr* r = retype(e, tp);
      r->cPtrConst = ptrConst;
      return r;
    }
    // static_cast
    if (t->plain()->kind == Type::Struct && e->ty->plain() != t->plain()) {
      if (Expr* cv = cxxTryConvCtor(e, (CStruct*)t->plain()->sd, true, l))
        return cv;
    }
    if (e->ty->plain()->kind == Type::Struct && e->ty->plain() != t->plain()) {
      if (Expr* cv = cxxTryConvOp(e, t->plain(), true, l))
        return cv;
    }
    if (t->plain()->kind == Type::Ptr && e->ty->plain()->kind == Type::Ptr) {
      Type *te = t->plain()->elem->plain(), *fe = e->ty->plain()->elem->plain();
      if (te->kind == Type::Struct && fe->kind == Type::Struct) {
        u64 off = 0;
        if (baseOffset((CStruct*)fe->sd, (CStruct*)te->sd, off))
          return cxxPtrAdjust(e, t->plain(), (i64)off, l, true);
        if (baseOffset((CStruct*)te->sd, (CStruct*)fe->sd, off))
          return cxxPtrAdjust(e, t->plain(), -(i64)off, l, true);
      }
    }
    Expr* r = cast(e, t);
    if (r == e && !esc && (getExprEnum(e) || (e->k == EK::Int && e->sym))) {
      r = mk(EK::Cast, t->plain(), l);
      r->a = e;
    }
    r->cRank = rk;
    r->cPtrConst = ptrConst;
    if (esc)
      setExprEnum(r, esc->name);
    return r;
  }
  void cxxNamespace() {
    bool isInline = acceptKey(K_inline);
    at++;  // consume 'namespace'
    attributes();
    bool isAnon = k() == T_LBRACE;
    Sym nm = isAnon ? strtab.internf("_A%u", anonNsCount++) : ident("a namespace name");
    attributes();
    // Namespace alias: namespace foo = bar::baz;
    if (!isAnon && accept(T_ASSIGN)) {
      CxxScope* sc = nullptr;
      u32 nextOff = 0;
      if (peekScopePrefix(0, sc, nextOff))
        at += nextOff;
      Sym tnm = ident("a namespace name");
      CxxScope* target = sc ? cxxLookupScopeIn(sc, tnm) : cxxLookupScope(tnm);
      if (target)
        curNs->subNs.set(nm, target);
      expect(T_SEMI);
      return;
    }
    CxxScope* saved = curNs;
    auto pushNs = [&](Sym name, bool anon, bool inl) {
      CxxScope* ns = getOrMakeNs(curNs, name, anon);
      if (inl)
        ns->isInline = true;
      if (anon || inl) {
        bool seen = false;
        for (CxxScope* u : curNs->usedNs)
          seen |= u == ns;
        if (!seen)
          curNs->usedNs.push(ns);
      }
      curNs = ns;
    };
    pushNs(nm, isAnon, isInline);
    // C++17 nested namespace: namespace a::b::inline c { ... }
    while (!isAnon && accept(C_DCOLON)) {
      bool subInl = acceptKey(K_inline);
      Sym subNm = ident("a namespace name");
      attributes();
      pushNs(subNm, false, subInl);
    }
    expect(T_LBRACE);
    while (at < toks.n && !accept(T_RBRACE))
      if (!accept(T_SEMI))
        declaration(nullptr);
    curNs = saved;
  }
  void cxxUsing(Vec<Stmt*>* out) {
    Loc l = loc();
    at++;  // consume 'using'
    if (acceptKey(K_namespace)) {
      CxxScope* sc = nullptr;
      u32 nextOff = 0;
      if (peekScopePrefix(0, sc, nextOff))
        at += nextOff;
      Sym nm = ident("a namespace name");
      CxxScope* target = sc ? cxxLookupScopeIn(sc, nm) : cxxLookupScope(nm);
      if (!target)
        cError(l, "unknown namespace '%s'", S(nm));
      expect(T_SEMI);
      if (out)
        blockUsedNs.push(makePair(depth, target));
      else
        curNs->usedNs.push(target);
      return;
    }
    if (acceptKey(K_enum)) {
      CxxScope* esc = nullptr;
      u32 nextOff = 0;
      if (peekScopePrefix(0, esc, nextOff))
        at += nextOff;
      Sym enm = ident("an enum name");
      expect(T_SEMI);
      Ent* te = esc ? cxxLookupInScope(esc, enm, true) : cxxLookupTag(enm);
      if (!te)
        te = esc ? cxxLookupInScope(esc, enm, false) : cxxLookupName(enm);
      CxxScope* enumSc = te ? te->enumScope : nullptr;
      if (!enumSc)
        cError(l, "'%s' is not an enum", S(enm));
      CxxScope* dst = curClass ? curClass->scope : curNs;
      for (const auto& sl : enumSc->entries.tab) {
        if (!sl.key || !sl.val || sl.val->k != Ent::Enum)
          continue;
        Sym s = sl.key - 1;
        if (out) {
          if (names.n <= s)
            names.resize(s + 1);
          undo.push(Undo{s, false, names[s]});
          names[s] = sl.val;
        } else {
          dst->setEnt(s, sl.val);
        }
      }
      return;
    }
    // Type alias: using Alias = Type;
    if (k() == T_IDENT && !key() && (k(1) == T_ASSIGN || (k(1) == T_LBRACK && k(2) == T_LBRACK))) {
      Sym alias = toks[at++].s;
      attributes();
      expect(T_ASSIGN);
      u8 rk = 0;
      bool isRef = false, isCnst = false, isRvalRef = false, ptrCnst = false;
      CxxScope* esc = nullptr;
      Type* ty = typeName_(&rk, &isRef, &isCnst, &isRvalRef, &ptrCnst, &esc, true);
      expect(T_SEMI);
      Ent* td = nullptr;
      if (curClass) {
        td = A.make<Ent>();
        td->k = Ent::Typedef;
        td->ty = ty;
        td->cnst = isCnst;
        td->ptrConst = ptrCnst;
        td->isRef = isRef;
        td->isRvalRef = isRvalRef;
        td->rank = rk;
        td->enumScope = esc;
        td->depth = depth;
        td->loc = l;
        curClass->scope->setEnt(alias, td);
      } else if (!out && curNs != globalNs) {
        td = A.make<Ent>();
        td->k = Ent::Typedef;
        td->ty = ty;
        td->cnst = isCnst;
        td->ptrConst = ptrCnst;
        td->isRef = isRef;
        td->isRvalRef = isRvalRef;
        td->rank = rk;
        td->enumScope = esc;
        td->depth = depth;
        td->loc = l;
        curNs->setEnt(alias, td);
      } else {
        td = bind(alias, Ent::Typedef, ty, l);
        td->cnst = isCnst;
        td->ptrConst = ptrCnst;
        td->isRef = isRef;
        td->isRvalRef = isRvalRef;
        td->rank = rk;
        td->enumScope = esc;
        if (!out)
          cxxRecordScope(alias, td, false);
      }
      return;
    }
    // using [::] scope::name;
    CxxScope* sc = nullptr;
    u32 nextOff = 0;
    if (!peekScopePrefix(0, sc, nextOff))
      cError(l, "expected qualified name in 'using' declaration");
    at += nextOff;
    Sym nm = 0;
    if (key() == K_operator) {
      if (isType(1)) {
        at++;
        typeName_();
        expect(T_SEMI);
        return;
      }
      nm = parseOperatorName();
    } else {
      nm = ident("a name");
    }
    expect(T_SEMI);
    bool isBaseCtor = sc->isClass && sc->cls && sc->cls->name == nm;
    if (!isBaseCtor && sc->isClass && sc->cls) {
      if (Ent* te = cxxLookupName(nm); te && te->k == Ent::Typedef && te->ty && te->ty->plain() == sc->cls->ty)
        isBaseCtor = true;
    }
    if (curClass && isBaseCtor) {
      // C++11 inheriting constructors: using Base::Base;
      CStruct* base = sc->cls;
      for (CxxFunc* bc : base->ctors) {
        if (bc == base->copyCtor || bc == base->moveCtor)
          continue;
        curClass->ctors.push(bc);
        curClass->hasUserCtor = true;
        if (bc == base->defCtor && !curClass->defCtor)
          curClass->defCtor = bc;
      }
      for (CxxFuncTmpl* bt : base->ctorTmpls) {
        curClass->ctorTmpls.push(bt);
        curClass->hasUserCtor = true;
      }
      return;
    }
    Ent* e = cxxLookupInScope(sc, nm, false);
    Ent* t = cxxLookupInScope(sc, nm, true);
    if (!e && !t && sc == globalNs) {
      e = get(names, nm);
      t = get(tags, nm);
    }
    if (!e && !t) {
      if (sc->isClass && sc->cls) {
        Vec<const Member_*> path;
        if (findMember(sc->cls->ty, nm, path))
          return;
      }
      cError(l, "'%s' not found in scope", S(nm));
    }
    if (out) {
      if (e) {
        if (names.n <= nm)
          names.resize(nm + 1);
        undo.push(Undo{nm, false, names[nm]});
        Ent* le = A.make<Ent>(*e);
        le->depth = depth;
        names[nm] = le;
      }
      if (t) {
        if (tags.n <= nm)
          tags.resize(nm + 1);
        undo.push(Undo{nm, true, tags[nm]});
        tags[nm] = t;
      }
    } else {
      CxxScope* dst = curClass ? curClass->scope : curNs;
      if (e) {
        if (e->k == Ent::Overload) {
          Ent* ov = cxxEnsureOverloadEnt(dst, nm, l);
          if (e->overloads)
            for (CxxFunc* cf : *e->overloads) {
              bool dup = false;
              for (CxxFunc* ex : *ov->overloads)
                if (ex == cf)
                  dup = true;
              if (!dup)
                ov->overloads->push(cf);
            }
          if (e->ftmpls) {
            if (!ov->ftmpls)
              ov->ftmpls = A.make<Vec<CxxFuncTmpl*>>();
            for (CxxFuncTmpl* ft : *e->ftmpls) {
              bool dup = false;
              for (CxxFuncTmpl* ex : *ov->ftmpls)
                if (ex == ft)
                  dup = true;
              if (!dup)
                ov->ftmpls->push(ft);
            }
          }
        } else {
          dst->setEnt(nm, e);
          if (dst == globalNs) {
            if (names.n <= nm)
              names.resize(nm + 1);
            undo.push(Undo{nm, false, names[nm]});
            names[nm] = e;
          }
        }
      }
      if (t) {
        dst->setTag(nm, t);
        if (dst == globalNs) {
          if (tags.n <= nm)
            tags.resize(nm + 1);
          undo.push(Undo{nm, true, tags[nm]});
          tags[nm] = t;
        }
      }
    }
  }
  void cxxExternC() {
    at++;  // consume 'extern'
    Expr* s = string();
    std::string_view lang = S(s->sym);
    if (lang != "C" && lang != "C++")
      cError(s->loc, "unsupported linkage specification '%s'", S(s->sym));
    bool isC = lang == "C";
    u32 savedExtC = externCDepth;
    externCDepth = isC ? savedExtC + 1 : 0;
    if (accept(T_LBRACE)) {
      while (at < toks.n && !accept(T_RBRACE))
        if (!accept(T_SEMI))
          declaration(nullptr);
    } else {
      bool savedExtDecl = inExternCDecl;
      inExternCDecl = true;
      declaration(nullptr);
      inExternCDecl = savedExtDecl;
    }
    externCDepth = savedExtC;
  }
  bool cxxHasTopSemiInParen() const {
    u32 i = at, par = 0, brk = 0, brc = 0;
    while (i < toks.n) {
      u16 tk = toks[i].k;
      if (tk == T_LPAREN)
        par++;
      else if (tk == T_RPAREN) {
        if (par == 0)
          return false;
        par--;
      } else if (tk == T_LBRACK)
        brk++;
      else if (tk == T_RBRACK && brk > 0)
        brk--;
      else if (tk == T_LBRACE)
        brc++;
      else if (tk == T_RBRACE && brc > 0)
        brc--;
      else if (tk == T_SEMI && par == 0 && brk == 0 && brc == 0)
        return true;
      i++;
    }
    return false;
  }
  void cxxSkipStmt() {
    attributes();
    if (k() == T_LBRACE) {
      skipBraces();
      return;
    }
    if (key() == K_if) {
      at++;
      if (key() == K_constexpr)
        at++;
      if (k() == T_LPAREN)
        skipParens();
      cxxSkipStmt();
      if (acceptKey(K_else))
        cxxSkipStmt();
      return;
    }
    if (key() == K_for || key() == K_while || key() == K_switch) {
      at++;
      if (k() == T_LPAREN)
        skipParens();
      cxxSkipStmt();
      return;
    }
    if (key() == K_do) {
      at++;
      cxxSkipStmt();
      if (acceptKey(K_while) && k() == T_LPAREN)
        skipParens();
      accept(T_SEMI);
      return;
    }
    while (at < toks.n && k() != T_SEMI && k() != T_RBRACE)
      if (k() == T_LPAREN)
        skipParens();
      else if (k() == T_LBRACE)
        skipBraces();
      else
        at++;
    accept(T_SEMI);
  }
  u32 cxxFindRangeColon() const {
    u32 i = at, par = 0, brk = 0, brc = 0, qm = 0;
    while (i < toks.n) {
      u16 tk = toks[i].k;
      if (tk == T_LPAREN)
        par++;
      else if (tk == T_RPAREN) {
        if (par == 0)
          return 0;
        par--;
      } else if (tk == T_LBRACK)
        brk++;
      else if (tk == T_RBRACK && brk > 0)
        brk--;
      else if (tk == T_LBRACE)
        brc++;
      else if (tk == T_RBRACE && brc > 0)
        brc--;
      else if (par == 0 && brk == 0 && brc == 0) {
        if (tk == T_SEMI)
          return 0;
        if (tk == C_QUEST)
          qm++;
        else if (tk == T_COLON) {
          if (qm)
            qm--;
          else
            return i;
        }
      }
      i++;
    }
    return 0;
  }
  void cxxRangeFor(const Loc& l, u32 colonPos, Vec<Stmt*>& out) {
    u32 declStart = at;
    at = colonPos + 1;
    Vec<Stmt*> ss;
    Expr* rng = nullptr;
    if (accept(T_LBRACE)) {
      Vec<Expr*> elems;
      if (k() != T_RBRACE)
        do {
          if (k() == T_RBRACE)
            break;
          elems.push(rv(assignment()));
        } while (accept(T_COMMA));
      expect(T_RBRACE);
      Type* ety = elems.n ? elems[0]->ty->plain() : types.ti32;
      u8 elemRank = elems.n ? elems[0]->cRank : 0;
      bool elemPtrConst = false;
      Sym elemEnum = elems.n ? getExprEnum(elems[0]) : 0;
      for (u32 i = 0; i < elems.n; i++) {
        elemPtrConst |= elems[i]->cPtrConst;
        elems[i] = convert(elems[i], ety, "range initializer");
      }
      Type* arrTy = types.array(ety, elems.n);
      Expr* lit = mk(EK::ArrayLit, arrTy, l);
      lit->args = A.slice(elems);
      Var* arr = newVar(strtab.internf("__rlist_%u", statics++), arrTy, l);
      arr->mem = true;
      ss.push(let(arr, lit, l));
      rng = nameOf(arr, l);
      rng->cRank = elemRank;
      rng->cPtrConst = elemPtrConst;
      if (elemEnum)
        setExprEnum(rng, elemEnum);
    } else {
      rng = expr();
    }
    expect(T_RPAREN);
    u32 bodyStart = at;
    u32 mark = enter();
    Type* rty = rng->ty->plain();
    Expr* rObj = nullptr;
    bool rConst = rng->cConst;
    if (isLval(rng)) {
      if (rty->kind == Type::Array) {
        rObj = rng;
      } else {
        Var* rp = newVar(strtab.internf("__rng_%u", statics++), types.ptr(rty), l);
        ss.push(let(rp, addrOf(rng, types.ptr(rty)), l));
        rObj = deref(nameOf(rp, l), l);
        rObj->cConst = rConst;
      }
    } else {
      Var* rv_ = newVar(strtab.internf("__rng_%u", statics++), rty, l);
      rv_->mem = true;
      ss.push(let(rv_, rv(rng), l));
      rObj = nameOf(rv_, l);
      rObj->cConst = rConst;
    }
    Expr *beginE = nullptr, *endE = nullptr;
    if (rty->kind == Type::Array) {
      beginE = rv(rObj);
      endE = advance(beginE, num(rty->len, tintptr(), l), false, l);
    } else if (rty->kind == Type::Struct) {
      CStruct* rcs = (CStruct*)rty->sd;
      auto callMem = [&](const char* mname) -> Expr* {
        Sym ms = strtab.intern(mname);
        Vec<CxxFunc*> mcands;
        Vec<CxxFuncTmpl*> mftmpls;
        cxxCollectMethods(rcs, ms, mcands, &mftmpls);
        if (mcands.n || mftmpls.n) {
          Vec<Expr*> none;
          Vec<bool> nl, nc;
          Vec<CxxTmplArg> ne;
          CxxFunc* cf = cxxResolveCall(mcands, mftmpls, ne, false, none, nl, nc, l, mname, false, rConst);
          return cxxCallFunc(cf, addrOf(rObj, types.ptr(rty)), none, l);
        }
        Vec<CxxFunc*> fcands;
        Vec<CxxFuncTmpl*> fftmpls;
        cxxCollectFreeOps(ms, rty, nullptr, fcands, &fftmpls);
        Vec<Expr*> fargs;
        fargs.push(rObj);
        Vec<bool> fl, fc;
        fl.push(true);
        fc.push(rConst);
        Vec<CxxTmplArg> ne;
        CxxFunc* cf = cxxResolveCall(fcands, fftmpls, ne, false, fargs, fl, fc, l, mname, false);
        return cxxCallFunc(cf, nullptr, fargs, l);
      };
      beginE = callMem("begin");
      endE = callMem("end");
    } else {
      cError(l, "cannot iterate over type %s in range-based for", tn(rty));
    }
    Type* itTy = beginE->ty->plain();
    Var* itV = newVar(strtab.internf("__it_%u", statics++), itTy, l);
    Var* endV = newVar(strtab.internf("__end_%u", statics++), endE->ty->plain(), l);
    if (itTy->kind == Type::Struct) {
      itV->mem = true;
      endV->mem = true;
    }
    ss.push(let(itV, rv(beginE), l));
    ss.push(let(endV, rv(endE), l));
    Stmt* loop = mkS(SK::While, l);
    loop->e = isTrue(binary(T_NE, nameOf(itV, l), nameOf(endV, l), l));
    // Step: ++it
    if (itTy->kind == Type::Struct) {
      Expr* inc = cxxTryUnaryOp("operator++", nameOf(itV, l), false, l);
      if (!inc)
        cError(l, "iterator type %s has no operator++", tn(itTy));
      loop->else_ = effect(inc);
    } else {
      loop->else_ = store(nameOf(itV, l), advance(nameOf(itV, l), num(1, tintptr(), l), false, l));
    }
    // Loop body: bind loop variable from *it, then parse body
    u32 bodyMark = enter();
    Vec<Stmt*> lb;
    Expr* elemE = nullptr;
    if (itTy->kind == Type::Struct) {
      elemE = cxxTryUnaryOp("operator*", nameOf(itV, l), false, l);
      if (!elemE)
        cError(l, "iterator type %s has no operator*", tn(itTy));
    } else {
      elemE = deref(nameOf(itV, l), l);
      elemE->cRank = beginE->cRank;
      if (rty->kind == Type::Array) {
        elemE->cConst = rObj->cConst;
        elemE->cPtrConst = rObj->cPtrConst;
        if (Sym es = getExprEnum(rObj))
          setExprEnum(elemE, es);
      } else {
        elemE->cConst = beginE->cPtrConst;
        if (Sym es = getExprEnum(beginE))
          setExprEnum(elemE, es);
      }
    }
    // Parse loop variable declaration at [declStart, colonPos)
    at = declStart;
    Spec sp;
    specifiers(sp);
    bool sbDone = false;
    if (sp.isAuto) {
      u32 sbSave = at;
      bool sbRef = false;
      if (accept(T_ANDAND) || accept(T_AMP))
        sbRef = true;
      if (accept(T_LBRACK)) {
        Vec<Sym> bnames;
        do {
          bnames.push(ident("structured binding name"));
        } while (accept(T_COMMA));
        expect(T_RBRACK);
        cxxStructuredBinding(bnames, elemE, sbRef, sp.cnst, l, lb);
        sbDone = true;
      } else {
        at = sbSave;
      }
    }
    if (!sbDone) {
      Declor d;
      declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
      if (sp.isAuto) {
        Type* ety = elemE->ty->plain();
        if (d.isRef) {
          if (d.isRvalRef && isLval(elemE))
            d.isRvalRef = false;
          d.cnst |= elemE->cConst;
          d.ptrConst |= elemE->cPtrConst;
          d.ty = ety;
        } else {
          d.ty = ety->kind == Type::Array ? types.ptr(ety->elem) : ety;
        }
      }
      auto setEntMeta = [&](Ent* e) {
        if (sp.isAuto) {
          e->ptrConst = d.ptrConst || elemE->cPtrConst;
          e->rank = elemE->cRank;
          e->enumName = getExprEnum(elemE);
          if (!e->enumName && elemE->k == EK::Int && elemE->sym)
            e->enumName = elemE->sym;
        } else {
          e->ptrConst = d.ptrConst || (sp.ptrConst && d.ty == sp.ty);
          if (d.ty == sp.ty ||
              ((d.ty->kind == Type::Ptr || d.ty->kind == Type::Array) && sp.ty && d.ty->elem->plain() == sp.ty->plain())) {
            e->rank = sp.rank;
            e->enumScope = sp.enumScope;
          }
        }
      };
      if (d.isRef) {
        Expr* rptr = cxxBindRef(elemE, d.ty, d.cnst, lb, d.loc, d.isRvalRef, true);
        Var* v = newVar(d.name, types.ptr(d.ty->plain()), d.loc);
        v->mut = false;
        Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
        e->var = v;
        e->isRef = true;
        e->isRvalRef = d.isRvalRef;
        e->cnst = d.cnst;
        setEntMeta(e);
        lb.push(let(v, rptr, d.loc));
      } else {
        Var* v = newVar(d.name, d.ty, d.loc);
        v->mut = !d.cnst;
        Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
        e->var = v;
        e->cnst = d.cnst;
        setEntMeta(e);
        if (d.ty->plain()->kind == Type::Struct) {
          CStruct* cs = (CStruct*)d.ty->plain()->sd;
          v->mem = true;
          lb.push(let(v, nullptr, d.loc));
          if (elemE->ty->plain() == cs->ty && !cs->copyCtor && !cs->moveCtor) {
            lb.push(store(nameOf(v, d.loc), rv(elemE)));
          } else {
            Vec<Expr*> cargs;
            cargs.push(elemE);
            cxxConstruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), cargs, d.loc, lb);
          }
          if (cs->dtorFn) {
            Stmt* def = mkS(SK::Defer, d.loc);
            def->then_ = cxxDestruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), d.loc, false);
            lb.push(def);
          }
        } else {
          lb.push(let(v, convert(elemE, d.ty, "range-for element"), d.loc));
        }
      }
    }
    at = bodyStart;
    ctl.push(nullptr);
    lb.push(one());
    ctl.pop();
    leave(bodyMark);
    Stmt* bodyBlk = mkS(SK::Block, l);
    bodyBlk->body = A.slice(lb);
    loop->then_ = bodyBlk;
    leave(mark);
    ss.push(loop);
    Stmt* outerBlk = mkS(SK::Block, l);
    outerBlk->body = A.slice(ss);
    out.push(outerBlk);
  }
  void cxxParseArgList(Vec<Expr*>& args, Vec<bool>* lv, Vec<bool>* cs, u16 endTok) {
    if (k() == endTok)
      return;
    do {
      if (k() == endTok)
        break;
      u32 argStart = at;
      u32 scan = at, par = 0, ang = 0;
      u32 ellPos = 0;
      while (scan < toks.n) {
        u16 tk = toks[scan].k;
        if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
          par++;
        else if (tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE) {
          if (par == 0)
            break;
          par--;
        } else if (par == 0) {
          if (tk == T_LT)
            ang++;
          else if (tk == T_GT && ang > 0)
            ang--;
          else if (tk == T_SHR && ang > 0)
            ang = ang >= 2 ? ang - 2 : 0;
          else if (tk == T_COMMA && ang == 0)
            break;
          else if (tk == T_ELLIPSIS && ang == 0 && scan + 1 < toks.n &&
                   (toks[scan + 1].k == T_COMMA || toks[scan + 1].k == endTok)) {
            ellPos = scan;
            break;
          }
        }
        scan++;
      }
      if (ellPos) {
        Vec<Pair<Sym, Ent*>> packs;
        i32 packLen = -1;
        for (u32 j = argStart; j < ellPos; j++) {
          if (toks[j].k != T_IDENT)
            continue;
          Sym s = toks[j].s;
          Ent* e = cxxLookupName(s);
          if (!e || (e->k != Ent::Pack && e->k != Ent::ValPack))
            continue;
          bool dup = false;
          for (const auto& p : packs)
            if (p.first == s)
              dup = true;
          if (!dup) {
            packs.push(makePair(s, e));
            i32 n = e->k == Ent::Pack ? (e->packElems ? (i32)e->packElems->n : 0)
                                      : (e->valPack ? (i32)e->valPack->n : 0);
            if (packLen < 0)
              packLen = n;
          }
        }
        if (packLen < 0)
          cError(toks[ellPos].loc, "pack expansion contains no parameter packs");
        for (i32 idx = 0; idx < packLen; idx++) {
          u32 mark = enter();
          for (const auto& p : packs) {
            if (p.second->k == Ent::Pack) {
              cxxBindTmplArg(p.first, (*p.second->packElems)[idx], toks[argStart].loc);
            } else {
              Ent* elem = (*p.second->valPack)[idx];
              if (names.n <= p.first)
                names.resize(p.first + 1);
              undo.push(Undo{p.first, false, names[p.first]});
              names[p.first] = elem;
            }
          }
          at = argStart;
          Expr* a = assignment();
          leave(mark);
          if (lv)
            lv->push(isLval(a) || (a->k == EK::Name && a->fn));
          if (cs)
            cs->push((bool)a->cConst);
          args.push(a);
        }
        at = ellPos + 1;
      } else if (k() == T_LBRACE) {
        Loc bl = loc();
        u32 bs = at;
        skipBraces();
        Expr* a = mk(EK::Block, types.tvoid, bl);
        a->ival = bs;
        if (lv)
          lv->push(false);
        if (cs)
          cs->push(false);
        args.push(a);
      } else {
        Expr* a = assignment();
        if (lv)
          lv->push(isLval(a));
        if (cs)
          cs->push((bool)a->cConst);
        args.push(a);
      }
    } while (accept(T_COMMA));
  }
  struct LamCap {
    Sym name = 0;
    bool byRef = false;
    bool isThis = false;
    Type* ty = nullptr;
    bool cnst = false;
    bool ptrConst = false;
    u8 rank = 0;
    CxxScope* enumScope = nullptr;
    Expr* initExpr = nullptr;
  };
  Expr* cxxLambdaExpr(const Loc& l) {
    expect(T_LBRACK);
    u8 defCap = 0;  // 0=none, 1=val (=), 2=ref (&)
    Vec<LamCap> caps;
    CStruct* encClass = (curClass && curClass->lamOuterClass) ? curClass->lamOuterClass : curClass;
    auto makeThisCap = [&]() {
      LamCap lc;
      lc.name = strtab.intern("__this");
      lc.isThis = true;
      lc.initExpr = (curClass && curClass->lamOuterClass) ? cxxOuterThis(l) : nameOf(thisVar, l);
      lc.ty = lc.initExpr->ty;
      caps.push(lc);
    };
    auto hasCap = [&](Sym s) {
      for (const LamCap& c : caps)
        if (c.name == s)
          return true;
      return false;
    };
    if (k() != T_RBRACK) {
      if (accept(T_ASSIGN)) {
        defCap = 1;
        accept(T_COMMA);
      } else if (accept(T_AMP)) {
        if (k() == T_RBRACK || k() == T_COMMA) {
          defCap = 2;
          accept(T_COMMA);
        } else {
          // [&x] explicit ref capture
          at--;
        }
      }
      while (k() != T_RBRACK && k() != T_EOF) {
        bool byRef = accept(T_AMP);
        if (acceptKey(K_this)) {
          if (!thisVar)
            cError(l, "'this' captured outside member function");
          if (!hasCap(strtab.intern("__this")))
            makeThisCap();
        } else {
          Sym nm = ident("capture name");
          LamCap lc;
          lc.name = nm;
          lc.byRef = byRef;
          if (accept(T_ASSIGN)) {
            lc.initExpr = assignment();
            lc.ty = lc.initExpr->ty->plain();
          } else {
            Ent* e = get(names, nm);
            if (!e || e->k != Ent::Var_)
              cError(l, "cannot capture '%s'", S(nm));
            lc.ty = e->ty->plain();
            lc.cnst = e->cnst;
            lc.ptrConst = e->ptrConst;
            lc.rank = e->rank;
            lc.enumScope = e->enumScope;
            u64 loff = 0;
            if (curClass && curClass->isLambda && thisVar && cxxFindField(curClass, nm, loff))
              lc.initExpr = member(nameOf(thisVar, l), nm, l);
            else
              lc.initExpr = use(e, nm, l);
          }
          caps.push(lc);
        }
        if (!accept(T_COMMA))
          break;
      }
    }
    expect(T_RBRACK);
    // Optional C++20 explicit template parameter list: [&]<typename... Ts>(...)
    Vec<CxxTmplParam> lamTParams;
    bool isGeneric = false;
    if (k() == T_LT) {
      parseTemplateParams(lamTParams);
      isGeneric = true;
    }
    // Optional parameter list
    u32 paramStart = 0, paramEnd = 0;
    u32 genParamCount = 0;
    Vec<Param_> params;
    Vec<Type*> paramTys;
    if (accept(T_LPAREN)) {
      paramStart = at;
      u32 scan = at, par = 0;
      while (scan < toks.n && (par || toks[scan].k != T_RPAREN)) {
        if (toks[scan].k == T_LPAREN)
          par++;
        else if (toks[scan].k == T_RPAREN)
          par--;
        else if (par == 0 && toks[scan].k == T_IDENT && toks[scan].s < kw.n && kw[toks[scan].s] == K_auto)
          isGeneric = true;
        scan++;
      }
      paramEnd = scan;
      if (isGeneric) {
        // Count comma-separated parameters
        if (paramStart < paramEnd) {
          genParamCount = 1;
          u32 p2 = 0;
          for (u32 j = paramStart; j < paramEnd; j++)
            if (toks[j].k == T_LPAREN)
              p2++;
            else if (toks[j].k == T_RPAREN && p2 > 0)
              p2--;
            else if (p2 == 0 && toks[j].k == T_COMMA)
              genParamCount++;
        }
        at = paramEnd;
        expect(T_RPAREN);
      } else {
        if (k() != T_RPAREN) {
          do {
            Spec psp;
            specifiers(psp);
            Declor pd;
            paramDeclarator(psp.ty, psp.cnst, pd, psp.isRef, psp.isRvalRef);
            Type* pt = pd.ty;
            if (!pd.isRef)
              pt = pt->kind == Type::Array ? types.ptr(pt->elem) : isFnType(pt) ? pt->elem
                                                                                : pt;
            u32 defStart = 0, defEnd = 0;
            if (accept(T_ASSIGN)) {
              defStart = at;
              u32 par = 0, brc = 0, brk = 0;
              while (at < toks.n) {
                u16 tk = k();
                if (tk == T_LPAREN)
                  par++;
                else if (tk == T_RPAREN) {
                  if (par == 0 && brc == 0 && brk == 0)
                    break;
                  if (par)
                    par--;
                } else if (tk == T_LBRACE)
                  brc++;
                else if (tk == T_RBRACE && brc)
                  brc--;
                else if (tk == T_LBRACK)
                  brk++;
                else if (tk == T_RBRACK && brk)
                  brk--;
                else if (tk == T_COMMA && par == 0 && brc == 0 && brk == 0)
                  break;
                at++;
              }
              defEnd = at;
            }
            params.push(Param_{pd.name, pt, pd.loc, pt == psp.ty ? psp.rank : (u8)0, pd.isRef, pd.isRvalRef, pd.cnst,
                               pd.ptrConst, defStart, defEnd, 0});
            paramTys.push(pd.isRef ? types.ptr(pt->plain()) : pt->plain());
          } while (accept(T_COMMA));
        }
        expect(T_RPAREN);
      }
    }
    bool isMut = false;
    while (key() == K_mutable || key() == K_constexpr || key() == K_consteval || key() == K_noexcept) {
      if (key() == K_mutable)
        isMut = true;
      else if (key() == K_noexcept) {
        at++;
        if (k() == T_LPAREN)
          skipParens();
        continue;
      }
      at++;
    }
    Type* retTy = nullptr;
    bool retRef = false, retConst = false, retRval = false, retAuto = false;
    if (accept(C_ARROW)) {
      retTy = typeName_(nullptr, &retRef, &retConst, &retRval, nullptr, nullptr, true, &retAuto);
      if (retAuto && retTy->plain() == types.tvoid)
        retTy = nullptr;
    }
    u32 bodyTok = at;
    skipBraces();
    u32 bodyEnd = at;

    // Implicit captures for [=] or [&]
    if (defCap != 0) {
      if (thisVar && encClass && !hasCap(strtab.intern("__this")))
        makeThisCap();
      for (u32 j = bodyTok; j < bodyEnd; j++) {
        if (toks[j].k == T_IDENT && toks[j].s < kw.n && kw[toks[j].s] == K_this) {
          if (thisVar && !hasCap(strtab.intern("__this")))
            makeThisCap();
          continue;
        }
        if (toks[j].k != T_IDENT)
          continue;
        if (j > bodyTok && (toks[j - 1].k == T_DOT || toks[j - 1].k == C_ARROW || toks[j - 1].k == C_DCOLON))
          continue;
        Sym s = toks[j].s;
        if (s < kw.n && kw[s])
          continue;
        if (hasCap(s))
          continue;
        // Skip parameter names of this lambda
        bool isPar = false;
        for (const Param_& p : params)
          if (p.name == s)
            isPar = true;
        if (isPar)
          continue;
        Ent* e = get(names, s);
        if (e && e->k == Ent::ValPack && e->valPack) {
          for (Ent* pe : *e->valPack) {
            if (!pe || pe->k != Ent::Var_ || pe->depth == 0 || !pe->var || pe->var->global || !pe->var->name)
              continue;
            Sym fsym = pe->var->name;
            if (hasCap(fsym))
              continue;
            LamCap lc;
            lc.name = fsym;
            lc.byRef = defCap == 2;
            lc.ty = pe->ty->plain();
            lc.cnst = pe->cnst;
            lc.ptrConst = pe->ptrConst;
            lc.rank = pe->rank;
            lc.enumScope = pe->enumScope;
            u64 loff = 0;
            if (curClass && curClass->isLambda && thisVar && cxxFindField(curClass, fsym, loff))
              lc.initExpr = member(nameOf(thisVar, l), fsym, l);
            else
              lc.initExpr = use(pe, fsym, l);
            caps.push(lc);
          }
          continue;
        }
        if (e && e->k == Ent::Var_ && e->depth > 0 && e->var && !e->var->global) {
          LamCap lc;
          lc.name = s;
          lc.byRef = defCap == 2;
          lc.ty = e->ty->plain();
          lc.cnst = e->cnst;
          lc.ptrConst = e->ptrConst;
          lc.rank = e->rank;
          lc.enumScope = e->enumScope;
          u64 loff = 0;
          if (curClass && curClass->isLambda && thisVar && cxxFindField(curClass, s, loff))
            lc.initExpr = member(nameOf(thisVar, l), s, l);
          else
            lc.initExpr = use(e, s, l);
          caps.push(lc);
        }
      }
    }

    // Create anonymous closure struct
    CStruct* lam = A.make<CStruct>();
    lam->name = strtab.internf("__lambda_%u", statics++);
    lam->loc = l;
    lam->isLambda = true;
    Type* lamTy = types.A.make<Type>();
    lamTy->kind = Type::Struct;
    lamTy->sd = lam;
    lam->ty = lamTy;
    lam->scope = A.make<CxxScope>();
    lam->scope->name = lam->name;
    lam->scope->isClass = true;
    lam->scope->cls = lam;
    lam->scope->parent = curClass ? curClass->scope : curNs;

    for (const LamCap& lc : caps) {
      Member_ mb;
      mb.name = lc.name;
      mb.loc = l;
      mb.ty = lc.byRef ? types.ptr(lc.ty->plain()) : lc.ty->plain();
      mb.isRef = lc.byRef;
      mb.isConst = lc.cnst;
      mb.ptrConst = lc.ptrConst;
      mb.rank = lc.rank;
      mb.enumScope = lc.enumScope;
      lam->members.push(mb);
    }
    layoutStruct(lam, false);
    if (encClass)
      lam->lamOuterClass = encClass;
    for (u32 ci = 0; ci < caps.n; ci++) {
      if (caps[ci].byRef)
        lam->members[ci].ty = caps[ci].ty->plain();
      if (caps[ci].isThis && encClass) {
        lam->lamHasThis = true;
        lam->lamThisOff = lam->members[ci].off;
        lam->lamOuterThisConst = (curClass && curClass->lamOuterClass) ? curClass->lamOuterThisConst : thisConst;
      }
    }
    if (!lam->size)
      lam->size = 1;
    lam->state = 2;
    if (caps.n) {
      bool needLamDtor = false;
      for (const Member_& mb : lam->members)
        if (!mb.isRef && cxxNeedsMemberDtor(mb.ty->plain()))
          needLamDtor = true;
      if (needLamDtor) {
        CxxFunc* dcf = A.make<CxxFunc>();
        dcf->name = lam->name;
        dcf->scope = lam->scope;
        dcf->owner = lam;
        dcf->member = MK_DTOR;
        dcf->retTy = types.tvoid;
        dcf->isImplicit = true;
        dcf->loc = l;
        dcf->mangled = mangleFunc(dcf);
        Vec<Type*> dps;
        dps.push(types.ptr(lamTy));
        Func* df = A.make<Func>();
        df->name = dcf->mangled;
        df->loc = l;
        df->pub = false;
        df->ty = types.fn(types.tvoid, dps);
        df->ret = types.tvoid;
        dcf->fn = df;
        lam->dtorFn = dcf;
        lam->dtor = df;
        cxxEmitDefaultedFn(lam, dcf);
        addFunc(df);
      }
      cxxSynthesizeSpecialMembers(lam);
    }

    Sym opCall = strtab.intern("operator()");
    if (isGeneric) {
      CxxFuncTmpl* ft = A.make<CxxFuncTmpl>();
      ft->name = opCall;
      ft->scope = lam->scope;
      ft->owner = lam;
      ft->isGenericLambda = true;
      ft->lamMutable = isMut;
      ft->lamRetTy = retTy;
      ft->lamRetRef = retRef;
      ft->lamRetConst = retConst;
      ft->declTok = bodyTok;
      ft->paramStartTok = paramStart;
      ft->paramEndTok = paramEnd;
      ft->endTok = bodyEnd;
      ft->loc = l;
      ft->lamExplTParams = (u8)lamTParams.n;
      for (const CxxTmplParam& tp : lamTParams)
        ft->params.push(tp);
      if (!lamTParams.n) {
        for (u32 gi = 0; gi < genParamCount; gi++) {
          CxxTmplParam tp;
          tp.isType = true;
          tp.name = strtab.internf("__lt%u", gi);
          tp.loc = l;
          ft->params.push(tp);
        }
      }
      Ent* ov = cxxEnsureOverloadEnt(lam->scope, opCall, l);
      if (!ov->ftmpls)
        ov->ftmpls = A.make<Vec<CxxFuncTmpl*>>();
      ov->ftmpls->push(ft);
    } else {
      Declor dc;
      dc.name = opCall;
      dc.loc = l;
      dc.isOp = true;
      dc.isConstMethod = !isMut;
      dc.isRef = retRef;
      dc.isRvalRef = retRval;
      dc.cnst = retConst;
      dc.params = std::move(params);
      Type* rty = retTy ? retTy : types.tvoid;
      Type* rAst = retRef ? types.ptr(rty->plain()) : rty->plain();
      dc.ty = fnTypeOf(types.fn(rAst, paramTys));
      Spec osp;
      osp.inl = true;
      CxxFunc* cf = cxxDeclareFunc(dc, osp, lam->scope, lam, MK_METHOD, 0);
      if (!retTy)
        cf->autoRet = true;
      TokPos saved = savePos();
      at = bodyTok;
      cxxDefineFunc(cf, false);
      restorePos(saved);

      // Captureless lambda: emit static thunk & conversion operator to function pointer
      if (!caps.n) {
        Type* fnPtrTy = types.fn(cf->fn->ret, paramTys);
        Func* inv = A.make<Func>();
        inv->name = strtab.internf("%s_inv", S(lam->name));
        inv->loc = l;
        inv->pub = false;
        inv->ty = fnPtrTy;
        inv->ret = cf->fn->ret;
        inv->checked = true;
        addFunc(inv);
        Func* savedFn = fn;
        fn = inv;
        Vec<Param> fps;
        Vec<Expr*> cargs;
        cargs.push(mk(EK::Null, types.ptr(lamTy), l));
        for (u32 pi = 0; pi < cf->params.n; pi++) {
          Type* pty = cf->params[pi].isRef ? types.ptr(cf->params[pi].ty->plain()) : cf->params[pi].ty->plain();
          Var* pv = newVar(strtab.internf("__p%u", pi), pty, l);
          pv->param = true;
          Param pq;
          pq.name = pv->name;
          pq.loc = l;
          pq.var = pv;
          fps.push(pq);
          cargs.push(nameOf(pv, l));
        }
        inv->params = A.slice(fps);
        Expr* call = mk(EK::Call, cf->fn->ret, l);
        call->fn = cf->fn;
        call->args = A.slice(cargs);
        addFunc(cf->fn);
        Vec<Stmt*> invBody;
        if (cf->fn->ret->kind == Type::Void) {
          invBody.push(exprStmt(call));
        } else {
          Stmt* rs = mkS(SK::Return, l);
          rs->e = call;
          invBody.push(rs);
        }
        Stmt* ib = mkS(SK::Block, l);
        ib->body = A.slice(invBody);
        inv->body = ib;
        fn = savedFn;

        // Conversion operator: operator fnPtrTy() const { return &inv; }
        Declor cdc;
        cdc.name = strtab.internf("operator %s", typeName(fnPtrTy));
        cdc.loc = l;
        cdc.isOp = true;
        cdc.isConstMethod = true;
        Vec<Type*> noParams;
        cdc.ty = fnTypeOf(types.fn(fnPtrTy, noParams));
        Spec csp;
        csp.inl = true;
        CxxFunc* conv = cxxDeclareFunc(cdc, csp, lam->scope, lam, MK_METHOD, 0);
        conv->isConvOp = true;
        conv->defined = true;
        conv->fn->pub = false;
        conv->fn->checked = true;
        addFunc(conv->fn);
        lam->convOps.push(conv);
        fn = conv->fn;
        Var* tv = newVar(strtab.intern("this"), types.ptr(lamTy), l);
        tv->param = true;
        Vec<Param> cfps;
        Param cpq;
        cpq.name = tv->name;
        cpq.loc = l;
        cpq.var = tv;
        cfps.push(cpq);
        conv->fn->params = A.slice(cfps);
        Expr* fnAddr = mk(EK::Name, fnPtrTy, l);
        fnAddr->fn = inv;
        Stmt* crs = mkS(SK::Return, l);
        crs->e = fnAddr;
        Vec<Stmt*> cbody;
        cbody.push(crs);
        Stmt* cb = mkS(SK::Block, l);
        cb->body = A.slice(cbody);
        conv->fn->body = cb;
        fn = savedFn;
      }
    }

    // Materialize closure object
    if (!caps.n)
      return zero(lamTy, l);
    Vec<Stmt*> pre;
    Var* cv = newVar(strtab.internf("__lam_%u", statics++), lamTy, l);
    cv->mem = true;
    pre.push(let(cv, nullptr, l));
    Expr* cptr = addrOf(nameOf(cv, l), types.ptr(lamTy));
    for (u32 ci = 0; ci < caps.n; ci++) {
      const Member_& mb = lam->members[ci];
      Expr* fld = field(cptr, mb.isRef ? types.ptr(mb.ty->plain()) : mb.ty, mb.off, l);
      if (caps[ci].byRef) {
        Expr* rp = cxxBindRef(caps[ci].initExpr, caps[ci].ty, caps[ci].cnst, pre, l);
        pre.push(store(fld, rp));
      } else if (mb.ty->plain()->kind == Type::Struct &&
                 (((CStruct*)mb.ty->plain()->sd)->copyCtor || ((CStruct*)mb.ty->plain()->sd)->moveCtor)) {
        Vec<Expr*> cargs;
        cargs.push(caps[ci].initExpr);
        cxxConstruct((CStruct*)mb.ty->plain()->sd, addrOf(fld, types.ptr(mb.ty->plain())), cargs, l, pre);
      } else {
        pre.push(store(fld, rv(caps[ci].initExpr)));
      }
    }
    return seq(pre, nameOf(cv, l));
  }
  // True if tokens at current position inside '(' look like 'T x = expr'
  bool isCxxCondDecl() {
    if (!cxx || !isType())
      return false;
    // Distinguish 'int(x)' functional cast from 'int x = expr'
    u32 i = 0;
    while (i < 8 && k(i) != T_EOF && k(i) != T_RPAREN && k(i) != T_SEMI) {
      if (k(i) == T_ASSIGN)
        return true;
      if (k(i) == T_LPAREN)
        return false;
      i++;
    }
    return false;
  }
  Expr* cxxCondDecl(Vec<Stmt*>& pre) {
    Spec sp;
    specifiers(sp);
    Declor d;
    declarator(sp.ty, sp.cnst, d);
    localVar(d, sp, pre);
    Ent* e = get(names, d.name);
    return isTrue(use(e, d.name, d.loc));
  }

  // --- files ---
  void file(const char* path, std::string_view defs, const Vec<const char*>& dirs,
            const Vec<const char*>& includes, bool c23, bool isCpp = false) {
    cxx = isCpp;
    curNs = globalNs;
    curClass = nullptr;
    curCxxFn = nullptr;
    thisVar = nullptr;
    externCDepth = 0;
    toks.clear();
    at = 0;
    cPreprocess(path, defs, dirs, includes, toks, c23, cxx);
    u32 mark = enter();
    while (at < toks.n)
      if (!accept(T_SEMI))
        declaration(nullptr);
    if (cxx && cxxGlobalInits.n) {
      Loc gl;
      Func* initFn = A.make<Func>();
      initFn->name = strtab.internf("__cxx_global_init_%u", statics++);
      initFn->loc = gl;
      initFn->pub = false;
      Vec<Type*> noP;
      initFn->ty = types.fn(types.tvoid, noP);
      initFn->ret = types.tvoid;
      initFn->checked = true;
      Stmt* blk = mkS(SK::Block, gl);
      blk->body = A.slice(cxxGlobalInits);
      initFn->body = blk;
      initFn->vars = std::move(cxxGlobalInitVars);
      cxxGlobalInitVars.clear();
      cxxGlobalInits.clear();
      addFunc(initFn);
      addHooks(initFn, 1, gl);
    }
    leave(mark);
    for (Extern* x : statObjs)
      finish(x);
    statObjs.clear();
  }
  void finish(Extern* x) {
    if (!x->var || (x->defined && !x->init))
      return;
    if (!x->tentative) {
      if (!x->used)
        return;
      x->var->undef = true;
    } else if (x->var->ty->kind == Type::Array && !x->var->ty->len) {
      x->var->ty = types.array(x->var->ty->elem, 1);
    } else {
      needComplete(x->var->ty, x->var->loc);
    }
    addGlobal(x->var, x->init);
  }
  void finishAll() {
    for (Extern* x : externs) {
      if (!x)
        continue;
      finish(x);
      // a static executable has no other place for them
      if (!object && !allowUndef && x->used && !x->defined && !x->tentative)
        errorAt(x->useLoc, "'%s' is not defined in the files given", S(x->name));
    }
    if (!object) {
      bool any = false;
      for (Func* f : m.funcs)
        any |= std::string_view(S(f->name)) == "main" && f->body;
      if (!any)
        errorAt(noLoc, "no 'main' function");
    }
    exitOnErrors();
  }
};

}  // namespace

void cCompile(const Vec<const char*>& paths, const Target& T, const Vec<const char*>& dirs,
              const Vec<const char*>& defines, const Vec<const char*>& includes, bool object, Module& m,
              bool allowUndef, u32 cStd, const Vec<u8>* isCxx, u32 cxxStd) {
  CParser p(T, m, object, allowUndef);
  auto mkDefs = [&](bool isCpp) {
    StrBuf d;
    cPredefine(T, d, cStd, isCpp, cxxStd);
    for (std::string_view x : defines) {
      if (x.size() > 1 && x[0] == '-') {
        d.put("- ").put(x.substr(1)).put('\n');
        continue;
      }
      size_t eq = x.find('=');
      d.put(x.substr(0, eq)).put(' ').put(eq == std::string_view::npos ? std::string_view("1") : x.substr(eq + 1)).put('\n');
    }
    return d;
  };
  StrBuf dC, dCxx;
  for (u32 i = 0; i < paths.n; i++) {
    bool isCpp = isCxx && i < isCxx->n && (*isCxx)[i] != 0;
    StrBuf& d = isCpp ? dCxx : dC;
    if (!d.size())
      d = mkDefs(isCpp);
    p.file(paths[i], d.sv(), dirs, includes, !isCpp && cStd >= 2023, isCpp);
  }
  p.finishAll();
}
