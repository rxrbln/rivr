// rivr - core language AST and types
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "lex.h"

struct StructDecl;
struct EnumDecl;
struct Generic;

struct Type {
  enum Kind : u8 { Void,
                   Bool,
                   Int,
                   Float,
                   Ptr,
                   Array,
                   Struct,
                   Fn,
                   Error } kind = Void;
  u8 bits = 0;
  bool sign = false;
  Type* elem = nullptr;  // Fn: the result type
  u64 len = 0;
  Vec<Type*> params;         // Fn: parameter types
  u32 sigIndex = 0;          // Fn: IRModule::sigs index + 1 after lowering
  Type* ptrTo = nullptr;     // cached pointer type
  u32 dbgIndex = 0;          // DbgType index + 1, with -g
  StructDecl* sd = nullptr;  // Struct: its declaration and layout
  EnumDecl* ed = nullptr;    // an enum: an Int of its base type, no arithmetic
  // volatile: every access of an object of this type happens as written;
  // base is the unqualified type of a qualified one (arrays: their elements)
  bool vol = false;
  bool atom = false;      // C _Atomic (volatile too): accesses are atomic operations
  bool any = false;       // C may_alias: its accesses alias every type
  bool word = false;      // isize, usize: of the pointer's width, distinct from the fixed ones
  bool variadic = false;  // Fn: C variadic call signature (for ABI %al / Win64 float shadow)
  bool cConv = false;     // Fn: i386-windows __cdecl (caller pops stack arguments)
  u32 named = ~0u;        // Fn: a call's arguments before those of '...'
  u32 al = 0;             // an alignment that is not its layout's (C aligned, packed members)
  Type* base = nullptr;
  Type *quals = nullptr, *nextQual = nullptr;  // of an unqualified type: its qualified ones
  // C++ types are more than their representation: const (below the top level),
  // the integer types of one width, enums, references, qualified functions, at
  // any depth. rep is the code generator's type then, base that without cv
  struct Ident {
    bool cnst = false, vol = false;  // vol: of void only
    u8 rank = 0;                     // as Expr::cRank, 6: nullptr_t
    u8 ref = 0;                      // Ptr: 1 a reference, 2 an rvalue reference
    u8 quals = 0;                    // Fn: FQ_*
    u8 width = 0;                    // Int: N of C's _BitInt(N), in an integer that holds it
    bool operator==(const Ident& o) const {
      return cnst == o.cnst && vol == o.vol && rank == o.rank && ref == o.ref && quals == o.quals && width == o.width;
    }
  } id;
  Type *rep = nullptr, *unq = nullptr;  // unq: without cv
  Type *kins = nullptr, *nextKin = nullptr;
  Type* fnOf = nullptr;  // Fn: from C and C++, the function itself (Void with elem)
  Type* plain() { return base ? base : this; }
  Type* unqual() { return unq ? unq : this; }
  Type* code() { return rep ? rep : this; }
  bool isConst() const { return kind == Array ? elem->isConst() : id.cnst; }
  bool anyVol() const;  // volatile, or holds volatile elements or fields
  u64 size() const;
  u32 align() const;
  bool isInt() const { return kind == Int; }
  bool isArith() const { return kind == Int && !ed; }  // an integer for arithmetic
  bool isErr() const { return kind == Error; }
  bool isFloat() const { return kind == Float; }
  bool isNum() const { return kind == Int || kind == Float; }
};

// the qualifiers of a C++ function type
enum : u8 { FQ_CONST = 1,
            FQ_VOLATILE = 2,
            FQ_LREF = 4,
            FQ_RREF = 8,
            FQ_NOEXCEPT = 16 };

