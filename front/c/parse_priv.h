// rivr - C/C++ parser internal declarations
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "c.h"
#include "codegen/target.h"
#include "comp/abi.h"
#include "comp/fold.h"
#include "comp/ir.h"
#include "front/consteval.h"
#include <errno.h>
#include <math.h>

namespace rivr_c {
bool cLibBuiltin(Sym s);  // __builtin_ and the name of a C library function

#define C_KEYWORDS(X)                                                                                                                               \
  X(auto) X(break) X(case) X(char) X(const) X(continue) X(default) X(do) X(double) X(else) X(enum) X(extern) \
  X(float) X(for) X(goto) X(if) X(inline) X(int) X(long) X(register) X(restrict) X(return) X(short) X(signed) \
  X(sizeof) X(static) X(struct) X(switch) X(typedef) X(union) X(unsigned) X(void) X(volatile) X(while) \
  X(_Alignas) X(_Alignof) X(_Bool) X(_Noreturn) X(_Static_assert) X(_Thread_local) X(_Atomic) X(_Complex) \
  X(_Generic) X(__attribute__) X(__asm__) X(__extension__) X(__typeof__) X(__builtin_offsetof) X(__builtin_va_list) \
  X(__builtin_va_start) X(__builtin_va_end) X(__builtin_va_arg) X(__builtin_va_copy) X(_Float16) X(_Float128) X(__float128) X(__real__) X(__imag__) \
  X(__int128) X(__int128_t) X(__uint128_t) X(_BitInt) X(__auto_type) X(__label__)

// C23's and C++'s
#define C23_KEYWORDS(X) \
  X(bool)               \
  X(true)               \
  X(false)              \
  X(nullptr)            \
  X(static_assert)      \
  X(constexpr)          \
  X(alignof)            \
  X(alignas)            \
  X(thread_local)       \
  X(typeof_unqual)

#define CXX_KEYWORDS(X) \
  X(class)              \
  X(public)             \
  X(private)            \
  X(protected)          \
  X(this)               \
  X(virtual)            \
  X(namespace)          \
  X(using)              \
  X(new)                \
  X(delete)             \
  X(operator)           \
  X(template)           \
  X(typename)           \
  X(explicit)           \
  X(mutable)            \
  X(friend)             \
  X(static_cast)        \
  X(reinterpret_cast)   \
  X(const_cast)         \
  X(dynamic_cast)       \
  X(typeid)             \
  X(try)                \
  X(catch)              \
  X(throw)              \
  X(consteval)          \
  X(constinit)          \
  X(decltype)           \
  X(__decltype)         \
  X(noexcept)           \
  X(char8_t)            \
  X(char16_t)           \
  X(char32_t)           \
  X(wchar_t)            \
  X(concept)            \
  X(requires)

enum Kw : u8 {
  K_NONE,
#define X(k) K_##k,
  C_KEYWORDS(X)
      K_C23_FIRST,
  C23_KEYWORDS(X)
      K_CXX_FIRST,
  CXX_KEYWORDS(X)
#undef X
};
struct KwName {
  const char* s;
  u8 k;
};
inline const KwName kwNames[] = {
#define X(k) {#k, K_##k},
    C_KEYWORDS(X)
        C23_KEYWORDS(X)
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
    {"__real", K___real__},
    {"__imag", K___imag__},
    {"__complex", K__Complex},
    {"__complex__", K__Complex}};

struct BuiltinName {
  const char* s;
  u8 bi;
  u8 bits;  // of the operand, 0 for long, 80 for long double
  bool fp;
  bool same;  // the result has the operand's type, else int
};
inline const BuiltinName builtinNames[] = {
    {"__builtin_clz", BI_CLZ, 32, false, false}, {"__builtin_clzl", BI_CLZ, 0, false, false}, {"__builtin_clzll", BI_CLZ, 64, false, false}, {"__builtin_ctz", BI_CTZ, 32, false, false}, {"__builtin_ctzl", BI_CTZ, 0, false, false}, {"__builtin_ctzll", BI_CTZ, 64, false, false}, {"__builtin_popcount", BI_POPCOUNT, 32, false, false}, {"__builtin_popcountl", BI_POPCOUNT, 0, false, false}, {"__builtin_popcountll", BI_POPCOUNT, 64, false, false}, {"__builtin_bswap16", BI_BSWAP, 16, false, true}, {"__builtin_bswap32", BI_BSWAP, 32, false, true}, {"__builtin_bswap64", BI_BSWAP, 64, false, true}, {"__builtin_sqrt", BI_SQRT, 64, true, true}, {"__builtin_sqrtf", BI_SQRT, 32, true, true}, {"__builtin_sqrtl", BI_SQRT, 80, true, true}, {"__builtin_fabs", BI_ABS, 64, true, true}, {"__builtin_fabsf", BI_ABS, 32, true, true}, {"__builtin_fabsl", BI_ABS, 80, true, true}};

struct CStruct;
struct Ent;
struct CxxScope;
struct CxxFunc;
struct CxxClassTmpl;
struct CxxFuncTmpl;
struct CxxAliasTmpl;
struct CxxVarTmpl;
struct Spec;

struct CxxVarTmpl;

struct CxxTmplParam {
  Sym name = 0;
  bool isType = true;
  bool isPack = false;
  bool isTmplTmpl = false;
  Sym depTyParam = 0;  // non-type param whose type is an earlier type param (e.g. template <typename T, T V>)
  Type* valTy = nullptr;
  bool isRef = false;
  u32 typeTok = 0;  // its type refers to parameters before it
  CxxVarTmpl* conceptTmpl = nullptr;
  u32 conceptArgsStart = 0;
  u32 defStart = 0;
  u32 defEnd = 0;
  const Vec<Sym>* defNames = nullptr;  // the parameters' where the default is of another declaration
  u32 depTypeStart = 0;
  const Vec<CxxTmplParam>* sub = nullptr;  // of a template template parameter
  Loc loc;
};

struct CxxTmplArg {
  bool isType = true;
  bool isPack = false;
  bool isTmplTmpl = false;
  Type* ty = nullptr;
  Ent* tmplEnt = nullptr;
  bool cnst = false;
  bool isRef = false;
  bool isRvalRef = false;
  i64 val = 0;
  Type* valTy = nullptr;
  Expr* obj = nullptr;          // the object or function whose address it is
  bool refTo = false;           // for a parameter that is a reference
  const CxxFunc* cf = nullptr;  // the function that obj names
  Vec<CxxTmplArg>* packElems = nullptr;
};

// template parameters by name with their arguments
using CxxBinds = Vec<Pair<Sym, CxxTmplArg>>;

struct CxxAliasTmpl {
  Sym name = 0;
  CxxScope* scope = nullptr;
  Vec<CxxTmplParam> params;
  u32 attrTok = 0;
  u32 rhsTok = 0;
  u32 reqTok = 0;
  Loc loc;
};

// a specialization, partial with parameters
struct CxxSpec {
  Vec<CxxTmplParam> params;
  u32 specArgsStart = 0;  // '<' token of its arguments
  u32 specArgsEnd = 0;    // after them
  u32 reqTok = 0;         // its requires-clause
  Sym fullSpecKey = 0;
  bool keyOpen = false;  // ... is made
  Loc loc;
};

struct CxxVarSpec : CxxSpec {
  u32 typeTok = 0;  // of the whole declaration
  u32 initTok = 0;  // its '=', '{' or ';'
};

template <class V>
struct SymMap {
  struct Slot {
    u32 key;  // Sym + 1 (0 = empty)
    V val;
  };
  Vec<Slot> tab;
  u32 count = 0;
  void clear() {
    tab.clear();
    count = 0;
  }
  V find(Sym s) const {
    if (!tab.n)
      return V();
    u32 mask = tab.n - 1, k = s + 1;
    for (u32 i = (s * 2654435761u) & mask;; i = (i + 1) & mask) {
      if (!tab[i].key)
        return V();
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

struct CxxVarTmpl {
  Sym name = 0;
  CxxScope* scope = nullptr;
  Vec<CxxTmplParam> params;
  u32 typeTok = 0;  // 0: a concept
  u32 initTok = 0;  // of a variable: its '=', '{' or ';', of a concept after the '='
  const CxxBinds* outer = nullptr;
  bool defined = false;  // a static member, outside of its class
  Loc loc;
  Vec<CxxVarSpec*> specs;
  Vec<Vec<CxxTmplArg>*> declared;  // the arguments of instances used before the definition
  SymMap<Ent*> instMap;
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

struct CxxClassSpec : CxxSpec {
  u32 bodyTok = 0;  // ':' or '{'
  u32 attrTok = 0;  // attributes and alignas
  u32 endTok = 0;
  bool isClass = false;
  bool isFinal = false;
  bool isEmptyClass = false;
  u8 what = K_class;
};

struct CxxClassTmpl {
  Sym name = 0;
  u32 uniq = 0;  // as CStruct's
  CxxScope* scope = nullptr;
  Vec<CxxTmplParam> params;
  u32 defTok = 0;  // ':' or '{'
  u32 attrTok = 0;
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
  SymMap<CStruct*> instMap;
  Vec<CxxFuncTmpl*> guides;            // for class template argument deduction: declared, of its constructors
  bool ctorGuides = false;             // the latter are among them
  SymMap<Pair<u32, u32>> memberTypes;  // the tokens of what its member typedefs name
  void addInst(Sym k, CStruct* d) {
    instances.push(makePair(k, d));
    instMap.set(k, d);
  }
};

struct CxxFuncTmpl {
  Sym name = 0;
  u32 pos = 0;  // as Ent's
  CxxScope* scope = nullptr;
  CStruct* owner = nullptr;
  CStruct* friendClass = nullptr;
  u8 access = 0;
  bool isGenericLambda = false;
  bool isSpec = false;              // defined by an explicit specialization of the class template's member
  CxxClassTmpl* guideOf = nullptr;  // a deduction guide,
  bool ctorGuide = false;           // of a constructor: its first parameters are the class template's
  bool isConvOp = false;
  bool isStatic = false;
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
  SymMap<CxxFunc*> instMap;
  // the types of the template itself, as the ABI encodes them; else its tokens
  CxxFunc* sig = nullptr;
  Sym sigText = 0;
  bool sigDone = false;
  const CxxBinds* outer = nullptr;  // as CxxFunc's
  inline void addInst(Sym k, CxxFunc* f);
};

struct CxxScope {
  Sym name = 0;
  bool isClass = false;
  bool isScopedEnum = false;
  bool isAnon = false;
  bool isInline = false;
  bool internal = false;  // a class that no other file can name
  u8 access = 0;          // of the members declared now
  u64 localId = 0;        // of a local enumeration
  mutable u32 visitGen = 0;
  CxxScope* parent = nullptr;
  CStruct* cls = nullptr;
  SymMap<Ent*> entries;
  SymMap<Ent*> tags;
  SymMap<CxxScope*> subNs;
  Vec<CxxScope*> usedNs;
  CxxScope* friends = nullptr;  // functions only declared as friends: found by their arguments ([namespace.memdef]/3)
  Ent* findEnt(Sym s) const { return entries.find(s); }
  Ent* findTag(Sym s) const { return tags.find(s); }
  CxxScope* findSubNs(Sym s) const { return subNs.find(s); }
  // pos: the token that declares e in a namespace
  inline void setEnt(Sym s, Ent* e, u32 pos = 0);
  inline void setTag(Sym s, Ent* e, u32 pos = 0);
  static void set(SymMap<Ent*>& m, Sym s, Ent* e, u32 pos);
  void setSubNs(Sym s, CxxScope* ns) { subNs.set(s, ns); }
};

struct CxxParam {
  Sym name = 0;
  Sym packName = 0;    // non-zero if expanded from a function parameter pack
  Type* ty = nullptr;  // logical type (for T&, this is T, not ptr(T))
  bool isRef = false;
  bool isRvalRef = false;
  bool isConst = false;
  u32 defStart = 0;
  u32 defEnd = 0;
  Loc loc;
};

struct CxxFunc {
  Func* fn = nullptr;
  u32 pos = 0;  // as Ent's
  Sym name = 0;
  Sym mangled = 0;
  CxxScope* scope = nullptr;
  CStruct* owner = nullptr;
  CStruct* friendClass = nullptr;
  bool manyFriends = false;  // of further classes
  bool definedInClass = false;
  // the class whose scope the body is in, of friends only where it defines them ([class.friend]/7)
  CStruct* bodyClass() const { return owner ? owner : definedInClass ? friendClass
                                                                     : nullptr; }
  u8 member = MK_NONE;  // MK_NONE, MK_METHOD, MK_STATIC, MK_CTOR, MK_DTOR
  u8 access = 0;        // 0=public, 1=protected, 2=private
  bool isVirtual = false;
  bool isPure = false;
  bool isConstMethod = false;
  bool isVolatileMethod = false;
  u8 refQual = 0;
  bool isConstexpr = false;
  bool weakAttr = false;
  bool isExplicit = false;
  bool isExternC = false;
  bool isVariadic = false;
  bool retRef = false;
  bool retRvalRef = false;
  bool retConst = false;
  bool defined = false;
  bool isImplicit = false;
  bool isCopyCtor = false;
  bool isDeleted = false;
  bool isDefaulted = false;
  bool usable() const { return !isDeleted && !access; }  // from outside of its class
  bool isConvOp = false;
  bool autoRet = false;
  u8 hooks = 0;      // 1 = constructor, 2 = destructor attribute
  u8 nothrow = 0;    // cxxNothrow(): 0 not known, 1 no, 2 yes
  u32 noexcTok = 0;  // the condition of its noexcept-specifier
  bool isTmplInst = false;
  bool atEnd = false;           // in cxxEndBodies
  bool isSpec = false;          // an explicit specialization, no instance of the template's body
  CxxFuncTmpl* tmpl = nullptr;  // of an instance
  Vec<CxxTmplArg> tmplArgs;
  Sym tmplArgsMangled = 0;
  u32 vslot = 0;
  // of a class with virtual bases: the constructor or destructor of a base
  // class part (C2, D2), which is given the VTT and leaves the virtual bases out
  Func* partFn = nullptr;
  Func* delFn = nullptr;  // a virtual destructor's D0
  Type* retTy = nullptr;  // logical return type (for T&, this is T)
  Vec<CxxParam> params;
  Vec<Sym> emptyPacks;  // parameter pack names expanded with 0 arguments
  CxxBinds tmplBindings;
  const CxxBinds* outer = nullptr;  // the class template's, where its definition names them differently
  u32 initListTok = 0;              // ctor initializer list start (':' token), 0 if none
  u32 bodyTok = 0;                  // deferred inline body '{' token, 0 if none
  u32 reqTok = 0;                   // trailing requires clause token, 0 if none
  Loc loc;
};

void CxxFuncTmpl::addInst(Sym k, CxxFunc* f) {
  instances.push(makePair(k, f));
  instMap.set(k, f);
  f->tmpl = this;
}

// a node of a constraint's normal form: an atom, or op of the nodes l and r
struct Constraint {
  u16 op;
  u32 l, r;
  Sym atom;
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
  u32 runLo = 0, runHi = 0;  // the bytes it and the bit-fields next to it may be stored with
  u32 align = 0;             // explicit member alignment (_Alignas / __attribute__((aligned)))
  u8 rank = 0;               // C, as Expr::cRank
  bool isBit = false;
  bool packed = false;
  bool isRef = false;
  bool isRvalRef = false;
  bool isConst = false;
  bool isMutable = false;
  bool isBase = false;      // a base class part
  bool isVirtBase = false;  // allocated behind all else of the complete object
  bool overlaps = false;    // [[no_unique_address]]
  u8 access = 0;
  const Ent* capOf = nullptr;  // of a lambda: the variable it holds
  u32 defInitTok = 0;          // C++11 in-class default member initializer ('=' or '{'), 0 if none
  u32 defInitEnd = 0;
};
struct CStruct : StructDecl {
  struct BaseSub {
    CStruct* base = nullptr;
    u8 access = 0;
    bool isVirtual = false;
    bool dep = false;  // depends on template parameters
    u64 off = 0;
  };
  Vec<Sym> usingNames;  // of using-declarations
  Vec<Sym> friends;     // the names of the classes and functions
  Vec<Member_> members;
  u32 pack = 0;  // #pragma pack: the largest alignment of a member
  // in place of a template parameter, in a template's own signature 1 + its number
  u32 uniq = 0;
  enum : u32 { UniqMember = ~0u,  // the member of a type that depends on parameters
               UniqInst = ~0u - 1,
               UniqText = ~0u - 2,  // the name is the whole encoding
               UniqDots = ~0u - 3,  // the expansion of dots
               UniqOrder = ~0u - 4 };
  Type* dots = nullptr;
  static bool isParam(u32 u) { return u && u < UniqOrder; }
  CxxScope* scope = nullptr;
  CStruct* cxxBase = nullptr;
  u8 baseAccess = 0;
  Vec<BaseSub> cxxBases;
  Vec<CxxFunc*> methods;
  Vec<CxxFunc*> ctors;                      // with inherited ones of a base class
  Vec<Pair<CxxFunc*, CxxFunc*>> inherited;  // constructors of bases, and this class's by them
  Vec<CxxFuncTmpl*> ctorTmpls;
  Vec<CxxFunc*> convOps;
  Vec<CxxFuncTmpl*> convOpTmpls;
  CxxFunc* dtorFn = nullptr;
  CxxFunc* defCtor = nullptr;
  CxxFunc* copyCtor = nullptr;
  CxxFunc* moveCtor = nullptr;
  CxxFunc* copyAssign = nullptr;
  CxxFunc* moveAssign = nullptr;
  struct VBase {
    CStruct* base = nullptr;
    u64 off = 0;  // in a complete object
  };
  Vec<VBase> vbases;  // direct and indirect ones, in inheritance graph order
  // of a class that is no POD for layout: the bytes and alignment without the
  // virtual bases, whose padding a derived class uses, and a type of just them
  u64 nvSize = 0, dSize = 0;
  u32 nvAlign = 1;
  Type* partTy = nullptr;
  bool layoutPod = true;
  bool nearlyEmpty = false;     // a virtual pointer and nothing else
  bool hasEmpty = false;        // it is or contains an empty class
  CStruct* vptrBase = nullptr;  // the primary base, at offset 0 and sharing its virtual pointer
  bool primaryVirt = false;
  // the virtual table: the functions of its slots as this class overrides
  // them, and those that introduced the slots, whose result types the calls expect
  Vec<CxxFunc*> vslots, vslotOf;
  u32 dtorPos = 0;  // the methods declared before the destructor
  Var* cxxVtable = nullptr;
  CxxFunc* keyFn = nullptr;  // the file that defines it has the virtual table (ABI 5.2.3)
  bool typeInfoExt = false;  // the type information was used before keyFn's definition
  struct VtPoint {
    const CStruct* base = nullptr;
    u64 off = 0;
    u32 idx = 0;
  };
  Vec<VtPoint> vtPoints;  // where in cxxVtable each base class part's pointer points
  // the table of tables (ABI 2.6) of a class with virtual bases: of base
  // class parts the pointers, and the parts of the table for their constructors
  struct VttEntry {
    CStruct* base = nullptr;
    CStruct* virt = nullptr;  // the virtual base it is in, at off, or null
    u64 off = 0;
    u32 idx = 0;
  };
  Var* cxxVtt = nullptr;
  Vec<VttEntry> vttPtrs, vttSubs;
  const Vec<Member_>* pending = nullptr;  // the data members so far, while the class is read
  u64 localId = 0;
  Vec<Pair<Sym, Ent*>>* env = nullptr;  // of a local class: the names of the functions around it
  Vec<CxxScope*> envNs;                 // and the namespaces used there
  CStruct* lamOuterClass = nullptr;
  u64 lamThisOff = 0;
  bool lamHasThis = false;
  bool lamThisCopy = false;  // [*this]
  bool lamOuterThisConst = false;
  bool isLambda = false;
  bool isMemberFn = false;  // a pointer to member function
  bool isClass = false;
  bool isFinal = false;
  bool isEmptyClass = false;
  bool isPolymorphic = false;
  bool isAbstract = false;
  bool hasUserCtor = false;
  bool hasVptr = false;
  bool ownsVptr = false;
  bool isTmplSpec = false;
  bool isExplSpec = false;
  bool instantiating = false;
  Type* complexElem = nullptr;
  Type* vecElem = nullptr;  // of the lanes of a GNU C vector
  Sym tmplArgsMangled = 0;
  CxxClassTmpl* tmpl = nullptr;
  Vec<CxxTmplArg> tmplArgs;
  bool isInst() const { return tmplArgs.n || tmplArgsMangled; }
  CxxBinds tmplBindings;
  Ent* selfEnt = nullptr;
  u32 deferredBodyTok = 0;
  CStruct* deferredOwner = nullptr;
  CxxScope* deferredNs = nullptr;
  bool deferredPacked = false;
  u32 deferredAlign = 0;
};

struct Extern;
enum { ENUM_AHEAD = 1 };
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
  bool isBinding = false;  // a structured binding: isRef, but of the type itself
  bool isTmplParam = false;
  u8 tag = 0;
  u8 access = 0;  // of a member of memberOf that is no function: 1 protected, 2 private
  const CStruct* memberOf = nullptr;
  enum : u8 { HOOK_WEAK = 4,       // C: declared weak in this file
              HOOK_DEFINED = 8 };  // and defined in it
  u8 hooks = 0;                    // 1 = constructor, 2 = destructor, and these
  u8 rank = 0;                     // C, as Expr::cRank
  i64 val = 0;                     // a Tag: ENUM_AHEAD for an enum not yet defined
  Var* var = nullptr;
  Extern* stat = nullptr;  // of a file's static object
  Func* fn = nullptr;
  const CxxTmplArg* arg = nullptr;  // Enum: of a template, an address
  Vec<CxxFunc*>* overloads = nullptr;
  Vec<CxxFuncTmpl*>* ftmpls = nullptr;
  CxxClassTmpl* ctmpl = nullptr;
  CxxAliasTmpl* atmpl = nullptr;
  CxxVarTmpl* vtmpl = nullptr;
  Vec<CxxTmplArg>* packElems = nullptr;
  Vec<Ent*>* valPack = nullptr;
  Ent* ofPack = nullptr;          // the pack that this is an element of
  const Member_* bits = nullptr;  // the bit-field of the struct at var that it names
  u32 depth = 0;
  u32 fnBaseDepth = 0;
  bool outer = false;  // of a function around the local class whose code is read
  u32 pos = 0;         // the token that first declares it in a namespace, 0: visible everywhere
  Loc loc;
};
inline void CxxScope::setEnt(Sym s, Ent* e, u32 pos) {
  if (isClass && e->k != Ent::Overload && e->k != Ent::Func_)
    e->access = access, e->memberOf = cls;
  set(entries, s, e, pos);
}
inline void CxxScope::setTag(Sym s, Ent* e, u32 pos) {
  if (isClass)
    e->access = access, e->memberOf = cls;
  set(tags, s, e, pos);
}
inline void CxxScope::set(SymMap<Ent*>& m, Sym s, Ent* e, u32 pos) {
  const Ent* old = pos ? m.find(s) : nullptr;
  if (old && old != e)
    e->pos = std::min(old->pos, pos);
  else if (!e->pos && !old)
    e->pos = pos;
  m.set(s, e);
}

// an object or function of external linkage, shared by the files
struct Extern {
  Sym name = 0;
  Var* var = nullptr;
  Func* fn = nullptr;
  bool defined = false, tentative = false, used = false;
  bool before = false;  // defined by an earlier file, and not weak
  // C++ names, for the files after the first: other files have this one too,
  // define it, use it undefined
  bool split = false, elsewhere = false, wanted = false;
  Expr* init = nullptr;
  Loc useLoc;
};

struct Param_ {
  Sym name;
  Type* ty;
  Loc loc;
  u8 rank = 0;  // C, as Expr::cRank
  bool isRef = false;
  bool isRvalRef = false;
  bool isConst = false;
  u32 defStart = 0;
  u32 defEnd = 0;
  Sym packName = 0;
  Var* var = nullptr;  // C
  u32 lenTok = 0;      // C, of an array's length
};
struct Spec;
struct Declor {
  Sym name = 0;
  Loc loc;
  Type* ty = nullptr;
  Ent* tmplEnt = nullptr;
  bool cnst = false;
  bool isRef = false;
  bool isRvalRef = false;
  bool toFn = false;      // a reference to a function
  bool ofResult = false;  // isRef, isRvalRef and cnst are of a function's result, which its type has
  void asType() {
    if (ofResult)
      isRef = isRvalRef = cnst = false;
  }
  bool restr = false;  // a restrict pointer
  bool isConstMethod = false;
  bool isVolatileMethod = false;
  bool isTrailing = false, hasTrailingRet = false;  // '-> T', not '-> auto'
  bool cConv = false;
  Spec* lambda = nullptr;  // of one, for its attributes
  u8 refQual = 0;
  bool isPure = false;
  bool ownParams = false;  // a parameter list of its own follows the name
  bool oldStyle = false;   // which may be one of names, their types behind it (C17 6.9.1)
  u32 lenTok = 0;          // of a parameter's array, in C
  Sym instLink = 0;        // the symbol of an instance of a variable template
  Ent* instEnt = nullptr;  // out: it
  bool isDtor = false;
  bool isOp = false;
  bool noexc = false;             // 'noexcept' without a condition or 'throw()'
  u32 noexcTok = 0;               // its condition
  CxxScope* qualScope = nullptr;  // for out-of-line Cls::method or ns::func
  Vec<Param_> params;
  Vec<Sym> emptyPacks;
  u32 reqTok = 0;
  Spec* attrs = nullptr;                // takes the attributes after the name
  Vec<CxxTmplArg>* tmplArgs = nullptr;  // takes those after the name of a specialization
};
struct ThreeWay {
  static constexpr bool relocatable = true;
  Declor d;
  CxxFunc* cf;
};
struct Spec {
  Type* ty = nullptr;
  bool cnst = false, inl = false, alwaysInline = false, noinline = false, returnsTwice = false, ctor = false, dtor = false, packed = false, overlaps = false, isConst = false, isPure = false,
       tls = false, inlObj = false, isTlsClass = false, isConstinit = false, isVirtual = false, isExplicit = false, isMutable = false, isFriend = false, isConstexpr = false,
       isRef = false, isRvalRef = false, isAuto = false, isPrefix = false,  // (the decltype before a '::')
      mayAlias = false, gnuInline = false, transparent = false, cConv = false,
       selectAny = false;  // Windows: any one of the definitions
  u32 align = 0;           // _Alignas / __attribute__((aligned))
  Sym section = 0;
  bool weak = false;
  Sym cleanup = 0;  // GNU C: the function called at the end of a variable's scope
  u32 mode = 0;     // bytes of __attribute__((mode)), of a typedef
  CxxClassTmpl* ctadTmpl = nullptr;
  u8 store = K_NONE, rank = 0, regparm = 0;
  u16 ctorPrio = Func::LAST_PRIORITY, dtorPrio = Func::LAST_PRIORITY, initPrio = Func::LAST_PRIORITY;
};

struct CParser : ConstHooks {
  const Target& T;
  Module& m;
  Arena& A;
  bool object, allowUndef;
  bool cxx = false;
  bool c23 = false;
  Vec<CTok> toks;
  u32 at = 0, lastDecl = 0;
  mutable u32 lookAt = 0;  // the token whose name is looked up, 0: at
  Vec<u8> kw, bname;
  Vec<Extern*> externs;   // by name
  Vec<Ent*> names, tags;  // the visible declaration of each name
  struct Undo {
    Sym s;
    bool tag;
    Ent* old;
  };
  Vec<Undo> undo;
  u32 outerUndo = 0;  // where the names of blocks start
  Vec<u32> hidden;    // where those before are hidden
  u32 depth = 0;
  u32 fnBaseDepth = 0;
  CxxScope* globalNs = nullptr;
  CxxScope* curNs = nullptr;
  CStruct* curClass = nullptr;
  CxxFunc* curCxxFn = nullptr;
  Var* thisVar = nullptr;
  bool thisConst = false;
  u32 externCDepth = 0;
  mutable u32 scopeVisitGen = 0;
  bool pendingGt = false;
  bool inTmplArg = false;
  Vec<Pair<u32, CxxScope*>> blockUsedNs;  // (depth, ns) for block-scope 'using namespace'; null hides those before
  Vec<Pair<CxxClassTmpl*, CStruct*>> sfinaeInsts;
  void rollbackSfinaeInsts(u32 mark) {
    while (sfinaeInsts.n > mark) {
      auto p = sfinaeInsts.back();
      sfinaeInsts.pop();
      if (p.second->state != 2) {
        p.second->instantiating = false;
        for (u32 i = p.first->instances.n; i-- > 0;)
          if (p.first->instances[i].second == p.second) {
            p.first->instMap.set(p.first->instances[i].first, nullptr);
            p.first->instances[i] = p.first->instances.back();
            p.first->instances.pop();
            break;
          }
      }
    }
  }
  Vec<Pair<CxxVarTmpl*, Sym>> activeVarTmpls;
  const CxxClassTmpl* guideClass = nullptr;  // deduced from one of its constructors, which name its member typedefs
  Type *tchar, *tlong, *tulong, *tdots, *tnoproto, *tdep, *tdeclauto, *tldouble, *tfloat128, *tvalist, *tvaTag = nullptr;
  Type *tint, *tuint, *tshort, *tushort;
  static constexpr u8 RANK_SHORT = 7;  // where int has the 16 bits of short
  const VaDesc* vaD = nullptr;         // null: no definitions of functions with '...'
  // C++: with their identities; C: the representations
  Type *tllong, *tullong, *tnullptr, *tsize, *tdiff, *tchar8, *tchar16, *tchar32, *twchar;
  CIntTypes ct;
  // the name of several functions, of type void: its context has to choose ([over.over])
  struct FnSet {
    Ent* e;
    const Vec<CxxTmplArg>* expl;  // the template arguments given
  };
  Vec<Pair<Expr*, FnSet>> fnSets;
  const FnSet* fnSetOf(const Expr* e) const {
    if (e->k == EK::Name && e->ty->kind == Type::Void && !e->ty->elem)
      for (const auto& p : fnSets)
        if (p.first == e)
          return &p.second;
    return nullptr;
  }
  Expr* cxxFnName(CxxFunc* f, const Loc& l);
  Expr* cxxFnNames(Ent* e, const Vec<CxxTmplArg>* expl, Sym s, const Loc& l);
  CxxFunc* cxxFromSet(const FnSet& set, Type* t, const Loc& l);
  Expr* cxxChosen(Expr* e, Type* t);
  u32 statics = 0;
  Vec<u32> fnLocalSeq;
  u64 cxxLocalHash(u32& seqOut) {
    if (fn && fn->name && (fn->weak || fn->pub)) {
      if (fn->name >= fnLocalSeq.n)
        fnLocalSeq.resize(fn->name + 1);
      seqOut = ++fnLocalSeq[fn->name];
      u64 h = 14695981039346656037ull;
      for (const char* p = S(fn->name); *p; p++)
        h = (h ^ (u8)*p) * 1099511628211ull;
      return h ? h : 1ull;
    }
    seqOut = ++statics;
    return 0;
  }
  u64 cxxLocalStructId() {
    u32 seq = 0;
    u64 h = cxxLocalHash(seq);
    if (!h)
      return seq;
    h = (h ^ seq) * 1099511628211ull;
    return h ? h : 1ull;
  }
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
    u32 vm;  // CParser::vmCur where it starts
  };
  Vec<Sw*> ctl;  // the enclosing loops (null) and switches
  struct LabelRef {
    Sym name;
    Stmt* label;
    bool defined;
    Loc loc;
    u32 number = 0;  // its address
    u32 vm = 0;      // CParser::vmCur where it is
  };
  // the declarations of variable-length types in the function, each with the one in whose
  // scope it is, and the innermost here (0: none); no jump goes into their scopes (6.8.6.1)
  Vec<u32> vmOuter;
  u32 vmCur = 0;
  struct GotoAt {
    Stmt* label;
    u32 vm;
    Loc loc;
  };
  Vec<GotoAt> gotos;
  Vec<LabelRef> labels;
  Vec<Pair<Sym, Sym>> localLabels;  // those of blocks (GNU C's __label__), their unique names
  u32 labelNumbers = 0;
  Var* gotoTarget = nullptr;  // of 'goto *', and the jump by it
  Stmt* gotoLabel = nullptr;
  void gotoTable(Vec<Stmt*>& ss, const Loc& l);
  bool jumps = false;
  Vec<Stmt*> hoisted;
  // the last compound literal of constants, and its initializer
  Expr *constLit = nullptr, *constInit = nullptr;
  SymSet symSet;
  // a bit-field as an lvalue: of the struct, or pointer to it, base (as Member_)
  struct BitRef {
    Expr* base;
    u32 bit, bits, lo, hi;
    u32 size;  // of its type
    bool vol;
  };
  // bits of it from pos on, in the unit of size bytes at off
  struct BitPart {
    u32 off, size, shift, bits, pos;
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
  u32 paramDepth = 0;  // in C's parameter lists
  u32 regparmTok = 0;  // behind a 'regparm' that no function took yet
  Loc regparmLoc;
  void regparmTaken() {
    if (!regparmTok)
      return;
    regparmTok = 0;
    cError(regparmLoc, "'regparm' is only supported on functions");
  }
  // t with arrays of unknown length for those of variable length, for function types
  Type* fixedType(Type* t) {
    if (t->kind != Type::Ptr && t->kind != Type::Array)
      return t;
    Type* e = fixedType(t->elem);
    return isVla(t) ? types.array(e, 0) : e == t->elem       ? t
                                      : t->kind == Type::Ptr ? types.ptr(e)
                                                             : types.array(e, t->len);
  }
  void bindParam(const Param_& p) {
    Ent* e = bind(p.name, Ent::Var_, p.ty, p.loc);
    e->var = p.var;
    e->rank = p.rank;
    e->cnst = p.isConst;
  }
  enum : u8 { IN_STATIC = 1,
              IN_EXTERN = 2,
              IN_DEF = 4,  // a definition that is only an inline one
              IN_GNU = 8,  // the same by gnu_inline, another may follow it
              IN_REAL = 16 };
  Vec<u8> inlineKinds;  // by name, of file-scope functions
  Sym symGnuInline = strtab.intern("gnu_inline"), symGnuInline_ = strtab.intern("__gnu_inline__");
  void inlineNames(bool gnu89);
  // without an external definition: the file gets a copy of its own
  bool inlineOnly(Sym s) const {
    u8 f = s < inlineKinds.n ? inlineKinds[s] : 0;
    return !(f & IN_STATIC) && ((f & IN_DEF && !(f & IN_EXTERN)) || (f & IN_GNU && !(f & IN_REAL)));
  }
  bool inlineSkipped(Sym s) const { return s < inlineKinds.n && inlineKinds[s] & IN_GNU && inlineKinds[s] & IN_REAL; }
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
  // evaluates the lengths in a declared type once, where it is declared; in a cast's
  // type only those with side effects, for the function's rest
  void materializeVla(Type* t, Vec<Stmt*>& out, const Loc& l, bool inCast = false) {
    for (; t && (t->kind == Type::Ptr || t->kind == Type::Array || t->kind == Type::Fn); t = t->elem)
      if (VlaInfo* vi = vlaOf(t); vi && !vi->lenVar && !(inCast && !hasEffects(vi->lenExpr))) {
        Var* lv = newVar(strtab.internf("__vla_len_%u", statics++), tuintptr(), l);
        Expr* len = convert(vi->lenExpr, tuintptr(), "array size");
        if (inCast) {
          hoisted.push(let(lv, nullptr, l));
          lv->mut = true;
          out.push(store(nameOf(lv, l), len));
        } else {
          out.push(let(lv, len, l));
        }
        vi->lenVar = lv;
      }
  }
  Loc noVla = noLoc;  // the first variable-length array on a target without them
  void vmScope() {
    vmOuter.push(vmCur);
    vmCur = vmOuter.n;
  }
  bool variablyModified(Type* t) {
    while (t && !isVla(t) && (t->kind == Type::Ptr || t->kind == Type::Array || t->kind == Type::Fn))
      t = t->elem;
    return isVla(t);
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
  static const u32 MAX_CODE = 2048, CODE_NEST = 16;  // (a level of each)
  u32 codeDepth = 0;                                 // the functions and classes read within others
  Vec<CxxFunc*> cxxPendingBodies, cxxEndBodies;
  // the template instances whose definition is read, with their scope's depth
  Vec<Pair<CStruct*, u32>> openInsts;
  bool cxxInstOpen() const {
    for (const auto& o : openInsts)
      if (o.first->state != 2)
        return true;
    return false;
  }
  static bool cxxClassesDone(const CxxFunc* cf);
  void cxxDefinePending(const CStruct* d);
  Vec<Stmt*> cxxGlobalInits;
  struct TlsVar {
    Var* v;
    Func *get, *init;
  };
  Vec<TlsVar> tlsVars;  // those with a Var::tlsGet at first
  Vec<Stmt*> tlsInits;  // what tlsInitFn runs once in a thread
  Func* tlsInitFn = nullptr;
  Vec<Pair<Stmt*, const Var*>> instInits;  // those for members of class templates
  Vec<Stmt*> repeatedInits;                // an inline variable is initialized once, by its first file
  Vec<Stmt*>& globalInits(Extern* x) { return x && x->elsewhere ? repeatedInits : cxxGlobalInits; }
  struct MemberPtrInfo {
    Type* ty;
    CStruct* cls;
    Type* elem;
  };
  Vec<MemberPtrInfo> memberPtrs;
  // the object of a call through a pointer to member function, and what computes both
  struct PmfCall {
    static constexpr bool relocatable = true;
    Expr *fn, *self;
    Vec<Stmt*> pre;
  };
  Vec<PmfCall> pmfBound;
  PmfCall* findPmfCall(Expr* e) {
    for (u32 i = pmfBound.n; i-- > 0;)
      if (pmfBound[i].fn == e)
        return &pmfBound[i];
    return nullptr;
  }
  Type* memberPtrType(CStruct* cls, Type* elem);
  const MemberPtrInfo* findMemberPtr(Type* t) const {
    t = t->unqual();
    if (t->kind != Type::Int && (t->kind != Type::Struct || !((CStruct*)t->sd)->isMemberFn))
      return nullptr;
    for (const MemberPtrInfo& m : memberPtrs)
      if (m.ty == t)
        return &m;
    return nullptr;
  }
  // where a pointer to a virtual function has its mark: in the adjustment where
  // the lowest bit of a function's address is in use (as by the ARM and MIPS ABIs)
  bool pmfMarksAdj() const { return T.elfMachine == 40 || T.elfMachine == 183 || T.elfMachine == 8; }
  Expr* pmfPart(Expr* pm, u32 i, const Loc& l);
  Expr* cxxMemberFnPtr(const CxxFunc* cf, const Loc& l);
  Expr* cxxMemberPtrCast(Expr* e, Type* t, bool isCast);
  Expr* cxxMemberPtrEq(Expr* a, Expr* b, const Loc& l);
  Expr* cxxVirtualFn(Expr* obj, u32 slot, Type* ft, const Loc& l);
  Expr* cxxMemberPtrCall(Expr* obj, Expr* pm, const Loc& l);
  bool hasMemberPtr(Type* t) const;
  struct Depth {
    CParser& p;
    Depth(CParser& x, const Loc& l) : p(x) {
      if (++p.parseDepth > MAX_NEST + p.codeDepth * CODE_NEST)
        cError(l, "nesting too deep");
    }
    ~Depth() { p.parseDepth--; }
  };

  void chained(u32& n) {
    if (++n > maxChain)
      cError(loc(), "expression too long");
  }

  CParser(const Target& t, Module& mod, bool obj, bool undef)
      : T(t), m(mod), A(mod.A), object(obj), allowUndef(undef) {
    for (const KwName& k : kwNames)
      setAt(kw, strtab.intern(k.s), k.k);
    for (u32 k = 0; k < countof(builtinNames); k++)
      setAt(bname, strtab.intern(builtinNames[k].s), (u8)(k + 1));
    setLang(false);
    tdots = types.A.make<Type>();
    tnoproto = types.A.make<Type>();
    tdeclauto = types.A.make<Type>();
    tdep = types.A.make<Type>();
    tdep->kind = Type::Int;
    tdep->bits = 64;
    tdep->sign = true;
    tldouble = types.A.make<Type>();
    tldouble->kind = Type::Float;
    LongDouble ld = cLongDouble(T);
    tldouble->bits = ld.bits;
    tldouble->al = ld.align;
    // binary128: long double where that is its format, else only declared (headers)
    tfloat128 = tldouble;
    if (T.longDouble != RF_QUAD || ld.bits != 128) {
      tfloat128 = types.A.make<Type>();
      tfloat128->kind = Type::Float;
      tfloat128->bits = 128;
      tfloat128->al = 16;
    }
    vaD = vaDesc(T.cc, T.macho);
    if (vaD && vaD->tag) {
      CStruct* vs = A.make<CStruct>();
      vs->name = strtab.intern(vaD->tag);
      vs->align = types.ptrBytes;
      vs->state = 2;
      Vec<Field> fs;
      for (const VaField& v : vaD->fields) {
        if (!v.name)
          break;
        Field f;
        f.name = strtab.intern(v.name);
        f.ty = !v.size ? types.ptr(types.tu8) : v.size == 1 ? types.tu8
                                            : v.sign        ? types.ti32
                                                            : types.tu32;
        f.off = alignUp(vs->size, f.ty->align());
        vs->size = f.off + f.ty->size();
        fs.push(f);
        Member_ mb;
        mb.name = f.name;
        mb.ty = f.ty;
        mb.off = f.off;
        mb.field = (i32)fs.n - 1;
        vs->members.push(mb);
      }
      vs->size = alignUp(vs->size, vs->align);
      vs->fields = A.slice(fs);
      tvaTag = types.A.make<Type>();
      tvaTag->kind = Type::Struct;
      tvaTag->sd = vs;
      vs->ty = tvaTag;
      if (T.cc == CC_AAPCS64) {  // std::__va_list to C++ (AAPCS64 10.1.5)
        CxxScope *sc = vs->scope = A.make<CxxScope>(), *stdSc = A.make<CxxScope>();
        stdSc->name = strtab.intern("std");
        sc->name = vs->name;
        sc->isClass = true;
        sc->cls = vs;
        sc->parent = stdSc;
      }
      tvalist = T.cc == CC_AAPCS64 || T.cc == CC_ALPHA || T.cc == CC_SH4 ? tvaTag : types.array(tvaTag, 1);
    } else {
      tvalist = types.ptr(vaD && vaD->chars ? tchar : types.tvoid);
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
  void setLang(bool isCpp) {
    cxx = isCpp;
    auto id = [&](Type* t, u8 rank) {
      Type::Ident i;
      i.rank = rank;
      return cxx ? types.kin(t, i) : t;
    };
    tchar = id(cUnsignedChar(T) ? types.tu8 : types.ti8, 3);
    auto plain = [&](CInt t) {
      Type* const by[] = {types.ti8, types.tu8, types.ti16, types.tu16, types.ti32, types.tu32, types.ti64, types.tu64};
      return by[(log2u(cIntBits(T, t)) - 3) * 2 + (t & 1)];
    };
    tint = plain(C_INT);
    tuint = plain(C_UINT);
    const u8 rShort = tint->bits == 16 ? RANK_SHORT : 0;
    tshort = id(types.ti16, rShort);
    tushort = id(types.tu16, rShort);
    tlong = id(plain(C_LONG), 1);
    tulong = id(plain(C_ULONG), 1);
    tllong = id(plain(C_LLONG), 2);
    tullong = id(plain(C_ULLONG), 2);
    Type::Ident nul;
    nul.rank = 6;
    tnullptr = cxx || c23 ? types.kin(types.ptr(types.tvoid), nul) : types.ptr(types.tvoid);
    tchar8 = id(types.tu8, 4);
    tchar16 = id(types.tu16, 4);
    tchar32 = id(types.tu32, 4);
    ct = cIntTypes(T);
    twchar = id(plain(ct.wchar), 5);
    Type* const named[] = {types.ti8, types.tu8, tshort, tushort, tint, tuint, tlong, tulong, tllong, tullong};
    tsize = named[ct.size];
    tdiff = named[ct.diff];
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
    if (r >= K_C23_FIRST && (cxx ? r == K_typeof_unqual : !c23 || r > K_CXX_FIRST))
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
  // a name with a meaning of its own, not only declared as a C function
  bool definedName(Sym s) {
    Ent* e = cxx ? cxxLookupName(s) : get(names, s);
    if (e && e->k == Ent::Overload && e->overloads && e->overloads->n == 1)
      return !(*e->overloads)[0]->isExternC || (*e->overloads)[0]->defined;
    return e && (e->k != Ent::Func_ || e->fn->checked);
  }
  Ent* bind(Sym s, Ent::K kind, Type* ty, const Loc& l) {
    Ent* e = A.make<Ent>();
    e->k = kind;
    e->ty = ty;
    e->depth = depth;
    e->loc = l;
    Vec<Ent*>& v = kind == Ent::Tag ? tags : names;
    if (v.n <= s)
      v.resize(s + 1);
    if (kind != Ent::Tag && v[s] && v[s]->depth == depth && !(kind == v[s]->k && (kind == Ent::Func_ || (kind == Ent::Var_ && (cxx || (v[s]->var && v[s]->var->global))) || (kind == Ent::Typedef && ty == v[s]->ty))))
      cError(l, "redefinition of '%s'", S(s));
    undo.push(Undo{s, kind == Ent::Tag, v[s]});
    v[s] = e;
    return e;
  }
  // class objects in scope and the returns of them so far: where there is no
  // other return, the object is the function's result (Var::inRet)
  struct NamedRet {
    Stmt *copy, *ret;
    Var* v;
  };
  struct Named {
    Func* fn;
    Var* v;
    u32 depth;
    bool other;
  };
  Vec<Named> named;
  Vec<NamedRet> namedRets;
  void endNamed();
  void namedReturn(Var* v, Stmt* copy, Stmt* ret);
  u32 enter() {
    if (depth++ == 1)  // (that of the file)
      outerUndo = undo.n;
    return undo.n;
  }
  // a scope in sc, with the template arguments of its classes, not in the current
  // one, whose local names it does not see; outer hide its class template's
  u32 cxxEnter(const CxxScope* sc, const CxxBinds* outer = nullptr);
  void cxxBindPack(Sym pack, Ent* e, const Loc& l);
  // the parameters of a function for operands in its declaration
  template <class P>
  void cxxBindParams(const Vec<P>& ps, const Vec<Sym>& emptyPacks) {
    for (const P& p : ps) {
      if (!p.name)
        continue;
      Ent* e = bind(p.name, Ent::Var_, p.ty, p.loc);
      e->var = A.make<Var>();
      e->var->name = p.name;
      e->var->ty = full(p.ty, p.isConst, p.isRef, p.isRvalRef)->unqual();
      e->var->loc = p.loc;
      e->var->mut = true;
      e->cnst = p.isConst;
      e->isRef = p.isRef;
      e->isRvalRef = p.isRvalRef;
      e->isTmplParam = true;
      if (p.packName)
        cxxBindPack(p.packName, e, p.loc);
    }
    for (Sym s : emptyPacks)
      cxxBindPack(s, nullptr, {});
  }
  // f's parameters are named as in its definition
  template <class P>
  static void cxxTakeNames(CxxFunc* f, const Vec<P>& ps, const Vec<Sym>& emptyPacks) {
    for (u32 i = 0; i < ps.n && i < f->params.n; i++)
      if (ps[i].name) {
        f->params[i].name = ps[i].name;
        f->params[i].packName = ps[i].packName;
      }
    for (Sym s : emptyPacks)
      f->emptyPacks.push(s);
  }
  // [expr.prim.this]/2: 'this' behind the parameters of a member function of curClass
  void cxxDeclThis(bool isConst, bool isVolatile);
  void cxxKeepEnv(CStruct* d);
  void leave(u32 mark) {
    if (named.n)
      endNamed();
    while (undo.n > mark) {
      Undo& u = undo.back();
      (u.tag ? tags : names)[u.s] = u.old;
      undo.pop();
    }
    while (hidden.n && hidden.back() > undo.n)
      hidden.pop();
    while (openInsts.n && openInsts.back().second >= depth)
      openInsts.pop();
    while (blockUsedNs.n && blockUsedNs.back().first == depth)
      blockUsedNs.pop();
    depth--;
  }

  // --- C++ scopes & qualified lookup ---
  static u64 cxxVbaseOff(const CStruct* d, const CStruct* base) {
    for (const CStruct::VBase& v : d->vbases)
      if (v.base == base)
        return v.off;
    return 0;
  }
  static bool isSynthMember(Sym s) { return !s || S(s)[0] == '.'; }
  // has an initializer in an aggregate's list
  static bool takesInit(const Member_& m) { return m.isBase || (m.name ? !isSynthMember(m.name) : !m.isBit); }
  // where a class has a base class part: in it or in its virtual base virt
  struct BasePart {
    CStruct* virt = nullptr;
    u64 off = 0;
  };
  // the number of parts of class base in derived, p the first one
  static u32 findBase(const CStruct* derived, const CStruct* base, BasePart& p) {
    u32 n = 0;
    auto scan = [&](auto& self, const CStruct* c, CStruct* virt, u64 off) -> void {
      if (c == base) {
        if (!n++)
          p = BasePart{virt, off};
        return;
      }
      for (const CStruct::BaseSub& b : c->cxxBases)
        if (!b.isVirtual)
          self(self, b.base, virt, off + b.off);
    };
    scan(scan, derived, nullptr, 0);
    for (const CStruct::VBase& v : derived->vbases)
      scan(scan, v.base, v.base, 0);
    return n;
  }
  // the offset in a complete object derived
  static bool baseOffset(const CStruct* derived, const CStruct* base, u64& off) {
    BasePart p;
    if (!derived || !base || !findBase(derived, base, p))
      return false;
    off = p.off + (p.virt ? cxxVbaseOff(derived, p.virt) : 0);
    return true;
  }
  Expr* cxxToPart(Expr* ptr, const BasePart& p, Type* to, const Loc& l, bool nullSafe);
  Expr* cxxToBase(Expr* ptr, CStruct* base, const Loc& l, bool nullSafe = false);
  Expr* cxxPartOf(Expr* p, CStruct* cls, bool cnst, bool vol, const Loc& l);
  Expr* cxxToDerived(Expr* ptr, CStruct* derived, const Loc& l, bool nullSafe = false);
  Expr* cxxVbasePtr(Expr* ptr, CStruct* virt, u64 off, const Loc& l);
  static void cxxCollectVbases(CStruct* d);
  static Vec<CStruct*> cxxVbaseOrder(CStruct* d);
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
  void cxxComplete(CStruct* cs, const Loc& l);
  bool cxxDerives(Type* d, Type* b) {
    return d->plain()->kind == Type::Struct && b->plain()->kind == Type::Struct &&
           isBaseOf((CStruct*)b->plain()->sd, (CStruct*)d->plain()->sd);
  }
  bool isBaseOf(const CStruct* base, CStruct* derived) {
    u64 off = 0;
    if (base != derived)
      cxxComplete(derived, derived->loc);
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
    Var* pv = newVar(strtab.internf("__padj_%u", statics++), ptr->ty->unqual(), l);
    Vec<Stmt*> ss;
    ss.push(let(pv, ptr, l));
    Expr* cond = isTrue(nameOf(pv, noLoc));  // (no check of the source's)
    Expr* adj = retype(advance(retype(nameOf(pv, l), pu8), num((u64)(delta < 0 ? -delta : delta), tintptr(), l), delta < 0, l), targetPtrTy);
    Expr* nul = mk(EK::Null, targetPtrTy, l);
    Stmt* s = mkS(SK::If, noLoc);
    s->e = cond;
    s->then_ = exprStmt(adj);
    s->else_ = exprStmt(nul);
    s->ty = s->then_->ty = s->else_->ty = targetPtrTy;
    s->then_->tail = s->else_->tail = true;
    Expr* te = mk(EK::If, targetPtrTy, l);
    te->st = s;
    return seq(ss, te);
  }
  void cxxParseBaseList(CStruct* d);
  // names without linkage to other files [basic.link]
  bool cxxInternal(Type* t) const;
  bool cxxInternal(const CxxTmplArg& a) const;
  static bool isInAnonNs(const CxxScope* sc) {
    for (; sc; sc = sc->parent)
      if (sc->isAnon || sc->internal)
        return true;
    return false;
  }
  CxxScope* getOrMakeNs(CxxScope* parent, Sym name, bool isAnon = false) {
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
    const u32 pos = curClass ? 0 : declares();
    if (isTag)
      sc->setTag(s, e, pos);
    else
      sc->setEnt(s, e, pos);
  }
  // the current token as the place of a declaration
  u32 declares() {
    lastDecl = std::max(lastDecl, at);
    return at;
  }
  // [temp.nondep]: e, or those of its functions, that are declared before the code that is
  // read, which may be a template's definition far behind the last declaration
  Ent* cxxSeen(Ent* e) const { return seenAt() >= lastDecl || !e || (e->k != Ent::Overload && e->pos <= seenAt()) ? e : cxxSeenOf(e); }
  u32 seenAt() const { return lookAt ? lookAt : at; }
  Ent* cxxSeenOf(Ent* e) const;
  Ent* cxxLookupInScope(CxxScope* sc, Sym s, bool isTag, u32 gen) const {
    if (!sc || sc->visitGen == gen)
      return nullptr;
    sc->visitGen = gen;
    Ent* e = isTag ? sc->findTag(s) : sc->findEnt(s);
    if (!sc->isClass)
      e = cxxSeen(e);
    if (e)
      return e;
    if (sc->isClass && sc->cls)
      for (const CStruct::BaseSub& bs : sc->cls->cxxBases)
        if (bs.base->scope && !(bs.dep && sc->cls == unqualIn))
          if (Ent* b = cxxLookupInScope(bs.base->scope, s, isTag, gen))
            return b;
    for (CxxScope* u : sc->usedNs)
      if (Ent* r = cxxLookupInScope(u, s, isTag, gen))
        return r;
    return nullptr;
  }
  Ent* cxxLookupInScope(CxxScope* sc, Sym s, bool isTag) const {
    if (!sc)
      return nullptr;
    if (Ent* e = isTag ? sc->findTag(s) : sc->findEnt(s); e && (sc->isClass || (e = cxxSeen(e))))
      return e;
    if (!sc->usedNs.n && (!sc->isClass || !sc->cls || !sc->cls->cxxBases.n))
      return nullptr;
    return cxxLookupInScope(sc, s, isTag, ++scopeVisitGen);
  }
  CxxScope* cxxLookupScopeLocal(CxxScope* sc, Sym s) const {
    if (CxxScope* sub = sc->findSubNs(s))
      return sub;
    if (Ent* t = sc->findTag(s)) {
      if (t->ty && t->ty->kind == Type::Struct && ((CStruct*)t->ty->sd)->scope)
        return ((CStruct*)t->ty->sd)->scope;
      if (t->tag == K_enum && t->ty)
        return enumScopeOf(t->ty);
    }
    if (Ent* td = sc->findEnt(s)) {
      if (td->k == Ent::Typedef && td->ty && td->ty->kind == Type::Struct && ((CStruct*)td->ty->sd)->scope)
        return ((CStruct*)td->ty->sd)->scope;
      if (td->k == Ent::Typedef && td->ty)
        return enumScopeOf(td->ty);
    }
    return nullptr;
  }
  CxxScope* cxxLookupScopeIn(CxxScope* sc, Sym s, u32 gen) const {
    if (!sc || sc->visitGen == gen)
      return nullptr;
    sc->visitGen = gen;
    if (CxxScope* r = cxxLookupScopeLocal(sc, s))
      return r;
    if (sc->isClass && sc->cls)
      for (const CStruct::BaseSub& bs : sc->cls->cxxBases)
        if (bs.base->scope)
          if (CxxScope* b = cxxLookupScopeIn(bs.base->scope, s, gen))
            return b;
    for (CxxScope* u : sc->usedNs)
      if (CxxScope* r = cxxLookupScopeIn(u, s, gen))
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
    return cxxLookupScopeIn(sc, s, ++scopeVisitGen);
  }
  struct TokPos {
    u32 at;
    bool pendingGt;
    bool inTmplArg;
    u32 fnBaseDepth;
  };
  TokPos savePos() const { return {at, pendingGt, inTmplArg, fnBaseDepth}; }
  void restorePos(TokPos p) {
    at = p.at;
    pendingGt = p.pendingGt;
    inTmplArg = p.inTmplArg;
    fnBaseDepth = p.fnBaseDepth;
  }
  // where a default member initializer of the class c is parsed: its names
  // are not those of the function that needs it
  struct MemberInitScope {
    CParser& p;
    TokPos pos;
    CStruct* cls;
    CxxScope* ns;
    u32 mark;
    MemberInitScope(CParser& p_, CStruct* c, const Member_& x);
    ~MemberInitScope() {
      p.leave(mark);
      p.curClass = cls;
      p.curNs = ns;
      p.restorePos(pos);
    }
  };
  struct SavedFnState : CSaved {
    CParser& p;
    TokPos pos;
    Func* fn;
    CxxFunc* curCxxFn;
    CStruct* curClass;
    Var *thisVar, *vttVar, *vttThis, *wholeVar;
    bool thisConst;
    CxxScope* curNs;
    Loc srcLocSite;
    bool jumps;
    u32 fnBaseDepth;
    u32 unevalDepth, throwing;
    bool extendInit, staticTemps;
    Vec<Sw*> ctl;
    Vec<LabelRef> labels;
    Vec<Stmt*> hoisted;
    Vec<BitRef> bitRefs;
    Vec<VlaInfo> vlaTypes;
    Vec<Pair<Expr*, FnSet>> fnSets;
    Vec<PmfCall> pmfBound;
    bool restoreTokPos;
    SavedFnState(CParser& p_, bool resetPos = true, bool clearState = true)
        : p(p_),
          pos(p_.savePos()),
          fn(p_.fn),
          curCxxFn(p_.curCxxFn),
          curClass(p_.curClass),
          thisVar(p_.thisVar),
          vttVar(p_.vttVar),
          vttThis(p_.vttThis),
          wholeVar(p_.wholeVar),
          thisConst(p_.thisConst),
          curNs(p_.curNs),
          srcLocSite(p_.srcLocSite),
          jumps(p_.jumps),
          fnBaseDepth(p_.fnBaseDepth),
          unevalDepth(p_.unevalDepth),
          throwing(p_.throwing),
          extendInit(p_.extendInit),
          staticTemps(p_.staticTemps),
          ctl(std::move(p_.ctl)),
          labels(std::move(p_.labels)),
          hoisted(std::move(p_.hoisted)),
          bitRefs(std::move(p_.bitRefs)),
          vlaTypes(std::move(p_.vlaTypes)),
          fnSets(std::move(p_.fnSets)),
          pmfBound(std::move(p_.pmfBound)),
          restoreTokPos(resetPos) {
      undo = [](CSaved* s) { ((SavedFnState*)s)->restore(); };
      p.extendInit = p.staticTemps = false;
      p.srcLocSite = Loc{};
      p.ctl.clear();
      p.labels.clear();
      p.hoisted.clear();
      p.bitRefs.clear();
      p.vlaTypes.clear();
      p.fnSets.clear();
      p.pmfBound.clear();
      if (clearState) {
        p.fn = nullptr;
        p.curCxxFn = nullptr;
        p.curClass = nullptr;
        p.thisVar = p.vttVar = p.vttThis = p.wholeVar = nullptr;
        p.thisConst = false;
        p.jumps = false;
        p.unevalDepth = 0;
      }
      if (resetPos) {
        p.inTmplArg = false;
        p.pendingGt = false;
      }
      if (++p.codeDepth > MAX_CODE)
        cError(p.loc(), "templates are instantiated too deeply");
    }
    ~SavedFnState() { restore(); }
    void restore() {
      cSaved = up;
      p.codeDepth--;
      p.fn = fn;
      p.curCxxFn = curCxxFn;
      p.curClass = curClass;
      p.thisVar = thisVar;
      p.vttVar = vttVar;
      p.vttThis = vttThis;
      p.wholeVar = wholeVar;
      p.thisConst = thisConst;
      p.curNs = curNs;
      p.srcLocSite = srcLocSite;
      p.jumps = jumps;
      p.fnBaseDepth = fnBaseDepth;
      p.unevalDepth = unevalDepth;
      p.extendInit = extendInit;
      p.staticTemps = staticTemps;
      p.throwing = throwing;
      p.ctl = std::move(ctl);
      p.labels = std::move(labels);
      p.hoisted = std::move(hoisted);
      p.bitRefs = std::move(bitRefs);
      p.vlaTypes = std::move(vlaTypes);
      p.fnSets = std::move(fnSets);
      p.pmfBound = std::move(pmfBound);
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
  u32 skipAngleBrackets(u32 i) const;
  void skipTmplParam(const Vec<CxxTmplParam>& params, bool type);
  CxxScope* cxxLookupScope(Sym s) const;
  // [temp.dep.type]: whether c has the member s, not only a base that depends on template
  // parameters, in which an unqualified name is not looked up
  bool cxxOwnMember(CStruct* c, Sym s) const;
  mutable const CStruct* unqualIn = nullptr;  // the class whose dependent bases a lookup passes over
  // whether s in the code of c is no member of c for that, but a name outside
  bool cxxPastBases(CStruct* c, Sym s) const;
  Ent* cxxLookupName(Sym s) const {
    if (!cxx)
      return get(names, s);
    Ent* loc = get(names, s);
    if (loc && (loc->isTmplParam || loc->k == Ent::Pack || loc->k == Ent::ValPack ||
                (fn && loc->depth >= fnBaseDepth) || (!fn && loc->k == Ent::Enum && loc->depth > 0)))
      return loc;
    Ent* dep = nullptr;
    for (CxxScope* csc = curClass ? curClass->scope : nullptr; csc && csc->isClass; csc = csc->parent) {
      if (Ent* m = cxxLookupInScope(csc, s, false)) {
        if (cxxOwnMember(csc->cls, s))
          return m;
        dep = dep ? dep : m;
      }
      if (loc && (loc->outer || loc->depth > 1) && csc->cls && (csc->cls->localId || csc->cls->isLambda))
        return loc;
    }
    for (CxxScope* sc = curNs; sc; sc = sc->parent) {
      if (Ent* r = cxxLookupInScope(sc, s, false))
        return r;
      for (u32 i = blockUsedNs.n; i-- > 0 && blockUsedNs[i].second;) {
        CxxScope* ns = blockUsedNs[i].second;
        CxxScope* parent = ns;
        while (parent && parent != sc)
          parent = parent->parent;
        if (parent || !ns->parent)
          if (Ent* r = cxxLookupInScope(ns, s, false))
            return r;
      }
      if (sc != globalNs && sc->findTag(s))
        return nullptr;  // hides what is outside
    }
    if (loc && loc->depth <= 1 && !loc->outer)
      loc = cxxSeen(loc);
    return loc ? loc : dep;
  }
  Ent* cxxLookupTag(Sym s) const {
    if (!cxx)
      return get(tags, s);
    Ent* loc = get(tags, s);
    if (loc && (loc->depth > 1 || loc->outer || loc->isTmplParam))
      return loc;
    Ent* dep = nullptr;
    for (CxxScope* csc = curClass ? curClass->scope : nullptr; csc && csc->isClass; csc = csc->parent)
      if (Ent* m = cxxLookupInScope(csc, s, true)) {
        if (cxxOwnMember(csc->cls, s))
          return m;
        dep = dep ? dep : m;
      }
    for (u32 i = blockUsedNs.n; i-- > 0 && blockUsedNs[i].second;)
      if (Ent* r = cxxLookupInScope(blockUsedNs[i].second, s, true))
        return r;
    for (CxxScope* sc = curNs; sc; sc = sc->parent)
      if (Ent* r = cxxLookupInScope(sc, s, true))
        return r;
    loc = cxxSeen(loc);
    return loc ? loc : dep;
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
  bool peekScopePrefix(u32 n, CxxScope*& outScope, u32& nextOff);
  Ent* cxxTmplIdType(Ent* e, u32 n, u32* afterOff, bool* outSplitGt);
  Ent* cxxLookupTypeAt(u32 n, u32* afterOff = nullptr, bool* outSplitGt = nullptr);

  // --- types ---
  static bool isFnType(Type* t) { return t->kind == Type::Void && t->elem; }
  static Type* fnTypeOf(Type* f) {
    if (!f->fnOf) {
      Type* t = f->fnOf = types.A.make<Type>();
      t->elem = f;
      if (f->rep)
        t->base = t->rep = fnTypeOf(f->rep);
    }
    return f->fnOf;
  }
  // --- C++ type identity: a declared type keeps its reference and its const in
  // flags beside it (Ent, CxxParam, CxxTmplArg, an expression's cConst); full()
  // puts them into the type, part() takes them out of it
  static Type* full(Type* t, bool cnst, bool isRef = false, bool isRvalRef = false) {
    if (cnst)
      t = types.constOf(t);
    return isRef ? types.ref(t, isRvalRef) : t;
  }
  template <class D>
  static void part(D& d, Type* t) {
    d.isRef = t->id.ref;
    d.isRvalRef = t->id.ref == 2;
    if (t->id.ref)
      t = t->elem;
    d.cnst = t->isConst();
    d.ty = types.unconst(t);
  }
  static Type* fnQuals(Type* f, u8 quals) {
    Type::Ident id;
    id.quals = quals;
    f = types.fn(f->elem, f->params);
    return quals ? types.kin(f, id) : f;
  }
  Type* volatOf(Type* t) const {
    if (!cxx || t->kind != Type::Void || t->elem || t->id.vol)
      return types.volat(t);
    Type::Ident id;
    id.vol = true;
    Type* q = types.kin(types.tvoid, id);
    q->unq = types.tvoid;
    return t->id.cnst ? types.constOf(q) : q;
  }
  static Type* argTy(const CxxParam& p) {
    return p.isRef ? full(p.ty, p.isConst, true, p.isRvalRef) : cxxIsNonTrivialByVal(p.ty) ? types.ptr(p.ty->plain())
                                                                                           : p.ty->unqual();
  }
  static Type* retTy(const CxxFunc* cf) {
    return cf->retRef ? full(cf->retTy, cf->retConst, true, cf->retRvalRef) : cf->retTy->unqual();
  }
  // f's type as declared, in place of its Func's (with 'this', objects by address)
  Type* fnTy(const CxxFunc* cf) {
    Vec<Type*> ps;
    for (const CxxParam& p : cf->params)
      ps.push(full(p.ty->unqual(), p.isRef && p.isConst, p.isRef, p.isRvalRef));
    if (cf->isVariadic)
      ps.push(tdots);
    u8 quals = (cf->isConstMethod ? FQ_CONST : 0) | (cf->isVolatileMethod ? FQ_VOLATILE : 0) |
               (cf->refQual == 1 ? FQ_LREF : cf->refQual == 2 ? FQ_RREF
                                                              : 0) |
               (cxxStd >= 2017 && cxxNothrow(cf) ? FQ_NOEXCEPT : 0);
    return fnQuals(types.fn(full(cf->retTy, cf->retConst, cf->retRef, cf->retRvalRef), ps), quals);
  }
  static bool isNullptr(Type* t) { return t->unqual()->id.rank == 6; }
  static bool toConst(Type* t) { return t->kind == Type::Ptr && t->elem->isConst(); }
  // the enumeration of an expression's type
  struct CEnum : EnumDecl {
    CxxScope* scope = nullptr;
    Type *under = nullptr, *promo = nullptr;  // underlying, promoted
    bool scoped = false, fixed = false;       // with a declared underlying type
  };
  static CEnum* enumOf(Type* t) { return (CEnum*)t->ed; }
  static CxxScope* enumScopeOf(Type* t) { return t->ed ? enumOf(t)->scope : nullptr; }
  // e with the type t of the same representation; what is still to be read
  // keeps how (volatile, may_alias, its alignment)
  Expr* as(Expr* e, Type* t) {
    t = types.unconst(t->unqual());
    t = types.qual(t, e->ty->vol, e->ty->atom, e->ty->any, e->ty->al);
    if (e->ty == t || e->ty->plain() != t->plain())
      return e;
    Expr* x = A.make<Expr>(*e);
    x->ty = t;
    return x;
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
  void needComplete(Type* t, const Loc& l);
  u32 unevalDepth = 0;
  void checkFloatCast(Type* from, Type* to, const Loc& l) {
    checkFloat128(to, l);
    if (!unevalDepth && from == tldouble && to->isFloat() && to->bits == 16)
      cError(l, "conversion from long double to _Float16 is not supported yet");
  }
  bool noFloat128(Type* t) const { return t == tfloat128 && t != tldouble; }
  void checkFloat128(Type* t, const Loc& l) {
    if (!unevalDepth && noFloat128(t->plain()))
      cError(l, "_Float128 is not supported yet");
  }

  // calls and definitions; headers declare such functions
  void noFloat16(Type* ft, const Loc& l) {
    bool f16 = ft->elem == types.tf16;
    for (Type* p : ft->params)
      f16 |= p == types.tf16;
    if (f16 && !unevalDepth)
      cError(l, "_Float16 parameters and results are not supported yet");
  }
  void checkReturnAbi(Type* t, const Loc& l) {
    Type* part = complexElemOf(t);
    checkFloat128(part ? part : t, l);
  }

  bool isType(u32 n = 0);

  // attributes that only advise are skipped; layout/linkage ones are parsed
  // or rejected when unsupported
  void attributes(Spec* sp = nullptr);
  void priority(const Loc& al, u16* to);
  void attribute(Sym name, const Loc& al, Spec* sp);
  void transparentUnion(Type* t, const Loc& l);
  Type* typedefType(Type* t, const Spec& sp, const Loc& l);
  u8 modeRank(const Spec& sp) const { return sp.mode != 8 ? 0 : types.ptrBytes == 8 ? 1
                                                                                    : 2; }
  Vec<PackAt> packs;
  u32 packHere() const {
    u32 lo = 0, hi = packs.n;
    while (lo < hi) {
      u32 mid = (lo + hi) / 2;
      (packs[mid].tok <= at ? lo : hi) = packs[mid].tok <= at ? mid + 1 : mid;
    }
    return lo ? packs[lo - 1].al : 0;
  }
  void classAttrs(Spec& sp);
  u32 pastAttributes(u32 n);
  bool atAttrDeclor(u32 n);

  void specifiers(Spec& sp);

  Type* cxxEnumType(CEnum* d, Type* under, Type* pack, bool neg, u64 most);
  Type* enumType();

  Type* structType();

  static constexpr u64 MAX_OBJ_SIZE = 1ull << 30;
  static constexpr u64 MAX_OBJ_BITS = MAX_OBJ_SIZE * 8;

  void layoutStruct(CStruct* d, bool structPacked, u32 minAlign = 1);
  static bool cxxPartConflict(const CStruct* d, u32 n, u64 off, u64 size);

  // 6.7.2.1; bit-fields as the System V ABIs place them: in the next bits,
  // unless they would cross a boundary of their type
  static Type* unitType(Type* t) {
    u64 n = t->size();
    return n == 1 ? types.tu8 : n == 2 ? types.tu16
                            : n == 4   ? types.tu32
                                       : types.tu64;
  }
  // int, or long where int has 16 bits
  Type* int32(bool sign) const {
    if (tint->bits == 32)
      return sign ? tint : tuint;
    return sign ? tlong : tulong;
  }
  void members(CStruct* d, bool structPacked);

  Sym parseOperatorName();
  Sym cxxConvName(Type* t);
  Type* cxxConvType(Declor& d, bool& cnst);
  void cxxConvDeclor(Declor& d);

  Type* typeName_(u8* rankOut = nullptr, bool* isRefOut = nullptr, bool* isConstOut = nullptr,
                  bool* isRvalRefOut = nullptr, bool* isAutoOut = nullptr);
  // C++: a type name with its reference and const
  Type* typeId() {
    bool isRef = false, cnst = false, rval = false;
    Type* t = typeName_(nullptr, &isRef, &cnst, &rval);
    return full(t, cnst, isRef, rval);
  }
  CxxTmplArg typeArg() {
    CxxTmplArg a;
    a.isType = true;
    part(a, typeId());
    return a;
  }

  // 6.7.6; a nested declarator is read again once the type around it is known
  void declarator(Type* t, bool cnst, Declor& d, bool initRef = false, bool initRvalRef = false,
                  bool allowName = true);
  void cxxFnSpecs(const Vec<Param_>& ps, Declor& d, Type*& t);
  void cxxLambdaDeclor(Declor& d, Spec& sp);
  Type* suffix(Type* t, Vec<Param_>* params, bool cnst, bool param = false, bool retRef = false, Declor* decl = nullptr,
               bool retRvalRef = false, bool autoArray = false);
  // T name[n]: the outermost length of a parameter may be anything
  void paramDeclarator(Type* t, bool cnst, Declor& d, bool initRef = false, bool initRvalRef = false);

  // --- tree nodes ---
  Expr* mk(EK kind, Type* t, const Loc& l) {
    Expr* e = A.make<Expr>();
    e->k = kind;
    if (cxx && t->isConst()) {
      e->cConst = true;
      t = types.unconst(t);
    }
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
    if (t->id.width)
      b = t->id.width;
    return b >= 64 ? v : (u64)extConst((i64)v, b, t->sign);
  }
  Expr* num(u64 v, Type* t, const Loc& l) {
    Expr* e = mk(EK::Int, t, l);
    e->ival = wrap(v, t);
    return e;
  }
  RealFmt realFmt(Type* t) const {
    return t->bits > 64 ? (RealFmt)T.longDouble : t->bits == 64 ? RF_64
                                              : t->bits == 32   ? RF_32
                                                                : RF_16;
  }
  Expr* fnum(const Real& v, Type* t, const Loc& l) {
    Expr* e = mk(EK::Float, t, l);
    u64 high;
    e->ival = v.encode(realFmt(e->ty), high);
    e->sym = high ? strtab.intern((const char*)&high, sizeof high) : 0;
    return e;
  }
  Real fval(Expr* e) {
    u64 high = 0;
    if (e->sym)
      memcpy(&high, S(e->sym), sizeof high);
    return Real::decode(realFmt(e->ty), e->ival, high);
  }
  Expr* zero(Type* t, const Loc& l) {
    t = t->unqual();
    // (a null pointer to data member is not zero)
    bool nulls = cxx && memberPtrs.n && hasMemberPtr(t);
    if (t->kind == Type::Array) {
      Expr* e = mk(EK::ArrayLit, t, l);
      Vec<Expr*> xs;
      for (u64 i = 0; nulls && i < t->len; i++)
        xs.push(zero(t->elem, l));
      e->args = A.slice(xs);
      return e;
    }
    if (nulls && t->kind == Type::Int)
      return num(~0ull, t, l);
    if (t->kind == Type::Struct) {
      Expr* e = mk(EK::StructLit, t, l);
      Vec<Expr*> none;
      none.resize(t->sd->fields.n);
      for (u32 i = 0; nulls && i < none.n; i++)
        none[i] = zero(t->sd->fields[i].ty, l);
      e->args = A.slice(none);
      return e;
    }
    return t->isFloat() ? fnum(Real(), t, l) : num(0, t, l);
  }
  Expr* nameOf(Var* v, const Loc& l) {
    Expr* e = mk(EK::Name, v->ty, l);
    e->var = v;
    return e;
  }
  Var* newVar(Sym name, Type* t, const Loc& l) {
    if (!fn && !cxx && !unevalDepth)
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
      t->ty = b->ty = v->ty->unqual();
    }
    ss.push(t);
    b->body = A.slice(ss);
    Expr* e = mk(EK::Block, v->ty->unqual(), v->loc);
    e->st = b;
    e->cRank = v->cRank;
    e->cConst = v->cConst;
    e->cXval = v->cXval;
    return e;
  }

  // --- conversions (6.3) ---
  static bool isBits(Expr* e) { return e->k == EK::Field && e->op == T_COLON; }
  static bool isFnName(Expr* e) { return e->k == EK::Name && e->fn; }
  // a function, also through a reference (deref()), not its address ('&f', with cXval)
  static bool isFnLval(Expr* e) {
    return e->ty->kind == Type::Fn && !e->cXval && (isFnName(e) || (e->k == EK::Cast && e->a->ty->kind == Type::Ptr && isFnType(e->a->ty->elem)));
  }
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
    case EK::If:
      return cxx && e->st && e->st->then_ && e->st->then_->tail && e->st->then_->e && e->st->else_ &&
             e->st->else_->tail && e->st->else_->e && isLval(e->st->then_->e) && isLval(e->st->else_->e);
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
    // (an object with a destructor is a temporary: Lower::blockTemp())
    if (e->k == EK::Block && e->st && e->st->body.n && !cxxNeedsMemberDtor(e->ty->plain()) && e->st->body[e->st->body.n - 1]->tail &&
        e->st->body[e->st->body.n - 1]->e) {
      Vec<Stmt*> ss;
      for (u32 i = 0; i + 1 < e->st->body.n; i++)
        ss.push(e->st->body[i]);
      return seq(ss, addrOf(e->st->body[e->st->body.n - 1]->e, t));
    }
    if (e->k == EK::If && e->st && e->st->then_ && e->st->then_->tail && e->st->then_->e && e->st->else_ &&
        e->st->else_->tail && e->st->else_->e) {
      Stmt* s = mkS(SK::If, e->loc);
      s->e = e->st->e;
      s->then_ = exprStmt(addrOf(e->st->then_->e, t));
      s->else_ = exprStmt(addrOf(e->st->else_->e, t));
      s->ty = s->then_->ty = s->else_->ty = t;
      s->then_->tail = s->else_->tail = true;
      Expr* r = mk(EK::If, t, e->loc);
      r->st = s;
      return r;
    }
    taken(e);
    Expr* x = mk(EK::AddrOf, t, e->loc);
    x->a = e;
    return x;
  }
  Expr* retype(Expr* e, Type* t) {
    if (e->ty == t)
      return e;
    if (cxx && e->ty->plain() == t->plain())
      return as(e, t);
    Expr* c = mk(EK::Cast, t, e->loc);
    c->a = e;
    return c;
  }
  Expr* deref(Expr* p, const Loc& l) {
    if (p->ty->kind == Type::Ptr && isFnType(p->ty->elem))
      return retype(p, p->ty->elem->elem);
    if (isVla(p->ty->elem))
      return mkVlaExpr(cast(p, types.ptr(types.tu8)), p->ty->elem, l);
    Expr* e = mk(EK::Deref, p->ty->elem, l);
    e->a = p;
    return e;
  }
  // C++: e as a prvalue of the type t
  Expr* prvalue(Expr* e, Type* t) {
    e = cast(rv(e), t);
    if (!isLval(e))
      return e;
    Expr* c = mk(EK::Cast, e->ty->unqual(), e->loc);
    c->a = e;
    return c;
  }
  // an array or function as the pointer it decays to
  Expr* rvArray(Expr* e) { return e->ty->kind == Type::Array || isFnType(e->ty) ? rv(e) : e; }
  // the value of an operand: arrays and functions as pointers, bit-fields
  // extracted
  Expr* rv(Expr* e);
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
    if (wideOf(e->ty))
      return fromWide(e, types.tbool);
    if (complexElemOf(e->ty))
      return isTrue(complexBinary(T_NE, e, num(0, tint, e->loc), e->loc));
    if (cxx && findMemberPtr(e->ty))
      return unary(T_BANG, cxxMemberPtrEq(e, zero(e->ty, e->loc), e->loc), e->loc);
    if (cxx && e->ty->ed)
      e = as(e, e->ty->plain());
    if (cxx && e->ty->plain()->kind == Type::Struct) {
      if (Expr* c = cxxTryConvOp(e, types.tbool, true, e->loc))
        return c;
    }
    // widening keeps the truth of a _Bool
    u8 hint = e->expect;
    Expr* in = e;
    while (in->k == EK::Cast && in->ty->isInt() && in->a->ty->isInt() && in->ty->bits >= in->a->ty->bits)
      in = in->a;
    if (in->k == EK::Cast && in->a->ty->kind == Type::Bool && in->ty->isInt()) {
      if (hint && !in->a->expect)
        in->a->expect = hint;
      return in->a;
    }
    if (!isScalar(e->ty))
      cError(e->loc, "%s is no condition", tn(e->ty));
    if (e->k == EK::Int || e->k == EK::Float)
      return num(e->k == EK::Int ? e->ival != 0 : !fval(e).zero(), types.tbool, e->loc);
    Address a;
    if (isPtr(e->ty) && address(e, a) && truth(a) >= 0)
      return num((u64)truth(a), types.tbool, e->loc);
    Expr* c = mk(EK::Binary, types.tbool, e->loc);
    c->op = T_NE;
    c->expect = hint;
    c->a = e;
    c->b = isPtr(e->ty) ? mk(EK::Null, e->ty, e->loc) : zero(e->ty, e->loc);
    return c;
  }
  Expr* intToFloatConst(Expr* e, Type* t) {
    bool neg = e->ty->plain()->sign && (i64)e->ival < 0;
    return fnum(Real::of(neg ? 0 - e->ival : e->ival, neg), t, e->loc);
  }
  // a value to type t, explicitly or with the checks done
  Expr* cast(Expr* e, Type* t);
  // C23's _BitInt(N): BITINT_MAXWIDTH, what an integer of the IR holds
  static constexpr u32 BITINT_MAX = 64;
  static Type* bitInt(u32 n, bool sign) {
    Type* t = n <= 8 ? (sign ? types.ti8 : types.tu8) : n <= 16 ? (sign ? types.ti16 : types.tu16)
                                                    : n <= 32   ? (sign ? types.ti32 : types.tu32)
                                                                : (sign ? types.ti64 : types.tu64);
    Type::Ident id;
    id.width = (u8)n;
    return types.kin(t, id, nullptr);
  }
  Expr* typed(Expr* e, Type* from, Type* t);
  Expr* extended(Expr* e, u32 n);  // from its low n bits
  Expr* converted(Expr* e, Type* want, bool expl);
  Expr* castRep(Expr* e, Type* t);
  // C: e with the rank of its type t (cRank)
  Expr* ranked(Expr* e, CInt t) const {
    if (!cxx)
      e->cRank = t >= C_LLONG ? 2 : t >= C_LONG;
    return e;
  }
  u32 alignment(const Loc& l);
  Type* tintptr() { return tdiff; }
  Type* tuintptr() const { return tsize; }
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
  bool isNullConst(Expr* e) const { return e->k == EK::Null || (e->k == EK::Int && isInt(e->ty) && !e->ival && !(cxx && findMemberPtr(e->ty))) || (e->k == EK::Cast && e->ty->kind == Type::Ptr && e->ty->elem->kind == Type::Void && e->a->k == EK::Int && !e->a->ival); }
  // as by assignment (6.5.16.1)
  Expr* convert(Expr* e, Type* t, const char* what);
  Expr* convertRep(Expr* e, Type* t, const char* what);
  // [conv.prom]
  Type* promoted(Type* t) const {
    if (cxx && t->ed)
      return enumOf(t)->scoped ? t : enumOf(t)->promo;
    if (t->kind == Type::Bool || (t->isInt() && t->bits < tint->bits))
      return tint;
    // the kinds of their own: as the integer of their values
    if (t->id.rank < 4 || !t->isInt())
      return t;
    return t->bits > tint->bits ? tulong : t->sign ? tint
                                                   : tuint;
  }
  // the type for _BitInt's operations: int or the integer that holds it
  Type* bitIntIn(Type* t) const {
    return t->bits > tint->bits ? t->plain() : t->sign ? tint
                                                       : tuint;
  }
  // 6.3.1.1: types narrower than int become int
  Expr* promote(Expr* e) {
    bool bits = isBits(e);
    u32 w = bits ? bitRefs[(u32)e->ival].bits : 0;
    e = rv(e);
    if (cxx && !bits && isScalar(e->ty)) {
      Type* p = promoted(e->ty);
      // a scoped enumeration of bool: compared as its values
      return e->ty->ed || p != e->ty ? cast(e, p->kind == Type::Bool ? tint : p) : e;
    }
    if (cxx && e->ty->ed)
      return enumOf(e->ty)->scoped ? e : cast(e, enumOf(e->ty)->promo);
    if (e->ty->id.width)  // C23 6.3.1.1p2
      return e;
    if (bits && w <= tint->bits && e->ty->isInt())
      return cast(e, w == tint->bits && !e->ty->sign ? tuint : tint);
    if (e->cRank == RANK_SHORT) {
      e = A.make<Expr>(*e);
      e->cRank = 0;
    }
    Type* p = promoted(e->ty);
    return p != e->ty ? cast(e, p) : e;
  }
  // an integer type's rank as cRank: 1 long, 2 long long, 0 int (6.3.1.1)
  u8 intRank(Type* t, u8 rank) const {
    bool l64 = tlong->bits == 64;
    return t->bits == 64 ? (l64 ? (rank == 2 ? 2 : 1) : 2) : t->bits > tint->bits || (rank == 1 && t->bits == 32 && !l64);
  }
  // a type as _Generic distinguishes them: with the rank that a C type does not have
  struct GenericType {
    Type* ty = nullptr;
    u8 rank = 0;
    bool operator==(const GenericType& o) const { return ty == o.ty && rank == o.rank; }
  };
  GenericType genericType(Type* t, u8 rank) const {
    Type *of = t->plain(), *given = t;
    if (t->kind == Type::Ptr && t->elem->id.width)
      return GenericType{t->unqual(), 0};
    if (t->kind == Type::Ptr) {
      Type* q = types.qual(of->elem->plain(), t->elem->vol, t->elem->atom, false, 0);
      t = types.ptr(t->elem->isConst() ? types.constOf(q) : q);
      of = q->plain();
    } else {
      t = of;
    }
    if (given->id.width)
      return GenericType{given->unqual(), 0};
    if (of->isInt() && of->bits >= 32)
      rank = intRank(of, rank);
    else if (!of->isInt() || (rank != 3 && rank != RANK_SHORT))
      rank = 0;
    return GenericType{t, rank};
  }
  // of an operation's result of type t
  u8 arithRank(Type* t, Expr* a, Expr* b) const {
    u8 r = 0;
    for (Expr* e : {a, b}) {
      Type* x = e->ty->plain();
      u8 er = t->isInt() && x->isInt() && x->bits == t->bits ? intRank(x, e->cRank) : 0;
      if (er > r)
        r = er;
    }
    return r;
  }
  // 6.3.1.8; [expr.arith.conv]; long double outranks a double of its size
  Type* common(Type* a, Type* b) const {
    a = a->unqual();
    b = b->unqual();
    if (a->isFloat() || b->isFloat())
      return !b->isFloat() || (a->isFloat() && (a->bits > b->bits || (a->bits == b->bits && b != tldouble))) ? a : b;
    if (cxx) {
      // conversion ranks: int, long, long long
      auto rank = [&](Type* t) { return t->id.rank ? t->id.rank : t->bits <= tint->bits ? 0
                                                              : t->bits == tlong->bits  ? 1
                                                                                        : 2; };
      u32 ra = rank(a), rb = rank(b), r = ra > rb ? ra : rb;
      bool sign = a->sign && b->sign;
      if (a->sign != b->sign) {
        Type *s = a->sign ? a : b, *u = a->sign ? b : a;
        sign = rank(s) > rank(u) && s->bits > u->bits;
      }
      return r == 2 ? (sign ? tllong : tullong) : r  ? (sign ? tlong : tulong)
                                              : sign ? tint
                                                     : tuint;
    }
    // of one width the standard type has the higher rank
    const u32 wa = a->id.width ? a->id.width : a->bits, wb = b->id.width ? b->id.width : b->bits;
    if (wa != wb)
      return wa > wb ? a : b;
    if (a->id.width && !b->id.width)
      std::swap(a, b);
    return !a->id.width && b->id.width && a->sign && !b->sign ? unitType(a)
           : a->id.width || !b->id.width                      ? (a->sign ? b : a)
                                                              : a;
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
  // whether it is known to be not null, or an integer's value (1, 0), else -1
  static i32 truth(const Address& a) { return !a.any() ? a.off != 0 : a.str || a.fn ? (a.fn && a.fn->weak ? -1 : 1)
                                                                                    : (a.var->weak ? -1 : 1); }
  bool lvAddress(Expr* e, Address& a) const;
  bool address(Expr* e, Address& a) const;
  bool foldAddresses(Tok op, const Address& x, const Address& y, Address& r) const;
  bool evalInt(Expr* e, i64& v) const;
  // an integer constant expression as its literal; the operators fold theirs
  Expr* fold(Expr* e) {
    e = rv(e);
    i64 v;
    return isInt(e->ty) && e->k != EK::Int && evalInt(e, v) ? num((u64)v, e->ty->unqual(), e->loc) : e;
  }
  // of an expression that has to be constant, or is where it can ([expr.const])
  bool manifest = false, strictConst = false;  // strictConst: C 6.6p6, without const objects
  const Expr* constObject(const Expr* e) const;
  Expr* foldConst(Expr* e) {
    bool saved = manifest;
    manifest = true;
    e = fold(e);
    if (i64 v; cxx && e->k != EK::Int && isInt(e->ty) && cxxEvalInt(e, v))
      e = num((u64)v, e->ty->unqual(), e->loc);
    manifest = saved;
    return e;
  }
  Expr* constEval(const Loc& l) {
    Expr* e = mk(EK::Call, types.tbool, l);
    e->builtin = BI_CONST_EVAL;
    return e;
  }
  i64 constInt(const char* what) {
    Loc l = loc();
    return constOf(conditional(), what, l);
  }
  // a condition: any value but 0
  bool constCond(const char* what) {
    Loc l = loc();
    Expr* e = conditional();
    return constOf(wideOf(e->ty) || (cxx && !isInt(e->ty)) ? convert(e, types.tbool, what) : e, what, l) != 0;
  }
  // e folded, one of type __int128 as the 64 bits that say all of its value
  Expr* foldWord(Expr* e, const Loc& l) {
    if (!wideOf(e->ty))
      return foldConst(e);
    Expr* x = foldConst(cast(e, wideOf(e->ty) == 2 ? types.tu64 : types.ti64));
    if (x->k == EK::Int && !foldConst(binary(T_EQ, e, x, l))->ival)
      cError(l, "the constant does not fit 64 bits");
    return x;
  }
  i64 constOf(Expr* e, const char* what, const Loc& l) {
    bool saved = strictConst;
    strictConst = !cxx;
    e = foldWord(e, l);
    strictConst = saved;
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
    e = foldConst(e);
    if (e->k == EK::Int || e->k == EK::Float)
      return true;
    Address a;
    return e->ty->size() == types.ptrBytes && !e->ty->isFloat() && address(e, a);
  }
  // an initializer of static storage as literals and addresses
  Expr* tryConstant(Expr* raw) {
    Expr* volatile iv = nullptr;
    return sfinae([&] { iv = constant(raw); }) ? iv : nullptr;
  }
  Expr* constant(Expr* e) {
    if (e->k == EK::Str && e->ty->kind == Type::Array)  // of an #embed
      return e;
    if (cxx && e->k == EK::Name && e->var && e->var->value)
      return constant(e->var->value);
    if (e->k == EK::ArrayLit || e->k == EK::StructLit) {
      for (Expr*& x : e->args)
        if (x)
          x = constant(x);
      return e;
    }
    e = foldConst(e);
    if (e->k == EK::Int || e->k == EK::Float)
      return e;
    if (wideOf(e->ty))
      if (Expr* w = wideConst(e))
        return w;
    Address a;
    if (e->ty->size() != types.ptrBytes || e->ty->isFloat() || !address(e, a))
      cError(e->loc, "the initializer of a static object has to be constant");
    if (!a.any())
      return num((u64)a.off, e->ty->unqual(), e->loc);
    Expr* x = mk(EK::Addr, e->ty, e->loc);
    x->fn = a.fn;
    if (!a.fn)
      x->var = a.var;
    x->sym = a.sym;
    x->ival = (u64)a.off;
    return x;
  }

  // w: the width of a bit-field of type t
  void checkBitField(Type* t, i64 w, bool named, const Loc& l) {
    if (wideOf(t))
      cError(l, "a bit-field of %s is not supported yet", tn(t));
    const i64 most = t->kind == Type::Bool ? 1 : t->id.width ? t->id.width
                                                             : t->bits;
    // C++: the bits above the type's are padding
    if (!isInt(t) || w < 0 || (w > most && !cxx) || (!w && named))
      cError(l, "not a valid bit-field");
  }

  // --- operators (6.5) ---
  Expr* binary(Tok op, Expr* a, Expr* b, const Loc& l);
  Expr* mkBin(Tok op, Expr* a, Expr* b, Type* t, const Loc& l) {
    Expr* e = mk(EK::Binary, t, l);
    e->op = op;
    e->a = a;
    e->b = b;
    e->noOvf = op == T_SLASH || op == T_PERCENT || op == T_PLUS || op == T_MINUS || op == T_STAR || op == T_SHL || op == T_SHR;
    return e;
  }
  Expr* foldRel(Tok op, i64 x, i64 y, bool u, const Loc& l) {
    u64 r = 0;
    foldTokInt(op, (u64)x, (u64)y, 64, !u, r);
    return num(r, cxx ? types.tbool : tint, l);
  }
  // not where the behaviour is undefined
  bool foldInt(Tok op, u64 x, u64 y, Type* t, u64& r) const {
    // in C a constant expression that overflows is only warned about
    return !(cxx && !m.wrapv && t->sign && tokOverflows(op, x, y, t->bits)) && foldTokInt(op, x, y, t->bits, t->sign, r);
  }
  // the size of what a pointer points to; void and functions count bytes
  u64 stride(Type* p, const Loc& l) {
    if (p->kind == Type::Fn || p->elem->kind == Type::Void)
      return 1;
    needComplete(p->elem, l);
    return p->elem->size();
  }
  Expr* advance(Expr* p, Expr* i, bool neg, const Loc& l) {
    Type* t = p->ty->unqual();
    if (t->kind == Type::Ptr && isVla(t->elem)) {
      Expr* idx = cast(i, tintptr());
      if (neg)
        idx = unary(T_MINUS, idx, l);
      Expr* off = mkBin(T_STAR, idx, cast(vlaSize(t->elem, l), tintptr()), tintptr(), l);
      Vec<Stmt*> ss;
      if (hasEffects(p)) {
        // it may give the length its value
        Var* v = newVar(0, t, l);
        ss.push(let(v, p, l));
        p = nameOf(v, l);
      }
      Expr* bp = cast(p, types.ptr(types.tu8));
      Expr* r = retype(addrOf(index(bp, off, l), types.ptr(types.tu8)), t);
      return ss.n ? seq(ss, r) : r;
    }
    stride(t, l);
    if (neg)
      i = unary(T_MINUS, cast(i, tintptr()), l);
    bool bytes = t->kind == Type::Fn || t->elem->kind == Type::Void;
    if (bytes)
      p = cast(p, types.ptr(types.tu8));
    Expr* r = retype(addrOf(index(p, i, l), t), t);
    r->cRank = p->cRank;
    return r;
  }
  Expr* index(Expr* a, Expr* i, const Loc& l) {
    Expr* e = mk(EK::Index, a->ty->elem, l);
    e->a = a;
    e->b = i;
    e->cRank = a->cRank;
    if (a->ty->kind == Type::Array)
      e->cConst = a->cConst;
    return e;
  }
  Expr* unary(Tok op, Expr* e, const Loc& l);

  // an lvalue that can be read and written without evaluating it twice
  Expr* once(Expr* e, Vec<Stmt*>& ss);
  Expr* bitRef(const BitRef& r, Expr* like) {
    Expr* f = mk(EK::Field, like->ty, like->loc);
    f->op = T_COLON;
    f->ival = bitRefs.n;
    f->a = like->a;
    bitRefs.push(r);
    return f;
  }
  // l = v, v converted to l's type
  Stmt* store(Expr* l, Expr* v);
  // the class object l to write: without its tail padding, which others may
  // use, unless it is a whole variable
  Expr* partOf(Expr* l) {
    if (!cxx || l->k == EK::Name || l->ty->plain()->kind != Type::Struct || !cxxClassOf(l->ty)->partTy)
      return l;
    Expr* p = A.make<Expr>(*l);
    p->ty = cxxClassOf(l->ty)->partTy;
    return p;
  }
  // l is a new object with v's bytes, no copy that v's destructor is called for
  Stmt* initStore(Expr* l, Expr* v) {
    Stmt* s = store(l, v);
    s->ctor = true;
    return s;
  }
  // C11 6.3.2.1p1: a struct with a const member, also in its members
  static bool hasConst(const Type* t) {
    while (t->kind == Type::Array)
      t = t->elem->plain();
    if (t->kind != Type::Struct || !t->sd)
      return false;
    for (const Member_& m : ((const CStruct*)t->sd)->members)
      if (m.isConst || hasConst(m.ty->plain()))
        return true;
    return false;
  }
  bool compatible(Type* x, Type* y) const;
  void checkPointers(Type* t, Type* f, const char* what, const Loc& l);
  void comparePointers(Expr*& a, Expr*& b, const Loc& l);
  void modifiable(Expr* l) {
    if (!isLval(l) || l->ty->kind == Type::Array)
      cError(l->loc, "not a modifiable lvalue");
    needComplete(l->ty, l->loc);
    Expr* r = l;
    while ((r->k == EK::Field || r->k == EK::Index) && r->a && !isPtr(r->a->ty))
      r = r->a;
    if (r->k == EK::Name && r->var && !r->var->mut)
      cError(l->loc, "assignment to read-only variable");
    if (!cxx && (l->cConst || l->ty->isConst() || hasConst(l->ty->plain())))
      cError(l->loc, "assignment to a const object");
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
  Type* complexType(Type* elem, const Loc& l);
  // the parts of a constant e as te, those of a real one with 0
  bool complexConst(Expr* e, Type* te, Expr*& re, Expr*& im) {
    bool lit = e->k == EK::StructLit && complexElemOf(e->ty);
    re = lit ? e->args[0] : e;
    im = lit ? e->args[1] : zero(te, e->loc);
    auto cnst = [](Expr* x) { return x->k == EK::Int || x->k == EK::Float; };
    if (!cnst(re) || !cnst(im))
      return false;
    re = cast(re, te);
    im = cast(im, te);
    return cnst(re) && cnst(im);
  }
  Expr* complexPart(Expr* e, Type* ce, bool im, const Loc& l) {
    return e->k == EK::StructLit && !hasEffects(e) ? e->args[im] : field(e, ce, im ? ce->size() : 0, l);
  }
  // after ss, whose variables re and im may use
  Expr* complexOf(Type* ct, Expr* re, Expr* im, Vec<Stmt*>& ss, const Loc& l) {
    Type* te = complexElemOf(ct);
    Vec<Expr*> parts;
    parts.push(cast(re, te));
    parts.push(cast(im, te));
    Expr* lit = mk(EK::StructLit, ct, l);
    lit->args = A.slice(parts);
    return ss.n ? seq(ss, lit) : lit;
  }
  Expr* makeComplex(Expr* e, Type* ct, Type* te, const Loc& l) {
    e = rv(e);
    if (e->ty->plain() == ct)
      return e;
    Vec<Stmt*> ss;
    Expr *re, *im;
    if (complexConst(e, te, re, im))
      return complexOf(ct, re, im, ss, l);
    if (Type* fe = complexElemOf(e->ty)) {
      Var* tv = newVar(0, e->ty->unqual(), l);
      tv->mem = true;
      ss.push(let(tv, e, l));
      re = cast(field(nameOf(tv, l), fe, 0, l), te);
      im = cast(field(nameOf(tv, l), fe, fe->size(), l), te);
    } else {
      re = cast(e, te);
      im = zero(te, l);
    }
    return complexOf(ct, re, im, ss, l);
  }
  Expr* complexBinary(Tok op, Expr* a, Expr* b, const Loc& l);
  // builtins.cc
  Expr* builtin(Sym s, const Loc& l);
  Expr* riscvBuiltin(Sym s, const Loc& l);
  Expr* fpClassFn(std::string_view s, const Loc& l);
  Expr* fpArg(Vec<Stmt*>& ss, Type* t, const Loc& l);
  Expr* fpKeep(Expr* a, Vec<Stmt*>& ss, const Loc& l);
  Expr* fpTest(u8 what, Expr* x, const Loc& l);
  Expr* bitCount(u8 what, Expr* a, Expr* other, const Loc& l);
  Expr* powi(Type* t, const Loc& l);
  Expr* vaArg(Expr* ap, Type* ty, const Loc& l);
  bool bytesLeft(Expr* p, bool part, u64& left);
  Expr* libFn(Sym name, const char* sig, Type* ft, const Loc& l);
  Expr* unchecked(Expr* f, Vec<Expr*>& args, const Loc& l);
  // GNU C's vectors (vec.cc)
  struct VecX;
  enum : u8 { VEC_SHUFFLE,
              VEC_SHUFFLE_LIST,
              VEC_CONVERT,
              VEC_MACHINE,
              VEC_MOVMSKPS,
              VEC_MINPS,
              VEC_MAXPS };
  Vec<Type*> vecTypes;
  Vec<VecX*> vecs;  // by Expr::ival of their values, from 1
  Loc vecAttr;      // of the attribute read last, until a type takes it
  u64 vecBytes = 0;
  static Type* vecElemOf(Type* t) {
    t = t->plain();
    return t->kind == Type::Struct && t->sd ? ((CStruct*)t->sd)->vecElem : nullptr;
  }
  Type* vecType(Type* elem, u64 bytes, const Loc& l);
  Type* vecOn(Type* t);
  bool hasVec(Type* t) const;
  bool vecAbi() const;
  void noVecAbi(Type* ft, const Loc& l);
  Type* vecTruthType(Type* et) const;
  Expr* vecLanes(Expr* v, const Loc& l);
  Expr* vecLane(Expr* v, Expr* i, const Loc& l);
  VecX* vecNode(u8 k, Type* ty, VecX* a = nullptr, VecX* b = nullptr, VecX* c = nullptr);
  VecX* vecKnown(const Expr* e) const;
  Expr* vecSqrt(Expr* v, const Loc& l);
  bool vecPure(const Expr* e) const;
  bool vecConst(Expr* e, Vec<Expr*>& lanes);
  VecX* vecOperand(Expr* e, bool copy = false, bool fuse = true);
  VecX* vecScalar(Expr* e, Type* et, bool count = false);
  Expr* vecAt(VecX* x, Expr* i, const Loc& l);
  static bool vecFixed(const VecX* x);
  Expr* vecMade(VecX* x, Vec<Stmt*>& ss, Var* v, const Loc& l);
  Expr* vecValue(VecX* x, const Loc& l);
  Expr* vecUnary(Tok op, Expr* e, const Loc& l);
  Expr* vecBinary(Tok op, Expr* a, Expr* b, const Loc& l);
  Expr* vecSelect(Expr* c, Expr* a, Expr* b, const Loc& l);
  Expr* vecConvert(Expr* e, Type* t, bool expl);
  Expr* vecBuiltin(u8 what, const Loc& l);
  Expr* vecMachine(const Loc& l, u8 what);
  // __int128 (wide.cc): CStruct::wide, 0 for other types
  Type* wideTypes[2] = {};
  // is d no class for the language?
  static bool cxxPlain(const CStruct* d) { return d->isMemberFn || d->wide || d->complexElem || d->vecElem; }
  static u8 wideOf(Type* t) {
    t = t->plain();
    return t->kind == Type::Struct && t->sd ? ((CStruct*)t->sd)->wide : 0;
  }
  Type* wideType(bool sign, const Loc& l);
  struct Words {
    Expr *lo, *hi;  // constants or names of variables
  };
  Var* wideVar(Expr* e, Vec<Stmt*>& ss);
  Expr* kept(Expr* e, Vec<Stmt*>& ss);
  Words wideWords(Expr* e, Vec<Stmt*>& ss);
  Expr* wideCall(const char* name, Vec<Expr*>& args, const Loc& l);
  Words floatWords(Expr* e, Vec<Stmt*>& ss);
  Expr* wideToFloat(const Words& w, bool sign, Type* t, const Loc& l);
  void wideDivide(bool rem, bool sign, Words& x, const Words& y, Vec<Stmt*>& ss, const Loc& l);
  Expr* wideOfWords(Type* t, Expr* lo, Expr* hi, Vec<Stmt*>& ss, const Loc& l);
  Expr* toWide(Expr* e, Type* t);
  Expr* wideConst(Expr* e);
  Expr* fromWide(Expr* e, Type* t);
  Expr* wideUnary(Tok op, Expr* e, const Loc& l);
  Expr* wideBinary(Tok op, Expr* a, Expr* b, const Loc& l);
  Type* atomicType(Type* t, const Loc& l) {
    Type* p = t->plain();
    if (t->id.width)
      cError(l, "'_Atomic' %s is not supported yet", tn(t));
    u64 s = p->isNum() || p->kind == Type::Bool || p->kind == Type::Ptr || p->kind == Type::Fn ? p->size() : 0;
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
    if (v->ty->isFloat() == to->isFloat())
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
  // the object at pointer p of type t, with memory order mo; a float through
  // the lock or an exchange (lower.cc) as its bits
  Expr* atomLoad(Expr* p, Type* t, MemOrder mo, const Loc& l) {
    Type* r = t->isFloat() && t->size() > T.wordBits() / 8 ? atomRep(t) : t;
    return atomBits(atomCall(BI_ATOMIC_LOAD, r, retype(p, types.ptr(r)), num(mo, types.ti32, l), nullptr, l), t);
  }
  Expr* atomStore(Expr* p, Type* t, Expr* v, MemOrder mo, const Loc& l) {
    Type* r = t->isFloat() && (t->size() > T.wordBits() / 8 || (T.features & (FT_ATOMIC_CALLS | FT_ATOMIC_LIB))) ? atomRep(t) : t;
    return atomCall(BI_ATOMIC_STORE, types.tvoid, retype(p, types.ptr(r)), atomBits(v, r), num(mo, types.ti32, l), l);
  }
  Expr* atomicAssign(Expr* l, Expr* r, const Loc& at_) {
    Type* t = l->ty->unqual();
    r = convert(r, t, "assignment");
    Vec<Stmt*> ss;
    Var* v = newVar(0, t, at_);
    ss.push(let(v, r, at_));
    ss.push(exprStmt(atomStore(addrOf(l, types.ptr(l->ty)), t, nameOf(v, at_), MO_SEQ_CST, at_)));
    return seq(ss, nameOf(v, at_));
  }
  // *p op= x on the object of type t at p (T_TILDE: GCC's nand, ~(old & x)),
  // the old value (post) or the new: integers' + - | & ^ by the fetch
  // operations, the others by a compare-exchange loop of the object's bits
  Expr* atomRmw(Tok op, Expr* p, Type* t, Expr* x, bool post, const Loc& at_);
  Expr* atomicUpdate(Tok op, Expr* l, Expr* r, bool post, const Loc& at_) {
    return atomRmw(op, addrOf(l, types.ptr(l->ty)), l->ty->unqual(), rv(r), post, at_);
  }
  // GCC's __atomic and __sync builtins (GCC manual, "Built-in Functions for
  // Memory Model Aware Atomic Operations" and "Legacy __sync Built-in
  // Functions"), at the name's '('; nullptr for other names. Loads, stores and
  // fences have their order, read-modify-write operations are always
  // sequentially consistent.
  // __c11_atomic_fetch_add and _sub (stdatomic.h's) scale pointers' operands.
  Expr* atomicBuiltin(std::string_view s, const Loc& l);
  static bool isAtomicBuiltin(std::string_view s);
  static bool isFence(std::string_view s);
  Expr* assign(Expr* l, Expr* r, const Loc& at_);
  // l op= r; post: the value is the one before
  Expr* update(Tok op, Expr* l, Expr* r, bool post, const Loc& at_);
  // a statement's expression without its value
  static void dropValue(Stmt* s) {
    bool joined = true;
    while (s->k == SK::Expr && s->e->k == EK::Block) {
      if (s->e->ty && s->e->ty->plain()->kind == Type::Struct && s->e->ty->plain()->sd->dtor)
        return;
      Stmt* b = s->e->st;
      bool tail = b->tail;
      joined &= !b->full;
      *s = *b;
      s->joined = joined;
      s->tail = false;
      s->ty = nullptr;
      if (!tail || !s->body.n)
        return;
      Stmt* last = s->body[s->body.n - 1];
      last->tail = false;
      last->ty = nullptr;
      if (last->e->k == EK::Name && !last->e->ty->vol) {
        s->body.n--;
        return;
      }
      s = last;
    }
  }

  Type* cxxComposite(Type* x, Type* y, bool top = true) const;
  Type* composite(Type* x, Type* y);
  Expr* select(Expr* c, Expr* a, Expr* b, const Loc& l);

  Expr* cxxOuterThis(const Loc& l) {
    Type *c = full(curClass->lamOuterClass->ty, curClass->lamOuterThisConst), *p = types.ptr(c);
    if (curClass->lamThisCopy)
      return addrOf(field(nameOf(thisVar, l), c, curClass->lamThisOff, l), p);
    return field(nameOf(thisVar, l), p, curClass->lamThisOff, l);
  }
  // r, after e for its effects
  Expr* after(Expr* e, Expr* r) {
    Vec<Stmt*> ss;
    ss.push(effect(e));
    if (!cxx || !isLval(r) || isBits(r))
      return seq(ss, rv(r));
    Expr* x;
    if (r->ty->plain()->kind != Type::Struct && r->ty->plain()->kind != Type::Array && !r->ty->atom && !isVla(r->ty) && !isFnType(r->ty))
      x = seq(ss, r);
    else
      x = deref(seq(ss, addrOf(r, types.ptr(r->ty->unqual()))), r->loc);
    x->cConst = r->cConst;
    x->cXval = r->cXval;
    return x;
  }
  Expr* expr() {
    Expr* e = assignment();
    for (u32 n = 0; k() == T_COMMA; chained(n)) {
      Loc cl = loc();
      at++;
      Expr* ops[2] = {e, nullptr};
      Expr* r = ops[1] = assignment();
      if (Expr* ov = cxx ? cxxOperator("operator,", ops, countof(ops), cl, T_COMMA) : nullptr) {
        e = ov;
        continue;
      }
      e = after(e, r);
    }
    return e;
  }
  Expr* cxxBracedExpr(Type* rt, const Loc& l, Vec<Stmt*>* keep = nullptr);
  Expr* cxxRightFirst(Expr* l, Expr* r, Vec<Stmt*>& ss, bool reads);
  Expr* assignment();
  Expr* assignWith(u16 op, Expr* l, Expr* r, const Loc& at_);
  static u16 assignedOp(u16 op);
  Expr* conditional();
  Expr* binaries(int min);
  Expr* castExpr();
  // 6.5.2.5: an object of the enclosing block; within a struct, so arrays
  // are assigned like one
  Expr* compound(Type* t, const Loc& l);
  Expr* sizeofExpr(bool align);
  Expr* unaryExpr();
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
  Expr* member(Expr* e, Sym s, const Loc& l);
  // aligned as its struct is at off, its accesses alias what the struct's do
  Expr* field(Expr* a, Type* t, u64 off, const Loc& l) {
    Type* o = a->ty->kind == Type::Ptr ? a->ty->elem : a->ty;
    if (o->kind == Type::Struct) {
      u32 al = o->align();
      while (off % al)
        al /= 2;
      if (al < t->align())
        t = types.aligned(t, al);
      if (o->any)
        t = types.aliasing(t);
    }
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
  void bitParts(const BitRef& r, bool write, Vec<BitPart>& ps);
  Expr* bitUnit(const BitRef& r, const BitPart& p, const Loc& l);
  Expr* bitValue(const BitRef& r, const Vec<BitPart>& ps, const Vec<Expr*>& units, Type* t, const Loc& l);
  Expr* bitUpdate(Tok op, Expr* l, Expr* r, bool post, const Loc& at_);
  Expr* bitMember(Expr* e, const Member_& x, bool vol, const Loc& l);
  Expr* memberField(Expr* base, const Member_& mb, const Loc& l) {
    return mb.isBit ? bitMember(base, mb, false, l)
                    : field(base, mb.isRef ? full(mb.ty, mb.isConst, true, mb.isRvalRef) : mb.ty, mb.off, l);
  }
  Expr* postfix(Expr* e);
  Expr* call(Expr* f);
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
    v->pub = v->variant = true;
    v->returnsTwice = f->returnsTwice;
    v->cConv = true;
    v->ty = t;
    v->ret = t->elem;
    addFunc(v);
    variants.push(v);
    return v;
  }
  // the calls through one, of functions a later file may define: those go
  // through the definition's address (finishAll())
  Vec<Pair<Expr*, Func*>> variantCalls;
  void callVariant(Expr* e, Func* f, Type* t) {
    e->fn = variant(f, t);
    variantCalls.push(makePair(e, f));
  }
  // the type of a function without its '...'
  Type* fixedPart(Type* ft) {
    if (!variadic(ft))
      return ft;
    Vec<Type*> fixed;
    for (u32 k = 0; k + 1 < ft->params.n; k++)
      fixed.push(ft->params[k]);
    return types.fn(ft->elem, fixed);
  }
  // how the ABIs pass the arguments of '...' other than as declared ones
  void varArgs(Vec<Expr*>& av, Vec<Type*>& ts, u32 np, Type* ret, const Loc& l);
  Expr* builtinCall(const BuiltinName& b) {
    Loc l = loc();
    at++;
    u32 w = b.bits ? b.bits : tulong->bits;
    if (b.bi == BI_SQRT && w == 80 && T.longDouble >= RF_QUAD)  // no instruction
      return libFn(strtab.intern("sqrtl"), "mm", tldouble, l);
    expect(T_LPAREN);
    Type* t = b.fp                 ? (w == 32 ? types.tf32 : w == 80 ? tldouble
                                                                     : types.tf64)
              : w == 16            ? types.tu16
              : !b.bits            ? tulong
              : w == 32            ? (b.same ? int32(false) : tuint)
              : tulong->bits == 64 ? tulong
                                   : tullong;
    Vec<Expr*> av;
    av.push(convert(assignment(), t, "argument"));
    expect(T_RPAREN);
    Expr* e = mk(EK::Call, t, l);
    e->builtin = b.bi;
    e->noOvf = b.bi == BI_CLZ || b.bi == BI_CTZ;
    e->args = A.slice(av);
    return b.same ? e : cast(e, tint);
  }
  // the last variable or member named: its expression and declared type
  struct Entity {
    Expr* e = nullptr;
    Type* ty = nullptr;
    u8 ref = 0;  // 1 '&', 2 '&&'
    bool cnst = false;
  } cxxNamed;
  Expr* cxxNames(Expr* x, const Ent* e) {
    cxxNamed = Entity{x, e->ty, u8(e->isRef && !e->isBinding ? 1 + e->isRvalRef : 0), e->cnst};
    return x;
  }
  Expr* cxxNames(Expr* x, const Member_& m) {
    if (m.capOf)
      return cxxNames(x, m.capOf);
    cxxNamed = Entity{x, m.ty, u8(m.isRef ? 1 + m.isRvalRef : 0), m.isConst};
    return x;
  }
  Entity cxxDecltype(Expr* e, bool paren);
  // are the tokens read since 'from' one group?
  bool inParens(u32 from) const { return toks[from].k == T_LPAREN && skipGroup(from) == at; }
  // the placeholder type decltype(auto) of D, a declarator or a specifier, by the same
  template <class D>
  void cxxDeclAuto(D& d, Expr* e, bool paren) {
    const Entity t = cxxDecltype(e, paren);
    d.ty = t.ty;
    d.isRef = t.ref;
    d.isRvalRef = t.ref == 2;
    d.cnst = t.cnst;
  }
  Expr* use(Ent* e, Sym s, const Loc& l);
  Expr* useOf(Ent* e, Sym s, const Loc& l);
  u32 valueDepth = 0;  // the block that gives a value, 0 for none
  Expr* primary();
  Expr* cxxPrimaryBuiltin(const Loc& l);
  Expr* overflowBuiltin(std::string_view n, const Loc& l);
  // 6.4.4.1 and 6.4.4.2
  Expr* number(const CTok& t);
  Expr* string();
  Type* wideString(u32 n);
  void wideElems(Type* et, Vec<u32>& out);

  // --- initializers (6.7.9) ---
  struct Init {
    static constexpr bool relocatable = true;
    // the elements, or the members as written, that are given: by index until one
    // comes before the last, then 'far' finds them until order()
    struct Part {
      u32 at;
      Init* i;
    };
    Vec<Part> sub;
    SymMap<Init*>* far = nullptr;
    // runs of an integer array's elements given as the bytes [off, off + n) of s, in order;
    // the parts given for some of them come after
    struct Bytes {
      Type* elem;
      Loc loc;
      Sym s;
      u32 at, off, n;
    };
    Vec<Bytes>* bytes = nullptr;
    u32 len = 0;  // the last one's index + 1
    Expr* e = nullptr;
    i32 which = -1;      // a union's member
    bool whole = false;  // given as one, not only by designators of its parts
    // to be given as one: what its parts were given before is overridden
    void all() {
      none();
      e = nullptr;
      which = -1;
      whole = true;
    }
    void none() {
      sub.clear();
      far = nullptr;
      bytes = nullptr;
      len = 0;
    }
    Init* find(u32 n) const {
      if (far)
        return far->find(n);
      if (n >= len)
        return nullptr;
      u32 lo = 0, hi = sub.n;
      while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (sub[mid].at < n)
          lo = mid + 1;
        else
          hi = mid;
      }
      return lo < sub.n && sub[lo].at == n ? sub[lo].i : nullptr;
    }
    void add(u32 n, Init* x, Arena& A) {
      if (n < len && !far) {
        far = A.make<SymMap<Init*>>();
        for (const Part& p : sub)
          far->set(p.at, p.i);
      }
      if (far)
        far->set(n, x);
      sub.push(Part{n, x});
      len = n < len ? len : n + 1;
    }
    void order() {
      if (far)
        msort(sub, [](const Part& a, const Part& b) { return a.at < b.at; });
      far = nullptr;
    }
  };
  u32 embedOff = 0;  // the bytes read of the C_EMBED token here
  void pastEmbed(u32 n) {
    embedOff += n;
    if (embedOff == strtab.len(peek().s)) {
      embedOff = 0;
      at++;
    }
  }
  Expr* embedByte() {
    Expr* e = num((u8)S(peek().s)[embedOff], tint, loc());
    pastEmbed(1);
    return e;
  }
  // the elements of b as parts
  void splitBytes(Init* i, const Init::Bytes& b, bool override) {
    for (u32 k = 0; k < b.n; k++) {
      if (!override && i->find(b.at + k))
        continue;
      Init* x = subInit(i, b.at + k);
      x->all();
      x->e = num((u8)S(b.s)[b.off + k], b.elem, b.loc);
    }
  }
  void addBytes(Init* i, const Init::Bytes& b) {
    if (b.at < i->len) {
      splitBytes(i, b, true);
      return;
    }
    if (!i->bytes)
      i->bytes = A.make<Vec<Init::Bytes>>();
    i->bytes->push(b);
    i->len = b.at + b.n;
  }
  // the value read at token 'from' to see whether it is the whole struct's
  struct {
    u32 from, end;
    Expr* e;
  } initValue = {};
  static bool isChar(Type* t) { return t->kind == Type::Int && t->bits == 8; }
  Init* subInit(Init* i, u32 n) {
    Init* x = i->find(n);
    if (!x)
      i->add(n, x = A.make<Init>(), A);
    return x;
  }
  // an aggregate whose bases are not all values: initialized by its constructors' code
  static bool ctorBases(const CStruct* d) {
    for (const CStruct::BaseSub& b : d->cxxBases)
      if (b.base->hasUserCtor || b.base->nonTrivial)
        return true;
    return false;
  }
  static u32 numSubs(Type* t) { return t->kind == Type::Struct ? ((CStruct*)t->sd)->members.n : t->len ? (u32)t->len
                                                                                                       : UINT32_MAX; }
  static Type* subType(Type* t, u32 n) { return t->kind == Type::Struct ? ((CStruct*)t->sd)->members[n].ty : t->elem; }
  bool strInit(Type* t, Init* i);
  bool literalBraces(Type*& t);
  void initOf(Type* t, Init* i);
  void initList(Type* t, Init* i, u32 n, bool braces);
  void initPart(Type* t, Init* i, u32 n);
  void initExpanded(Type* t, Init* i);
  bool oneInit = false;  // without braces: only the first initializer
  void excessInit(bool first);
  void overrides(Expr* lv, Type* t, Init* i, const Loc& l);
  static void setUnion(Init* i, u32 n) {
    if (i->which != (i32)n)
      i->none();
    i->which = (i32)n;
  }
  bool flexInit = false;  // of an object whose flexible array member takes elements
  Vec<Stmt*> initPre;
  void hoistInit(Init* i) {
    if (!i)
      return;
    if (i->e) {
      Expr* val = fold(i->e);
      bool simple = !fn || val->k == EK::Int || val->k == EK::Float || val->k == EK::Bool || val->k == EK::Null ||
                    val->k == EK::Str;
      if (!simple) {
        Var* tmp = newVar(strtab.intern(""), val->ty->unqual(), val->loc);
        initPre.push(let(tmp, val, val->loc));
        val = nameOf(tmp, val->loc);
      }
      i->e = val;
    }
    i->order();
    for (const Init::Part& s : i->sub)
      hoistInit(s.i);
  }
  void mergeInit(Init* dst, const Init* src) {
    if (src->whole) {
      dst->all();
      dst->e = src->e;
    }
    if (src->which >= 0)
      setUnion(dst, (u32)src->which);
    if (src->bytes)
      for (const Init::Bytes& b : *src->bytes)
        addBytes(dst, b);
    for (const Init::Part& s : src->sub)
      mergeInit(subInit(dst, s.at), s.i);
  }
  // .a[3].b = value; the index after the first is where the list goes on
  u32 designator(Type* t, Init* i);
  // the literal of type t from i; null for zero
  Expr* literal(Type* t, Init* i, const Loc& l);
  // reads an initializer; completes an array's length
  Expr* initializer(Type*& t, const Loc& l, Vec<Stmt*>* pre = nullptr);
  void nullMembers(Expr* e);

  // --- declarations (6.7) ---
  void staticAssert() {
    Loc l = loc();
    at++;
    expect(T_LPAREN);
    const bool v = constCond("a static assertion");
    const char* msg = "";
    if (accept(T_COMMA))
      msg = S(string()->sym);
    expect(T_RPAREN);
    expect(T_SEMI);
    if (!v)
      cError(l, "static assertion failed: %s", msg);
  }
  void use(Func* f) override { addFunc(f); }
  void addFunc(Func* f) {
    if (f->used)
      return;
    if (f->index < m.funcs.n && m.funcs[f->index] == f)
      return;
    f->used = true;
    f->cxx = cxx;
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
    if (!init && cxx && memberPtrs.n && hasMemberPtr(v->ty))
      init = zero(v->ty, v->loc);
    // an initializer of only zeros needs no data
    if (init && (v->mut || v->tls) && allZero(init))
      init = nullptr;
    if (v->pub) {
      Extern* x = ext(v->name);
      x->var = v;
      x->defined = !v->undef;
    }
    Stmt* s = v->decl = mkS(SK::Let, v->loc);
    s->var = v;
    s->e = init;
    m.globals.push(s);
  }
  // "name" after a declarator names its symbol, or its register
  Sym asmName(Sym s, bool reg = false) {
    if (acceptKey(K___asm__)) {
      expect(T_LPAREN);
      s = string()->sym;
      expect(T_RPAREN);
      if (reg)
        return s;
      // it has the prefix that every name gets, or \1 says that it has none
      if (u32 n = strlen(T.symPrefix); n && std::string_view(S(s)).substr(0, n) == T.symPrefix)
        s = strtab.intern(S(s) + n);
      else if (n && T.macho)
        s = strtab.internf("\1%s", S(s));
    }
    return s;
  }
  // a declaration's function attributes, accumulated over redeclarations (C and C++)
  void fnAttrs(Func* f, const Spec& sp, const Declor& d) {
    // a callee with '...' can not know the bytes to pop, the C runtime calls main
    f->cConv |= sp.cConv || d.cConv || variadic(d.ty->elem) || std::string_view(S(f->name)) == "main";
    if (f->cConv && T.cc == CC_I386 && T.pe && f->ty && f->ty->kind == Type::Fn && !f->ty->cConv)
      f->ty = types.fn(f->ty->elem, f->ty->params, f->ty->variadic, true);
    if (sp.regparm) {
      if (noproto(d.ty->elem))
        cError(d.loc, "'regparm' needs a prototype");
      f->regparm = sp.regparm;
      regparmTok = 0;
    }
    f->isConst |= sp.isConst;
    f->isPure |= sp.isPure;
    f->noinline |= sp.noinline;
    f->inlineHint |= sp.alwaysInline;
    f->softInline &= !sp.alwaysInline;
    f->alwaysInline |= sp.alwaysInline;
    std::string_view n = S(f->name);
    f->returnsTwice |= sp.returnsTwice || n == "setjmp" || n == "_setjmp" || n == "sigsetjmp" || n == "__sigsetjmp" ||
                       n == "getcontext" || n == "savectx" || n == "vfork";
    if (sp.section)
      f->section = sp.section;
    if (sp.ctorPrio != Func::LAST_PRIORITY)
      f->ctorPrio = sp.ctorPrio;
    if (sp.dtorPrio != Func::LAST_PRIORITY)
      f->dtorPrio = sp.dtorPrio;
  }
  // the constructor (1) and destructor (2) attributes: the definition's address in .init_array, .fini_array,
  // with a priority before the others in .init_array.N, .fini_array.N (sorted by N)
  void addHooks(Func* f, u8 hooks, const Loc& loc) {
    if (hooks & 1)
      addHook(f, ".init_array", f->ctorPrio, loc);
    if (hooks & 2)
      addHook(f, ".fini_array", f->dtorPrio, loc);
  }
  void addHook(Func* f, const char* sec, u16 prio, const Loc& loc) {
    StrBuf nb;
    nb.put("__rivr_").put(sec + 1).put('_').putU64(statics++);
    Var* gv = global(nb.intern(), f->ty, loc);
    gv->section = prio == Func::LAST_PRIORITY ? strtab.intern(sec) : strtab.internf("%s.%05u", sec, prio);
    Expr* fnRef = mk(EK::Addr, f->ty, loc);
    fnRef->fn = f;
    addGlobal(gv, fnRef);
  }
  Func* declareFunc(Declor& d, const Spec& sp);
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
  void paramVar(Param_& p, const Declor& d);
  void oldStyleParams(Declor& d);
  Type* oldStyleType(const Declor& d, Type* ft, Type* proto);
  void define(Declor& d, const Spec& sp);

  // true if a declaration was read; the statements of local ones in out
  void declaration(Vec<Stmt*>* out);
  void variable(Declor& d, const Spec& sp, Vec<Stmt*>* out);
  void cleanup(Sym name, Sym f, const Loc& l, Vec<Stmt*>& out);
  Vec<Extern*> statObjs;
  void localVar(Declor& d, const Spec& sp, Vec<Stmt*>& out, Expr* autoInit = nullptr);
  // the declared type p, 'auto' read as void, with the initializer's type t for it
  Type* cxxAutoType(Type* p, Type* t, const Loc& l) {
    if (p->kind == Type::Void && !p->elem) {
      if (p->vol || p->id.vol)
        t = volatOf(t);
      return full(t, p->id.cnst);
    }
    if (p->kind == Type::Array) {
      if (t->kind != Type::Array)
        cError(l, "cannot deduce 'auto' array from non-array %s", tn(t));
      if (!p->len || p->len != t->len)
        cError(l, "array bounds differ in 'auto' deduction");
      return types.array(cxxAutoType(p->elem, t->elem, l), t->len);
    }
    if (p->kind == Type::Fn && t->kind == Type::Fn)
      return t;
    if (p->kind == Type::Ptr && t->kind == Type::Fn && p->elem->plain()->kind == Type::Void && !p->elem->elem)
      return t;
    if (p->kind != Type::Ptr || t->kind != Type::Ptr)
      cError(l, "cannot deduce 'auto*' from non-pointer %s", tn(t));
    return types.ptr(cxxAutoType(p->elem, t->elem, l));
  }

  // --- statements (6.8) ---
  Stmt* block(bool scope = true);
  // the first part of a for, if or switch, with its ';'
  void initStatement(Vec<Stmt*>& ss) {
    if (declAt(0)) {
      declaration(&ss);
    } else if (!accept(T_SEMI)) {
      ss.push(effect(expr()));
      expect(T_SEMI);
    }
  }
  Stmt* one() {
    Vec<Stmt*> ss;
    Loc l = loc();
    u32 mark = enter();
    bool decl = cxx && declAt(0);
    if (decl)
      declaration(&ss);
    else
      statement(ss);
    leave(mark);
    if (ss.n == 1 && !decl)
      return ss[0];
    Stmt* b = mkS(SK::Block, l);
    b->body = A.slice(ss);
    return b;
  }
  Stmt* breakTo = nullptr;  // the loop that a break leaves, null: the innermost
  Stmt* loopBody(Stmt* leaves = nullptr) {
    SaveVal<Stmt*> to(breakTo, leaves);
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
    for (u32 i = localLabels.n; i--;)
      if (localLabels[i].first == s) {
        s = localLabels[i].second;
        break;
      }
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
  void statement(Vec<Stmt*>& out);
  void cAsmStmt(Loc l, Vec<Stmt*>* out);
  struct AsmFunc {
    Sym name;
    Loc loc;
    u32 text, off, end;  // in Module::texts
    bool global;
  };
  struct AsmData {
    Sym name, bytes;
    Loc loc;
    bool global;
  };
  Vec<AsmData> asmData;
  Vec<AsmFunc> asmFuncs;
  void bindAsmFuncs();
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
  void switchStmt(Vec<Stmt*>& out);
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
  static const char* mangleOpCode(std::string_view op, bool unary);
  static void mangleParam(StrBuf& b, u32 uniq) {
    b.put('T');
    if (uniq > 1)
      b.putU64(uniq - 2);
    b.put('_');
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
        cs->tmplArgs.n == 2 && cs->tmplArgs[0].isType && cs->tmplArgs[0].ty == tchar &&
        cs->tmplArgs[1].isType && cs->tmplArgs[1].ty->plain()->kind == Type::Struct) {
      CStruct* tr = (CStruct*)cs->tmplArgs[1].ty->plain()->sd;
      if (std::string_view(S(tr->name)) == "char_traits" && tr->scope &&
          mangleIsDirectStd(tr->scope->parent) && tr->tmplArgs.n == 1 &&
          tr->tmplArgs[0].isType && tr->tmplArgs[0].ty == tchar) {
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
  // ps: the parameters, the last a pack that the other arguments are in
  void mangleTmplArgsTo(StrBuf& b, const Vec<CxxTmplArg>& args, MangleSubs* subs, const Vec<CxxTmplParam>* ps = nullptr) const {
    bool pack = ps && ps->n && (*ps)[ps->n - 1].isPack && !(args.n == ps->n && args[args.n - 1].isPack);
    b.put('I');
    for (u32 i = 0; i < args.n; i++) {
      if (pack && i == ps->n - 1)
        b.put('J');
      mangleTmplArgOne(b, args[i], subs);
    }
    if (pack)
      b.put(args.n < ps->n ? "JE" : "E");
    b.put('E');
  }
  void mangleTmplArgsTo(StrBuf& b, const CStruct* c, MangleSubs* subs) const {
    mangleTmplArgsTo(b, c->tmplArgs, subs, c->tmpl ? &c->tmpl->params : nullptr);
  }
  void mangleScopeChain(StrBuf& b, CxxScope* sc, MangleSubs* subs = nullptr, bool isLast = false) const;
  bool mangleUniq(StrBuf& b, const CStruct* c, MangleSubs* subs) const;
  void mangleTmplName(StrBuf& b, CxxScope* parent, Sym name, MangleSubs* subs, u32 uniq = 0) const;
  void mangleFnType(StrBuf& b, Type* f, MangleSubs* subs) const;
  void mangleType(StrBuf& b, Type* t, MangleSubs* subs = nullptr) const;
  Sym mangleFunc(const CxxFunc* cf, char variant = '1') const;
  void mangleFuncTo(StrBuf& b, const CxxFunc* cf, char variant, MangleSubs& subs) const;
  Sym mangleGlobal(Sym name, CxxScope* sc, Type* t) const;
  static bool cxxSameSig(const CxxFunc* a, const CxxFunc* b) {
    if (a->params.n != b->params.n || a->isVariadic != b->isVariadic || a->isConstMethod != b->isConstMethod ||
        a->isVolatileMethod != b->isVolatileMethod || a->refQual != b->refQual || a->reqTok != b->reqTok)
      return false;
    std::string_view an = strtab.str(a->name);
    if (a->isConvOp || b->isConvOp || (an.size() > 9 && an.substr(0, 9) == "operator "))
      if (a->retTy->unqual() != b->retTy->unqual() || a->retConst != b->retConst || a->retRef != b->retRef ||
          a->retRvalRef != b->retRvalRef)
        return false;
    for (u32 i = 0; i < a->params.n; i++) {
      const CxxParam &pa = a->params[i], &pb = b->params[i];
      if ((pa.isRef ? pa.ty != pb.ty : pa.ty->unqual() != pb.ty->unqual()) || pa.isRef != pb.isRef || pa.isRvalRef != pb.isRvalRef)
        return false;
      if (pa.isRef && pa.isConst != pb.isConst)
        return false;
    }
    return true;
  }
  Ent* cxxEnsureOverloadEnt(CxxScope* sc, Sym name, const Loc& l);
  static bool cxxIsNonTrivialByVal(Type* t) {
    Type* pt = t ? t->plain() : nullptr;
    return pt && pt->kind == Type::Struct && pt->sd && ((CStruct*)pt->sd)->nonTrivial;
  }
  static bool cxxByHiddenPtr(const CxxParam& cp) { return cp.isRef || cxxIsNonTrivialByVal(cp.ty); }
  CxxFunc* cxxDeclareFunc(Declor& d, const Spec& sp, CxxScope* sc, CStruct* owner, u8 member, u8 access, bool friend_ = false);
  static CxxScope* cxxNamespaceOf(CxxScope* sc) {
    while (sc->isClass)
      sc = sc->parent;
    return sc;
  }
  CxxScope* cxxFriends(CxxScope* ns) {
    if (!ns->friends)
      ns->friends = A.make<CxxScope>();
    return ns->friends;
  }
  // an argument {..}, parsed for each parameter that it is for
  static bool isBraces(const Expr* a) { return a->k == EK::Block && !a->st && a->ty->kind == Type::Void; }
  // [expr.unary.noexcept]: evaluations seen that may throw, counted in an operand of noexcept
  u32 throwing = 0;
  bool noexcOperand = false;
  bool cxxNothrow(const CxxFunc* f);
  bool cxxNothrowMembers(CStruct* c, CxxFunc* CStruct::* f);
  template <class T>
  struct SaveVal : CSaved {
    T& ref;
    T old;
    SaveVal(T& r, T v) : ref(r), old(r) {
      undo = [](CSaved* s) {
        auto* p = (SaveVal*)s;
        p->ref = p->old;
      };
      ref = v;
    }
    ~SaveVal() {
      ref = old;
      cSaved = up;
    }
  };
  // whether nothing f generates may throw
  template <class F>
  bool cxxQuiet(F&& f) {
    SaveVal<u32> st(throwing, throwing);
    SaveVal<bool> sn(noexcOperand, true);
    SaveVal<u32> su(unevalDepth, unevalDepth + 1);
    f();
    return throwing == st.old;
  }
  // an implicit conversion sequence ([over.best.ics])
  struct Conv {
    enum : u8 { None,
                Std,
                User,
                Ellipsis } kind = None;
    enum : u8 { Exact,
                Promotion,
                Conversion,
                ToComplex };  // GNU C++, of a real number
    u8 rank = Exact;
    u8 ref = 0;           // of an lvalue (1) or rvalue (2) reference
    bool rval = false;    // ... bound to an rvalue
    bool fn = false;      // ... to a function
    bool obj = false;     // of an object, the function without a ref-qualifier
    bool qual = false;    // with a qualification conversion
    bool toBool = false;  // of a pointer
    bool under = false;   // promotion to an enumeration's underlying type
    bool list = false;    // of a braced list to std::initializer_list
    Type *from = nullptr, *to = nullptr;
    CxxFunc* conv = nullptr;  // the constructor or conversion function of User
  };
  struct CxxMatch {
    static constexpr bool relocatable = true;
    CxxFunc* cf;
    Vec<Conv> seq;
    u32 args = 0;
    u8 rev = 0;  // rewritten operator, 2: with reversed operands
  };
  u32 cxxStd = 1998;
  // the elements of a braced list; names: of a designated one, per element
  struct ListElems {
    static constexpr bool relocatable = true;
    Expr* list;
    Vec<Expr*>* els;
    Vec<Sym>* names;
  };
  Vec<ListElems> listElems;
  Vec<Type*> uniqueTys;
  Type* cxxUniqueClass(Sym name, u32 uniq = CStruct::UniqOrder, CxxScope* parent = nullptr);
  // a function template's own signature is parsed: what depends on its parameters is named, not computed
  bool depSig = false;
  SymMap<Type*> depTys;
  Type* tunformed = nullptr;        // cxxSpecArgsEach's
  SymMap<const CxxFunc*> namedFns;  // by the names of what expressions name
  Vec<Sym> depVals;
  static constexpr u64 depLen = 1ull << 62;  // + the number in depVals, of an array
  bool cxxDependent(const Type* t) const;
  bool cxxDependent(const CxxTmplArg& a) const;
  Type* cxxDepType(Sym key, u32 uniq, Type* dots = nullptr);
  Type* cxxDots(Type* t);
  i64 cxxDepVal(Sym text);
  Ent* cxxDepMember(CxxScope* sc, Sym s, bool tmpl);
  Sym cxxDepText(u32 s, u32 e, bool& dep);
  bool cxxDepArg(u32 e, CxxTmplArg& a, bool dots = false);
  const CxxFunc* cxxTmplSig(CxxFuncTmpl* ft);
  void cxxTmplDeclor(const CxxFuncTmpl* ft, Spec& sp, Declor& d, const Loc& l);
  void cxxSetSig(CxxFunc* cf, const Declor& d);
  // the element type of a std::initializer_list
  static Type* initListElem(Type* t) {
    const CStruct* c = t->kind == Type::Struct ? (const CStruct*)t->sd : nullptr;
    return c && c->tmpl && c->tmplArgs.n && std::string_view(S(c->name)) == "initializer_list"
               ? full(c->tmplArgs[0].ty, c->tmplArgs[0].cnst)
               : nullptr;
  }
  Conv cxxStdConv(Type* from, Type* to, bool null);
  Conv cxxConvSeq(Expr* a, bool lv, bool cs, const CxxParam& p, bool user = true);
  Conv cxxListConv(Expr* a, const CxxParam& p, bool user);
  Conv cxxUserConv(Expr* a, bool lv, bool cs, const CxxParam& p);
  Conv cxxObjConv(const CxxFunc* f, Type* t, bool lv, bool cs, bool vol) const;
  Expr* cxxScalarOf(Expr* e);
  Conv cxxBuiltinOperand(Expr* x, bool cond);
  ListElems cxxList(Expr* a);
  const Vec<Expr*>& cxxListElems(Expr* a) { return *cxxList(a).els; }
  CxxFunc* cxxListCtor(CStruct* d, const Vec<Expr*>& els, const Loc& l);
  void cxxConvFns(CStruct* c, Type* to, Vec<CxxFunc*>& out, const Loc& l);
  CxxFunc* cxxConvFn(Expr* a, bool lv, bool cs, const CxxParam& p, bool expl, Conv& second);
  CxxFunc* cxxResolveCtor(CStruct* c, const Vec<Expr*>& args, const Vec<bool>& lv, const Vec<bool>& cs, const Loc& l,
                          bool implicit);
  i32 cxxCmpConv(const Conv& a, const Conv& b);
  bool cxxBetter(const CxxMatch& a, const CxxMatch& b);
  i32 cxxBest(const Vec<CxxMatch>& v);
  void cxxAddMatch(CxxFunc* cf, const Vec<Expr*>& args, const Vec<bool>& lv, const Vec<bool>& cs, const Conv* obj,
                   bool implicit, Vec<CxxMatch>& out);
  CxxFunc* cxxResolveOverload(const Vec<CxxFunc*>& cands, const Vec<Expr*>& args, const Vec<bool>& argLval,
                              const Vec<bool>& argConst, const Loc& l, const char* name, bool allowFail = false,
                              bool objConst = false, bool objVol = false, bool objRval = false, bool implicit = false);
  CxxTmplArg cxxUnique(const CxxTmplParam& p, u32 i);
  bool cxxUniquePack(const CxxTmplArg& a) const;
  u32 cxxBindUnique(const Vec<CxxTmplParam>& params);
  u32 cxxBindOwner(const CxxFuncTmpl* f, u32 elem);
  bool cxxClassPack(const CxxFuncTmpl* f, const Pair<u32, u32>& p, u32& n) const;
  bool cxxUniqueParam(const CxxFuncTmpl* f, const Vec<Pair<u32, u32>>& ps, u32 k, CxxTmplArg& out, u32 elem = 0);
  bool cxxSameParams(const CxxFuncTmpl* f, const CxxFuncTmpl* g);
  i32 cxxOrder(CxxFuncTmpl* f, CxxFuncTmpl* g, u32 args);
  struct TmplDeduct;
  void cxxFillDefaults(const Vec<CxxTmplParam>& primary, CxxScope* scope, Vec<CxxTmplArg>& as);
  bool cxxSpecArgsEach(const CxxSpec& s, const Vec<CxxTmplParam>& primary, CxxScope* scope, Vec<CxxTmplArg>& out);
  bool cxxMatchSpecArgs(const CxxSpec& s, const Vec<CxxTmplParam>& primary, const Vec<CxxTmplArg>& args, TmplDeduct& d);
  i32 cxxOrderSpecs(const CxxSpec& a, const CxxSpec& b, const Vec<CxxTmplParam>& primary, CxxScope* scope);
  bool cxxMatchSpec(CxxSpec& s, const Vec<CxxTmplParam>& primary, CxxScope* scope, const Vec<CxxTmplArg>& args, Sym key,
                    CxxBinds& binds);
  // the most specialized one for args ([temp.spec.partial.match])
  template <class S>
  S* cxxPickSpec(const Vec<S*>& specs, const Vec<CxxTmplParam>& primary, CxxScope* scope, const Vec<CxxTmplArg>& args,
                 Sym key, CxxBinds& binds, const Loc& l) {
    S *best = nullptr, *tie = nullptr;
    u32 bestOut = 0;
    // a match may instantiate what declares further ones
    for (u32 i = 0; i < specs.n; i++) {
      S* s = specs[i];
      CxxBinds bs;
      const u32 before = leftOut;
      if (!cxxMatchSpec(*s, primary, scope, args, key, bs))
        continue;
      const u32 out = leftOut - before;
      i32 o = !best || !s->params.n ? -1 : !best->params.n ? 1
                                                           : cxxOrderSpecs(*s, *best, primary, scope);
      if (!o)
        o = out < bestOut ? -1 : out > bestOut;
      if (o < 0) {
        best = s;
        bestOut = out;
        binds = std::move(bs);
        if (tie && s->params.n && cxxOrderSpecs(*s, *tie, primary, scope) < 0)
          tie = nullptr;
      } else if (!o) {
        tie = s;
      }
    }
    if (tie && best->params.n)
      cError(l, "the partial specializations of the template are ambiguous");
    return best;
  }
  void cxxTokText(u32 s, u32 e, const Vec<Pair<Sym, Sym>>& map, StrBuf& t) const;
  u32 cxxNormal(u32 s, u32 e, const Vec<Pair<Sym, Sym>>& map, Vec<Constraint>& out);
  u32 cxxNormalConcept(CxxVarTmpl* c, const Vec<Sym>& args, Vec<Constraint>& out);
  i32 cxxCmpConstraints(const Vec<CxxTmplParam>* pa, u32 ra, CxxScope* sa, const Vec<CxxTmplParam>* pb, u32 rb, CxxScope* sb);
  Expr* cxxOperator(const char* name, Expr** ops, u32 n, const Loc& l, u16 op, bool post = false);
  CxxFunc* tryInstConvOp(CxxFuncTmpl* ft, Type* to, const Loc& l);
  void cxxSpecial(CxxFunc* f);
  Expr* cxxDirect(Expr* e, Type* t);
  Expr* cxxScalarArgs(u16 end, Type* t, const Loc& l);
  Expr* cxxTryConvOp(Expr* e, Type* to, bool allowExplicit, const Loc& l, const CxxParam* ref = nullptr);
  CStruct* inConvCtorFor = nullptr;
  Expr* cxxTryConvCtor(Expr* e, CStruct* to, bool allowExplicit, const Loc& l) {
    if (inConvCtorFor == to || e->ty->plain() == to->ty)
      return nullptr;
    needComplete(to->ty, l);
    Vec<Expr*> args;
    args.push(e);
    Vec<bool> lv, cs;
    lv.push(isLval(e));
    cs.push((bool)e->cConst);
    SaveVal<CStruct*> sc(inConvCtorFor, to);
    CxxFunc* f = cxxResolveCtor(to, args, lv, cs, l, !allowExplicit);
    return f && !f->isDeleted ? cxxTempConstruct(to, args, l, false, f) : nullptr;
  }
  Expr* cxxBindRef(Expr* arg, Type* targetTy, bool isConstRef, Vec<Stmt*>& pre, const Loc& l, bool isRvalRef = false,
                   bool extendLife = false);
  bool extendInit = false;   // an aggregate's reference members extend their temporaries
  bool staticTemps = false;  // extended temporaries have static storage duration
  // whose temporaries the current initializer makes: by default nobody's
  struct TempsOf : CSaved {
    CParser& p;
    bool extend, stat;
    TempsOf(CParser& p_, bool e = false, bool s = false) : p(p_), extend(p_.extendInit), stat(p_.staticTemps) {
      undo = [](CSaved* sv) {
        auto* t = (TempsOf*)sv;
        t->p.extendInit = t->extend;
        t->p.staticTemps = t->stat;
      };
      p.extendInit = e;
      p.staticTemps = s;
    }
    ~TempsOf() {
      p.extendInit = extend;
      p.staticTemps = stat;
      cSaved = up;
    }
  };
  Var* cxxKeepTemp(Expr* val, Vec<Stmt*>& out, const Loc& l);
  Expr* cxxInPlace(const Vec<Stmt*>& made, Expr* e, const Loc& l) { return cxxInPlace(made, e, l, initPre); }
  Expr* cxxInPlace(const Vec<Stmt*>& made, Expr* e, const Loc& l, Vec<Stmt*>& keep);
  Vec<Stmt*>* keepIn = nullptr;  // the scope of the variable whose initializer is applied
  static bool cxxKeeps(Type* t);
  Vec<Pair<Expr*, Stmt*>> keptBy;  // the end of what such a part keeps
  Expr** cxxTempIn(Expr*& e, bool ptr, Vec<Stmt*>& out);
  Expr* cxxRefInit(Type* t);
  Expr* cxxStaticRef(Declor& d, Type*& t, Expr* ie, bool isAuto, Vec<Stmt*>& pre);
  Var* cxxListArray(Type* ety, const Vec<Expr*>& args, const Loc& l, Vec<Stmt*>& out);
  static bool isInitList(const CStruct* d) {
    return std::string_view(S(d->name)) == "initializer_list" && d->tmplArgs.n == 1 && d->tmplArgs[0].isType;
  }
  CStruct* cxxListClass(const Vec<Expr*>& args, const Loc& l);
  void cxxConstructVar(Var* v, Vec<Expr*>& args, const Loc& l, Vec<Stmt*>& out, bool braced = false, bool copy = false);
  Expr* cxxListExpr(CStruct* il, const Vec<Expr*>& args, const Loc& l, Vec<Stmt*>* keep = nullptr);
  void cxxAddDtor(CStruct* d);
  Expr* cxxEvalDefaultArg(const CxxParam& p, CxxFunc* cf = nullptr, const Loc& callLoc = {});
  static bool hasEffects(const Expr* e, Vec<const Var*>& own);
  static bool hasEffects(const Expr* e) {
    Vec<const Var*> own;
    return hasEffects(e, own);
  }
  struct ConstVars;
  ConstEval* constants = nullptr;
  Expr* value(Var* v) override;
  void define(Func* f) override;
  Expr* cxxLiteral(const ConstData& d, Type* t, u64 at, const Loc& l, u32& has);
  Expr* cxxEval(const Vec<Stmt*>& ss, u32 from, Var& to, const Loc& l);
  Expr* cxxEvalTo(Vec<Stmt*>& ss, Expr* e);
  bool cxxConstVar(Var* v, const Vec<Stmt*>& ss, u32 from);
  // ... whose statements are cxxGlobalInits since 'from'
  void cxxConstGlobal(Var* v, Extern* x, u32 from, u32 vars);
  bool cxxEvalInt(Expr* e, i64& v);
  void cxxDefineUsed(CxxFunc* cf) {
    if (cf->defined || (unevalDepth && !cf->autoRet))
      return;
    bool body = cf->bodyTok || cf->initListTok;
    if (cf->isDefaulted && cf->bodyClass())
      cxxEmitDefaultedFn(cf->bodyClass(), cf);
    else if (body && (cf->isTmplInst || (!cf->autoRet && cf->bodyClass() && cxxOfTmpl(cf->bodyClass()->scope))))
      cxxDefineAtEnd(cf);
    else if (body && !cf->autoRet && (cxxInstOpen() || !cxxClassesDone(cf)))
      // [temp.point]/8: the body may need classes that are not complete yet
      cxxPendingBodies.push(cf);
    else if (body)
      cxxDefineBody(cf);
  }
  // [temp.point]/8: the end of the file is a point of instantiation too, where every
  // class and specialization that the body needs is known
  void cxxDefineAtEnd(CxxFunc* cf) {
    if (cf->autoRet)
      return cxxDefineTmplFuncBody(cf);
    if (cf->defined || unevalDepth || cf->atEnd)
      return;
    cf->atEnd = true;
    cxxEndBodies.push(cf);
  }
  void cxxDefineBody(CxxFunc* cf) {
    if (cf->defined)
      return;
    if (cf->isTmplInst)
      cxxDefineTmplFuncBody(cf);
    else if (cf->autoRet || cf->bodyClass())
      cxxInstantiateClassTmplMethod(cf);
  }
  void cxxEnsureFuncDefined(CxxFunc* cf) {
    if (!cf)
      return;
    cxxDefineUsed(cf);
    if (cf->fn)
      addFunc(cf->fn);
  }
  Expr* cxxArgCopy(Expr* a, CStruct* pcs, Vec<Stmt*>& pre, const Loc& l);
  Expr* cxxPassArg(Expr* a, const CxxParam& p, Vec<Stmt*>& pre, const Loc& l);
  Expr* cxxCallFunc(CxxFunc* cf, Expr* thisPtr, const Vec<Expr*>& rawArgs, const Loc& l, bool nonVirtual = false, Expr* vtt = nullptr);
  struct CxxMemInit {
    static constexpr bool relocatable = true;
    Sym name = 0;
    CStruct* cls = nullptr;  // a base class or, delegating, the class itself
    bool braced = false;
    u32 tok = 0;  // the list of an array, parsed with its type
    Vec<Expr*> args;
    Loc loc;
  };
  static bool cxxInitializes(const CStruct* u, const Member_& m, const Vec<CxxMemInit>& inits);
  void cxxInitMember(const Member_& mb, Expr* obj, bool inUnion, const Vec<CxxMemInit>& inits, Vec<Stmt*>& out, const Loc& l);
  void cxxDefineFunc(CxxFunc* cf, bool hasInitList = false);
  void cxxDefinedHere(CxxFunc* cf);
  void cxxMemInitName(CStruct* d, CxxMemInit& mi);
  void cxxValueInit(CStruct* d, Expr* ptr, const Loc& l, Vec<Stmt*>& to);
  static i64 cxxCastHint(const CStruct* from, const CStruct* to);

  void cxxCheckAbstract(Type* t, const Loc& l) const {
    if (!cxx || !t)
      return;
    t = t->plain();
    if (t->kind == Type::Struct && ((CStruct*)t->sd)->isAbstract)
      cError(l, "cannot instantiate abstract class '%s'", S(t->sd->name));
  }
  struct FieldAt {
    const Member_* m = nullptr;
    CStruct* cls = nullptr;       // the class that has it, a base class part of the searched one
    const CStruct* in = nullptr;  // that, or the anonymous one in it
    BasePart at;
    u64 off = 0;
    bool many = false;
  };
  FieldAt cxxFieldAt(CStruct* d, Sym s) const;
  void cxxFriendName(CStruct* d);
  Expr* cxxConstructExpr(const Ent* te, u32 after, const Loc& l);
  void cxxScopeText(StrBuf& b, const CxxScope* sc) const;
  void cxxArgText(StrBuf& b, const CxxTmplArg& a) const;
  void cxxTypeText(StrBuf& b, Type* t, std::string_view in = {}) const;
  Sym cxxPretty(const CxxFunc* cf) const;
  bool cxxMayUse(const CStruct* in, const CStruct* of, u8 access);
  bool cxxOpenBase(const CStruct* c, const CStruct* base);
  void cxxCheckBase(const CStruct* c, const CStruct* base, const Loc& l);
  void cxxCheckAccess(const CStruct* in, const CStruct* of, u8 access, Sym name, const Loc& l);
  // the type names before a declarator are checked in the scope of what it declares ([class.access]/6)
  struct LateAccess {
    const Ent* e;
    Sym name;
    Loc loc;
  };
  Vec<LateAccess>* lateAccess = nullptr;
  void cxxCheckLate(const Vec<LateAccess>& late, CStruct* owner);
  const Member_* cxxFindField(CStruct* d, Sym s, u64& outOff) const {
    FieldAt f = cxxFieldAt(d, s);
    outOff = f.off + f.at.off + (f.at.virt ? cxxVbaseOff(d, f.at.virt) : 0);
    return f.m;
  }
  void cxxCollectMethods(CStruct* d, Sym s, Vec<CxxFunc*>& out, Vec<CxxFuncTmpl*>* outTmpls = nullptr);
  void cxxEmitMemberDefInit(const Member_& mb, Expr* fld, Vec<Stmt*>& out, const Loc& l);
  void cxxEmitSynthCtorBody(CStruct* d, CxxFunc* cf, CxxFunc* by = nullptr, CStruct* byBase = nullptr);
  CxxFunc* cxxInheritCtor(CStruct* d, CxxFunc* by);
  static bool cxxZeroed(const CStruct* d);
  void cxxEmitDefaultedFn(CStruct* d, CxxFunc* cf);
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
  // while (i < n) { body; i = i + 1; }
  Stmt* countUp(Var* i, Expr* n, Vec<Stmt*>& body, const Loc& l);
  static Tok cxxCompareOf(Sym name);
  CStruct* cxxOrdering(const char* name, const Loc& l);
  Expr* cxxThreeWay(Expr* a, Expr* b, const Loc& l);
  template <class F>
  void cxxCompared(CStruct* d, Expr* lhs, Expr* rhs, const Loc& l, F each);
  void cxxEmitCompare(CStruct* d, CxxFunc* cf, Tok op, Expr* lhs, Expr* rhs, Vec<Stmt*>& ss);
  void cxxEmitCompared(Type* t, Type* order, Expr* a, Expr* b, Vec<Stmt*>& ss, const Loc& l);
  void cxxEmitCopyOrMoveOne(Type* t, Expr* dst, Expr* src, bool isMove, bool isAssign, Vec<Stmt*>& ss, const Loc& l,
                            Expr* vtt = nullptr);
  void cxxEmitCopyOrMoveMembers(CStruct* d, Var* tv, Var* other, bool isMove, bool isAssign, Vec<Stmt*>& ss, const Loc& l);
  void cxxEmitSynthCopyOrMove(CStruct* d, bool isMove, bool isAssign, bool isDeleted = false);
  void cxxSynthesizeSpecialMembers(CStruct* d);
  bool cxxNoDefault(CStruct* d);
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
    cf->isDeleted = cxxNoDefault(d);
    if (!cf->isDeleted)
      cxxEmitSynthCtorBody(d, cf);
    d->defCtor = cf;
    d->ctors.push(cf);
  }
  // adjustments of a thunk, in bytes: of this, first by nv, then by the vtable's
  // entry at vcall; of the result, first by the vtable's entry at vbase, then by nv
  struct ThunkAdj {
    i64 nv = 0, vcall = 0;
    bool ret = false;
    i64 retVbase = 0, retNv = 0;
  };
  SymMap<Func*> thunks;
  SymMap<Func*> internalFns;  // this file's, by their mangled names, as ext() has the others
  Func* cxxThunk(CxxFunc* cf, Func* target, const ThunkAdj& a);
  Func* cxxDeletingDtor(CxxFunc* cf);
  void cxxUseFn(Func* f, const Loc& l) {
    addFunc(f);
    if (!f->pub)
      return;
    Extern* g = ext(f->name);
    if (!g->used)
      g->useLoc = l;
    g->used = true;
  }
  Expr* fnAddr(Func* f, Type* t, const Loc& l) {
    cxxUseFn(f, l);
    Expr* a = mk(EK::Addr, t, l);
    a->fn = f;
    return a;
  }
  Expr* varAddr(Var* v, u64 off, Type* t, const Loc& l) {
    Expr* a = mk(EK::Addr, t, l);
    a->var = v;
    a->ival = off;
    return a;
  }
  Func* cxxPartFn(CxxFunc* cf);
  void cxxWholeFn(CxxFunc* cf);
  // of a constructor or destructor of a class with virtual bases: the VTT and
  // (in constructors) whether the object is a complete one, whose virtual bases it constructs
  Var *vttVar = nullptr, *vttThis = nullptr, *wholeVar = nullptr;
  struct VttScope {
    CParser& p;
    Var *vtt, *self, *whole;
    VttScope(CParser& p_) : p(p_), vtt(p_.vttVar), self(p_.vttThis), whole(p_.wholeVar) {
      p.vttVar = p.vttThis = p.wholeVar = nullptr;
    }
    ~VttScope() {
      p.vttVar = vtt;
      p.vttThis = self;
      p.wholeVar = whole;
    }
  };
  void cxxVttParam(CxxFunc* cf, Vec<Param>& ps, Vec<Stmt*>& ss);
  Expr* cxxSubVtt(CStruct* d, const CStruct* base, bool virt, const Loc& l);
  // make(virtual base, pointer to it, its VTT, statements) for each virtual base
  // of d in the order of their construction, run where the object is a complete one
  template <typename F>
  void cxxVbaseInits(CStruct* d, Var* tv, Vec<Stmt*>& ss, const Loc& l, F make) {
    if (!wholeVar)
      return;
    for (CStruct* v : cxxVbaseOrder(d)) {
      Vec<Stmt*> vs;
      make(v, cxxVbasePtr(d, v, tv, l), cxxSubVtt(d, v, true, l), vs);
      if (vs.n)
        ss.push(ifWhole(vs, l));
      cxxOnThrow(cxxUndoVbase(d, v, tv, l), ss);
    }
  }
  Stmt* ifWhole(Vec<Stmt*>& vs, const Loc& l) {
    Stmt* s = mkS(SK::If, l);
    s->e = nameOf(wholeVar, l);
    s->then_ = mkS(SK::Block, l);
    s->then_->body = A.slice(vs);
    return s;
  }
  Expr* cxxPartPtr(CStruct* d, const CStruct::BaseSub& b, Var* tv, const Loc& l);
  void cxxCollectAdl(Sym name, const Vec<Type*>& types, Vec<CxxFunc*>& cands, Vec<CxxFuncTmpl*>* tmpls) const;
  Ent* cxxFnsIn(CxxScope* sc, Ent* e) const;
  void cxxCollectFns(Sym name, Vec<CxxFunc*>& cands, Vec<CxxFuncTmpl*>* tmpls) const;
  template <class F>
  bool cxxEachNs(CxxScope* sc, Sym name, bool all, u32 gen, F&& f) const;
  void cxxInitVptrs(CStruct* d, Var* tv, Vec<Stmt*>& ss, const Loc& l);
  void cxxMarkVirtual(CStruct* d);
  void cxxAssignVslots(CStruct* d);
  u32 cxxCovariant(const CxxFunc* f, const CxxFunc* of, BasePart& p) const;
  SymMap<Var*> cxxTypeInfos;
  SymMap<Var*> cxxExtGlobals;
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
    if (Var* v = cxxExtGlobals.find(s))
      return v;
    Var* v = global(s, ty, l);
    v->pub = true;
    v->mut = false;
    Extern* x = ext(s);
    x->var = v;
    x->used = true;
    x->useLoc = l;
    cxxExtGlobals.set(s, v);
    return v;
  }
  Func* cxxEhFn(const char* nm, Type* ret, std::initializer_list<Type*> ps, const Loc& l, bool nothrow = false) {
    Sym s = strtab.intern(nm);
    Extern* x = ext(s);
    x->used |= !unevalDepth;
    if (x->fn) {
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
    f->nothrow = nothrow;
    x->fn = f;
    x->useLoc = l;
    addFunc(f);
    return f;
  }
  void cxxEnableEh() {
    if (m.emitEhFrame || unevalDepth)
      return;
    m.emitEhFrame = T.exceptions && m.exceptions;
    Loc l = loc();
    if (!m.fnCxaBeginCatch)
      m.fnCxaBeginCatch = cxxEhFn("__cxa_begin_catch", types.ptr(types.tvoid), {types.ptr(types.tvoid)}, l, true);
    if (!m.fnUnwindResume)
      m.fnUnwindResume = cxxEhFn("_Unwind_Resume", types.tvoid, {types.ptr(types.tvoid)}, l);
  }
  void cxxNeedEh(const Loc& l) {
    if (!m.exceptions)
      cError(l, "exceptions are disabled by -fno-exceptions");
    cxxEnableEh();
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
  Var* cxxTypeInfoGlobal(Type* t, const Loc& l);
  Expr* cxxThrowExpr(const Loc& l);
  void cxxTryStmt(const Loc& l, Vec<Stmt*>& out);
  Stmt* cxxHandlers(const Loc& l, Stmt* body, bool rethrow);
  void cxxFnTries();
  Expr* cxxTypeidExpr(const Loc& l);
  void cxxEmitVtable(CStruct* d);
  void cxxEmitThunks(CxxFunc* cf);
  static CxxFunc* cxxKeyFn(const CStruct* d);
  // is the virtual table of d and its type information in another file?
  static bool cxxVtableElsewhere(const CStruct* d) { return d->keyFn && !d->keyFn->defined; }
  void cxxClassBody(CStruct* d, Spec& sp);
  void cxxLayoutClass(CStruct* d, const Vec<Member_>& data, const Spec& sp);
  static bool cxxLayoutPod(const CStruct* d, const Vec<Member_>& data);
  // the class of an object or base class part of type t
  static CStruct* cxxClassOf(Type* t) {
    StructDecl* s = t->plain()->sd;
    return (CStruct*)(s->partOf ? s->partOf : s);
  }
  static Type* cxxPartTy(const CStruct* d) { return d->partTy ? d->partTy : d->ty; }
  void cxxInstantiateClassTmplMethod(CxxFunc* cf);
  void cxxConstruct(CStruct* d, Expr* objPtr, Vec<Expr*>& args, const Loc& l, Vec<Stmt*>& out,
                    bool isBaseSubobj = false, bool fromBraced = false, Expr* vtt = nullptr, CxxFunc* ctor = nullptr);
  void cxxCopyConstruct(CStruct* d, Expr* objPtr, Expr* e, const Loc& l, Vec<Stmt*>& out);
  Stmt* cxxDestruct(CStruct* d, Expr* objPtr, const Loc& l, bool virt, Expr* vtt = nullptr) {
    if (!d->dtorFn)
      return effect(objPtr);
    Vec<Expr*> none;
    return exprStmt(cxxCallFunc(d->dtorFn, objPtr, none, l, !virt, vtt));
  }
  // does T x; call a constructor of d, or have to?
  static bool cxxHasInit(const CStruct* d) { return d->defCtor || d->hasUserCtor || d->ctorTmpls.n || d->hasVptr; }
  static bool cxxNeedsMemberCtor(Type* t) {
    while (t->kind == Type::Array)
      t = t->elem->plain();
    if (t->kind != Type::Struct)
      return false;
    CStruct* ms = cxxClassOf(t);
    return cxxHasInit(ms);
  }
  // a class whose implicit default constructor only initializes its members
  static bool cxxImplicitInit(Type* t) {
    if (t->plain()->kind != Type::Struct)
      return false;
    const CStruct* cs = cxxClassOf(t);
    return cs->defCtor && !cs->hasUserCtor && !cs->hasVptr;
  }
  static bool cxxNeedsMemberDtor(Type* t) {
    while (t->kind == Type::Array)
      t = t->elem->plain();
    return t->kind == Type::Struct && cxxClassOf(t)->dtorFn && !cxxTrivial(t, TrivDtor);
  }
  // objects of t, or in it, are constructed, not copied as bytes
  static bool cxxByCtor(Type* t) {
    t = t->plain();
    while (t->kind == Type::Array)
      t = t->elem->plain();
    if (t->kind != Type::Struct)
      return false;
    CStruct* cs = cxxClassOf(t);
    if (cs->dtorFn || cs->copyCtor || cs->moveCtor || cxxNeedsMemberCtor(t))
      return true;
    for (const Field& f : cs->fields)
      if (cxxByCtor(f.ty))
        return true;
    return false;
  }
  static bool cxxOmitted(Type* t, Expr* e);
  static bool cxxOmits(Expr* e);
  void cxxInitAs(Expr* dst, Expr* e, const Loc& l, Vec<Stmt*>& out);
  void letInit(Var* v, Expr* init, const Loc& l, Vec<Stmt*>& out) {
    bool ctors = cxx && init && cxxByCtor(v->ty);
    out.push(let(v, ctors ? nullptr : init, l));
    if (!ctors)
      return;
    Vec<Stmt*> ss;
    {
      SaveVal<Vec<Stmt*>*> in(keepIn, &out);
      cxxInitAs(nameOf(v, l), init, l, ss);
    }
    // one full expression: the temporaries live to its end
    if (ss.n > 1) {
      Expr* e = seq(ss, retypeVoid(num(0, tint, l)));
      ss.clear();
      ss.push(exprStmt(e));
    }
    for (Stmt* s : ss)
      out.push(s);
  }
  void cxxInitFn(Var* v, u32 from, u32 vars, bool cnst, const Loc& l);
  static bool cxxHasMutable(const Type* t);
  void cxxInitOnce(Var* v, u32 from, const Loc& l);
  void cxxInitLate(const Var* v, u32 from);
  void cxxLateInits();
  void cxxAggregate(CStruct* d, Expr* o, const Vec<Expr*>& args, u32& i, const Loc& l, Vec<Stmt*>& out, bool parens = false);
  void cxxElement(Expr* p, Type* t, bool base, const Vec<Expr*>& args, u32& i, const Loc& l, Vec<Stmt*>& out);
  Var* cxxUndo(Expr* dst, const Loc& l, Vec<Stmt*>& out);
  Stmt* countDown(Var* n, const Vec<Stmt*>& body, const Loc& l);
  Stmt* cxxBuilt(Expr* p, const Loc& l, Vec<Stmt*>& out, const Expr* from = nullptr);
  Var* cxxLocalObj(Expr* e) const;
  u32 tryDepth = 0;  // of the innermost try block
  void cxxConstructMember(Type* t, Expr* fld, Vec<Stmt*>& ss, const Loc& l);
  void cxxDestructMember(Type* t, Expr* fld, Vec<Stmt*>& ss, const Loc& l);
  Var* exits = nullptr;  // the list of the static objects to destroy, the last one first
  Func* cxxSynthFunc(const char* name, const Loc& l);
  // v's object, a thread's own constructed before
  Expr* cxxVarUse(Var* v, const Loc& l);
  Func* cxxTlsFunc(const char* pfx, const Var* v, Type* ret);
  void cxxTlsVar(Var* v);
  void cxxTlsInit(Var* v, u32 from, u32 vars, bool elsewhere, const Loc& l);
  void cxxTlsInitBody();
  void cxxTlsGetBody(const TlsVar& t);
  Func* cxxTakeInits(u32 from, u32 vars, const Loc& l);
  Stmt* cxxCallOf(Func* f, const Loc& l);
  Sym cxxVarSym(const char* pfx, const Var* v);
  void cxxDynInit(Var* v, Expr* init, const Vec<Stmt*>& pre, Vec<Stmt*>& out);
  void cxxDeferDestroy(Var* v, const Loc& l, Vec<Stmt*>& out);
  bool cxxDeclarator(u32 i) const;
  // the '*' of 'A::B::*' at token i, else i
  u32 memberStar(u32 i) const {
    u32 star = toks[i].k == T_IDENT || toks[i].k == C_DCOLON ? skipQualified(i) : i;
    return star > i && toks[star].k == T_STAR && toks[star - 1].k == C_DCOLON ? star : i;
  }
  bool declAt(u32 i);
  u32 cxxCastType(u32 i);
  static bool isSimpleType(u8 w);
  bool cxxTempAt(u32 i);
  bool cxxValueAt(u32 i);
  bool cxxArgsAt(u32 i);
  void cxxAtExit(Var* v, const Loc& l, Vec<Stmt*>& out, bool threads = false);
  Stmt* cxxOnThrow(Stmt* s, Vec<Stmt*>& out);
  void cxxEndThrow(Stmt* s, Vec<Stmt*>& out);
  Stmt* cxxUndoVbase(CStruct* d, CStruct* v, Var* tv, const Loc& l);
  Stmt* cxxUndoBase(CStruct* d, const CStruct::BaseSub& b, Var* tv, const Loc& l);
  Stmt* cxxUndoMember(const Member_& mb, Var* tv, const Loc& l);
  Expr* cxxVbasePtr(CStruct* d, CStruct* v, Var* tv, const Loc& l) {
    return cxxPtrAdjust(nameOf(tv, l), types.ptr(v->ty), (i64)cxxVbaseOff(d, v), l);
  }
  // make(element, its index, to) for each one of the array dst, in one block; made: an exception destroys those before
  template <class F>
  void cxxEach(Expr* dst, bool made, Vec<Stmt*>& ss, const Loc& l, F make) {
    const u64 len = dst->ty->plain()->len;
    Vec<Stmt*> to;
    Var* n = made ? cxxUndo(dst, l, to) : nullptr;
    const bool undo = n;
    if (len <= 8) {
      for (u64 i = 0; i < len; i++) {
        make(index(dst, num(i, tuintptr(), l), l), num(i, tuintptr(), l), to);
        if (undo)
          to.push(store(nameOf(n, l), num(i + 1 < len ? i + 1 : 0, tuintptr(), l)));
      }
    } else {
      if (!undo) {
        n = newVar(strtab.internf("__each_%u", statics++), tuintptr(), l);
        to.push(let(n, num(0, tuintptr(), l), l));
      }
      Vec<Stmt*> body;
      make(index(dst, nameOf(n, l), l), nameOf(n, l), body);
      to.push(countUp(n, num(len, tuintptr(), l), body, l));
      if (undo)
        to.push(store(nameOf(n, l), num(0, tuintptr(), l)));
    }
    ss.push(mkS(SK::Block, l));
    ss.back()->body = A.slice(to);
  }
  void cxxLocked(Var* g, const Vec<Stmt*>& ss, const Loc& l, Vec<Stmt*>& out);
  void cxxExitHook();
  CStruct* cxxStdInst(const char* name, Vec<CxxTmplArg>& args, const Loc& l);
  bool cxxTupleSize(Type* t, u64& n, const Loc& l);
  bool cxxHasFields(const CStruct* d) const;
  void cxxStructuredBinding(const Vec<Sym>& bnames, Expr* ie, bool sbRef, bool sbConst, const Loc& sbl,
                            Vec<Stmt*>& out);
  // what the variable of a temporary's expression holds: T(args), or
  // c ? args[0] : args[1]
  struct TempArgs {
    Slice<Stmt*> pre;
    Expr* init = nullptr;  // an aggregate's, after the statements pre
    Slice<Expr*> args;
    bool braced = false, zeroed = false;
    Expr* c = nullptr;
    CxxFunc* ctor = nullptr;  // where the conversion chose it
  };
  SymMap<TempArgs*> tempArgs;  // by the variable's name
  static bool cxxMadeIn(const Expr* e);
  bool cxxInitFrom(CStruct* d, Expr* objPtr, Expr* e, const Loc& l, Vec<Stmt*>& out, bool isBaseSubobj = false, Expr* vtt = nullptr);
  // a temporary t of the initializer init, after the statements ss
  Expr* cxxTempInit(Type* t, Expr* init, Vec<Stmt*>& ss, const Loc& l) {
    Var* tmp = newVar(strtab.internf("__agg_%u", statics++), t, l);
    tmp->mem = true;
    if (cxxByCtor(t))
      tempArgs.set(tmp->name, A.make<TempArgs>(TempArgs{A.slice(ss), init, {}}));
    letInit(tmp, init, l, ss);
    Expr* res = seq(ss, nameOf(tmp, l));
    res->cXval = true;
    return res;
  }
  // the initializer of a named object, its temporaries bound to references live on in pre's scope
  Expr* cxxNamedInit(Type*& t, const Loc& l, Vec<Stmt*>& pre) {
    TempsOf temps(*this, true, staticTemps);
    return initializer(t, l, &pre);
  }
  Expr* cxxStaticInit(Type*& t, const Loc& l, Vec<Stmt*>& pre) {
    TempsOf temps(*this, true, true);
    return initializer(t, l, &pre);
  }
  bool cxxInitUsesObj(CStruct* d, const Member_& x) const;
  Expr* cxxDefaultConst(Type* t, const Loc& l);
  Expr* cxxTempAggregate(Type* t, const Loc& l) {
    TempsOf temps(*this);
    Vec<Stmt*> ss;
    Expr* init = initializer(t, l, &ss);
    if (!ss.n && vecElemOf(t) && isStaticConstExpr(init))
      return init;
    return cxxTempInit(t, init, ss, l);
  }
  Expr* cxxTempConstruct(CStruct* d, Vec<Expr*>& args, const Loc& l, bool fromBraced = false, CxxFunc* ctor = nullptr) {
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
    bool zeroed = !args.n && !fromBraced && cxxZeroed(d);
    tempArgs.set(tmp->name, A.make<TempArgs>(TempArgs{{}, nullptr, A.slice(args), fromBraced, zeroed, nullptr, ctor}));
    ss.push(let(tmp, zeroed ? zero(d->ty, l) : nullptr, l));
    cxxConstruct(d, addrOf(nameOf(tmp, l), types.ptr(d->ty)), args, l, ss, false, fromBraced, nullptr, ctor);
    throwing += noexcOperand && d->dtorFn && !cxxNothrow(d->dtorFn);
    Expr* res = seq(ss, nameOf(tmp, l));
    res->cXval = true;
    return res;
  }

  // --- C++ Tier 2 Templates ---
  void mangleTmplArgOne(StrBuf& b, const CxxTmplArg& a, MangleSubs* subs = nullptr) const;
  Sym mangleTmplArgs(const Vec<CxxTmplArg>& args) const {
    StrBuf b;
    b.put('I');
    for (const CxxTmplArg& a : args)
      mangleTmplArgOne(b, a);
    b.put('E');
    return b.intern();
  }
  SymMap<CxxTmplParam*> invented;  // by name
  bool cxxInventParams(u32 open, Vec<CxxTmplParam>& params);
  bool cxxTypeConstraint(CxxTmplParam& p);
  u32 cxxAutoParams();
  u32 cxxSkipConstraint(u32 i) const;
  void parseTemplateParams(Vec<CxxTmplParam>& params);
  bool cxxTmplNameArg(CxxTmplArg& a);
  void parseTemplateArgs(Vec<CxxTmplArg>& args, const Vec<CxxTmplParam>* expectedParams = nullptr);
  void cxxBindTmplArg(Sym name, const CxxTmplArg& arg, const Loc& l);
  void takeDefaults(Vec<CxxTmplParam>& to, const Vec<CxxTmplParam>& from);
  CxxTmplArg cxxEvalTmplDefault(const CxxTmplParam& p, const Vec<CxxTmplParam>& prevParams, const Vec<CxxTmplArg>& prevArgs, CxxScope* sc);
  static bool cxxTmplArgEq(const CxxTmplArg& a, const CxxTmplArg& b) {
    if (a.isType != b.isType || a.isPack != b.isPack)
      return false;
    if (a.isPack) {
      u32 n = a.packElems ? a.packElems->n : 0;
      if (n != (b.packElems ? b.packElems->n : 0))
        return false;
      for (u32 i = 0; i < n; i++)
        if (!cxxTmplArgEq((*a.packElems)[i], (*b.packElems)[i]))
          return false;
      return true;
    }
    if (a.isType) {
      if (a.tmplEnt || b.tmplEnt)
        return a.tmplEnt && b.tmplEnt && a.tmplEnt->ctmpl == b.tmplEnt->ctmpl && a.tmplEnt->atmpl == b.tmplEnt->atmpl;
      return a.ty == b.ty && a.isRef == b.isRef && a.isRvalRef == b.isRvalRef && a.cnst == b.cnst;
    }
    return a.val == b.val && (a.obj ? b.obj && a.obj->var == b.obj->var && a.obj->fn == b.obj->fn : !b.obj);
  }
  // a type-id, only its specifiers, a parameter's declaration
  enum TypeForm : u8 { TypeId,
                       Specifiers,
                       ParamDecl };
  Type* parseTypeAtNoThrow(u32 tokPos, CxxScope* scope, bool* isRefOut, bool* isConstOut, bool* isRvalRefOut,
                           TypeForm form) {
    at = tokPos;
    pendingGt = false;
    inTmplArg = false;
    curNs = scope;
    if (form != TypeId) {
      Spec sp;
      specifiers(sp);
      if (form == ParamDecl) {
        Declor d;
        paramDeclarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
        *isRefOut = d.isRef;
        *isConstOut = d.cnst;
        *isRvalRefOut = d.isRvalRef;
        return d.ty;
      }
      *isRefOut = sp.isRef;
      *isConstOut = sp.cnst;
      *isRvalRefOut = sp.isRvalRef;
      return sp.ty;
    }
    return typeName_(nullptr, isRefOut, isConstOut, isRvalRefOut);
  }
  // whether f, which reads tokens, goes through without an error
  template <class F>
  bool sfinae(F&& f) {
    SavedFnState sv(*this, true, false);
    bool savedNoexc = noexcOperand;
    u32 savedParseDepth = parseDepth, savedDepth = depth, savedBlockUsedNs = blockUsedNs.n;
    u32 instMark = sfinaeInsts.n, savedUneval = unevalDepth, mark = enter();
    CTry jb;
    CTry* prevJmp = cSfinaeJmp;
    cSfinaeJmp = &jb;
    volatile bool ok = false;
    if (setjmp(jb.buf) == 0) {
      f();
      ok = true;
    }
    cSfinaeJmp = prevJmp;
    noexcOperand = savedNoexc;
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
  bool sfinaeTypeName(u32 tokPos, CxxScope* scope, Type** outTy, bool* isRefOut = nullptr, bool* isConstOut = nullptr,
                      bool* isRvalRefOut = nullptr, TypeForm form = TypeId);
  void cxxSplitAngleArgs(u32 ltPos, Vec<Pair<u32, u32>>& out) const;
  Expr* cxxPendingField(const CStruct* d, Sym s, bool cnst, const Loc& l);
  u32 cxxFold(u32 i) const;
  Pair<u32, u32> cxxRetPat(const CxxFuncTmpl* ft) const;
  // [temp.variadic]: the packs that the '...' behind [s, e) expands, and their length
  struct Packs {
    Vec<Pair<Sym, Ent*>> names;
    u32 n = 0;
  };
  bool cxxPacksIn(u32 s, u32 e, Packs& p) const;
  u32 cxxEnterElem(const Packs& p, u32 i, const Loc& l);
  template <class F>
  void cxxExpand(const Packs& p, u32 s, F&& read) {
    const Loc l = toks[s].loc;
    for (u32 i = 0; i < p.n; i++) {
      u32 mark = cxxEnterElem(p, i, l);
      at = s;
      read();
      leave(mark);
    }
  }
  // the element of a list up to e, if it is an expansion
  template <class F>
  bool cxxExpansion(u32 e, F&& read) {
    const u32 s = at;
    Packs packs;
    if (e < s + 2 || toks[e - 1].k != T_ELLIPSIS || cxxFindTop(T_ELLIPSIS, s, e) != e - 1 || !cxxPacksIn(s, e - 1, packs))
      return false;
    cxxExpand(packs, s, read);
    at = e;
    return true;
  }
  CxxClassTmpl* cxxClassTmplAt(u32 i) const;
  u32 cxxTmplNameAt(u32 i, u32 e, CxxScope* scope, CxxScope*& qsc) const;
  Ent* cxxTmplEnt(u32 i, CxxScope* qsc, CxxScope* scope) const;
  bool cxxDeduces(u32 s, u32 e, const Vec<CxxTmplParam>& ps, const Vec<bool>* given, CxxScope* scope) const;
  i32 cxxFindTmplParam(Sym s, const Vec<CxxTmplParam>& tparams) const {
    for (u32 i = 0; i < tparams.n; i++)
      if (tparams[i].name == s)
        return (i32)i;
    return -1;
  }
  Type* cxxValueType(const Vec<CxxTmplParam>& ps, u32 i, const Vec<CxxTmplArg>& args, bool& isRef);
  void cxxValueArg(CxxTmplArg& a, Type* want, bool isRef);
  void cxxTypeValues(const Vec<CxxTmplParam>& ps, Vec<CxxTmplArg>& args);
  bool tryEvalNonTypePattern(u32 s, CxxScope* scope, CxxTmplArg& out);
  // the template parameters that a match deduces, their names seen from scope
  struct TmplDeduct {
    const Vec<CxxTmplParam>& params;
    Vec<bool>& bound;
    Vec<CxxTmplArg>& args;
    CxxScope* scope;
    enum : u8 { Not,
                Args,
                Params } order = Not;  // of two templates, by their arguments or parameters ([temp.deduct.partial])
  };
  u32 leftOut = 0;      // default arguments of what matched a template template parameter
  u32 lateMatches = 0;  // patterns taken unread, whose parameters were not deduced yet
  u8 kwAt(u32 i) const { return i < toks.n && toks[i].k == T_IDENT && toks[i].s < kw.n ? kw[toks[i].s] : (u8)K_NONE; }
  u32 skipGroup(u32 i) const;
  u32 skipAttrs(u32 i) const;
  u32 skipQualified(u32 i) const;
  const Vec<Sym>* declValues = nullptr;  // the value parameters of the template whose declaration is read
  bool cxxValueTok(u32 i) const;
  u32 cxxTmplArgEnd(u32 i) const;
  u32 cxxFindTop(u16 tk, u32 i, u32 e) const;
  void cxxSplitList(u32 s, u32 e, Vec<Pair<u32, u32>>& out) const;
  u32 cxxDeclStart(u32 s, u32 e) const;
  bool cxxNested(u32 s) const;
  u32 cxxDeclRef(u32 s, u32 e) const;
  u32 cxxPackEnd(u32 s, u32 e) const;
  void cxxParamPats(u32 s, u32 e, Vec<Pair<u32, u32>>& out, bool& isVar) const;
  bool cxxBindParam(TmplDeduct& d, u32 i, CxxTmplArg a);
  u32 cxxBindDeduced(const TmplDeduct& d);
  bool cxxMatchArgs(const Vec<Pair<u32, u32>>& pats, const Vec<CxxTmplArg>& args, TmplDeduct& d, bool param);
  bool cxxMatchPack(u32 s, u32 e, const Vec<CxxTmplArg>& args, u32 from, TmplDeduct& d, bool param, bool call);
  static bool cxxTmplFits(const CxxTmplParam& p, const Ent* te);
  bool cxxMatchArg(u32 s, u32 e, const CxxTmplArg& a, TmplDeduct& d, bool param);
  bool cxxMatchType(u32 s, u32 e, Type* t, TmplDeduct& d, bool relax, bool param);
  Type* cxxMatchDeclarator(u32 s, u32 e, Type* t, TmplDeduct& d, bool relax, bool& param);
  bool cxxMatchBase(u32 s, u32 e, Type* t, TmplDeduct& d, bool relax, bool param);
  bool cxxMatchPattern(u32 pStart, u32 pEnd, CxxTmplArg actual, const Vec<CxxTmplParam>& tparams,
                       Vec<bool>& bound, Vec<CxxTmplArg>& deduced, CxxScope* scope, bool isFuncParam);
  Expr* cxxDeclval(const CxxTmplArg& a, const Loc& l);
  bool cxxConstructible(const CxxTmplArg& to, const Vec<Expr*>& args, bool direct);
  bool cxxNothrowInit(const CxxTmplArg& to, Vec<Expr*>& args, const Loc& l);
  // [class.prop]: whether these special member functions of t are trivial
  enum : u32 { TrivDtor = 1,
               TrivCopy = 2,
               TrivAssign = 4,
               TrivCtor = 8 };
  static bool cxxTrivial(Type* t, u32 what);
  static bool cxxIsTypeTraitName(std::string_view tr);
  u8 cxxTypeTransform(u32 n) const;
  CxxTmplArg cxxTransform(CxxTmplArg a, u8 what);
  Expr* cxxEvalTypeTrait(std::string_view tr, const Loc& l);
  Ent* instantiateAliasTmpl(CxxAliasTmpl* at_, Vec<CxxTmplArg>& args, const Loc& l);
  bool cxxCheckParamConcepts(const Vec<CxxTmplParam>& params, const Vec<CxxTmplArg>& deduced, CxxScope* scope,
                             const Loc& l, CStruct* ownerCls = nullptr);
  Ent* instantiateVarTmpl(CxxVarTmpl* vt, Vec<CxxTmplArg>& args, const Loc& l);
  u32 cxxAngleStart(u32 i) const;
  void cxxVarArgs(const CxxVarTmpl* vt, Vec<CxxTmplArg>& args, const Loc& l);
  void cxxBindVarTmpl(CxxVarTmpl* vt, bool inClass);
  Expr* cxxConceptValue(u32 tok, Type* t, const Loc& l);
  Sym mangleVarInst(const CxxVarTmpl* vt, const Vec<CxxTmplArg>& args) const;
  Ent* cxxDefineVarInst(CxxVarTmpl* vt, const Vec<CxxTmplArg>& args, Declor& d, Spec& sp);
  bool cxxVarTemplate(CxxScope* sc, Vec<CxxTmplParam>& params, u32 reqTok, bool inClass, const Loc& l);
  bool inMemberSpec = false;  // in an explicit specialization of a member template
  bool inOutOfLineReplay = false;
  CStruct* replayClass = nullptr;
  const CxxBinds* replayOuter = nullptr;
  void cxxReplayOutOfLineMember(CxxOutOfLineMember* om, CStruct* inst);
  bool cxxEvalRequiresClause(u32 reqTok, CxxScope* sc, const Vec<CxxTmplParam>* params,
                             const Vec<CxxTmplArg>* args, const Loc& l);
  CStruct* instantiateClassTmpl(CxxClassTmpl* ct, Vec<CxxTmplArg>& args, const Loc& l, bool fwdOnly = false);
  CxxFunc* cxxMakeTmplFunc(Declor& d, const Spec& sp, CxxScope* sc, CStruct* owner, u8 member, u8 access, CxxFuncTmpl* ft,
                           const Vec<CxxTmplArg>& args, Sym tmplKey);
  bool cxxFillDefaultArgs(CxxFuncTmpl* ft, Vec<bool>& bound, Vec<CxxTmplArg>& outDeduced);
  bool cxxDeduceFuncTmpl(CxxFuncTmpl* ft, const Vec<CxxTmplArg>& explicitArgs, const Vec<Expr*>& args,
                         Vec<CxxTmplArg>& outDeduced, Type* fty = nullptr);
  void cxxDefineTmplFuncBody(CxxFunc* cf);
  CStruct* cxxCtadDeduce(CxxClassTmpl* ct, const Vec<Expr*>& args, u32 brace, const Loc& l);
  CStruct* cxxCtadOf(CxxClassTmpl* ct, const Loc& l);
  void cxxCtorGuides(CxxClassTmpl* ct);
  // what the member typedef in [s, e) of guideClass names, or none
  Pair<u32, u32> cxxMemberTypedef(u32 s, u32 e) const {
    return guideClass && e == s + 1 && toks[s].k == T_IDENT ? guideClass->memberTypes.find(toks[s].s) : Pair<u32, u32>();
  }
  CxxFunc* cxxGuideFunc(CxxFuncTmpl* ft, const Vec<CxxTmplArg>& args, const Loc& l);
  CStruct* cxxCtadAggregate(CxxClassTmpl* ct, const Vec<Expr*>& args, const Loc& l);
  bool cxxGuide(CxxScope* sc, Vec<CxxTmplParam>& params, u32 reqTok, const Loc& l);
  void cxxClassArgs(const CxxClassTmpl* ct, const Vec<CxxTmplArg>& bound, Vec<CxxTmplArg>& args) const;
  CxxFunc* instantiateFuncTmpl(CxxFuncTmpl* ft, const Vec<CxxTmplArg>& args, const Loc& l, bool sfinaeSig = false,
                               bool deferBody = false);
  void cxxAddInstances(const Vec<CxxFuncTmpl*>& tmpls, const Vec<CxxTmplArg>& expl, const Vec<Expr*>& args,
                       const Loc& l, bool sfinaeSig, bool implicit, Vec<CxxFunc*>& out);
  CxxFunc* cxxResolveCall(const Vec<CxxFunc*>& nonTmpls, const Vec<CxxFuncTmpl*>& ftmpls,
                          const Vec<CxxTmplArg>& explicitArgs, bool hasExplicitArgs,
                          const Vec<Expr*>& args, const Vec<bool>& lv, const Vec<bool>& cs,
                          const Loc& l, const char* name, bool allowFail = false, bool objConst = false,
                          bool objVol = false, bool objRval = false, bool implicit = false);
  void cxxSkipDeclOrBody();
  Expr* cxxRequiresExpr(const Loc& l);
  void cxxSkipRequiresClause();
  u32 cxxSkipOperand(u32 i) const;
  bool cxxFriendDecl() const;
  void cxxParseTemplateDecl(bool inClass, u8 access);
  void cxxParseTemplateClassDecl(Vec<CxxTmplParam>& params, u32 reqTok, CxxScope* sc, bool inClass, const Loc& l);
  void cxxParseTemplateExplicitSpec(CxxScope* sc, bool inClass, u8 access, const Loc& l, bool inst = false);
  bool cxxNamesAny(u32 open, const Vec<CxxTmplParam>& params) const;
  void cxxOutMember(CxxClassTmpl* ct, u32 open, Vec<CxxTmplParam>& params, CxxScope* sc, u32 start, const Loc& l);
  void cxxExplicitInst();
  void cxxInstClass(CStruct* c, const Loc& l);
  void cxxInstVar(Var* v);
  void cxxSpecFunc(CxxFunc* cf, bool inl);
  // is s part of an instance of a class template? (an explicit specialization is none)
  static bool cxxOfTmpl(const CxxScope* s) {
    while (s && !(s->cls && s->cls->tmpl && !s->cls->isExplSpec))
      s = s->parent;
    return s;
  }
  void cxxInstFunc(CxxFunc* cf);

  // --- C++ Operator Overloading ---
  static const char* tokToOpName(u16 op);
  void cxxCollectFreeOps(Sym opSym, Type* t1, Type* t2, Vec<CxxFunc*>& out,
                         Vec<CxxFuncTmpl*>* outTmpls = nullptr) const;
  void argCats(const Vec<Expr*>& args, Vec<bool>& lv, Vec<bool>& cs) {
    for (Expr* x : args) {
      lv.push(isLval(x));
      cs.push((bool)x->cConst);
    }
  }
  Expr* cxxMemberOp(Expr* a, const char* opName, Vec<Expr*>& args, const Loc& l, bool mustExist = false,
                    bool isAssign = false);
  Expr* cxxTryAssignOp(Expr* a, Expr* b, const Loc& l);
  Expr* cxxTrySubscript(Expr* a, Expr* idx, const Loc& l);
  Type* cxxSurrogate(Expr* a, const Vec<Expr*>& args, const Loc& l);
  Expr* cxxTryCallOp(Expr* a, Vec<Expr*>& args, const Loc& l);
  Expr* cxxTryArrowOp(Expr* a, const Loc& l);

  // --- C++ new / delete ---
  bool cxxAllocFns(bool isNew, bool isArray, Type* t, bool global, Vec<CxxFunc*>& fns, Vec<CxxFuncTmpl*>& tmpls);
  bool cxxOverAligned(Type* t);
  Type* cxxAlignVal();
  bool cxxOwnAligned() const { return T.pe || !m.foreignThrows; }
  Func* cxxAlignedFn(bool isNew, bool isArray, const Loc& l);
  CxxFunc* cxxUsualDelete(Type* t, bool isArray, bool global, bool known, bool& cls);
  CxxFunc* cxxPlacementDelete(CxxFunc* a, Type* t, bool isArray, bool global);
  u64 cxxCookie(Type* t, bool global);
  Expr* cxxNewCall(Type* t, Expr* bytes, bool isArray, bool global, Vec<Expr*>& place, const Loc& l, CxxFunc*& used);
  Stmt* cxxDeleteCall(Type* t, Expr* ptr, Expr* bytes, bool isArray, bool global, const Loc& l);
  Expr* cxxAllocCall(Expr* sz, const Loc& l);
  Stmt* cxxFreeCall(Expr* ptr, const Loc& l);
  Expr* cxxNewExpr(const Loc& l);
  Expr* cxxDeleteExpr(const Loc& l);

  // --- C++ casts, namespace, using, extern "C", cond decl ---
  Expr* cxxCastExpr(u8 kind, const Loc& l);
  Expr* cxxCastTo(u8 kind, Expr* e, Type* t, const Loc& l);
  Expr* cxxRefCast(u8 kind, Expr* e, Type* t, bool isConst, bool isRvalRef, const Loc& l);
  void cxxNamespace(bool local);
  void cxxUsing(Vec<Stmt*>* out);
  void cxxUsingName(Vec<Stmt*>* out, const Loc& l);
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
  void cxxSkipStmt();
  u32 cxxFindRangeColon() const;
  void cxxRangeFor(const Loc& l, u32 colonPos, Vec<Stmt*>& out);
  void cxxParseArgList(Vec<Expr*>& args, Vec<bool>* lv, Vec<bool>* cs, u16 endTok);
  void cxxParseArg(Vec<Expr*>& args, Vec<bool>* lv = nullptr, Vec<bool>* cs = nullptr);
  struct LamCap {
    Sym name = 0;
    bool byRef = false;
    bool isThis = false;
    Type* ty = nullptr;
    bool cnst = false;
    Expr* initExpr = nullptr;
    const Ent* of = nullptr;  // without an own initializer
  };
  struct CtadLam {
    Func* fn;
    u32 from, to;  // its tokens
    Expr* e;
  };
  Vec<CtadLam> ctadLams;
  bool ctadInit = false;
  struct CtadGuard {
    CParser& p;
    bool init;
    u32 n;
    ~CtadGuard() {
      p.ctadInit = init;
      p.ctadLams.resize(n);
    }
  };
  Expr* cxxLambda(const Loc& l);
  Expr* cxxLambdaExpr(const Loc& l);
  // True if tokens at current position inside '(' look like 'T x = expr'
  bool isCxxCondDecl() {
    if (!cxx || !isType())
      return false;
    // 'int(x)' and 'T{x}' are expressions, 'int x = expr' and 'T x{expr}' declarations
    u32 i = 0;
    while (k(i) != T_EOF && k(i) != T_RPAREN && k(i) != T_SEMI && k(i) != T_LPAREN && k(i) != T_LBRACE && k(i) != T_ASSIGN)
      i++;
    return k(i) == T_ASSIGN || (k(i) == T_LBRACE && i > 1 && k(i - 1) == T_IDENT && !key(i - 1) && k(i - 2) != C_DCOLON);
  }
  // '[' at the token here starts a lambda, not the designator of an element
  bool isLambda() const {
    const u16 tk = toks[skipGroup(at)].k;
    return tk != T_ASSIGN && tk != T_DOT && tk != T_LBRACK && (tk != T_LBRACE || k(1) != T_INT);
  }
  // a round of a loop whose condition c is declared by pre
  Stmt* untilNot(Expr* c, Vec<Stmt*>& pre, Stmt* body, Stmt* step = nullptr) {
    Stmt *s = mkS(SK::If, c->loc), *b = mkS(SK::Block, c->loc);
    s->e = unary(T_BANG, c, c->loc);
    s->then_ = mkS(SK::Break, c->loc);
    pre.push(s);
    pre.push(body);
    if (step)
      pre.push(step);
    b->body = A.slice(pre);
    return b;
  }
  Expr* cxxCondVar(Vec<Stmt*>& pre) {
    Spec sp;
    specifiers(sp);
    Declor d;
    declarator(sp.ty, sp.cnst, d);
    localVar(d, sp, pre);
    Ent* e = get(names, d.name);
    return use(e, d.name, d.loc);
  }
  Expr* cxxCondDecl(Vec<Stmt*>& pre) { return isTrue(cxxCondVar(pre)); }

  // --- files ---
  void file(const char* path, std::string_view defs, const Vec<const char*>& dirs,
            const Vec<const char*>& includes, u32 cStd, bool isCpp = false);
  void noWeakDef(bool weak, const Loc& l) {
    if (weak && object && T.pe)
      cError(l, "weak definitions are not supported in Windows objects");
  }
  // where one that has no definition is reported
  void markUsed(const Ent* e, const Loc& l) {
    if (e->fn ? !e->fn->pub : !e->var->global)
      return;
    Extern* g = e->fn ? ext(e->fn->name) : e->var->pub ? ext(e->var->name)
                                                       : e->stat;
    if (!g)
      return;
    if (!g->used)
      g->useLoc = l;
    g->used = true;
  }
  void finish(Extern* x) {
    if (!x->var || (x->defined && !x->init))
      return;
    if (isDefined(x))
      noWeakDef(x->var->replaceable, x->var->loc);
    if (!x->tentative) {
      if (!x->used)
        return;
      x->var->undef = x->var->pub = true;  // (the linker reports it)
    } else if (x->var->ty->kind == Type::Array && !x->var->ty->len) {
      x->var->ty = types.array(x->var->ty->elem, 1);
    } else {
      needComplete(x->var->ty, x->var->loc);
    }
    addGlobal(x->var, x->init);
  }
  // each file has its own copies of C++ functions and variables, with its own
  // types (and, next to a C++ file, of all global variables); joinCopies()
  // makes them one, as a linker
  static bool hasStruct(Type* t) {
    if (!t)
      return false;
    t = t->plain();
    if (t->kind == Type::Struct)
      return true;
    if (t->kind == Type::Ptr || t->kind == Type::Array)
      return hasStruct(t->elem);
    if (t->kind == Type::Fn) {
      if (hasStruct(t->elem))
        return true;
      for (Type* p : t->params)
        if (hasStruct(p))
          return true;
    }
    return false;
  }
  void nextFile(bool isCpp) {
    bindAsmFuncs();
    for (Extern* x : externs) {
      if (!x || (!x->fn && !x->var))
        continue;
      bool weak = (x->fn && x->fn->weak) || (x->var && x->var->weak);
      bool typed = x->var ? cxx || isCpp : cxx && hasStruct(x->fn->ty);
      if (!weak && !isCxxName(x->name) && !typed) {
        x->before = isDefined(x);
        continue;
      }
      const bool def = isDefined(x);  // (finish() also adds undefined ones)
      finish(x);
      Extern y;
      y.name = x->name;
      y.split = true;
      y.elsewhere = x->elsewhere || def;
      y.wanted = x->wanted || (x->used && !def);
      y.useLoc = x->useLoc;
      *x = y;
    }
  }
  static bool isCxxName(Sym s) { return std::string_view(S(s)).substr(0, 2) == "_Z"; }
  static bool isDefined(const Extern* x) { return x->defined || x->tentative; }
  static bool isDefinedAnywhere(const Extern* x) { return isDefined(x) || x->elsewhere; }
  Extern* splitOf(Sym s, bool pub) {
    return pub && s < externs.n && externs[s] && externs[s]->split ? externs[s] : nullptr;
  }
  static void redefined(Sym s, const Loc& l) { errorAt(l, "redefinition of '%s'", S(s)); }
  // t instead of first: a definition before a declaration, a weak one last
  template <class T>
  void pick(T*& first, T* t, bool def, bool firstDef) {
    if (first && def && firstDef && !first->weak && !t->weak)
      redefined(t->name, t->loc);
    if (!first || (def && (!firstDef || (first->weak && !t->weak))))
      first = t;
  }
  void joinCopies() {
    for (Extern* x : externs)
      if (x && x->split) {
        x->fn = nullptr;
        x->var = nullptr;
      }
    Vec<Func*> funcs = std::move(m.funcs);
    m.funcs.clear();
    for (Func* f : funcs)
      if (Extern* x = splitOf(f->name, f->pub && !f->variant))
        pick(x->fn, f, f->checked || f->text >= 0, x->fn && (x->fn->checked || x->fn->text >= 0));
    for (Func* f : funcs) {
      Extern* x = splitOf(f->name, f->pub && !f->variant);
      if (x && x->fn != f)
        continue;
      f->index = m.funcs.n;
      m.funcs.push(f);
    }
    for (Func* f : funcs)
      if (Extern* x = splitOf(f->name, f->pub && !f->variant))
        f->index = x->fn->index;
    Vec<Stmt*> globals = std::move(m.globals);
    m.globals.clear();
    for (Stmt* s : globals)
      if (Extern* x = s->var ? splitOf(s->var->name, s->var->pub) : nullptr)
        pick(x->var, s->var, !s->var->undef, x->var && !x->var->undef);
    for (Stmt* s : globals) {
      Extern* x = s->var ? splitOf(s->var->name, s->var->pub) : nullptr;
      if (x && x->var != s->var) {
        u64 size = s->var->ty->size(), def = x->var->ty->size();
        if (s->var->tls != x->var->tls || (size && def && size != def))
          errorAt(s->var->loc, "'%s' is declared with another type", S(x->name));
        m.copies.push(makePair(s->var, x->var));
      } else {
        m.globals.push(s);
      }
    }
  }
  void finishAll() {
    bindAsmFuncs();
    for (Extern* x : externs)
      if (x)
        finish(x);
    for (const TlsVar& t : tlsVars) {
      if (t.v->pub)
        ext(t.get->name)->split = true;  // one for all files (joinCopies)
      // these formats have no weak reference to _ZTH: the object that defines a variable has its _ZTW for all
      if (object && (T.pe || T.macho) && t.v->pub && !t.v->weak) {
        if (!isDefinedAnywhere(ext(t.v->name))) {
          t.get->weak = false;
          continue;
        }
        addFunc(t.get);
        t.get->replaceable = true;
      }
      if (t.get->used)
        cxxTlsGetBody(t);
    }
    if (exits)
      cxxExitHook();
    joinCopies();
    for (auto& c : variantCalls) {
      Extern* x = splitOf(c.second->name, true);
      Func* f = x ? x->fn : c.second;
      if (f && f->checked) {
        Expr* e = mk(EK::Name, f->ty, c.first->loc);
        e->fn = f;
        c.first->a = retype(e, c.first->fn->ty);
        c.first->fn = nullptr;
      } else if (!object && !allowUndef) {
        c.first->fn->undef = true;
        c.first->fn->loc = c.first->loc;
      }
    }
    // a static executable has no other place for them
    for (Extern* x : externs)
      if (x && (x->used || x->wanted) && !isDefined(x) && !x->elsewhere) {
        if ((!object || T.pe || T.macho) && !cxx && (x->fn ? x->fn->weak : x->var && x->var->replaceable)) {
          errorAt(x->useLoc, "weak references require ELF object output");
        } else if (!object && !allowUndef) {
          // functions are reported where the program reaches them
          if (x->fn) {
            x->fn->undef = true;
            x->fn->loc = x->useLoc;
          } else if (!isCxxName(x->name)) {
            errorAt(x->useLoc, "'%s' is not defined in the files given", S(x->name));
          }
        }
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
}  // namespace rivr_c