struct Types {
  Arena A;
  Type *terr, *tvoid, *tbool, *ti8, *ti16, *ti32, *ti64, *tu8, *tu16, *tu32, *tu64;
  Type *tf16, *tf32, *tf64;
  Type *tisize, *tusize;
  Type* tcount;      // the vector registers a C call of '...' uses (x86-64: in al)
  Type* tquadarg;    // a long double among them in the integer registers (AbiArg::dots)
  u32 ptrBytes = 8;  // target pointer size
  u32 maxAlign = 0;  // the largest scalar alignment, 0: their size
  void init(u32 ptrBytes, u32 maxAlign);
  Type* ptr(Type* e);
  Type* array(Type* e, u64 n);
  // t with these qualifiers and no others
  Type* qual(Type* t, bool vol, bool atom, bool any, u32 al);
  Type* volat(Type* t, bool atom = false);  // atom: C's _Atomic
  Type* aliasing(Type* t);                  // C's may_alias
  Type* aligned(Type* t, u32 al);
  // C++: without attributes (may_alias, aligned), as template arguments are
  Type* bare(Type* t);
  Type* fn(Type* ret, const Vec<Type*>& params, bool variadic = false, bool cConv = false, u32 named = ~0u);  // interned, equal ones are one
  Type* like(Type* t);
  Type* kin(Type* t, const Type::Ident& id, EnumDecl* ed = nullptr);  // C++: t told apart by id (and ed), interned
  Type* constOf(Type* t);
  Type* unconst(Type* t);
  Type* ref(Type* t, bool rval);
  // the results of a function with several: a hidden struct of them, interned
  Type* multi(const Vec<Type*>& results);
  Vec<Type*> multis;
  Vec<Type*> fnTab, arrTab;
  u32 fnCount = 0, arrCount = 0;
};
extern Types types;
const char* typeName(Type* t);

struct Expr;
struct TypeExpr {
  // Multi: the result list of a function (params), Fn: elem one; Name with
  // params: an instance of a generic, its type arguments; Bound: a type
  // parameter of an instance, its argument's type
  enum K : u8 { Name,
                Ptr,
                Array,
                Volatile,
                Fn,
                Multi,
                Bound } k = Name;
  Loc loc;
  Sym name = 0;
  TypeExpr* elem = nullptr;  // Fn: the result type, null for none
  Expr* lenExpr = nullptr;   // Array: the length, a constant expression
  u64 len = 0;               // its value once evaluated, 0 when invalid
  bool sized = false;
  Slice<TypeExpr*> params;
  Type* bound = nullptr;
};

struct Var;
struct Func;
struct Stmt;

// Field: a.sym, through a pointer too; ival is the field offset after sema
// ArrayLit: [args], an array of the type its context gives; from C names their
// places where most elements are zero, and an arg Str of an array type is that
// many elements, the bytes of its sym from ival on (#embed)
// StructLit: {args} of the struct type its context gives, names their
// designators (none positional); after sema a value per field, null zero
// SizeOf: sizeof(te) or alignof(te) (op), an Int literal after sema
// Addr: an address constant after sema, of global var, function fn or
// string sym, plus ival bytes
// builtin calls: syscall and the numeric functions a program may also define;
// stack_pointer(), program_counter(), eh_frame() and register_stack() start
// an unwinder
enum Builtin : u8 { BI_NONE,
                    BI_SYSCALL,
                    BI_SQRT,
                    BI_ABS,
                    BI_MIN,
                    BI_MAX,
                    BI_FMA,
                    BI_CLZ,
                    BI_CTZ,
                    BI_POPCOUNT,
                    BI_BSWAP,
                    BI_BITREV,
                    BI_UMULH,
                    BI_SMULH,
                    BI_CLMUL,
                    BI_CLMULH,
                    BI_CRC32,
                    BI_CRC32C,
                    BI_PREFETCH,
                    BI_FROUND,
                    BI_BITCAST,
                    BI_BUILD_ERROR,
                    BI_STACK_POINTER,
                    BI_PROGRAM_COUNTER,
                    BI_EH_FRAME,
                    BI_REGISTER_STACK,
                    BI_FRAME_POINTER,
                    BI_ATOMIC_ADD,
                    BI_ATOMIC_AND,
                    BI_ATOMIC_OR,
                    BI_ATOMIC_XOR,
                    BI_ATOMIC_XCHG,
                    BI_ATOMIC_CMPXCHG,
                    BI_VASTART,
                    BI_UNREACHABLE,
                    BI_TRAP,
                    BI_ATOMIC_FENCE,
                    BI_ALLOCA,
                    BI_STACK_SAVE,
                    BI_STACK_RESTORE,
                    BI_ATOMIC_LOAD,
                    BI_ATOMIC_STORE,
                    BI_SRET_ADDR,
                    BI_VEC_MACHINE,  // (instruction, address of the result or 0, those of the vectors)
                    BI_VEC_MACHINE_MEM,
                    BI_CONST_EVAL,  // C++: is this constant evaluation?
                    BI_RETURN_ADDRESS,
                    BI_COUNT };
// C's memory orders (__ATOMIC_*), a last argument of BI_ATOMIC_LOAD, _STORE
// and _FENCE; without it MO_SEQ_CST
enum MemOrder : u8 { MO_RELAXED,
                     MO_CONSUME,
                     MO_ACQUIRE,
                     MO_RELEASE,
                     MO_ACQ_REL,
                     MO_SEQ_CST,
                     MO_COUNT };
enum class EK : u8 { Int,
                     Float,
                     Bool,
                     Str,
                     Name,
                     Unary,
                     Binary,
                     Call,
                     Index,
                     Deref,
                     AddrOf,
                     Cast,
                     If,
                     Block,
                     Switch,
                     Field,
                     ArrayLit,
                     StructLit,
                     Ctor,
                     SizeOf,
                     Addr,
                     Move,
                     Null };

struct Expr {
  EK k = EK::Int;
  bool neg = false;  // negated numeric literal
  Tok op = T_EOF;
  u8 builtin = 0;    // a Builtin
  bool multiOk : 1;  // Call: may give several results (taken apart)
  bool ro : 1;       // read-only memory access (vtable lookup)
  u8 lit : 2;        // Unary, Binary: Sema::isLit once asked, 1 no, 2 yes
  u8 cRank : 3;      // C integer rank (1: long, 2: long long, 3: plain char, 4: char8/16/32_t, 5: wchar_t)
  bool cConst : 1;   // C++ const-qualified lvalue
  bool cXval : 1;    // C++ xvalue (rvalue reference result)
  bool exact : 1;    // Binary T_SLASH: no remainder (a pointer difference)
  bool noOvf : 1;    // Binary T_SLASH, T_PERCENT: never INT_MIN / -1; clz, ctz: never of 0; + - *: no overflow, << >>: by less than the width (undefined in C)
  bool noConst : 1;  // undefined as an integer constant expression
  u8 expect : 2;     // a condition expected to be 1 true, 2 false (__builtin_expect)
  Expr() : multiOk(false), ro(false), lit(0), cRank(0), cConst(false), cXval(false), exact(false), noOvf(false), noConst(false), expect(0) {}
  Loc loc;
  Sym sym = 0;  // C extended Float: the bits above the low 64, a string of 8 bytes
  Type* ty = nullptr;
  u64 ival = 0;  // integer value, float bit pattern after sema
  Expr* a = nullptr;
  union {
    Expr* b = nullptr;     // Binary, Index
    TypeExpr* te;          // Cast, SizeOf
    Stmt* st;              // If, Block, Switch
    StructDecl* ctorBase;  // Call: deferred base-constructor overload call
    Var* var;              // Name, Addr
  };
  Func* fn = nullptr;
  Slice<Expr*> args;
  union {
    Slice<TypeExpr*> targs{};  // Name, Call: type arguments of a generic
    Slice<Sym> names;          // StructLit: field designators, ArrayLit: places
  };
};
static_assert(sizeof(Expr) <= 96, "Expr size");
// a constant whose bytes are all zero
inline bool allZero(Expr* e) {
  if (!e)
    return true;
  if (e->k == EK::ArrayLit || e->k == EK::StructLit) {
    // (the elements of a flexible array member are not in the type's size)
    if (e->k == EK::ArrayLit && !e->ty->len && e->args.n)
      return false;
    for (Expr* x : e->args)
      if (x && !allZero(x))
        return false;
    return true;
  }
  return (e->k == EK::Int || (e->k == EK::Float && !e->sym)) && !e->ival;
}

enum class SK : u8 { Let,
                     Expr,
                     Assign,
                     If,
                     While,
                     Return,
                     Break,
                     Continue,
                     Block,
                     Switch,
                     Defer,
                     Inline,
                     TypeSwitch,
                     Throw,
                     Asm,
                     Label,
                     Goto,
                     Try };

struct AsmCode {
  Expr* e = nullptr;
  u64 val = 0;
  u8 bytes = 1;
};

struct AsmOp {
  Sym reg = 0;
  Loc loc;
  Expr* e = nullptr;
  u32 phys = 0;
  bool vec = false;  // a vector: of an input the address
};

struct AsmClob {
  Sym name = 0;
  Loc loc;
  u32 phys = 0;
};

struct AsmStmt {
  bool vol = false;
  bool readMem = false, clobMem = false, clobCC = false;  // readMem: reads its "m" inputs
  bool push = false;                                      // writes below the stack pointer
  Slice<AsmCode> code;
  Slice<AsmOp> outs, ins;
  Slice<AsmClob> clobs;
};

// a switch case: its constant labels (none for default) and its body
struct Case {
  Loc loc;
  Slice<Expr*> labels;
  Slice<TypeExpr*> types;  // of a type switch
  Stmt* body = nullptr;
};

struct CatchClause {
  Loc loc;
  Var* typeInfo = nullptr;  // _ZTI... global, nullptr for catch (...)
  Var* ptrVar = nullptr;    // local void* receiving __cxa_begin_catch(exPtr)
  Stmt* body = nullptr;
};

// a tail Expr after sema: var is a local whose address its value may be;
// While: name is its label (0 without), else_ the step of a for loop;
// Break and Continue: the label named, then_ the loop it names after sema;
// Defer: then_ runs when its block is left (end, return, break, continue),
// the last deferred first; Inline: inline for, body a block per element
// of the pack (continue goes to the next one, break past the last);
// TypeSwitch: inline switch, the case matching e's type becomes a Block;
// Throw: e, after sema the runtime's call that ends the program;
// only from C (front/c): Goto jumps to the Label then_, variables of functions
// with labels live in memory; a While with tail set tests after the body, a
// Let with tail set leaves the variable undefined
struct Stmt {
  SK k = SK::Expr;
  bool mut = false;
  Tok op = T_EOF;           // compound assignment operator; T_ASSIGN with list for chained assignment
  bool pub = false;         // a top-level declaration: exported
  bool tail = false;        // Block: the last statement gives its value; Expr: no ';'
  bool exhaustive = false;  // Switch: a case runs for every value (the last one without default)
  bool endless = false;     // While: no condition or break ends it (set by its check)
  bool full = false;        // Block of an expression from the source: its statements end their temporaries
  bool joined = false;      // Block of one expression's parts: temporaries end after it
  bool ctor = false;        // Assign: lhs is a new object
  bool thrown = false;      // Defer and its statement: only an exception that leaves the block runs it, up to a
                            // Defer whose else_ it is
  Loc loc;
  Sym name = 0;
  Loc end;             // closing brace of a block
  Type* ty = nullptr;  // value type of a Block or If used as a value
  Expr *e = nullptr, *lhs = nullptr;
  Stmt *then_ = nullptr, *else_ = nullptr;
  union {
    TypeExpr* te = nullptr;  // Let
    AsmStmt* asm_;           // Asm
    u32 at;                  // Label: its place in Lower::labels, if it has one
  };
  Var* var = nullptr;
  union {
    Slice<Stmt*> body{};  // Block, Inline, multi-result Let
    Slice<Case> cases;    // Switch, TypeSwitch: on e, without fallthrough
    // Let: T x(args) gives constructor arguments (ctor); after sema lhs is
    // the constructor call and else_ the destructor call deferred
    Slice<Expr*> cargs;
    // several results: Return the values, Assign the targets ('_' discards)
    Slice<Expr*> list;
    Slice<CatchClause> catches;  // Try: catch clauses in order
  };
};
static_assert(sizeof(Stmt) <= 112, "Stmt size");

// C layout: fields at their natural alignment (a union's all at 0), size a
// multiple of the largest
struct Field {
  Sym name = 0;
  bool pub = true;  // not private: usable outside the member functions
  Loc loc;
  TypeExpr* te = nullptr;
  Type* ty = nullptr;
  u64 off = 0;
  u32 begins = 1;  // fields starting here: the bit-fields of a C struct are bytes
};

// member functions (the struct overlay): methods, static ones,
// constructors and the destructor, plain functions named Struct.member
// with a first parameter 'this' (*Struct) but for static ones
enum Member : u8 { MK_NONE,
                   MK_METHOD,
                   MK_STATIC,
                   MK_CTOR,
                   MK_DTOR };

// a C bit-field as declared; the fields hold the bytes it shares
struct BitField {
  Sym name;
  Type* ty;
  u32 bit, bits;  // the first from the start of the struct, in memory order
};

struct StructDecl {
  Sym name = 0;
  Loc loc;
  Slice<Field> fields;
  Slice<BitField> bitFields;
  Vec<Func*> funcs;      // member functions, implicit ones included
  Func* dtor = nullptr;  // explicit, or for members with destructors
  // single inheritance: the base is a hidden first field (.base), so its
  // members keep their offsets; a polymorphic struct (virtual member
  // functions, its own or inherited) points to its vtable (.vptr, in the
  // first polymorphic struct of the chain)
  Sym baseName = 0;
  Loc baseLoc;
  StructDecl* base = nullptr;
  u8 poly = 0;            // 0 unknown, 1 checking, 2 yes, 3 no
  bool membered = false;  // member functions checked, implicit ones made
  bool lanes = false;     // a GNU C vector
  Vec<Func*> slots;       // vtable entries
  Var* vtable = nullptr;
  u8 life = 0;  // needs a destructor: 0 unknown, 1 checking, 2 yes, 3 no
  Type* ty = nullptr;
  StructDecl* partOf = nullptr;  // the C++ class whose base class part this is
  u64 size = 0;
  u32 align = 1;
  u32 natAlign = 0;  // of the members where the struct's own attribute raised align
  u32 reqAlign = 0;  // the largest that an attribute asked for, a member's included
  u8 state = 0;      // layout: 0 not yet, 1 in progress, 2 done
  bool isUnion = false;
  u8 zeros = 0;              // C, 1: holds an array [0], 2: ends in a flexible one
  bool packed = false;       // C: members aligned less than their types
  bool multi = false;        // the hidden struct of a function's results
  bool complex = false;      // C's _Complex
  u8 wide = 0;               // 1 __int128, 2 unsigned __int128
  bool transparent = false;  // C's __attribute__((transparent_union))
  bool variadic = false;     // an argument of '...' (AbiArg::dots)
  bool nonTrivial = false;   // C++ non-trivial copy/move/dtor: returned via sret
  bool pub = false;
  StructDecl* nextSame = nullptr;  // other declarations of the name
  Generic* gen = nullptr;          // an instance: its generic and arguments
  Slice<Type*> genArgs;
  const char* what() const { return isUnion ? "union" : "struct"; }
};

inline bool isStrPtr(Type* t) {
  t = t->plain();
  return t->kind == Type::Ptr && t->elem->plain() == types.tu8;
}
inline bool isStrStruct(Type* t) {
  t = t->plain();
  if (t->kind != Type::Struct || t->sd->isUnion || t->sd->fields.n != 2)
    return false;
  if (std::string_view(S(t->sd->name)) != "Str")
    return false;
  Field &p = t->sd->fields[0], &n = t->sd->fields[1];
  return p.ty && n.ty && std::string_view(S(p.name)) == "p" && isStrPtr(p.ty) &&
         std::string_view(S(n.name)) == "n" &&
         (n.ty->plain() == types.tisize || n.ty->plain() == types.tusize);
}

struct EnumItem {
  Sym name = 0;
  Loc loc;
  Expr* value = nullptr;  // explicit value, else the previous one plus 1
  i64 v = 0;
  bool done = false;  // v is known
};

struct EnumDecl {
  Sym name = 0;
  Loc loc;
  TypeExpr* base = nullptr;  // i32 without
  Slice<EnumItem> items;
  Type* ty = nullptr;
  bool valued = false;  // items evaluated or in progress
  bool pub = false;
  bool flags = false;  // flags enum: bit operations, a value as a condition
  EnumDecl* nextSame = nullptr;
};

struct Var {
  Sym name = 0;
  Loc loc;
  Type* ty = nullptr;
  bool mut = false;
  bool manifest = false;  // C23's constexpr
  bool mem = false;       // lives in a stack slot (array or address taken)
  bool param = false;
  bool restr = false;      // a restrict parameter, only assigned addresses derived from it
  bool inRet = false;      // a struct every return in its scope returns: it is the function's result
  bool read = false;       // value used
  bool written = false;    // assigned after its declaration
  bool everMoved = false;  // moved out at least once (needs SSA drop flag if it has a dtor)
  bool global = false;     // a module variable, id is its IR global after lowering
  u32 id = 0;
  Expr* value = nullptr;     // a const scalar global: its literal, used in place of loads
  Stmt* decl = nullptr;      // a global's declaration, checked on first use
  u8 state = 0;              // global: 0 unchecked, 1 in progress, 2 done
  bool pub = false;          // global: exported, visible in every file
  bool weak = false;         // ELF STB_WEAK linkage (C++ inline/template)
  bool replaceable = false;  // GNU C's weak: another file's or object's definition may be used instead
  bool keep = false;         // weak, but emitted without a use (C++ vtables, explicit instantiations)
  bool ofTmpl = false;       // C++: a static member of a class template's instance
  bool hidden = false;       // shared by the objects of one program or library only
  u32 align = 0;             // at least this alignment (C's _Alignas)
  bool undef = false;        // global: declared only, a symbol another object defines
  bool tls = false;          // global: thread-local storage (_Thread_local / __thread)
  Func* tlsGet = nullptr;    // C++: a function that constructs this thread's one first and returns its address
  Sym section = 0;           // custom ELF section name, 0 = default; of a C local, its register in asm statements
  Var* nextSame = nullptr;
};

struct Param {
  Sym name = 0;
  Loc loc;
  bool mut = false;
  TypeExpr* te = nullptr;
  Expr* def = nullptr;
  Var* var = nullptr;
};

struct Func {
  Sym name = 0;
  Loc loc;
  StructDecl* owner = nullptr;  // a member function
  u8 member = MK_NONE;
  Sym mname = 0;           // its member name
  bool mpub = true;        // not private: usable outside the struct's functions
  bool isVirtual = false;  // dispatched through the vtable, at slot
  u32 slot = 0;
  bool baseCall = false;  // a constructor: : Base(baseArgs)
  Slice<Expr*> baseArgs;
  Slice<Param> params;
  TypeExpr* retTe = nullptr;
  Type* ret = nullptr;
  Stmt* body = nullptr;
  u32 index = 0;
  bool used = false;
  bool checked = false;
  bool inlineHint = false;
  bool softInline = false;    // C's inline: a larger budget, not a demand
  bool alwaysInline = false;  // C's attribute, without optimization too
  bool noinline = false;      // never inlined (C noinline attribute)
  bool cConv = false;         // 'fn cdecl'
  u8 regparm = 0;             // C, i386: the integer words passed in registers
  bool cxx = false;           // C++: a block's value may be an object that lives on
  bool variadic = false;      // C function defined with '...'
  bool variant = false;       // the declaration of one with '...' for the calls of one signature
  bool isConst = false, isPure = false;
  bool nothrow = false;       // C++ noexcept: an exception leaving it ends the program
  u8 retRank = 0;             // C: of the result, as Expr::cRank
  bool returnsTwice = false;  // setjmp and the like
  Sym section = 0;            // custom ELF section name, 0 = default
  static const u16 LAST_PRIORITY = 65535;
  u16 ctorPrio = LAST_PRIORITY, dtorPrio = LAST_PRIORITY;  // GNU C's constructor(N), destructor(N)
  bool pub = false;                                        // exported, visible in every file
  bool weak = false;                                       // ELF STB_WEAK linkage (C++ inline/template)
  bool replaceable = false;                                // a weak definition in an object: another object's may be used instead
  Sym alias = 0;                                           // a second symbol in ELF objects (constructors as a base's)
  bool undef = false;                                      // C++: used at loc, defined nowhere: an error where the program reaches it
  // C: asm at file scope defines it: Module::texts' index, the place there
  i32 text = -1;
  u32 textOff = 0, textSize = 0;
  Func* nextSame = nullptr;  // other functions of the name, in other files
  Vec<Var*> vars;
  Type* ty = nullptr;  // its function type
  u8 sigState = 0;     // signature: 0 unchecked, 1 in progress, 2 done
  // of an instance of a generic (or its struct): 1 the generic's first, 2
  // a later one; where it was first used, how deep in other instances
  u8 inst = 0;
  Loc instAt;
  u32 depth = 0;
  // a variadic generic's pack '...name': in an instance, parameters name.0 ...
  Sym pack = 0;
};

// a generic struct, union or function: its tokens, parsed again for each
// instance with the parameters bound to the type arguments
struct Generic {
  Sym name = 0;
  Loc loc;
  bool pub = false;
  bool isStruct = false;
  bool variadic = false;  // a pack's types follow the parameters' in an instance's arguments
  Slice<Sym> params;
  Vec<Token> toks;       // from 'struct', 'union', 'inline' or 'fn' on, then the end
  Func* decl = nullptr;  // a function: as written (its parameters' types for inference)
  struct Inst {
    Slice<Type*> args;
    StructDecl* sd = nullptr;
    Func* fn = nullptr;
  };
  Vec<Inst> insts;
  Generic* nextSame = nullptr;
};

struct Module {
  Arena A;
  Vec<Func*> funcs;
  Vec<StructDecl*> structs;
  Vec<EnumDecl*> enums;
  Vec<Stmt*> globals;  // top-level declarations (SK::Let)
  Vec<Pair<Stmt*, Sym>> globalSections;
  Vec<Pair<Var*, Var*>> copies;  // globals that are another file's: C++ inline variables
  Vec<Generic*> generics;
  Vec<Vec<u8>> texts;  // the code of asm at file scope
  // C++: functions that only initialize a global, done at compile time where
  // they are constant; the global is const, and not destroyed either
  struct StaticInit {
    Func* fn;
    Var* var;
    bool isConst, readOnly;
  };
  Vec<StaticInit> staticInits;
  bool emitEhFrame = false;
  bool object = false;  // for an object file
  bool wrapv = false;   // -fwrapv
  bool exceptions = true;
  bool foreignThrows = false;  // exceptions of code that is not given may pass through
  // what locks C++'s local statics: nothing, the C++ library's __cxa_guard_acquire, __guard.h's functions
  enum Statics : u8 { NoLock,
                      LibLock,
                      OwnLock } statics = NoLock;
  Func* fnCxaBeginCatch = nullptr;
  Func* fnUnwindResume = nullptr;
};

// generics: the names declared generic in toks, before any file is parsed
// (a generic's name followed by '<' starts type arguments); an instance
// of g for the types args, named name, parsed into m
void markGenerics(const Vec<Token>& toks);
// forgets the generics marked so far
void clearGenerics();
// the modules toks imports at the top level, 'import a.b;' as "a/b" with
// the import's location
struct Import {
  Sym path = 0;
  Loc loc;
};
// single-pass top-level scan: marks generics and, if ims is non-null, collects imports
void scanTopLevel(const Vec<Token>& toks, Vec<Import>* ims);
StructDecl* parseStructInstance(Module& m, Generic* g, Slice<Type*> args, Sym name);
Func* parseFuncInstance(Module& m, Generic* g, Slice<Type*> args, Sym name);
void parseTokens(Vec<Token>& toks, Module& m);
// a program needs main; names are file-local unless pub, an object exports
// the pub functions and globals; a freestanding target has no command line
// for main's parameters
struct Target;
void sema(Module& m, u32 ptrBytes, u32 maxAlign, bool program, bool freestanding, const Target* tgt = nullptr, bool checkAll = false);
bool foldTokInt(Tok op, u64 a, u64 b, u32 bits, bool sign, u64& r);
bool tokOverflows(Tok op, u64 a, u64 b, u32 bits);  // a signed + - * / % (foldOverflows)
struct AbiArg;
void abiAggregate(Type* t, u8 cc, AbiArg& a);  // a struct for abiSignature()

// generation-stamped Sym set for O(n) duplicate-name checks
struct SymSet {
  Vec<u32> mark;
  u32 gen = 0;
  template <class S, class F>
  void checkDups(const S& items, F&& onDup) {
    if (++gen == 0) {
      mark.fill(0);
      gen = 1;
    }
    for (const auto& it : items) {
      if (!it.name)
        continue;
      if (it.name >= mark.n)
        mark.resize(it.name + 1);
      if (mark[it.name] == gen)
        onDup(it);
      else
        mark[it.name] = gen;
    }
  }
};
