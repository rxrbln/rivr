// rivr - test harness: generator of random rivr programs that print
// checksums of what they compute, for differential tests (the output must
// be the same at every optimization level and on every target) and for
// scaling tests (large sources). The programs avoid what differs between
// targets: division by zero and MIN / -1, shift counts beyond the width,
// indices out of bounds, pointer-width arithmetic, and floats that are not
// small integers (exact in any precision, order and contraction). Calls
// that write memory are statements of their own, so no result depends on
// an evaluation order. As Csmith (Yang, Chen, Eide, Regehr, "Finding and
// Understanding Bugs in C Compilers", PLDI 2011).
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

typedef std::string Str;

enum Ty { I8,
          U8,
          I16,
          U16,
          I32,
          U32,
          I64,
          U64,
          F32,
          F64,
          BOOL,
          NTY,
          NINT = F32 };
static const char* const tyName[NTY] = {"i8", "u8", "i16", "u16", "i32", "u32", "i64", "u64", "f32", "f64", "bool"};
static int bitsOf(Ty t) {
  return 8 << (t / 2);
}
static bool isSigned(Ty t) {
  return t < NINT && !(t & 1);
}
static bool isInt(Ty t) {
  return t < NINT;
}
static bool isFloat(Ty t) {
  return t == F32 || t == F64;
}

// floats in variables, fields, elements, arguments and results are integers
// below 2^FSTORE; expressions stay exact below 2^FEXPR32 (f32) and 2^FEXPR64
enum { FSTORE = 10,
       FEXPR32 = 22,
       FEXPR64 = 50 };
// the elements of array arguments, the items of the enums and of optab
enum { ARGLEN = 16,
       ENUM0 = 4,
       ENUM1 = 8,
       NOPS = 8,
       NCLASS = 3,
       NVIRT = 4,
       NLINK = 16 };  // --links: the nodes, half the places of their hash table

struct Opt {
  uint64_t seed = 1;
  int funcs = 20;     // random functions
  int stmts = 12;     // statements of a function's body, on average
  int depth = 3;      // expression depth
  int budget = 1000;  // statements a call of a function may run, its callees included
  int structs = -1;   // plain structs (default: from funcs)
  int globals = -1;   // global scalars and arrays per type (default: from funcs)
  // scaling axes, each a function of its own
  int deepExpr = 0;   // nesting depth of one expression
  int deepNest = 0;   // nesting depth of blocks
  int bigSwitch = 0;  // cases of one switch
  int bigArray = 0;   // elements of one constant array
  int isolate = -1;   // the globals set up again before each call (default: up to 100 functions)
  int only = -1;      // main calls this function alone, the program is the same otherwise
  int profile = 0;    // P_NARROW, P_WIDE, P_VEC: what the programs have more of
  int dead = 0;       // percent of statements that an unreached block precedes (--dead)
  int exhaust = 0;    // functions of narrow integers over all their inputs (--exhaust)
  int opaque = 0;     // percent of integer expressions the compiler cannot fold (--opaque)
  int wrap = 0;       // percent of statements in a branch always taken (--wrap)
  int asmPct = 0;     // percent of statements followed by a no-op asm (--asm, for --asm-target)
  int atomicPct = 0;  // percent of statements followed by an atomic operation (--atomic)
  int casts = 0;      // percent of array elements and statements with addresses computed as integers (--casts)
  int linkPct = 0;    // percent of statements followed by a walk along linked nodes (--links)
  const struct AsmArch* asmArch = nullptr;
  bool floats = true, calls = true, vectors = true, classes = true, generics = true, loops = true, switches = true;
};
static Opt O;
enum { P_MIX,
       P_NARROW,
       P_WIDE,
       P_VEC };

// splitmix64 (Steele, Lea, Flood, "Fast Splittable Pseudorandom Number
// Generators", OOPSLA 2014)
struct Rng {
  uint64_t s;
  uint64_t next() {
    uint64_t z = (s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  unsigned below(unsigned n) {
    return (unsigned)(next() % n);
  }
  bool chance(unsigned pct) {
    return below(100) < pct;
  }
};
static Rng R;
// of the unreached blocks: the program around them stays the one of its seed
static Rng E;
static bool inDead;

// --asm-target: the targets' no-op instruction, register width and allocatable
// integer registers (asm operands and clobbers; ia64's bundles have no no-op word)
struct AsmArch {
  const char *targets, *nop;
  int bits;
  const char* regs;
};
static const AsmArch asmArchs[] = {
    {"x86-64 x86-64-windows x86-64-macos x86-64-krnl", "0x90", 64, "rax rcx rdx rbx rbp rsi rdi r8 r9 r12 r13 r14 r15"},
    {"i386 i386-windows i386-krnl", "0x90", 32, "eax ecx edx ebx ebp"},
    {"arm64 arm64-macos arm64-krnl", "0xd503201f as u32", 64,
     "x0 x1 x2 x3 x4 x5 x6 x7 x8 x9 x10 x11 x12 x13 x14 x19 x20 x21 x22 x23 x24 x25 x26 x27 x28"},
    {"arm", "0xe320f000 as u32", 32, "r0 r1 r2 r3 r4 r5 r6 r7 r8 r9 r10 r11"},
    {"rv64 rv64-krnl", "0x13 as u32", 64, "s0 s1 a0 a1 a2 a3 a4 a5 a6 a7 s2 s3 s4 s5 s6 s7 s8 s9 s10 s11 t3 t4 t5 t6"},
    {"rv32", "0x13 as u32", 32, "s0 s1 a0 a1 a2 a3 a4 a5 a6 a7 s2 s3 s4 s5 s6 s7 s8 s9 s10 s11 t3 t4 t5 t6"},
    {"ppc ppc-krnl", "0x60000000 as u32", 32,
     "r3 r4 r5 r6 r7 r8 r9 r10 r14 r15 r16 r17 r18 r19 r20 r21 r22 r23 r24 r25 r26 r27 r28 r29 r30 r31"},
    {"ppc64 ppc64be ppc64-krnl", "0x60000000 as u32", 64,
     "r3 r4 r5 r6 r7 r8 r9 r10 r14 r15 r16 r17 r18 r19 r20 r21 r22 r23 r24 r25 r26 r27 r28 r29 r30 r31"},
    {"mips mipsel mips-krnl mipsel-krnl", "0 as u32", 32, "$2 $3 $4 $5 $6 $7 $8 $9 $10 $11 $12 $13 $14 $15 $16 $17 $18 $19 $20 $21 $22 $23 $30"},
    {"mips64 mips64el", "0 as u32", 64, "$2 $3 $4 $5 $6 $7 $8 $9 $10 $11 $12 $13 $14 $15 $16 $17 $18 $19 $20 $21 $22 $23 $30"},
    {"sparc", "0x01000000 as u32", 32, "g2 g3 o0 o1 o2 o3 o4 o5 l0 l1 l2 l3 l4 l5 l6 l7 i0 i1 i2 i3 i4 i5"},
    {"sparc64", "0x01000000 as u32", 64, "g2 g3 o0 o1 o2 o3 o4 o5 l0 l1 l2 l3 l4 l5 l6 l7 i0 i1 i2 i3 i4 i5"},
    {"alpha", "0x47ff041f as u32", 64, "v0 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 fp a0 a1 a2 a3 a4 a5 t10 t11 pv"},
    {"hppa", "0x08000240 as u32", 32, "r3 r4 r5 r6 r7 r8 r9 r10 r11 r12 r13 r14 r15 r16 r17 r18 r20 r21 r22 r23 r24 r25 r26 r28 r29"},
    {"m68k", "0x4e71 as u16", 32, "d0 d1 d2 d3 d4 d5"},
    {"sh4", "0x0009 as u16", 32, "r2 r4 r5 r6 r7 r8 r9 r10 r11 r12 r13 r14"},
    {"avr32", "0xd703 as u16", 32, "r0 r1 r2 r3 r4 r5 r8 r9 r10 r11 r12"},
    {"bfin", "0 as u16", 32, "r0 r1 r2 r3 r4 r5"},
};

struct Field {
  Str name;
  Ty ty;
  int len;   // > 0: an array of ty
  int sidx;  // >= 0: a nested struct
};
struct SDef {
  Str name;
  std::vector<Field> fields;
};
enum VKind { Scalar,
             Array,
             ArrP,
             StructV,
             StructP,
             Counter,
             ClassV };
struct Var {
  Str name;
  VKind kind;
  Ty ty;     // of a scalar or the elements
  int len;   // elements; a counter's bound
  int sidx;  // struct or class
  bool mut;
};
struct Fn {
  Str name;
  Ty ret;
  int ret2;  // the second result's type, or -1
  bool isVoid, pure;
  std::vector<Var> params;
  long cost;
};
struct GArr {
  Str name;
  int len;
  bool konst;
};

static std::vector<SDef> structs;
static std::vector<Fn> fns;
static std::vector<int> pureByRet[NTY], pure2, impure;
static std::vector<Str> gScalar[NTY], gInit[NTY], gConst[NTY];
static std::vector<GArr> gArray[NTY];
// the function being generated
static std::vector<Var> L;
struct Loop {
  Str label;
  int sw;
};
static std::vector<Loop> loops;
static bool curPure;
static long cost, mult;
static int names, switches;
static const Fn* cur;
static Str out, cmdline;

static Str dec(uint64_t v) {
  return std::to_string(v);
}
// the parts in order: a braced list is evaluated left to right, the operands of
// + and a call's arguments are not (a seed's program the same from any compiler)
static Str cat(std::initializer_list<Str> parts) {
  Str s;
  for (const Str& p : parts)
    s += p;
  return s;
}
static Str hex(uint64_t v) {
  char b[24];
  snprintf(b, sizeof b, "0x%llx", (unsigned long long)v);
  return b;
}
static void emit(int ind, const Str& s) {
  out.append(ind * 4, ' ');
  out += s;
  out += '\n';
}
static void flush() {
  fwrite(out.data(), 1, out.size(), stdout);
  out.clear();
}
static Str newName(const char* p) {
  return p + dec(names++);
}
static Ty randInt() {
  // narrow: 8 and 16 bits (extensions, masks, known zero bits); wide: 64
  // bits (pairs of registers on the 32-bit targets)
  if (O.profile == P_NARROW && R.chance(75))
    return (Ty)R.below(U16 + 1);
  if (O.profile == P_WIDE && R.chance(75))
    return R.chance(50) ? I64 : U64;
  return (Ty)R.below(NINT);
}
static Ty randFloat() {
  return R.chance(50) ? F32 : F64;
}
static Ty randTy() {
  unsigned r = R.below(100);
  if (r < 12 && O.floats)
    return randFloat();
  return r < 20 ? BOOL : randInt();
}
static long room() {
  return O.budget - cost;
}

static Str genInt(Ty t, int d, bool bare);
static Str genFloat(Ty t, int b, int d);
static Str genBool(int d);

static Str typed(const Str& lit, Ty t) {
  return "(" + lit + " as " + tyName[t] + ")";
}

// an integer literal of t: small values, powers of two, the type's limits,
// random bits; with its type (an untyped literal is an i64 first, so a u64
// beyond that is written as a complement) or bare where the context types it
static Str litInt(Ty t, bool bare = true) {
  int w = bitsOf(t);
  uint64_t mask = w == 64 ? ~0ull : (1ull << w) - 1, v;
  switch (R.below(10)) {
  case 0:
    v = R.below(17);
    break;
  case 1:
    v = 1ull << R.below(w);
    v -= R.below(2);
    break;
  case 2:
    v = mask - R.below(4);
    break;
  case 3:
    v = (mask >> 1) + R.below(3);
    break;
  default:
    v = R.next() >> R.below(64);
  }
  v &= mask;
  Str s;
  if (!bare && t == U64 && v >> 63)
    return "(~(" + dec(~v) + " as u64))";
  if (!isSigned(t))
    s = R.chance(30) ? hex(v) : dec(v);
  else if (v >> (w - 1))
    s = "(-" + dec((~v & mask) + 1) + ")";
  else
    s = dec(v);
  return bare ? s : typed(s, t);
}
static Str litFloat(int b) {
  Str s = dec(R.below(1u << (b < 9 ? b : 9))) + ".0";
  return R.chance(30) ? "(-" + s + ")" : s;
}

static const Var* pickCounter(int bound) {
  std::vector<const Var*> c;
  for (const Var& v : L)
    if (v.kind == Counter && v.len <= bound)
      c.push_back(&v);
  return c.empty() ? nullptr : c[R.below((unsigned)c.size())];
}

// an index below len (a power of two): a loop counter or a masked value
static Str genIndex(int len, int d) {
  const Var* c = R.chance(40) ? pickCounter(len) : nullptr;
  if (c)
    return c->name;
  if (d <= 0)
    return dec(R.below(len));
  Ty t;
  do
    t = randInt();
  while (len > 128 && t == I8);
  return "(" + genInt(t, d - 1 < 2 ? d - 1 : 2, false) + " & " + dec(len - 1) + ")";
}

// an element of an array of len; --casts: by an address computed as an integer, from either end
static Str element(const Str& a, int len, Ty t, int d) {
  Str i = genIndex(len, d);
  if (!O.casts || !R.chance((unsigned)O.casts))
    return a + "[" + i + "]";
  bool back = R.chance(30);
  return cat({"(*(((&", a, "[", back ? dec(len - 1) : Str("0"), "]) as usize ", back ? "- " : "+ ", i,
              " as usize * sizeof(", tyName[t], ")) as *", tyName[t], "))"});
}

// the places of type t in a struct at base: their count, the pick-th in *s
static int structPlaces(const Str& base, int sidx, Ty t, int pick, Str* s, int d) {
  int n = 0;
  for (const Field& f : structs[sidx].fields) {
    if (f.sidx >= 0)
      n += structPlaces(pick < 0 ? base : base + "." + f.name, f.sidx, t, pick < 0 ? -1 : pick - n, s, d);
    else if (f.ty == t) {
      if (pick == n)
        *s = f.len ? element(base + "." + f.name, f.len, t, d) : base + "." + f.name;
      n++;
    }
  }
  return n;
}
static int varPlaces(const Var& v, Ty t, bool wr, int pick, Str* s, int d) {
  if (wr && !v.mut)
    return 0;
  switch (v.kind) {
  case Scalar:
    if (v.ty != t)
      return 0;
    if (pick == 0)
      *s = v.name;
    return 1;
  case Array:
  case ArrP:
    if (v.ty != t)
      return 0;
    if (pick == 0)
      *s = element(v.name, v.len, t, d);
    return 1;
  case StructV:
  case StructP:
    return structPlaces(v.name, v.sidx, t, pick, s, d);
  default:
    return 0;
  }
}
static bool globalPlace(Ty t, bool wr, int d, Str* s) {
  unsigned k = R.below(4);
  if (k == 0 && !wr && !gConst[t].empty()) {
    *s = gConst[t][R.below((unsigned)gConst[t].size())];
    return true;
  }
  if (k == 1 && !gArray[t].empty()) {
    const GArr& a = gArray[t][R.below((unsigned)gArray[t].size())];
    if (!(wr && a.konst)) {
      *s = element(a.name, a.len, t, d);
      return true;
    }
  }
  if (k == 2 && !structs.empty()) {
    int si = (int)R.below((unsigned)structs.size());
    Str base = "gs_" + dec(si);
    int n = structPlaces(base, si, t, -1, nullptr, d);
    if (n) {
      structPlaces(base, si, t, (int)R.below(n), s, d);
      return true;
    }
  }
  if (gScalar[t].empty())
    return false;
  *s = gScalar[t][R.below((unsigned)gScalar[t].size())];
  return true;
}
// a place of type t to read or (wr) to write; pure functions write no globals
static bool pickPlace(Ty t, bool wr, int d, Str* s) {
  bool glob = !wr || !curPure;
  if (glob && R.chance(25) && globalPlace(t, wr, d, s))
    return true;
  int n = 0;
  for (size_t i = 0; i < L.size(); i++)
    n += varPlaces(L[i], t, wr, -1, nullptr, d);
  if (n == 0)
    return glob && globalPlace(t, wr, d, s);
  int k = (int)R.below(n);
  for (size_t i = 0; i < L.size(); i++) {
    int c = varPlaces(L[i], t, wr, k, s, d);
    if (k < c)
      return true;
    k -= c;
  }
  return false;
}

static const Var* pickVar(VKind k, int sidx) {
  std::vector<const Var*> c;
  for (const Var& v : L)
    if (v.kind == k && (sidx < 0 || v.sidx == sidx))
      c.push_back(&v);
  return c.empty() ? nullptr : c[R.below((unsigned)c.size())];
}

static uint64_t maskOf(Ty t);
static Str genExpr(Ty t, int d, bool bare) {
  if (isInt(t))
    return genInt(t, d, bare);
  return t == BOOL ? genBool(d) : genFloat(t, FSTORE, d);
}

static Str argFor(const Var& p, int d, bool calleePure) {
  switch (p.kind) {
  case StructV: {
    const Var* v = pickVar(StructV, p.sidx);
    if (v && R.chance(60))
      return v->name;
    return R.chance(50) ? "gs_" + dec(p.sidx) : "mk_" + structs[p.sidx].name + "(" + genInt(U64, d - 1, true) + ")";
  }
  case StructP: {
    const Var* v = pickVar(R.chance(50) ? StructV : StructP, p.sidx);
    if (v && (calleePure || v->mut))
      return v->kind == StructV ? "&" + v->name : v->name;
    return "&gs_" + dec(p.sidx);
  }
  case ArrP: {
    std::vector<const Var*> c;
    for (const Var& v : L)
      if ((v.kind == Array || v.kind == ArrP) && v.ty == p.ty && v.len >= ARGLEN && (calleePure || v.mut))
        c.push_back(&v);
    if (!c.empty() && R.chance(70)) {
      const Var* v = c[R.below((unsigned)c.size())];
      return v->kind == ArrP ? v->name : "&" + v->name + "[" + dec(R.below(v->len - ARGLEN + 1)) + "]";
    }
    return "&" + gArray[p.ty][0].name + "[0]";
  }
  default:
    return genExpr(p.ty, d - 1 < 2 ? d - 1 : 2, true);
  }
}
static bool affordable(const Fn& f) {
  return O.calls && mult * (f.cost + 1) <= room();
}
static Str callExpr(const Fn& f, int d) {
  Str s = f.name + "(";
  for (size_t i = 0; i < f.params.size(); i++)
    s += (i ? ", " : "") + argFor(f.params[i], d, f.pure);
  cost += mult * (f.cost + 1);
  return s + ")";
}
// a pure function of result type t that the budget allows, recent ones first
static const Fn* pickPure(Ty t) {
  const std::vector<int>& c = pureByRet[t];
  for (int k = 0; k < 4 && !c.empty(); k++) {
    size_t n = c.size(), i = R.chance(70) && n > 16 ? n - 1 - R.below(16) : R.below((unsigned)n);
    if (affordable(fns[c[i]]))
      return &fns[c[i]];
  }
  return nullptr;
}

static Str leafInt(Ty t, int d, bool bare) {
  unsigned r = R.below(100);
  Str s;
  if (r >= 22 && r < 30) {
    const Var* c = pickCounter(1 << 30);
    if (c)
      return typed(c->name, t);
  }
  if (r >= 22 && pickPlace(t, false, d - 1, &s))
    return s;
  return litInt(t, bare);
}

// bytes of one or two values moved and joined: whole byte swaps, parts of
// them and trees that look like one, converted to t
static Str genBytes(Ty t, int d) {
  Ty u = R.chance(60) ? U32 : U64;
  int n = bitsOf(u) / 8, terms = 2 + (int)R.below((unsigned)n), delta = R.chance(50) ? 8 * (1 + (int)R.below((unsigned)n - 1)) : 0;
  Str x[2] = {leafInt(u, d, false), leafInt(u, d, false)}, e;
  const char* join = R.chance(70) ? " | " : R.chance(50) ? " ^ "
                                                         : " + ";
  bool swap = R.chance(50);
  for (int k = 0; k < terms; k++) {
    int to = k % n, from = swap ? n - 1 - to : (int)R.below((unsigned)n);
    if (delta)
      from = (to + delta / 8) % n;
    const Str& v = x[R.chance(15)];
    uint64_t mask = R.chance(90) ? 0xff : 0xffff;
    int s = 8 * (from - to);
    // masked before or after the shift
    bool after = R.chance(50);
    Str m = hex(mask << 8 * (after ? to : from) & maskOf(u));
    Str sh = (s < 0 ? " << " : " >> ") + dec((uint64_t)(s < 0 ? -s : s));
    Str b = after ? "((" + v + sh + ") & " + m + ")" : "((" + v + " & " + m + ")" + sh + ")";
    e = k ? "(" + e + join + b + ")" : b;
  }
  return "(" + e + " as " + tyName[t] + ")";
}

// a u64 from the helpers and overlays: function values, strings, packs,
// member functions, generics over structs, objects
static Str genSpecial(int d) {
  switch (R.below(10)) {
  case 0:
    return cat({"optab[", genIndex(NOPS, d), "](", genInt(U64, d - 1, true), ", ", genInt(U64, d - 1, true), ")"});
  case 1: {
    Str s = "shash(\"";
    for (unsigned n = R.below(24); n; n--)
      s += (char)('a' + R.below(26));
    return s + "\")";
  }
  case 2: {
    Str s = "vsum(";
    for (unsigned i = 0, n = 1 + R.below(5); i < n; i++)
      s += (i ? ", " : "") + genInt(randInt(), d - 1, false);
    return s + ")";
  }
  case 3: {
    const Var* v = pickVar(R.chance(50) ? StructV : StructP, -1);
    if (v)
      return v->name + ".mix()";
    int si = (int)R.below((unsigned)structs.size());
    return "hash_" + structs[si].name + "(mk_" + structs[si].name + "(" + genInt(U64, d - 1, true) + "))";
  }
  case 4: {
    if (!O.generics)
      break;
    const Var* v = pickVar(StructV, -1);
    if (v)
      return "ghash<" + structs[v->sidx].name + ">(&" + v->name + ")";
    int si = (int)R.below((unsigned)structs.size());
    return "ghash<" + structs[si].name + ">(&gs_" + dec(si) + ")";
  }
  case 5: {
    const Var* v = pickVar(ClassV, -1);
    if (v)
      return v->name + ".get(" + genInt(U64, d - 1, true) + ")";
    break;
  }
  // recursion: a call whose result is used, tail calls (also with arguments
  // on the stack), two functions calling each other
  case 6:
    return cat({R.chance(50) ? "rsum(" : "reven(", genInt(U64, d - 1, true), ", (", genInt(I32, d - 1, false), " & 15))"});
  case 7:
    return cat({"rtail(", genInt(U64, d - 1, true), ", ", genInt(U64, d - 1, true), ", (", genInt(I32, d - 1, false), " & 15))"});
  case 8:
    return cat({"rwide(", genInt(U64, d - 1, true), ", 1, 2, 3, 4, 5, 6, 7, ", genInt(U64, d - 1, true), ", (", genInt(I32, d - 1, false),
                " & 7))"});
  // a float's bits (never of a zero: its sign is another matter)
  default:
    if (!O.floats)
      break;
    if (R.chance(50))
      return "fbits(abs(" + genFloat(F64, FSTORE, d - 1) + ") + 1.0)";
    return "fbits32(abs(" + genFloat(F32, FSTORE, d - 1) + ") + 1.0)";
  }
  return cat({"op", dec(R.below(NOPS)), "(", genInt(U64, d - 1, true), ", ", genInt(U64, d - 1, true), ")"});
}

// --opaque: an expression XORed with a volatile zero of its type, the same value
// that no fold sees through; its choices come from E, the program stays the seed's
static Str genInt0(Ty t, int d, bool bare);
static Str genInt(Ty t, int d, bool bare) {
  Str s = genInt0(t, d, bare);
  if (O.opaque && cur && !inDead && E.chance((unsigned)O.opaque))
    s = "(" + s + " ^ vz_" + tyName[t] + ")";
  return s;
}

static Str genInt0(Ty t, int d, bool bare) {
  if (d <= 0 || R.chance(18))
    return leafInt(t, d, bare);
  const char* T = tyName[t];
  int w = bitsOf(t);
  static const char* const arith[] = {" + ", " - ", " * ", " & ", " | ", " ^ "};
  if (R.chance(4))
    return genBytes(t, d);
  unsigned r = R.below(26);
  // narrow: counts, swaps, selects and casts; wide: division, rotates, shifts
  if (O.profile == P_NARROW && R.chance(30))
    r = R.chance(60) ? 18 : R.chance(50) ? 17
                                         : 13;
  if (O.profile == P_WIDE && R.chance(30))
    r = 8 + R.below(4);
  if (r < 8)
    return cat({"(", genInt(t, d - 1, false), arith[R.below(6)], genInt(t, d - 1, true), ")"});
  switch (r) {
  case 8:
  case 9: {
    Str c = R.chance(40) ? dec(R.below(w)) : "(" + genInt(randInt(), d - 1, false) + " & " + dec(w - 1) + ")";
    return cat({"(", genInt(t, d - 1, false), R.chance(50) ? " << " : " >> ", c, ")"});
  }
  case 10:
    return cat({"(", genInt(t, d - 1, false), R.chance(50) ? " <<< " : " >>> ",
                R.chance(40) ? dec(R.below(w)) : genInt(randInt(), d - 1, false), ")"});
  case 11: {
    // a divisor that is neither 0 nor -1
    Str l = genInt(t, d - 1, false), op = R.chance(50) ? " / " : " % ", v;
    uint64_t pos = (w == 64 ? ~0ull : (1ull << w) - 1) >> isSigned(t);
    if (R.chance(50)) {
      uint64_t c = R.chance(50) ? 2 + R.below(15) : R.chance(50) ? 1ull << R.below(w - 1)
                                                                 : R.next();
      c = c & pos ? c & pos : 3;
      v = isSigned(t) && c > 1 && R.chance(30) ? "(-" + dec(c) + ")" : dec(c);
    } else if (isSigned(t))
      v = cat({"((", genInt(t, d - 1, false), " & ", dec((1ull << (1 + R.below(w - 2))) - 1), ") + 1)"});
    else
      v = "(" + genInt(t, d - 1, false) + " | 1)";
    return "(" + l + op + v + ")";
  }
  case 12:
    if (isSigned(t) && R.chance(50))
      return "(-" + genInt(t, d - 1, false) + ")";
    return R.chance(70) ? "(~" + genInt(t, d - 1, false) + ")" : "(0 - " + genInt(t, d - 1, false) + ")";
  case 13:
  case 14: {
    Ty u;
    do
      u = randInt();
    while (u == t);
    return "(" + genInt(u, d - 1, false) + " as " + T + ")";
  }
  case 15:
    return "(" + genBool(d - 1) + " as " + T + ")";
  case 16: {
    if (!O.floats)
      break;
    // floats convert in range: to i64 and i32, their magnitudes to u64 and u32
    Str s;
    Ty u;
    switch (R.below(4)) {
    case 0:
      s = "(" + genFloat(F64, FEXPR64, d - 1) + " as i64)", u = I64;
      break;
    case 1:
      s = "(" + genFloat(F32, FEXPR32, d - 1) + " as i32)", u = I32;
      break;
    case 2:
      s = "(abs(" + genFloat(F64, 31, d - 1) + ") as u32)", u = U32;
      break;
    default:
      s = "(abs(" + genFloat(R.chance(50) ? F64 : F32, FEXPR32, d - 1) + ") as u64)", u = U64;
    }
    return u == t ? s : "(" + s + " as " + T + ")";
  }
  case 17:
    return cat({"(if (", genBool(d - 1), ") ", genInt(t, d - 1, false), " else ", genInt(t, d - 1, false), ")"});
  case 18:
  case 19: {
    Str a = genInt(t, d - 1, false);
    switch (R.below(isSigned(t) ? 8 : 7)) {
    case 0:
      return "(clz(" + a + ") as " + T + ")";
    case 1:
      return "(ctz((" + a + " | 1)) as " + T + ")";
    case 2:
      return "(popcount(" + a + ") as " + T + ")";
    case 3:
      return w > 8 ? "bswap(" + a + ")" : "bitrev(" + a + ")";
    case 4:
      if (w >= 32 && !isSigned(t) && R.chance(50))
        return "clmul(" + a + ", " + genInt(t, d - 1, true) + ")";
      return "bitrev(" + a + ")";
    case 5:
      return "min(" + a + ", " + genInt(t, d - 1, true) + ")";
    case 6:
      return "max(" + a + ", " + genInt(t, d - 1, true) + ")";
    default:
      return "abs(" + a + ")";
    }
  }
  case 20:
  case 21: {
    const Fn* f = pickPure(t);
    if (f)
      return callExpr(*f, d);
    break;
  }
  case 22:
    if (!O.generics)
      break;
    if (R.chance(50))
      return cat({"gmix<", T, ">(", genInt(t, d - 1, true), ", ", genInt(t, d - 1, true), ")"});
    return cat({"gsel<", T, ">(", genInt(t, d - 1, true), ", ", genInt(t, d - 1, true), ", ", genBool(d - 1), ")"});
  case 23: {
    Str s = genSpecial(d);
    return t == U64 ? s : "(" + s + " as " + T + ")";
  }
  case 24: {
    Str n = newName("t");
    return cat({"({ ", T, " ", n, " = ", genInt(t, d - 1, true), "; (", n, arith[R.below(6)], genInt(t, d - 1, true), ") })"});
  }
  }
  return leafInt(t, d, bare);
}

// a float of type t, an integer of magnitude below 2^b
static Str genFloat(Ty t, int b, int d) {
  const char* T = tyName[t];
  if (b < 3)
    return typed(R.chance(50) ? "1.0" : "0.0", t);
  unsigned r = d <= 0 ? 11 : R.below(14);
  switch (r) {
  case 0:
  case 1:
  case 2:
    return cat({"(", genFloat(t, b - 1, d - 1), r ? " + " : " - ", genFloat(t, b - 1, d - 1), ")"});
  case 3:
  case 4:
    return cat({"(", genFloat(t, b / 2, d - 1), " * ", genFloat(t, b / 2, d - 1), ")"});
  case 5:
    return "(-" + genFloat(t, b, d - 1) + ")";
  case 6:
    return cat({"(if (", genBool(d - 1), ") ", genFloat(t, b, d - 1), " else ", genFloat(t, b, d - 1), ")"});
  case 7:
    if (R.chance(30))
      return "abs(" + genFloat(t, b, d - 1) + ")";
    return cat({R.chance(50) ? "min(" : "max(", genFloat(t, b, d - 1), ", ", genFloat(t, b, d - 1), ")"});
  case 8: {
    int c = b < FEXPR32 ? b : FEXPR32;
    return "(" + genFloat(t == F32 ? F64 : F32, c, d - 1) + " as " + T + ")";
  }
  case 9:
    return cat({"fma(", genFloat(t, (b - 1) / 2, d - 1), ", ", genFloat(t, (b - 1) / 2, d - 1), ", ", genFloat(t, b - 1, d - 1), ")"});
  case 10: {
    const Fn* f = b >= FSTORE ? pickPure(t) : nullptr;
    if (f)
      return callExpr(*f, d);
    break;
  }
  }
  Str s;
  r = R.below(10);
  if (r < 4 && b >= FSTORE && pickPlace(t, false, d - 1, &s))
    return s;
  if (r < 8) {
    // from an integer of up to b bits, of any width and sign
    Ty u = randInt();
    int k = bitsOf(u) - isSigned(u);
    k = 1 + (int)R.below(k < b ? k : b);
    return cat({"((", genInt(u, d - 1, false), " & ", dec((1ull << k) - 1), ") as ", T, ")"});
  }
  s = litFloat(b);
  return t == F64 ? s : typed(s, t);
}

static Str genBool(int d) {
  static const char* const cmp[] = {" == ", " != ", " < ", " <= ", " > ", " >= "};
  Str s;
  unsigned r = d <= 0 ? 9 : R.below(10);
  if (r < 5) {
    Ty t = randInt();
    return cat({"(", genInt(t, d - 1, false), cmp[R.below(6)], genInt(t, d - 1, true), ")"});
  }
  switch (r) {
  case 5:
    if (O.floats) {
      Ty t = randFloat();
      int b = t == F32 ? FEXPR32 : FEXPR64;
      return cat({"(", genFloat(t, b, d - 1), cmp[R.below(6)], genFloat(t, b, d - 1), ")"});
    }
    break;
  case 6:
    return cat({"(", genBool(d - 1), R.chance(50) ? " && " : " || ", genBool(d - 1), ")"});
  case 7:
    return "(!" + genBool(d - 1) + ")";
  case 8:
    return cat({"(", genBool(d - 1), R.chance(50) ? " == " : " != ", genBool(d - 1), ")"});
  }
  if (R.chance(70) && pickPlace(BOOL, false, d - 1, &s))
    return s;
  if (R.chance(15))
    return R.chance(50) ? "true" : "false";
  Ty t = randInt();
  return cat({"(", leafInt(t, d, false), cmp[R.below(6)], leafInt(t, d, true), ")"});
}

// x as a u64 for the checksums
static Str asU64(const Str& x, Ty t) {
  if (t == U64)
    return x;
  if (isFloat(t))
    return "((" + x + " as i64) as u64)";
  return "(" + x + " as u64)";
}
static Str hashOf(int d) {
  Ty t = randTy();
  if (isFloat(t) && R.chance(50))
    return asU64(genFloat(t, t == F32 ? FEXPR32 : FEXPR64, d), t);
  return asU64(genExpr(t, d, false), t);
}
static void hmix(int ind, const Str& x) {
  switch (R.below(3)) {
  case 0:
    emit(ind, "h = ((h ^ " + x + ") * 1099511628211);");
    break;
  case 1:
    emit(ind, "h = ((h <<< " + dec(1 + R.below(63)) + ") + " + x + ");");
    break;
  default:
    emit(ind, "h ^= " + x + ";");
  }
}

// h as the function's results
static Str retOf(Ty t) {
  Str h = R.chance(50) ? "h" : "(h ^ (h >> " + dec(1 + R.below(40)) + "))";
  if (t == U64)
    return h;
  if (t == BOOL)
    return "((" + h + " & 1) == 1)";
  if (isFloat(t))
    return "((" + h + " & " + dec((1 << (FSTORE - 1)) - 1) + ") as " + tyName[t] + ")";
  return "(" + h + " as " + tyName[t] + ")";
}
static Str retStmt() {
  if (cur->isVoid)
    return "return;";
  if (cur->ret2 >= 0)
    return cat({"return ", retOf(cur->ret), ", ", retOf((Ty)cur->ret2), ";"});
  return "return " + retOf(cur->ret) + ";";
}

static void genStmt(int ind, int d);
static void genBlock(int ind, int n, int d);
// A block that no run reaches (vdead is false) but the compiler cannot know:
// the program with such blocks prints what the one without them prints
// (Le, Afshari, Su, "Compiler Validation via Equivalence Modulo Inputs",
// PLDI 2014). Its statements come from a generator of their own.
static void deadBlock(int ind, int d) {
  if (!O.dead || inDead || !E.chance((unsigned)O.dead))
    return;
  Rng keep = R;
  long keepCost = cost;
  int keepNames = names, keepSwitches = switches;
  R = E;
  names += 1 << 20;
  inDead = true;
  emit(ind, "if (vdead) {");
  genBlock(ind + 1, 1 + (int)R.below(3), d > 0 ? d - 1 : 0);
  emit(ind, "}");
  inDead = false;
  E = R;
  R = keep;
  cost = keepCost;
  names = keepNames;
  switches = keepSwitches;
}

// --wrap: a statement that declares nothing inside if (vlive) { ... }, a branch
// always taken that the compiler cannot know; choices from E as --opaque's
static void wrapStmt(size_t at, int ind) {
  Str body = out.substr(at), in;
  for (size_t p = 0; p < body.size();) {
    size_t e = body.find('\n', p);
    in += "    " + body.substr(p, e - p + 1);
    p = e + 1;
  }
  out.resize(at);
  emit(ind, "if (vlive) {");
  out += in;
  emit(ind, "}");
}

// --asm: the target's no-op with a variable through a register (output and
// input the same), further inputs and clobbers: the program prints the same
static void asmStmt(int ind) {
  const AsmArch& a = *O.asmArch;
  std::vector<Str> regs;
  for (const char* p = a.regs; *p;) {
    const char* e = p;
    while (*e && *e != ' ')
      e++;
    regs.push_back(Str(p, e));
    p = *e ? e + 1 : e;
  }
  std::vector<const Var*> vs;
  for (const Var& v : L)
    if (v.kind == Scalar && isInt(v.ty) && bitsOf(v.ty) <= a.bits)
      vs.push_back(&v);
  std::vector<bool> used(regs.size());
  size_t free = regs.size();
  auto reg = [&]() {
    unsigned r;
    do
      r = E.below((unsigned)regs.size());
    while (used[r]);
    used[r] = true, free--;
    return "\"" + regs[r] + "\"";
  };
  Str outs, ins, clobs;
  const Var* v = vs.empty() ? nullptr : vs[E.below((unsigned)vs.size())];
  if (v && v->mut && E.chance(60))
    ins = outs = reg() + "(" + v->name + ")";
  for (unsigned k = vs.empty() ? 0 : E.below(3); k && free > 1; k--)
    ins += cat({ins.empty() ? "" : ", ", reg(), "(", vs[E.below((unsigned)vs.size())]->name, ")"});
  for (unsigned k = E.below(4); k && free; k--)
    clobs += (clobs.empty() ? "" : ", ") + reg();
  if (E.chance(30))
    clobs += Str(clobs.empty() ? "" : ", ") + "\"memory\"";
  if (E.chance(30))
    clobs += Str(clobs.empty() ? "" : ", ") + "\"cc\"";
  bool vol = outs.empty() || E.chance(70);
  Str s = cat({"asm", vol ? " volatile" : "", "(", a.nop}), part[] = {outs, ins, clobs};
  int last = -1;
  for (int k = 0; k < 3; k++)
    if (part[k].size())
      last = k;
  for (int k = 0; k <= last; k++)
    s += part[k].empty() ? " :" : " : " + part[k];
  emit(ind, s + ");");
}

// --atomic: an atomic operation on an integer place (locals, globals, elements
// and fields), its result stored to another or dropped
static void atomicStmt(int ind, int d) {
  Ty t = randInt();
  Str p, dst;
  if (!pickPlace(t, true, d, &p))
    return;
  Str a = "&" + p;
  static const char* const rmw[] = {"atomic_add", "atomic_and", "atomic_or", "atomic_xor", "atomic_xchg"};
  const unsigned N = sizeof rmw / sizeof rmw[0];
  unsigned k = R.below(N + 4);
  Str call;
  if (k < N)
    call = cat({rmw[k], "(", a, ", ", genInt(t, d, true), ")"});
  else if (k == N)
    call = cat({"atomic_cmpxchg(", a, ", ", R.chance(50) ? p : genInt(t, d, true), ", ", genInt(t, d, true), ")"});
  else if (k == N + 1)
    call = "atomic_load(" + a + ")";
  else {
    emit(ind, k == N + 2 ? cat({"atomic_store(", a, ", ", genInt(t, d, true), ");"}) : Str("atomic_fence();"));
    return;
  }
  emit(ind, (R.chance(70) && pickPlace(t, true, d, &dst) ? dst + " = " : Str()) + call + ";");
}

// --casts: stores to a small array of its own by an index just written to a narrow global,
// the address computed as an integer, then each element read
static void castStmt(int ind) {
  const int n = 2 << R.below(4);
  if (mult * n * 2 > room())
    return;
  cost += mult * n * 2;
  Ty t = randInt();
  const Str T = tyName[t], a = newName("a");
  emit(ind, "{");
  emit(ind + 1, "[" + dec(n) + "]" + T + " " + a + ";");
  if (R.chance(40))
    emit(ind + 1, a + "[" + dec(R.below(n)) + "] = " + genInt(t, 1, true) + ";");
  for (int k = 1 + R.below(2); k-- > 0;) {
    static const Ty narrow[] = {I8, U8, I16, U16};
    Ty g = narrow[R.below(4)];
    Str i = "(" + genInt(g, 2, false) + ")";
    if (!curPure && !gScalar[g].empty()) {
      Str s = gScalar[g][R.below((unsigned)gScalar[g].size())];
      emit(ind + 1, s + " = " + i + ";");
      i = s;
    }
    bool back = R.chance(30), cond = R.chance(30);
    if (cond)
      emit(ind + 1, "if (" + genBool(2) + ")");
    emit(ind + 1 + cond, cat({"*(((&", a, "[", back ? dec(n - 1) : Str("0"), "]) as usize ", back ? "- (" : "+ (", i, " & ", dec(n - 1),
                              ") as usize * sizeof(", T, ")) as *", T, ") = ", genInt(t, 2, false), ";"}));
  }
  for (int k = 0; k < n; k++)
    emit(ind + 1, "h = h * 31 + (" + a + "[" + dec(k) + "] as u64);");
  emit(ind, "}");
}

// --links: a walk of a few nodes from one of them, a search of the hash table, or a node moved
// behind another; a node's next and skip are never null, so each walk stays among them, half
// of its functions f and nodes opt are
static void linkStmt(int ind) {
  const long steps = 8;
  if (mult * steps * 2 > room())
    return;
  cost += mult * steps * 2;
  Str p = newName("p"), q = newName("p"), k = newName("k");
  auto at = [] { return "&lnode[" + genInt(U32, 2, false) + " & " + dec(NLINK - 1) + "]"; };
  auto next = [] { return Str(R.chance(75) ? ".next" : ".skip"); };
  auto field = [](const Str& n) {
    static const char* const f[] = {".key", ".a", ".b"};
    return "(" + n + f[R.below(3)] + " as u64)";
  };
  // a node up to two links from n
  auto near = [&](const Str& n) {
    Str r = n;
    for (unsigned i = R.below(3); i-- > 0;)
      r += next();
    return r;
  };
  auto write = [&](int in, const Str& n) {
    if (!curPure && R.chance(40))
      emit(in, near(n) + (R.chance(50) ? ".a += " : ".b ^= ") + (R.chance(50) ? "1" : "3") + ";");
  };
  auto maybe = [&](int in, const Str& n) {
    if (!R.chance(30))
      return;
    Str z = newName("p");
    bool call = R.chance(60);
    emit(in, "*LNode " + z + " = " + near(n) + ";");
    emit(in, "if (" + z + (call ? ".f" : ".opt") + " != null) {");
    hmix(in + 1, call ? z + ".f(" + field(z) + ")" : field(near(z + ".opt")));
    emit(in, "}");
  };
  emit(ind, "{");
  unsigned kind = R.below(curPure ? 5 : 6);
  if (kind < 3) {
    emit(ind + 1, "*LNode " + p + " = " + at() + ";");
    if (R.chance(50))
      hmix(ind + 1, field(near(p) + next()));
    Str n = next(), more = " && (" + field(near(p) + n) + " & " + dec(1 + R.below(7)) + ") != " + dec(R.below(3));
    emit(ind + 1, "for (i32 " + k + " = 0; " + k + " < " + dec(1 + R.below(steps)) + (R.chance(60) ? more : Str()) + "; " + k + " += 1) {");
    bool first = R.chance(50);
    if (first)
      emit(ind + 2, p + " = " + p + n + ";");
    for (unsigned i = 1 + R.below(3); i-- > 0;) {
      hmix(ind + 2, field(near(p)));
      write(ind + 2, p);
    }
    maybe(ind + 2, p);
    if (R.chance(30))
      emit(ind + 2, "if ((" + field(near(p)) + " & 7) == " + dec(R.below(8)) + ")\n" + Str(4 * (size_t)(ind + 3), ' ') + (first && R.chance(50) ? "continue;" : "break;"));
    if (!first)
      emit(ind + 2, p + " = " + p + n + ";");
    emit(ind + 1, "}");
    hmix(ind + 1, field(near(p)));
    maybe(ind + 1, p);
  } else if (kind < 5) {
    // linear probing, half the places are null
    Str mask = dec(2 * NLINK - 1);
    emit(ind + 1, "u64 " + q + " = lnode[" + genInt(U32, 2, false) + " & " + dec(NLINK - 1) + "].key" + (R.chance(25) ? " + 1;" : ";"));
    emit(ind + 1, "for (u32 " + k + " = " + q + " as u32 & " + mask + "; ltab[" + k + "] != null; " + k + " = (" + k + " + 1) & " + mask + ") {");
    emit(ind + 2, "*LNode " + p + " = ltab[" + k + "];");
    emit(ind + 2, "if (" + p + ".key == " + q + (R.chance(50) ? " && " + p + ".b != " + dec(R.below(4)) : Str()) + ") {");
    hmix(ind + 3, field(near(p)));
    write(ind + 3, p);
    emit(ind + 3, "break;");
    emit(ind + 2, "}");
    hmix(ind + 2, R.chance(50) ? field(p) : "(" + k + " as u64)");
    emit(ind + 1, "}");
  } else {
    Str n = next(), t = newName("p");
    emit(ind + 1, "*LNode " + p + " = " + at() + ", " + q + " = " + at() + ", " + t + " = " + p + n + ";");
    emit(ind + 1, p + n + " = " + t + n + ";");
    emit(ind + 1, t + n + " = " + q + n + ";");
    emit(ind + 1, q + n + " = " + t + ";");
    hmix(ind + 1, field(near(p)));
  }
  emit(ind, "}");
}

static void genBlock(int ind, int n, int d) {
  size_t mark = L.size();
  while (n-- > 0) {
    deadBlock(ind, d);
    size_t at = out.size(), vars = L.size();
    genStmt(ind, d);
    if (O.wrap && !inDead && L.size() == vars && out.size() > at && E.chance((unsigned)O.wrap))
      wrapStmt(at, ind);
    if (O.asmArch && !inDead && E.chance((unsigned)O.asmPct))
      asmStmt(ind);
    if (O.atomicPct && R.chance((unsigned)O.atomicPct))
      atomicStmt(ind, d);
    if (O.casts && R.chance((unsigned)O.casts))
      castStmt(ind);
    if (O.linkPct && R.chance((unsigned)O.linkPct))
      linkStmt(ind);
  }
  L.resize(mark);
}

static void declVar(const Str& n, VKind k, Ty t, int len, int sidx, bool mut) {
  L.push_back({n, k, t, len, sidx, mut});
}

struct ArrRef {
  Str name;
  int len;
};
static bool pickArr(Ty t, int minLen, bool wr, ArrRef* a) {
  std::vector<ArrRef> c;
  for (const Var& v : L)
    if ((v.kind == Array || v.kind == ArrP) && v.ty == t && v.len >= minLen && (!wr || v.mut))
      c.push_back({v.name, v.len});
  if (!wr || !curPure)
    for (int k = 0; k < 2; k++) {
      const GArr& g = gArray[t][R.below((unsigned)gArray[t].size())];
      if (g.len >= minLen && !(wr && g.konst))
        c.push_back({g.name, g.len});
    }
  if (c.empty())
    return false;
  *a = c[R.below((unsigned)c.size())];
  return true;
}

// loops over whole arrays, as the vectorizer, the unroller and the idiom
// passes look for them
static bool genVecLoop(int ind) {
  static const char* const iop[] = {" + ", " - ", " * ", " & ", " | ", " ^ "};
  Ty t = O.floats && R.chance(20) ? randFloat() : randInt();
  const char* T = tyName[t];
  bool fl = isFloat(t);
  // trip counts at the lane and unroll boundaries: a power of two, one off
  // it, or a few; a start past 0 leaves partial vectors
  int n = 8 << R.below(4);
  unsigned tc = R.below(4);
  if (tc == 1)
    n += R.chance(50) ? 1 : -1;
  else if (tc == 2)
    n = 1 + (int)R.below(7);
  while (n > 1 && mult * n > room())
    n /= 2;
  if (mult * n > room())
    return false;
  int from = R.chance(20) ? (int)R.below((unsigned)std::min(n, 4)) : 0;
  ArrRef dst, a, b;
  Str i = newName("i"), N = dec(n), at = "[" + i + "]";
  Str head = "for (isize " + i + " = " + dec(from) + "; " + i + " < " + N + "; " + i + " += 1)";
  Str c = fl ? (t == F64 ? litFloat(FSTORE - 1) : typed(litFloat(FSTORE - 1), t)) : litInt(t);
  cost += mult * n;
  switch (R.below(10)) {
  case 0:
    if (!pickArr(t, n, true, &dst) || !pickArr(t, n, false, &a) || !pickArr(t, n, false, &b))
      return false;
    emit(ind, head);
    if (fl)
      emit(ind + 1, dst.name + at + " = " + (R.chance(50) ? "min(" : "max(") + a.name + at + ", " + b.name + at + ");");
    else
      emit(ind + 1, dst.name + at + " = (" + a.name + at + iop[R.below(6)] + b.name + at + ");");
    return true;
  case 1:
    if (!pickArr(t, n, true, &dst) || !pickArr(t, n, false, &a))
      return false;
    emit(ind, head);
    if (fl)
      emit(ind + 1, dst.name + at + " = " + (R.chance(50) ? "(-" : "abs(") + a.name + at + ");");
    else if (R.chance(25))
      emit(ind + 1, cat({dst.name, at, " = (", a.name, at, R.chance(50) ? " >> " : " << ", dec(R.below(bitsOf(t))), ");"}));
    else
      emit(ind + 1, dst.name + at + " = (" + a.name + at + iop[R.below(6)] + c + ");");
    return true;
  case 2: {
    if (!pickArr(t, n, false, &a) || (t == F64 && !pickArr(t, n, false, &b)))
      return false;
    Str s = newName("s");
    emit(ind, "{");
    emit(ind + 1, Str(fl ? "f64" : T) + " " + s + " = " + (fl ? "0.0" : c) + ";");
    emit(ind + 1, head);
    if (t == F64)
      emit(ind + 2, s + " += " + a.name + at + (R.chance(50) ? " * " + b.name + at : Str()) + ";");
    else if (fl)
      emit(ind + 2, s + " += (" + a.name + at + " as f64);");
    else if (R.chance(30))
      emit(ind + 2, s + " = " + (R.chance(50) ? "min(" : "max(") + s + ", " + a.name + at + ");");
    else
      emit(ind + 2, s + " = (" + s + iop[R.below(6)] + a.name + at + ");");
    hmix(ind + 1, asU64(s, fl ? F64 : t));
    emit(ind, "}");
    return true;
  }
  case 3: {
    if (fl || !pickArr(t, n, false, &a))
      return false;
    Ty u = R.chance(50) ? U64 : R.chance(50) ? I64
                                             : U32;
    Str s = newName("s");
    emit(ind, "{");
    emit(ind + 1, Str(tyName[u]) + " " + s + " = 0;");
    emit(ind + 1, head);
    int k = R.chance(30) ? 2 + (int)R.below(3) : 1;
    if (k > 1)
      emit(ind + 1, "{");
    for (int j = 0; j < k; j++) {
      if (j && !pickArr(t, n, false, &a))
        break;
      if (j && R.chance(25))
        emit(ind + 2, "if (" + a.name + at + " > " + c + ")");
      emit(ind + 2, s + (R.chance(80) ? " += (" : " -= (") + a.name + at + " as " + tyName[u] + ");");
    }
    if (k > 1)
      emit(ind + 1, "}");
    hmix(ind + 1, asU64(s, u));
    emit(ind, "}");
    return true;
  }
  case 4:
    if (!pickArr(t, n, true, &dst) || !pickArr(t, n, false, &a) || !pickArr(t, n, false, &b))
      return false;
    emit(ind, head + " {");
    emit(ind + 1, "if (" + a.name + at + (R.chance(50) ? " > " : " <= ") + c + ")");
    emit(ind + 2, dst.name + at + " = " + (fl ? "(-" + b.name + at + ")" : cat({"(", b.name, at, iop[R.below(6)], litInt(t), ")"})) + ";");
    emit(ind, "}");
    return true;
  case 5: {
    Ty u = randInt();
    if (fl || u == t || !pickArr(t, n, true, &dst) || !pickArr(u, n, false, &a))
      return false;
    emit(ind, head);
    emit(ind + 1, dst.name + at + " = (" + a.name + at + " as " + T + ");");
    return true;
  }
  case 6: {
    // one array at two offsets: a dependence the vectorizer must respect
    int k = 1 + (int)R.below((unsigned)std::max(n / 2, 1));
    if (!pickArr(t, n + k, true, &dst))
      return false;
    Str lo = dst.name + at, hi = dst.name + "[" + i + " + " + dec(k) + "]";
    if (R.chance(50))
      std::swap(lo, hi);
    emit(ind, head);
    emit(ind + 1, lo + " = " + (fl ? "(-" + hi + ")" : "(" + hi + iop[R.below(6)] + c + ")") + ";");
    return true;
  }
  case 7: {
    // several sums over several arrays in one loop: many live vectors, so
    // a unit's register groups shrink (RISC-V LMUL) or vectors spill
    if (fl)
      return false;
    int k = 2 + (int)R.below(4);
    std::vector<ArrRef> src((size_t)k);
    for (ArrRef& s : src)
      if (!pickArr(t, n, false, &s))
        return false;
    Str s0 = newName("s");
    emit(ind, "{");
    for (int j = 0; j < k; j++)
      emit(ind + 1, Str(T) + " " + s0 + "_" + dec(j) + " = " + c + ";");
    emit(ind + 1, head + " {");
    for (int j = 0; j < k; j++) {
      Str x = src[(size_t)j].name + at;
      if (R.chance(50))
        x = "(" + x + iop[R.below(6)] + src[(size_t)((j + 1) % k)].name + at + ")";
      emit(ind + 2, s0 + "_" + dec(j) + " = (" + s0 + "_" + dec(j) + iop[R.below(2)] + x + ");");
    }
    emit(ind + 1, "}");
    for (int j = 0; j < k; j++)
      hmix(ind + 1, asU64(s0 + "_" + dec(j), t));
    emit(ind, "}");
    return true;
  }
  case 8: {
    // one expression of many arrays (floats by min and max: they stay below 2^FSTORE)
    int k = 3 + (int)R.below(6);
    Str e;
    if (!pickArr(t, n, true, &dst))
      return false;
    for (int j = 0; j < k; j++) {
      if (!pickArr(t, n, false, &a))
        return false;
      if (!j)
        e = a.name + at;
      else if (fl)
        e = (R.chance(50) ? "min(" : "max(") + e + ", " + a.name + at + ")";
      else
        e = "(" + e + iop[R.below(6)] + a.name + at + ")";
    }
    emit(ind, head);
    emit(ind + 1, dst.name + at + " = " + e + ";");
    return true;
  }
  default: {
    if (!pickArr(t, n, false, &a))
      return false;
    Str s = newName("n");
    emit(ind, "{");
    emit(ind + 1, "u64 " + s + " = 0;");
    emit(ind + 1, head + " {");
    emit(ind + 2, "if (" + a.name + at + " == " + c + ")");
    emit(ind + 3, "break;");
    emit(ind + 2, s + " += 1;");
    emit(ind + 1, "}");
    hmix(ind + 1, s);
    emit(ind, "}");
    return true;
  }
  }
}

// a call as a statement: the only place of functions that write memory
static bool genCall(int ind) {
  const Fn* f = nullptr;
  for (int k = 0; k < 4 && !f; k++) {
    const Fn* c;
    if (curPure || impure.empty() || R.chance(25)) {
      const std::vector<int>& v = R.chance(15) ? pure2 : pureByRet[randTy()];
      if (v.empty())
        continue;
      c = &fns[v[R.below((unsigned)v.size())]];
    } else {
      size_t n = impure.size();
      c = &fns[impure[R.chance(70) && n > 16 ? n - 1 - R.below(16) : R.below((unsigned)n)]];
    }
    if (affordable(*c))
      f = c;
  }
  if (!f)
    return false;
  Str call = callExpr(*f, O.depth);
  if (f->isVoid) {
    emit(ind, call + ";");
    return true;
  }
  Str r = newName("r");
  if (f->ret2 >= 0) {
    Str r2 = newName("r");
    emit(ind, "auto " + r + ", " + r2 + " = " + call + ";");
    declVar(r2, Scalar, (Ty)f->ret2, 0, -1, true);
  } else
    emit(ind, Str(tyName[f->ret]) + " " + r + " = " + call + ";");
  declVar(r, Scalar, f->ret, 0, -1, true);
  return true;
}

static void genAssign(int ind) {
  Ty t = randTy();
  Str p;
  if (!pickPlace(t, true, O.depth, &p)) {
    hmix(ind, hashOf(O.depth));
    return;
  }
  if (!isInt(t)) {
    emit(ind, p + " = " + genExpr(t, O.depth, true) + ";");
    return;
  }
  static const char* const ops[] = {" = ", " = ", " = ", " += ", " -= ", " *= ", " ^= ", " |= ", " &= "};
  unsigned r = R.below(12);
  if (r < 9) {
    emit(ind, p + ops[r] + genInt(t, O.depth, true) + ";");
    return;
  }
  bool left = R.chance(50);
  Str v = genInt(randInt(), O.depth - 1, false);
  if (r == 9)
    emit(ind, p + (left ? " <<= " : " >>= ") + "(" + v + " & " + dec(bitsOf(t) - 1) + ");");
  else
    emit(ind, p + (left ? " <<<= " : " >>>= ") + v + ";");
}

static void genLoop(int ind, int d) {
  int k = 1 + (int)R.below(8);
  while (k > 1 && mult * k * 2 > room())
    k--;
  Str i = newName("i"), K = dec(k), label = R.chance(30) ? newName("L") : Str();
  Str pre = label.empty() ? Str() : label + ": ";
  size_t mark = L.size();
  bool isWhile = R.chance(25);
  if (isWhile) {
    emit(ind, "isize " + i + " = " + K + ";");
    emit(ind, pre + "while " + i + " > 0 {");
    emit(ind + 1, i + " -= 1;");
  } else
    switch (R.below(4)) {
    case 0:
      emit(ind, pre + "for (isize " + i + " = " + K + " - 1; " + i + " >= 0; " + i + " -= 1) {");
      break;
    case 1:
      emit(ind, pre + "for (isize " + i + " = 0; " + i + " < " + K + "; " + i + " += 2) {");
      break;
    case 2:
      // a trip count the compiler does not know, at most k
      emit(ind, pre + "for (isize " + i + " = 0; " + i + " < ((" + genInt(randInt(), 2, false) + " & 7) as isize) && " + i + " < " + K +
                    "; " + i + " += 1) {");
      break;
    default:
      emit(ind, pre + "for (isize " + i + " = 0; " + i + " < " + K + "; " + i + " += 1) {");
    }
  declVar(i, Counter, I64, k, -1, false);
  loops.push_back({label, switches});
  long m = mult;
  mult *= k;
  genBlock(ind + 1, 1 + (int)R.below(4), d - 1);
  mult = m;
  loops.pop_back();
  emit(ind, "}");
  // a while loop's counter stays declared, a for loop's ends with the loop
  if (!isWhile)
    L.resize(mark);
}

static void genSwitch(int ind, int d) {
  bool en = R.chance(25);
  int range = en ? (R.chance(50) ? ENUM0 : ENUM1) : 4 << R.below(4);
  Ty t = randInt();
  Str v = "(" + genInt(t, 2, false) + " & " + dec(range - 1) + ")";
  const char* E = range == ENUM0 ? "E0" : "E1";
  emit(ind, en ? Str("switch (") + v + " as " + E + ") {" : "switch " + v + " {");
  std::vector<bool> used(range);
  switches++;
  for (int n = 1 + (int)R.below(range < 6 ? range : 6); n > 0; n--) {
    Str s;
    for (int k = 1 + (int)R.below(3); k > 0; k--) {
      unsigned c = R.below(range);
      if (used[c])
        continue;
      used[c] = true;
      s += (s.empty() ? "" : ", ") + (en ? Str(E) + ".A" + dec(c) : dec(c));
    }
    if (s.empty())
      continue;
    emit(ind, "case " + s + ": {");
    genBlock(ind + 1, 1 + (int)R.below(2), d - 1);
    emit(ind, "}");
  }
  if (R.chance(70)) {
    emit(ind, "default: {");
    genBlock(ind + 1, 1 + (int)R.below(2), d - 1);
    emit(ind, "}");
  }
  switches--;
  emit(ind, "}");
}

// loops of the shapes the optimizer recognizes: copies and fills (MemCopy,
// MemSet), a state machine (jump threading of a DFA), bitwise CRC steps, runs
// of statements over consecutive elements (rerolling); each a block of its own
static void genIdiom(int ind) {
  Ty t = randInt();
  Str T = tyName[t], i = newName("i");
  int n = 8 << R.below(4);
  emit(ind, "{");
  switch (R.below(9)) {
  case 0: {
    Str s = newName("a"), dst = newName("a");
    int off = (int)R.below(4), k = (int)R.below((unsigned)n);
    emit(ind + 1, "[" + dec(n) + "]" + T + " " + s + ", " + dst + ";");
    emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 1)");
    emit(ind + 2, cat({s, "[", i, "] = ((", i, " as ", T, ") * ", litInt(t), ") ^ ", genInt(t, 2, false), ";"}));
    emit(ind + 1, "for (isize " + i + " = " + dec(off) + "; " + i + " < " + dec(n) + "; " + i + " += 1)");
    emit(ind + 2, dst + "[" + i + " - " + dec(off) + "] = " + s + "[" + i + "];");
    emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(k) + "; " + i + " += 1)");
    emit(ind + 2, dst + "[" + i + "] = " + litInt(t, false) + ";");
    emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 1)");
    emit(ind + 2, "h = ((h <<< 5) + (" + dst + "[" + i + "] as u64));");
    break;
  }
  case 1: {
    // the next state constant on each path through the loop's body
    Str st = newName("st"), k = newName("k");
    int ns = 3 + (int)R.below(4);
    emit(ind + 1, "u32 " + st + " = (" + genInt(U32, 2, false) + ") % " + dec(ns) + ";");
    emit(ind + 1, "for (isize " + k + " = 0; " + k + " < " + dec(4 + R.below(20)) + "; " + k + " += 1) {");
    emit(ind + 2, "switch " + st + " {");
    for (int c = 0; c < ns; c++) {
      emit(ind + 2, "case " + dec(c) + ": {");
      emit(ind + 3, cat({"h = ((h * ", dec(3 + 2 * R.below(8)), ") + ", dec(R.below(100)), ");"}));
      if (R.chance(50))
        emit(ind + 3, st + " = " + dec(R.below((unsigned)ns)) + ";");
      else
        emit(ind + 3, cat({st, " = if ((h & ", dec(1 << R.below(4)), ") != 0) ", dec(R.below((unsigned)ns)), " else ", dec(R.below((unsigned)ns)), ";"}));
      emit(ind + 2, "}");
    }
    emit(ind + 2, "default:");
    emit(ind + 3, st + " = 0;");
    emit(ind + 2, "}");
    emit(ind + 1, "}");
    emit(ind + 1, "h ^= " + st + " as u64;");
    break;
  }
  case 2: {
    // a reflected CRC-32 (IEEE or Castagnoli) of bytes, bit by bit: a select, a mask or branches
    Str c = newName("c"), p = newName("a"), b = newName("b"), poly = R.chance(50) ? "0xedb88320" : "0x82f63b78";
    emit(ind + 1, "[" + dec(n) + "]u8 " + p + ";");
    emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 1)");
    emit(ind + 2, cat({p, "[", i, "] = ((", i, " as u8) * ", litInt(U8), ") ^ ", genInt(U8, 2, false), ";"}));
    emit(ind + 1, "u32 " + c + " = " + genInt(U32, 2, false) + ";");
    emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 1) {");
    emit(ind + 2, c + " ^= " + p + "[" + i + "] as u32;");
    emit(ind + 2, "for (i32 " + b + " = 0; " + b + " < 8; " + b + " += 1)");
    switch (R.below(3)) {
    case 0:
      emit(ind + 3, c + " = (" + c + " >> 1) ^ (if ((" + c + " & 1) != 0) " + poly + " else 0);");
      break;
    case 1:
      emit(ind + 3, c + " = (" + c + " >> 1) ^ ((0 - (" + c + " & 1)) & " + poly + ");");
      break;
    default:
      emit(ind + 3, "if ((" + c + " & 1) != 0)");
      emit(ind + 4, c + " = (" + c + " >> 1) ^ " + poly + ";");
      emit(ind + 3, "else");
      emit(ind + 4, c + " >>= 1;");
    }
    emit(ind + 1, "}");
    emit(ind + 1, "h ^= " + c + " as u64;");
    break;
  }
  case 3: {
    // a loop unrolled by hand: K copies of a body per step, a runtime bound
    Str a = newName("a"), r = newName("r"), m = newName("m");
    int K = 2 << R.below(3);
    emit(ind + 1, "[" + dec(n) + "]" + T + " " + a + ";");
    emit(ind + 1, T + " " + r + " = " + genInt(t, 1, false) + ";");
    emit(ind + 1, "isize " + m + " = ((" + genInt(I32, 2, false) + ") as isize & " + dec(n / K > 1 ? n / K - 1 : 1) + ") * " + dec(K) + ";");
    emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + m + "; " + i + " += " + dec(K) + ") {");
    Str x = litInt(t, false), y = litInt(t, false);
    for (int j = 0; j < K; j++) {
      Str at = i + " + " + dec(j);
      emit(ind + 2, a + "[" + at + "] = ((" + at + ") as " + T + ") * " + x + " + " + y + ";");
      emit(ind + 2, r + " = " + r + " ^ " + a + "[" + at + "];");
    }
    emit(ind + 1, "}");
    emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 1)");
    emit(ind + 2, "h = ((h * 31) + (" + a + "[" + i + "] as u64));");
    emit(ind + 1, "h ^= " + r + " as u64;");
    break;
  }
  case 4:
  case 5: {
    // permutations: reversed, pairs swapped, two arrays interleaved and taken apart
    Str s = newName("a"), u = newName("a"), z = newName("a");
    emit(ind + 1, "[" + dec(n) + "]" + T + " " + s + ", " + u + ";");
    emit(ind + 1, "[" + dec(2 * n) + "]" + T + " " + z + ";");
    emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 1)");
    emit(ind + 2, cat({s, "[", i, "] = ((", i, " as ", T, ") * ", litInt(t), ") ^ ", genInt(t, 2, false), ";"}));
    if (R.chance(50)) {
      emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 1)");
      emit(ind + 2, u + "[" + i + "] = " + s + "[" + dec(n - 1) + " - " + i + "];");
    } else {
      emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 2) {");
      emit(ind + 2, u + "[" + i + "] = " + s + "[" + i + " + 1];");
      emit(ind + 2, u + "[" + i + " + 1] = " + s + "[" + i + "];");
      emit(ind + 1, "}");
    }
    emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 1) {");
    emit(ind + 2, z + "[2 * " + i + "] = " + s + "[" + i + "];");
    emit(ind + 2, z + "[2 * " + i + " + 1] = " + u + "[" + i + "] + " + litInt(t, false) + ";");
    emit(ind + 1, "}");
    emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 1)");
    emit(ind + 2, s + "[" + i + "] = " + z + "[2 * " + i + " + 1] - " + z + "[2 * " + i + "];");
    emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 1)");
    emit(ind + 2, "h = ((h <<< 7) ^ (" + s + "[" + i + "] as u64) ^ (" + z + "[" + i + "] as u64));");
    break;
  }
  case 6:
    if (O.floats) {
      // half floats: small integers, exact in every precision
      Str a = newName("a"), b = newName("a");
      emit(ind + 1, "[" + dec(n) + "]f16 " + a + ";");
      emit(ind + 1, "[" + dec(n) + "]f32 " + b + ";");
      emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 1)");
      emit(ind + 2, a + "[" + i + "] = (((" + i + " ^ " + dec(R.below(256)) + ") & 255) as f16);");
      emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 1)");
      emit(ind + 2, b + "[" + i + "] = (" + a + "[" + i + "] as f32) * 2.0 + (" + a + "[" + dec(n - 1) + " - " + i + "] as f32);");
      emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 1)");
      emit(ind + 2, "h = ((h * 31) + (" + b + "[" + i + "] as u64));");
      break;
    }
    [[fallthrough]];
  case 7: {
    // straight lines over four elements, their sources permuted (SLP shuffles)
    // through global arrays: locals become scalars before the SLP vectorizer
    bool fl = O.floats && R.chance(30);
    Ty et = fl ? F64 : R.chance(50) ? U32
                                    : I32;
    Str ET = tyName[et], s, dst;
    for (const GArr& g : gArray[et])
      if (!g.konst && g.len >= 4)
        (s.empty() ? s : dst.empty() ? dst
                                     : s) = g.name;
    // (the globals' values: four stored here would reach the loads as unlike scalars)
    if (dst.empty()) {
      s = newName("a"), dst = newName("a");
      emit(ind + 1, "[4]" + ET + " " + s + ", " + dst + ";");
      for (int j = 0; j < 4; j++)
        emit(ind + 1, s + "[" + dec(j) + "] = " + (fl ? "((" + genInt(U8, 1, false) + ") as f64)" : "((" + genInt(U32, 1, false) + ") as " + ET + ")") + ";");
    }
    int p[4] = {0, 1, 2, 3};
    for (int j = 3; j > 0; j--) {
      int k = (int)R.below((unsigned)j + 1), x = p[j];
      p[j] = p[k];
      p[k] = x;
    }
    Str op = fl ? " + " : (R.chance(50) ? " + " : " ^ "), c = fl ? dec(1 + R.below(8)) + ".0" : dec(R.below(1000));
    // four values stored in order, then again permuted: the vector of the first
    // bundle shuffled
    Str tv = newName("t");
    for (int j = 0; j < 4; j++)
      emit(ind + 1, ET + " " + tv + dec(j) + " = " + s + "[" + dec(j) + "]" + op + c + ";");
    for (int j = 0; j < 4; j++)
      emit(ind + 1, dst + "[" + dec(j) + "] = " + tv + dec(j) + ";");
    for (int j = 0; j < 4; j++)
      emit(ind + 1, s + "[" + dec(j) + "] = " + tv + dec(p[j]) + (fl ? " + 1.0" : " ^ 5") + ";");
    for (int j = 0; j < 4; j++)
      emit(ind + 1, "h = ((h * 31) + " + asU64(dst + "[" + dec(j) + "]", et) + ");");
    break;
  }
  default: {
    // a strided stream through an array (prefetching at -O3)
    Str a = newName("a"), s = newName("r");
    int m = 64 << R.below(3), st = 2 << R.below(3);
    emit(ind + 1, "[" + dec(m) + "]u64 " + a + ";");
    emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(m) + "; " + i + " += 1)");
    emit(ind + 2, cat({a, "[", i, "] = ((", i, " as u64) * ", litInt(U64), ") ^ ", genInt(U64, 2, false), ";"}));
    emit(ind + 1, "u64 " + s + " = 0;");
    emit(ind + 1, "for (isize " + i + " = 0; " + i + " < " + dec(m) + "; " + i + " += " + dec(st) + ")");
    emit(ind + 2, s + " += " + a + "[" + i + "] * " + dec(3 + 2 * R.below(8)) + ";");
    emit(ind + 1, "h ^= " + s + ";");
    n = m;
  }
  }
  emit(ind, "}");
  cost += mult * 4 * n;
}

static void genStmt(int ind, int d) {
  cost += mult;
  if (d > 0 && O.loops && !curPure && room() > 8 * mult * 64 && R.chance(6)) {
    genIdiom(ind);
    return;
  }
  unsigned r = R.below(100);
  bool nest = d > 0 && room() > 4 * mult;
  // vec: more of the loops over arrays that the vectorizer takes
  if (O.profile == P_VEC && O.vectors && O.loops && R.chance(30))
    r = 89;
  if (r < 14) {
    Ty t = randTy();
    Str n = newName("v");
    emit(ind, Str(tyName[t]) + " " + n + " = " + genExpr(t, O.depth, true) + ";");
    declVar(n, Scalar, t, 0, -1, true);
  } else if (r < 36)
    genAssign(ind);
  else if (r < 46)
    hmix(ind, hashOf(O.depth));
  else if (r < 55 && nest) {
    emit(ind, "if " + genBool(O.depth) + " {");
    genBlock(ind + 1, 1 + (int)R.below(3), d - 1);
    if (R.chance(30)) {
      emit(ind, "} else if " + genBool(O.depth) + " {");
      genBlock(ind + 1, 1 + (int)R.below(3), d - 1);
    }
    if (R.chance(50)) {
      emit(ind, "} else {");
      genBlock(ind + 1, 1 + (int)R.below(3), d - 1);
    }
    emit(ind, "}");
  } else if (r < 64 && nest && O.loops)
    genLoop(ind, d);
  else if (r < 68 && nest && O.switches)
    genSwitch(ind, d);
  else if (r < 72) {
    // an array: zeroed, from a list, or filled by a loop
    Ty t = O.floats && R.chance(15) ? randFloat() : randInt();
    int n = 4 << R.below(5);
    Str a = newName("a"), decl = "[" + dec(n) + "]" + tyName[t] + " " + a;
    unsigned k = R.below(3);
    if (k == 1 && n <= 16) {
      decl += " = [";
      for (int i = 0, m = 1 + (int)R.below(n); i < m; i++)
        decl += (i ? ", " : "") + genExpr(t, 1, true);
      decl += "]";
    }
    emit(ind, decl + ";");
    if (k == 2 && mult * n <= room()) {
      Str i = newName("i");
      emit(ind, "for (isize " + i + " = 0; " + i + " < " + dec(n) + "; " + i + " += 1)");
      if (isFloat(t))
        emit(ind + 1, a + "[" + i + "] = ((" + i + " & " + dec((1 << (FSTORE - 1)) - 1) + ") as " + tyName[t] + ");");
      else
        emit(ind + 1, a + "[" + i + "] = ((" + i + " as " + tyName[t] + ") * " + litInt(t) + ");");
      cost += mult * n;
    }
    declVar(a, Array, t, n, -1, true);
  } else if (r < 76) {
    int si = (int)R.below((unsigned)structs.size());
    Str s = newName("s"), init;
    const Var* v = pickVar(StructV, si);
    switch (R.below(4)) {
    case 0:
      break;
    case 1:
      init = " = gs_" + dec(si);
      break;
    case 2:
      if (v) {
        init = " = " + v->name;
        break;
      }
      [[fallthrough]];
    default:
      init = " = mk_" + structs[si].name + "(" + genInt(U64, O.depth, true) + ")";
    }
    emit(ind, structs[si].name + " " + s + init + ";");
    declVar(s, StructV, I64, 0, si, true);
  } else if (r < 84) {
    if (!genCall(ind))
      genAssign(ind);
  } else if (r < 90 && O.vectors && O.loops) {
    if (!genVecLoop(ind))
      genAssign(ind);
  } else if (r < 92 && nest && O.classes && !curPure) {
    // an object with a destructor, which writes a global
    Str o = newName("o");
    size_t mark = L.size();
    emit(ind, "{");
    emit(ind + 1, cat({"C", dec(R.below(NCLASS)), " ", o, "(", genInt(U64, O.depth, true), ");"}));
    declVar(o, ClassV, I64, 0, -1, true);
    for (int n = 1 + (int)R.below(3); n > 0; n--)
      if (R.chance(30))
        emit(ind + 1, o + ".upd(" + genInt(U64, O.depth, true) + ");");
      else
        genStmt(ind + 1, d - 1);
    L.resize(mark);
    emit(ind, "}");
  } else if (r < 94 && nest && O.classes) {
    // virtual calls through base pointers
    Str a = newName("o") + "_", all = newName("p"), i = newName("i");
    emit(ind, "{");
    Str list;
    for (int k = 0; k < 3; k++) {
      emit(ind + 1, cat({"V", dec(R.below(NVIRT)), " ", a, dec(k), "(", genInt(U64, O.depth, true), ");"}));
      list += (k ? ", &" : "&") + a + dec(R.below(k + 1));
    }
    emit(ind + 1, "[3]*V0 " + all + " = [" + list + "];");
    emit(ind + 1, "for (isize " + i + " = 0; " + i + " < 3; " + i + " += 1)");
    emit(ind + 2, "h = ((h * 31) ^ " + all + "[" + i + "].vf(h));");
    emit(ind + 1, cat({"h ^= vcall(&", a, dec(R.below(3)), ", ", genInt(U64, O.depth, true), ");"}));
    emit(ind, "}");
    cost += mult * 8;
  } else if (r < 96 && nest) {
    emit(ind, "{");
    emit(ind + 1, cat({"defer h = ((h <<< ", dec(1 + R.below(63)), ") ^ ", hashOf(2), ");"}));
    genBlock(ind + 1, 1 + (int)R.below(3), d - 1);
    emit(ind, "}");
  } else if (r < 98 && !loops.empty()) {
    // leave or continue a loop: the innermost one, or a labeled one
    const Loop& l = loops[R.below((unsigned)loops.size())];
    bool inner = &l == &loops.back() && l.sw == switches;
    if (!inner && l.label.empty()) {
      genAssign(ind);
      return;
    }
    emit(ind, "if " + genBool(O.depth) + " {");
    emit(ind + 1, cat({R.chance(50) ? "break" : "continue", inner && R.chance(50) ? Str() : " " + l.label, ";"}));
    emit(ind, "}");
  } else if (r < 99) {
    emit(ind, "if " + genBool(O.depth) + " {");
    emit(ind + 1, retStmt());
    emit(ind, "}");
  } else {
    // a struct copy
    const Var* a = pickVar(StructV, -1);
    const Var* b = a ? pickVar(StructV, a->sidx) : nullptr;
    if (a)
      emit(ind, a->name + " = " + (b != a ? b->name : "mk_" + structs[a->sidx].name + "(" + genInt(U64, O.depth, true) + ")") + ";");
    else
      genAssign(ind);
  }
}

static Str paramDecl(const Var& p) {
  switch (p.kind) {
  case StructV:
    return structs[p.sidx].name + " " + p.name;
  case StructP:
    return "*" + structs[p.sidx].name + " " + p.name;
  case ArrP:
    return Str("*") + tyName[p.ty] + " " + p.name;
  default:
    return Str(tyName[p.ty]) + " " + p.name;
  }
}

static void genFn(int idx, int stmts) {
  Fn f;
  f.name = "f" + dec(idx);
  f.pure = R.chance(50);
  f.ret = randTy();
  f.ret2 = R.chance(10) ? (int)randTy() : -1;
  f.isVoid = !f.pure && R.chance(10);
  if (f.isVoid)
    f.ret2 = -1;
  names = 0;
  for (int n = R.chance(10) ? 7 + (int)R.below(8) : (int)R.below(7); n > 0; n--) {
    unsigned r = R.below(100);
    Str p = newName("p");
    if (r < 70)
      f.params.push_back({p, Scalar, randTy(), 0, -1, true});
    else if (r < 78)
      f.params.push_back({p, StructV, I64, 0, (int)R.below((unsigned)structs.size()), true});
    else if (r < 88)
      f.params.push_back({p, StructP, I64, 0, (int)R.below((unsigned)structs.size()), !f.pure});
    else
      f.params.push_back({p, ArrP, O.floats && R.chance(15) ? randFloat() : randInt(), ARGLEN, -1, !f.pure});
  }
  Str head = R.chance(15) ? "pub fn " : "fn ";
  if (!f.isVoid)
    head += Str(tyName[f.ret]) + (f.ret2 >= 0 ? Str(", ") + tyName[f.ret2] : Str()) + " ";
  head += f.name + "(";
  for (size_t i = 0; i < f.params.size(); i++)
    head += (i ? ", " : "") + paramDecl(f.params[i]);
  emit(0, head + ") {");
  L = f.params;
  curPure = f.pure;
  cur = &f;
  cost = 0;
  mult = 1;
  emit(1, "u64 h = " + litInt(U64) + ";");
  declVar("h", Scalar, U64, 0, -1, true);
  for (int n = stmts / 2 + (int)R.below(stmts + 1); n > 0; n--) {
    deadBlock(1, 3);
    genStmt(1, 3);
  }
  if (f.isVoid)
    emit(1, gScalar[U64][R.below((unsigned)gScalar[U64].size())] + " ^= h;");
  else if (f.ret2 >= 0)
    emit(1, retStmt());
  else
    emit(1, retOf(f.ret));
  emit(0, "}\n");
  f.cost = cost;
  if (f.pure)
    (f.ret2 < 0 ? pureByRet[f.ret] : pure2).push_back(idx);
  if (!f.pure)
    impure.push_back(idx);
  fns.push_back(f);
  flush();
}

// plain structs with their hash (a member function), a constructor
// function and a hash that takes them by value
static void genStructs() {
  for (int si = 0; si < O.structs; si++) {
    SDef s;
    s.name = "P" + dec(si);
    emit(0, "struct " + s.name + " {");
    Str mix, mk;
    for (int n = 2 + (int)R.below(6), i = 0; i < n; i++) {
      Field f = {"m" + dec(i), randTy(), 0, -1};
      Str x = "(x >> " + dec(R.below(48)) + ")";
      if (si > 0 && R.chance(15)) {
        f.sidx = (int)R.below(si);
        emit(1, structs[f.sidx].name + " " + f.name + ";");
        mix += "        h = ((h * 31) + " + f.name + ".mix());\n";
        mk += "    r." + f.name + " = mk_" + structs[f.sidx].name + "((x * " + dec(3 + 2 * i) + ") + 1);\n";
        s.fields.push_back(f);
        continue;
      }
      if (R.chance(20))
        f.len = 2 << R.below(3);
      emit(1, (f.len ? "[" + dec(f.len) + "]" : Str()) + tyName[f.ty] + " " + f.name + ";");
      for (int k = 0; k < (f.len ? f.len : 1); k++) {
        Str at = f.len ? "[" + dec(k) + "]" : Str(), v;
        if (f.ty == BOOL)
          v = "((" + x + " & " + dec(1 << k) + ") != 0)";
        else if (isFloat(f.ty))
          v = "(((" + x + " + " + dec(k) + ") & " + dec((1 << (FSTORE - 1)) - 1) + ") as " + tyName[f.ty] + ")";
        else
          v = "((" + x + " + " + dec(k) + ") as " + tyName[f.ty] + ")";
        mix += "        h = ((h * 31) + " + asU64(f.name + at, f.ty) + ");\n";
        mk += "    r." + f.name + at + " = " + v + ";\n";
      }
      s.fields.push_back(f);
    }
    emit(1, "fn u64 mix() {");
    emit(2, "u64 h = " + dec(si + 1) + ";");
    out += mix;
    emit(2, "h");
    emit(1, "}");
    emit(0, "}\n");
    emit(0, "fn " + s.name + " mk_" + s.name + "(u64 x) {");
    emit(1, s.name + " r;");
    out += mk;
    emit(1, "r");
    emit(0, "}\n");
    emit(0, "fn u64 hash_" + s.name + "(" + s.name + " s) {");
    emit(1, "s.mix()");
    emit(0, "}\n");
    emit(0, s.name + " gs_" + dec(si) + ";\n");
    structs.push_back(s);
  }
  flush();
}

static void genGlobals() {
  for (int t = 0; t < NTY; t++) {
    if (isFloat((Ty)t) && !O.floats)
      continue;
    const char* T = tyName[t];
    auto lit = [&]() {
      if (t == BOOL)
        return Str(R.chance(50) ? "true" : "false");
      return isFloat((Ty)t) ? litFloat(FSTORE - 1) : litInt((Ty)t);
    };
    for (int i = 0; i < O.globals; i++) {
      Str n = Str("g_") + T + "_" + dec(i);
      Str v = R.chance(50) ? lit() : t == BOOL    ? "false"
                                 : isFloat((Ty)t) ? "0.0"
                                                  : "0";
      emit(0, Str(T) + " " + n + " = " + v + ";");
      gScalar[t].push_back(n);
      gInit[t].push_back(v);
    }
    Str n = Str("K_") + T;
    emit(0, Str("const ") + T + " " + n + " = " + lit() + ";");
    gConst[t].push_back(n);
    if (t == BOOL)
      continue;
    // the first array of a type is what array arguments fall back to
    for (int i = 0; i < 1 + O.globals / 2; i++) {
      int len = i ? 16 << R.below(5) : 64;
      n = Str("ga_") + T + "_" + dec(i);
      emit(0, "[" + dec(len) + "]" + T + " " + n + ";");
      gArray[t].push_back({n, len, false});
    }
    int len = 16 << R.below(3);
    n = Str("kt_") + T;
    Str s = "const [" + dec(len) + "]" + T + " " + n + " = [";
    for (int i = 0; i < len; i++)
      s += (i ? ", " : "") + lit();
    emit(0, s + "];");
    gArray[t].push_back({n, len, true});
  }
  emit(0, "");
  flush();
}

static void genPrelude() {
  emit(0, "// generated by tests/fuzz/rvgen.cc" + cmdline);
  emit(0, "import std;\n");
  for (int e = 0; e < 2; e++) {
    Str s = "enum E" + dec(e) + " { ";
    for (int i = 0, n = e ? ENUM1 : ENUM0; i < n; i++)
      s += (i ? ", A" : "A") + dec(i);
    emit(0, s + " }\n");
  }
  if (O.wrap)
    out += "volatile bool vlive = true;\n";
  for (int t = 0; O.opaque && t < NINT; t++)
    out += "volatile " + Str(tyName[t]) + " vz_" + tyName[t] + ";\n";
  out += "volatile u64 vseed = " + dec(O.seed) + ";\nu64 gsum, gd;\nbool verbose;\n" + Str(O.dead ? "volatile bool vdead;\n" : "") + "\n"
                                                                                                                                     "fn note(i64 id, u64 v) {\n    gsum = ((gsum ^ v) * 1099511628211);\n    if (verbose)\n"
                                                                                                                                     "        printf(\"f%d %u\\n\", id, v);\n}\n\n";
  static const char* const ops[NOPS] = {"a + b", "a ^ b", "a * (b | 1)", "(a <<< 7) - b", "a & ~b", "(a >> 3) | (b << 5)", "max(a, b)", "a - (b * 31)"};
  Str tab;
  for (int i = 0; i < NOPS; i++) {
    out += "fn u64 op" + dec(i) + "(u64 a, u64 b) return " + ops[i] + ";\n\n";
    tab += (i ? ", op" : "op") + dec(i);
  }
  out += "const [" + dec(NOPS) + "]fn u64(u64, u64) optab = [" + tab + "];\n\n"
                                                                       "fn u64 shash(*u8 s) {\n    u64 h = 5381;\n    for (isize i = 0; s[i] != 0; i += 1)\n"
                                                                       "        h = h * 33 + s[i] as u64;\n    h\n}\n\n"
                                                                       "fn u64 vsum<>(...args) {\n    u64 s = 0;\n    inline for (auto a : args)\n"
                                                                       "        s = s * 31 + a as u64;\n    s\n}\n\n"
                                                                       "fn T gmix<T>(T a, T b) {\n    a * b + a\n}\n\n"
                                                                       "fn T gsel<T>(T a, T b, bool c) {\n    if (c) a else b\n}\n\n"
                                                                       "fn u64 ghash<T>(*T p) {\n    p.mix()\n}\n\n"
                                                                       "fn u64 rsum(u64 x, i32 d) {\n    if (d <= 0)\n        return x ^ 0x9e3779b9;\n    rsum(x * 31 + d as u64, d - 1) + (x >> 3)\n}\n\n"
                                                                       "fn u64 rtail(u64 x, u64 acc, i32 d) {\n    if (d <= 0)\n        return acc ^ x;\n    rtail(x <<< 5, acc * 33 + x, d - 1)\n}\n\n"
                                                                       "fn u64 rwide(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f, u64 g, u64 h, u64 i, i32 n) {\n    if (n <= 0)\n"
                                                                       "        return a ^ b ^ c ^ d ^ e ^ f ^ g ^ h ^ i;\n    rwide(b, c, d, e, f, g, h, i, a + n as u64, n - 1)\n}\n\n"
                                                                       "fn u64 reven(u64 x, i32 d) {\n    if (d <= 0)\n        return x;\n    rodd(x + d as u64, d - 1)\n}\n\n"
                                                                       "fn u64 rodd(u64 x, i32 d) {\n    if (d <= 0)\n        return ~x;\n    reven(x * 3, d - 1)\n}\n\n"
                                                                       "fn u64 fbits(f64 x) {\n    u64 b = bitcast(x);\n    b\n}\n\n"
                                                                       "fn u64 fbits32(f32 x) {\n    u32 b = bitcast(x);\n    b as u64\n}\n\n";
  if (O.linkPct)
    out += "struct LNode {\n    *LNode next;\n    u64 key;\n    i32 a;\n    *LNode skip;\n    u8 b;\n    fn u64(u64) f;\n    *LNode opt;\n}\n\n"
           "fn u64 lfn0(u64 x) {\n    x * 5 ^ x >> 3\n}\n\nfn u64 lfn1(u64 x) {\n    vseed + x\n}\n\n[" +
           dec(NLINK) + "]LNode lnode;\n[" +
           dec(2 * NLINK) + "]*LNode ltab;\n\n";
  for (int i = 0; i < NCLASS; i++) {
    Ty t = randInt();
    Str c = "C" + dec(i), T = tyName[t];
    out += "struct " + c + " {\n    u64 a;\n    " + T + " b;\n    " + c + "(u64 x) {\n        a = x;\n        b = (x >> " +
           dec(R.below(32)) + ") as " + T + ";\n    }\n    ~" + c + "() {\n        gd = gd * 31 + a + b as u64;\n    }\n"
                                                                    "    fn u64 get(u64 x) {\n        (a ^ x) + b as u64\n    }\n    fn upd(u64 x) {\n        a += x;\n        b ^= x as " +
           T +
           ";\n    }\n}\n\n";
  }
  static const char* const vf[NVIRT] = {"k + x", "k * x + m as u64", "(k ^ x) <<< 9", "k - x * n as u64"};
  out += "struct V0 {\n    u64 k;\n    V0(u64 x) {\n        k = x;\n    }\n    virtual fn u64 vf(u64 x) {\n        k + x\n    }\n}\n\n"
         "struct V1 : V0 {\n    u32 m;\n    V1(u64 x) : V0(x + 1) {\n        m = x as u32;\n    }\n    fn u64 vf(u64 x) {\n        " +
         Str(vf[1]) + "\n    }\n}\n\nstruct V2 : V0 {\n    V2(u64 x) : V0(x * 3) {}\n    fn u64 vf(u64 x) {\n        " + vf[2] +
         "\n    }\n}\n\nstruct V3 : V1 {\n    i16 n;\n    V3(u64 x) : V1(x ^ 5) {\n        n = x as i16;\n    }\n    fn u64 vf(u64 x) {\n        " +
         vf[3] + "\n    }\n}\n\nfn u64 vcall(*V0 p, u64 x) {\n    p.vf(x)\n}\n\n";
  flush();
}

// the scaling axes: one function per axis, each returning a u64
static std::vector<Str> axes;
static void genAxes() {
  if (O.deepExpr) {
    // parentheses nested to the left and to the right, and a flat chain
    Str l, r = "x";
    for (int i = 0; i < O.deepExpr; i++)
      l += '(';
    l += 'x';
    for (int i = 0; i < O.deepExpr; i++) {
      l += (i & 1 ? " ^ " : " + ") + dec(i * 7 + 1) + ")";
      r = "(" + dec(i * 5 + 3) + (i & 1 ? " + " : " ^ ") + r + ")";
    }
    emit(0, "fn u64 deep_left(u64 x) {\n    " + l + "\n}\n");
    emit(0, "fn u64 deep_right(u64 x) {\n    " + r + "\n}\n");
    Str c = "x";
    for (int i = 0; i < O.deepExpr; i++)
      c += " + x * " + dec(i + 3);
    emit(0, "fn u64 deep_chain(u64 x) {\n    " + c + "\n}\n");
    axes.push_back("deep_left");
    axes.push_back("deep_right");
    axes.push_back("deep_chain");
  }
  if (O.deepNest) {
    emit(0, "fn u64 deep_nest(u64 x) {\n    u64 h = x;");
    for (int i = 0; i < O.deepNest; i++)
      emit(1, "if h != " + dec(i) + " {\n    h = h * 31 + " + dec(i) + ";");
    for (int i = 0; i < O.deepNest; i++)
      emit(1, "}");
    emit(0, "    h\n}\n");
    axes.push_back("deep_nest");
  }
  if (O.bigSwitch) {
    // dense and sparse case values
    for (int sparse = 0; sparse < 2; sparse++) {
      Str n = sparse ? "big_sparse" : "big_dense";
      emit(0, "fn u64 " + n + "(u64 x) {\n    u64 h = 0;\n    for (u64 i = 0; i < 64; i += 1) {");
      emit(2, "switch (x + i * " + dec(O.bigSwitch / 64 + 1) + ") % " + dec((uint64_t)O.bigSwitch * (sparse ? 37 : 1)) + " {");
      for (int i = 0; i < O.bigSwitch; i++)
        emit(2, "case " + dec((uint64_t)i * (sparse ? 37 : 1)) + ":\n            h = h * 31 + " + dec(R.below(1000)) + ";");
      emit(2, "default:\n            h += 1;\n        }\n    }\n    h\n}\n");
      axes.push_back(n);
    }
  }
  if (O.bigArray) {
    Str s = "const [" + dec(O.bigArray) + "]u32 big_tab = [";
    for (int i = 0; i < O.bigArray; i++) {
      s += (i ? ", " : "") + dec(R.below(1u << 31));
      if (s.size() > 1 << 16) {
        out += s;
        s.clear();
        flush();
      }
    }
    emit(0, s + "];\n");
    emit(0, "fn u64 big_array(u64 x) {\n    u64 h = x;\n    for (isize i = 0; i < countof(big_tab); i += 1)\n"
            "        h = h * 31 + big_tab[i] as u64;\n    h\n}\n");
    axes.push_back("big_array");
  }
  flush();
}

// the calls of name0 to name(n-1) in order; beyond FAN of them through
// group functions, so no function is a list of all calls
static Str callTree(Str name, int n) {
  enum { FAN = 64 };
  while (n > FAN) {
    Str grp = name + "g";
    int groups = (n + FAN - 1) / FAN;
    for (int g = 0; g < groups; g++) {
      emit(0, "fn " + grp + dec(g) + "() {");
      for (int i = g * FAN; i < n && i < (g + 1) * FAN; i++)
        emit(1, name + dec(i) + "();");
      emit(0, "}\n");
    }
    name = grp;
    n = groups;
  }
  Str calls;
  for (int i = 0; i < n; i++)
    calls += "    " + name + dec(i) + "();\n";
  flush();
  return calls;
}

// the globals: arrays filled from a generator (again before each call with
// --isolate, so a function's result depends on nothing before it),
// everything hashed at the end
static Str initCalls, hashCalls;
static void genInits() {
  enum { CHUNK = 16 };
  std::vector<Str> fill, hash;
  for (int t = 0; t < NTY; t++) {
    const char* T = tyName[t];
    for (const GArr& a : gArray[t]) {
      Str idx = "[i]", loop = "    for (isize i = 0; i < " + dec(a.len) + "; i += 1)";
      if (!a.konst)
        fill.push_back(loop + " {\n        x = x * 6364136223846793005 + 1442695040888963407;\n        " + a.name + idx + " = " +
                       (isFloat((Ty)t) ? "((x >> 33) & " + dec((1 << (FSTORE - 1)) - 1) + ") as " + T : "(x >> 33) as " + Str(T)) + ";\n    }");
      hash.push_back(loop + "\n        h = h * 31 + " + asU64(a.name + idx, (Ty)t) + ";");
    }
    for (size_t i = 0; i < gScalar[t].size(); i++)
      fill.push_back("    " + gScalar[t][i] + " = " + gInit[t][i] + ";");
    for (const Str& g : gScalar[t])
      hash.push_back("    h = h * 31 + " + asU64(g, (Ty)t) + ";");
  }
  for (size_t i = 0; i < structs.size(); i++) {
    fill.push_back("    gs_" + dec(i) + " = mk_" + structs[i].name + "(x + " + dec(i) + ");");
    hash.push_back("    h = h * 31 + gs_" + dec(i) + ".mix();");
  }
  if (O.linkPct) {
    Str n = dec(NLINK), m = dec(NLINK - 1), tm = dec(2 * NLINK - 1);
    fill.push_back("    for (isize i = 0; i <= " + tm + "; i += 1)\n        ltab[i] = null;\n    for (isize i = 0; i < " + n +
                   "; i += 1) {\n        *LNode p = &lnode[i];\n        x = x * 6364136223846793005 + 1442695040888963407;\n"
                   "        p.next = &lnode[(i + 5) & " +
                   m + "];\n        p.skip = &lnode[(i * 3 + 7) & " + m +
                   "];\n        p.key = x >> 60;\n        p.a = (x >> 33) as i32;\n        p.b = (x >> 40) as u8;\n"
                   "        p.f = null;\n        p.opt = null;\n        if ((x >> 50 & 1) != 0)\n            p.f = if ((x >> 51 & 1) != 0) lfn0 else lfn1;\n"
                   "        if ((x >> 52 & 1) != 0)\n            p.opt = p.skip;\n"
                   "        u32 s = p.key as u32 & " +
                   tm + ";\n        while (ltab[s] != null)\n            s = (s + 1) & " + tm +
                   ";\n        ltab[s] = p;\n    }");
    hash.push_back("    for (isize i = 0; i < " + n + "; i += 1)\n        h = h * 31 + lnode[i].next.key * 7 + lnode[i].skip.a as u64 + lnode[i].b as u64;");
  }
  int inits = 0, hashes = 0;
  for (size_t at = 0; at < fill.size(); at += CHUNK, inits++) {
    emit(0, "fn init" + dec(inits) + "() {\n    u64 x = vseed ^ " + dec(inits) + ";");
    for (size_t i = at; i < fill.size() && i < at + CHUNK; i++)
      emit(0, fill[i]);
    emit(0, "}\n");
  }
  for (size_t at = 0; at < hash.size(); at += CHUNK, hashes++) {
    emit(0, "fn gh" + dec(hashes) + "() {\n    u64 h = gsum;");
    for (size_t i = at; i < hash.size() && i < at + CHUNK; i++)
      emit(0, hash[i]);
    emit(0, "    gsum = h;\n}\n");
  }
  initCalls = callTree("init", inits);
  emit(0, "fn reinit() {");
  out += initCalls;
  emit(0, "}\n");
  hashCalls = callTree("gh", hashes);
  if (O.isolate)
    out += "fn u64 gstate() {\n    u64 keep = gsum;\n    gsum = 0;\n" + hashCalls + "    u64 r = gsum;\n    gsum = keep;\n    r\n}\n\n";
  flush();
}

static void genDrivers() {
  enum { PER = 32 };
  curPure = false;
  mult = 0;
  cost = 0;
  int drivers = 0;
  for (size_t at = 0; at < fns.size(); at += PER, drivers++) {
    emit(0, "fn drv" + dec(drivers) + "() {");
    emit(1, "u64 x = vseed + " + dec(drivers) + ";");
    for (size_t i = at; i < fns.size() && i < at + PER; i++) {
      const Fn& f = fns[i];
      L.clear();
      declVar("x", Scalar, U64, 0, -1, false);
      names = 0;
      // (the arguments are generated also for calls --only leaves out: the
      // same random numbers, so the same program otherwise)
      Str call = callExpr(f, 2), id = dec(i);
      if (O.only >= 0 && (int)i != O.only)
        continue;
      emit(1, "{");
      if (O.isolate)
        emit(2, "reinit();");
      if (f.isVoid) {
        emit(2, call + ";");
        emit(2, "u64 r = 0;");
      } else if (f.ret2 >= 0) {
        emit(2, "auto a, b = " + call + ";");
        emit(2, "u64 r = " + asU64("a", f.ret) + " ^ " + asU64("b", (Ty)f.ret2) + ";");
      } else
        emit(2, "u64 r = " + asU64(call, f.ret) + ";");
      // isolated, a call's result includes what it left in the globals
      emit(2, O.isolate ? "note(" + id + ", r * 31 + gstate());" : "note(" + id + ", r);");
      emit(1, "}");
    }
    emit(1, "printf(\"d" + dec(drivers) + " %u\\n\", gsum);");
    emit(0, "}\n");
    flush();
  }
  if (!axes.empty()) {
    emit(0, "fn drv" + dec(drivers) + "() {");
    for (size_t i = 0; i < axes.size(); i++)
      emit(1, "printf(\"" + axes[i] + " %u\\n\", " + axes[i] + "(vseed + " + dec(i) + "));");
    emit(0, "}\n");
    drivers++;
  }
  Str calls = initCalls + callTree("drv", drivers) + hashCalls;
  emit(0, "fn isize main(isize argc, **u8 argv) {");
  // arguments: v prints each function's result, a number is another input
  emit(1, "for (isize a = 1; a < argc; a += 1) {");
  emit(2, "*u8 s = argv[a];");
  emit(2, "if (s[0] == 'v')");
  emit(3, "verbose = true;");
  emit(2, "else {");
  emit(3, "u64 n = 0;");
  emit(3, "for (isize k = 0; s[k] != 0; k += 1)");
  emit(4, "n = n * 10 + ((s[k] - '0') as u64);");
  emit(3, "vseed = vseed + n * 0x9e3779b97f4a7c15;");
  emit(2, "}");
  emit(1, "}");
  out += calls;
  emit(1, "printf(\"%u %u\\n\", gsum, gd);");
  emit(1, "0");
  emit(0, "}");
  flush();
}

// --exhaust: functions of two integers run over all their inputs of 8 and 16
// bits, wider ones over boundary values (see genExhaust); rvgen evaluates each
// expression as well, so the program checks itself
enum XOp { X_A,
           X_B,
           X_LIT,
           X_CONV,
           X_NOT,
           X_NEG,
           X_ABS,
           X_POP,
           X_CLZ,
           X_CTZ,
           X_REV,
           X_SWAP,
           X_ADD,
           X_SUB,
           X_MUL,
           X_AND,
           X_OR,
           X_XOR,
           X_MIN,
           X_MAX,
           X_SHL,
           X_SHR,
           X_ROTL,
           X_ROTR,
           X_DIV,
           X_REM,
           X_CMP,
           X_SEL,
           X_CLMUL,
           NXOP };
struct XNode {
  XOp op;
  Ty t, s;         // the result's type, the operands' (counts, conversions, compares)
  uint64_t k;      // a literal's bits, a constant count or divisor, the compare (0..5)
  int a, b, c, e;  // operands; a select's compare of a and b, then c else e
};
static std::vector<XNode> X;
static Ty xTy[2];
static bool xVec;  // only what vector units have: no counts, swaps, divisions, variable shifts

static uint64_t maskOf(Ty t) {
  return bitsOf(t) == 64 ? ~0ull : (1ull << bitsOf(t)) - 1;
}
static int64_t sext(uint64_t v, Ty t) {
  int w = bitsOf(t);
  return w == 64 ? (int64_t)v : (int64_t)(v << (64 - w)) >> (64 - w);
}
static uint64_t conv(uint64_t v, Ty from, Ty to) {
  return (isSigned(from) ? (uint64_t)sext(v, from) : v) & maskOf(to);
}
static Ty xNarrow() {
  return (Ty)R.below(U16 + 1);
}
static Ty xAny() {
  return R.chance(70) ? xNarrow() : (Ty)(I32 + R.below(4));
}

static int xGen(Ty t, int d) {
  XNode n = {X_LIT, t, t, 0, -1, -1, -1, -1};
  unsigned r = d <= 0 ? R.below(3) : 3 + R.below(NXOP - 3);
  n.op = r < 3 ? (r == 2 && R.chance(50) ? X_LIT : R.chance(50) ? X_A
                                                                : X_B)
               : (XOp)r;
  int w = bitsOf(t);
  if ((n.op == X_NEG || n.op == X_ABS) && !isSigned(t))
    n.op = X_NOT;
  if (n.op == X_CLMUL && (xVec || (t != U32 && t != U64)))
    n.op = X_XOR;
  if (xVec && ((n.op >= X_POP && n.op <= X_SWAP) || n.op == X_DIV || n.op == X_REM))
    n.op = (XOp)(X_ADD + R.below(X_MAX - X_ADD + 1));
  if (n.op == X_SWAP && w == 8)
    n.op = X_REV;
  switch (n.op) {
  case X_A:
  case X_B:
    n.s = xTy[n.op - X_A];
    break;
  case X_LIT:
    n.k = R.next() & maskOf(t);
    if (R.chance(50)) {
      n.k = R.below(17);
      n.k = (n.k - (R.chance(30) ? 8 : 0)) & maskOf(t);
    }
    break;
  case X_CONV:
  case X_POP:
  case X_CLZ:
  case X_CTZ:
    n.s = xAny();
    n.a = xGen(n.s, d - 1);
    break;
  case X_NOT:
  case X_NEG:
  case X_ABS:
  case X_REV:
  case X_SWAP:
    n.a = xGen(t, d - 1);
    break;
  case X_SHL:
  case X_SHR:
  case X_ROTL:
  case X_ROTR:
    // counts within the width: a constant or a masked expression
    n.a = xGen(t, d - 1);
    n.s = xNarrow();
    if (xVec || R.chance(40))
      n.k = R.below(w);
    else
      n.b = xGen(n.s, d - 1);
    break;
  case X_DIV:
  case X_REM:
    // never by zero nor MIN / -1: a nonzero constant (not -1) or a positive divisor
    n.a = xGen(t, d - 1);
    if (R.chance(50)) {
      do
        n.k = (R.chance(50) ? R.below(40) : R.next()) & maskOf(t);
      while (!n.k || (isSigned(t) && n.k == maskOf(t)));
    } else
      n.b = xGen(t, d - 1);
    break;
  case X_CMP:
    n.s = xAny();
    n.k = R.below(6);
    n.a = xGen(n.s, d - 1);
    n.b = xGen(n.s, d - 1);
    break;
  case X_SEL:
    n.s = xAny();
    n.k = R.below(6);
    n.a = xGen(n.s, d - 1);
    n.b = xGen(n.s, d - 1);
    n.c = xGen(t, d - 1);
    n.e = xGen(t, d - 1);
    break;
  default:
    n.a = xGen(t, d - 1);
    n.b = xGen(t, d - 1);
  }
  X.push_back(n);
  return (int)X.size() - 1;
}

static Str xLit(uint64_t k, Ty t) {
  Str T = tyName[t];
  if (t == I64 && k == 1ull << 63)
    return "(((-9223372036854775807) as i64) - (1 as i64))";
  if (isSigned(t) && k >> (bitsOf(t) - 1))
    return "((-" + dec((~k & maskOf(t)) + 1) + ") as " + T + ")";
  if (k >> 63)
    return "(~(" + dec(~k) + " as u64))";
  return "(" + dec(k) + " as " + T + ")";
}

static const char* const xCmp[6] = {" == ", " != ", " < ", " <= ", " > ", " >= "};

static Str xStr(int i) {
  const XNode& n = X[i];
  Str T = tyName[n.t], S = tyName[n.s];
  Str w = dec(bitsOf(n.t) - 1);
  auto a = [&]() { return xStr(n.a); };
  auto b = [&]() { return xStr(n.b); };
  auto count = [&]() { return n.b < 0 ? dec(n.k) : "((" + b() + " & " + w + ") as " + S + ")"; };
  switch (n.op) {
  case X_A:
  case X_B: {
    Str p = n.op == X_A ? "a" : "b";
    return n.s == n.t ? p : "(" + p + " as " + T + ")";
  }
  case X_LIT: return xLit(n.k, n.t);
  case X_CONV: return "(" + a() + " as " + T + ")";
  case X_NOT: return "(~" + a() + ")";
  case X_NEG: return "(-" + a() + ")";
  case X_ABS: return "abs(" + a() + ")";
  case X_POP: return "(popcount(" + a() + ") as " + T + ")";
  case X_CLZ: return "(clz(" + a() + ") as " + T + ")";
  case X_CTZ: return "(ctz((" + a() + " | 1)) as " + T + ")";
  case X_REV: return "bitrev(" + a() + ")";
  case X_SWAP: return "bswap(" + a() + ")";
  case X_MIN: return "min(" + a() + ", " + b() + ")";
  case X_MAX: return "max(" + a() + ", " + b() + ")";
  case X_SHL: return "(" + a() + " << " + count() + ")";
  case X_SHR: return "(" + a() + " >> " + count() + ")";
  case X_ROTL: return "(" + a() + " <<< " + count() + ")";
  case X_ROTR: return "(" + a() + " >>> " + count() + ")";
  case X_DIV:
  case X_REM: {
    Str op = n.op == X_DIV ? " / " : " % ";
    if (n.b < 0)
      return "(" + a() + op + xLit(n.k, n.t) + ")";
    if (!isSigned(n.t))
      return "(" + a() + op + "(" + b() + " | 1))";
    return "(" + a() + op + "((" + b() + " & " + dec((1ull << (bitsOf(n.t) - 2)) - 1) + ") | 1))";
  }
  case X_CMP: return "((" + a() + xCmp[n.k] + b() + ") as " + T + ")";
  case X_SEL: return "(if (" + a() + xCmp[n.k] + b() + ") " + xStr(n.c) + " else " + xStr(n.e) + ")";
  case X_CLMUL: return "clmul(" + a() + ", " + b() + ")";
  default: {
    static const char* const ops[] = {" + ", " - ", " * ", " & ", " | ", " ^ "};
    return "(" + a() + ops[n.op - X_ADD] + b() + ")";
  }
  }
}

static bool xLess(uint64_t x, uint64_t y, Ty t) {
  return isSigned(t) ? sext(x, t) < sext(y, t) : x < y;
}
static bool xCompare(uint64_t x, uint64_t y, Ty t, uint64_t k) {
  switch (k) {
  case 0: return x == y;
  case 1: return x != y;
  case 2: return xLess(x, y, t);
  case 3: return !xLess(y, x, t);
  case 4: return xLess(y, x, t);
  default: return !xLess(x, y, t);
  }
}

static uint64_t xEval(int i, const uint64_t* in) {
  const XNode& n = X[i];
  Ty t = n.t;
  int w = bitsOf(t);
  uint64_t m = maskOf(t), x = n.a >= 0 ? xEval(n.a, in) : 0, y = 0;
  auto count = [&]() { return n.b < 0 ? n.k : xEval(n.b, in) & (uint64_t)(w - 1); };
  switch (n.op) {
  case X_A:
  case X_B: return conv(in[n.op - X_A], n.s, t);
  case X_LIT: return n.k;
  case X_CONV: return conv(x, n.s, t);
  case X_NOT: return ~x & m;
  case X_NEG: return (0 - x) & m;
  case X_ABS: return (sext(x, t) < 0 ? 0 - x : x) & m;
  case X_POP: return (uint64_t)__builtin_popcountll(x) & m;
  case X_CLZ: return (uint64_t)(x ? __builtin_clzll(x) - (64 - bitsOf(n.s)) : bitsOf(n.s)) & m;
  case X_CTZ: return (uint64_t)__builtin_ctzll(x | 1) & m;
  case X_REV: {
    uint64_t r = 0;
    for (int k = 0; k < w; k++)
      r |= (x >> k & 1) << (w - 1 - k);
    return r;
  }
  case X_SWAP: {
    uint64_t r = 0;
    for (int k = 0; k < w / 8; k++)
      r |= (x >> (8 * k) & 255) << (w - 8 - 8 * k);
    return r;
  }
  case X_SHL: return (x << count()) & m;
  case X_SHR: return isSigned(t) ? (uint64_t)(sext(x, t) >> count()) & m : x >> count();
  case X_ROTL:
  case X_ROTR: {
    uint64_t c = count() % (uint64_t)w;
    if (n.op == X_ROTR)
      c = (w - c) % w;
    return c ? (x << c | x >> (w - c)) & m : x;
  }
  case X_DIV:
  case X_REM:
    y = n.b < 0 ? n.k : (xEval(n.b, in) & (isSigned(t) ? (1ull << (w - 2)) - 1 : m)) | 1;
    if (isSigned(t)) {
      int64_t p = sext(x, t), q = sext(y, t);
      return (uint64_t)(n.op == X_DIV ? p / q : p % q) & m;
    }
    return n.op == X_DIV ? x / y : x % y;
  case X_CMP: return xCompare(x, xEval(n.b, in), n.s, n.k);
  case X_SEL: return xEval(xCompare(x, xEval(n.b, in), n.s, n.k) ? n.c : n.e, in);
  case X_CLMUL: {
    uint64_t r = 0;
    for (y = xEval(n.b, in); y; y &= y - 1)
      r ^= x << __builtin_ctzll(y);
    return r & m;
  }
  default:
    y = xEval(n.b, in);
    switch (n.op) {
    case X_ADD: return (x + y) & m;
    case X_SUB: return (x - y) & m;
    case X_MUL: return (x * y) & m;
    case X_AND: return x & y;
    case X_OR: return x | y;
    case X_XOR: return x ^ y;
    case X_MIN: return xLess(x, y, t) ? x : y;
    default: return xLess(x, y, t) ? y : x;
    }
  }
}

static void genExhaust(int count) {
  // inputs: all values of 8 and 16 bits, EDGE (16) or WIDE (64) boundary values
  static const uint64_t edge[16] = {0, 1, 2, 3, 7, 8, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0x8000, 0xffff, 0x5555555555555555, 0xaaaaaaaaaaaaaaaa, ~1ull};
  static const uint64_t fixed[] = {0, 1, 2, 3, 0x1f, 0x20, 0x21, 0x3f, 0x40, 0x7f, 0x80, 0x81, 0xff, 0x100, 0x7fff, 0x8000, 0x8001, 0xffff, 0x10000,
                                   0x7fffffff, 0x80000000, 0x80000001, 0xffffffff, 0x100000000, 0xffffffff00000000, 0x7fffffffffffffff,
                                   0x8000000000000000, 0x8000000000000001, ~0ull, ~1ull, 0x5555555555555555, 0xaaaaaaaaaaaaaaaa,
                                   0x0123456789abcdef, 0xfedcba9876543210, 0xffff0000, 0xdeadbeef};
  const int NWIDE = 64;
  uint64_t wide[NWIDE];
  for (int k = 0; k < NWIDE; k++)
    wide[k] = k < (int)(sizeof fixed / sizeof fixed[0]) ? fixed[k] : R.next() >> R.below(64);
  emit(0, "//" + Str(" generated by tests/fuzz/rvgen.cc") + cmdline);
  emit(0, "import std;");
  emit(0, "");
  Str e = "const [16]u64 EDGE = [", w = "const [" + dec(NWIDE) + "]u64 WIDE = [";
  for (int k = 0; k < 16; k++)
    e += (k ? ", " : "") + hex(edge[k]);
  for (int k = 0; k < NWIDE; k++)
    w += (k ? ", " : "") + hex(wide[k]);
  emit(0, e + "];");
  emit(0, w + "];");
  Str body;
  for (int f = 0; f < count; f++) {
    X.clear();
    auto pick = []() { return R.chance(60) ? xNarrow() : (Ty)(I32 + R.below(4)); };
    xTy[0] = pick(), xTy[1] = pick();
    xVec = R.chance(50);
    Ty t = pick();
    int root = xGen(t, O.depth);
    emit(0, "");
    emit(0, "fn " + Str(tyName[t]) + " e" + dec(f) + "(" + tyName[xTy[0]] + " a, " + tyName[xTy[1]] + " b) return " + xStr(root) + ";");
    // a: all its values up to 16 bits, else WIDE; b: all of 8 or 16 bits up to 2^20
    // pairs, else EDGE after all of 16 bits of a, else WIDE
    enum { ALL,
           EDGE,
           WIDE };
    int ka = bitsOf(xTy[0]) <= 16 ? ALL : WIDE;
    uint64_t na = ka == ALL ? 1ull << bitsOf(xTy[0]) : NWIDE, h = 14695981039346656037ull;
    int kb = bitsOf(xTy[1]) <= 16 && na << bitsOf(xTy[1]) <= 1u << 20 ? ALL : na >= 65536 ? EDGE
                                                                                          : WIDE;
    uint64_t nb = kb == ALL ? 1ull << bitsOf(xTy[1]) : kb == EDGE ? 16
                                                                  : NWIDE;
    auto val = [&](int k, uint64_t i) { return k == ALL ? i : k == EDGE ? edge[i]
                                                                        : wide[i]; };
    for (uint64_t i = 0; i < na; i++)
      for (uint64_t j = 0; j < nb; j++) {
        uint64_t in[2] = {conv(val(ka, i), U64, xTy[0]), conv(val(kb, j), U64, xTy[1])};
        h = (h ^ conv(xEval(root, in), t, U64)) * 1099511628211ull;
      }
    // a row of results first: a loop the vectorizer takes, lanes of narrow types
    auto arg = [&](int k, const char* i, Ty ty) {
      Str s = k == ALL ? i : Str(k == EDGE ? "EDGE[" : "WIDE[") + i + "]";
      return "(" + s + " as " + tyName[ty] + ")";
    };
    body += "    {\n        u64 h = 14695981039346656037;\n        [" + dec(nb) + "]" + tyName[t] + " r;\n";
    body += "        for (isize i = 0; i < " + dec(na) + "; i += 1) {\n";
    body += "            for (isize j = 0; j < " + dec(nb) + "; j += 1)\n";
    body += "                r[j] = e" + dec(f) + "(" + arg(ka, "i", xTy[0]) + ", " + arg(kb, "j", xTy[1]) + ");\n";
    body += "            for (isize j = 0; j < " + dec(nb) + "; j += 1)\n";
    body += "                h = (h ^ (r[j] as u64)) * 1099511628211;\n        }\n";
    body += "        if (h != " + dec(h) + ") {\n            printf(\"e" + dec(f) + " %u\\n\", h);\n            bad += 1;\n        }\n    }\n";
  }
  emit(0, "");
  emit(0, "fn isize main() {");
  emit(1, "isize bad = 0;");
  out += body;
  emit(1, "bad");
  emit(0, "}");
  flush();
}

static void usage() {
  fprintf(stderr, "usage: rvgen [--seed N] [--funcs N] [--stmts N] [--depth N] [--budget N] [--structs N]\n"
                  "             [--globals N] [--deep-expr N] [--deep-nest N] [--big-switch N] [--big-array N]\n"
                  "             [--isolate 0|1] [--only FUNCTION] [--profile narrow|wide|vec] [--dead PERCENT]\n"
                  "             [--exhaust FUNCTIONS] [--opaque PERCENT] [--wrap PERCENT]\n"
                  "             [--asm PERCENT --asm-target TARGET]\n"
                  "             [--atomic PERCENT] [--links PERCENT] [--casts PERCENT]\n"
                  "             [--without floats,calls,vectors,classes,generics,loops,switches]\n"
                  "writes a random rivr program to stdout; --dead: the same program with blocks\n"
                  "that are never reached before PERCENT of its statements; --exhaust: functions of\n"
                  "narrow integers over all their inputs, checked against values rvgen computes;\n"
                  "--opaque: the same program with PERCENT of its integer expressions XORed with\n"
                  "volatile zeros (the same values, no folding through them); --wrap: PERCENT of\n"
                  "its statements in a branch always taken (if (vlive)); --asm: PERCENT of its\n"
                  "statements followed by the target's no-op in an asm statement, with variables\n"
                  "through registers and clobbers (exit status 3: no --asm for that target)\n"
                  "--atomic: PERCENT of its statements followed by an atomic operation (for\n"
                  "targets with atomics); --links: PERCENT of its statements followed by a walk\n"
                  "along linked nodes, a search of a hash table or a change of the links;\n"
                  "--casts: PERCENT of the array elements by addresses computed as integers, and of\n"
                  "the statements followed by stores through such ones\n");
  exit(2);
}

int main(int argc, char** argv) {
  for (int i = 1; i < argc; i++) {
    Str a = argv[i];
    if (i + 1 >= argc)
      usage();
    Str v = argv[++i];
    cmdline += " " + a + " " + v;
    uint64_t n = strtoull(v.c_str(), nullptr, 0);
    if (a == "--seed")
      O.seed = n;
    else if (a == "--funcs")
      O.funcs = (int)n;
    else if (a == "--stmts")
      O.stmts = (int)n;
    else if (a == "--depth")
      O.depth = (int)n;
    else if (a == "--budget")
      O.budget = (int)n;
    else if (a == "--structs")
      O.structs = (int)n;
    else if (a == "--globals")
      O.globals = (int)n;
    else if (a == "--deep-expr")
      O.deepExpr = (int)n;
    else if (a == "--deep-nest")
      O.deepNest = (int)n;
    else if (a == "--big-switch")
      O.bigSwitch = (int)n;
    else if (a == "--big-array")
      O.bigArray = (int)n;
    else if (a == "--isolate")
      O.isolate = (int)n;
    else if (a == "--only")
      O.only = (int)n;
    else if (a == "--dead")
      O.dead = (int)n;
    else if (a == "--exhaust")
      O.exhaust = (int)n;
    else if (a == "--opaque")
      O.opaque = (int)n;
    else if (a == "--wrap")
      O.wrap = (int)n;
    else if (a == "--asm")
      O.asmPct = (int)n;
    else if (a == "--atomic")
      O.atomicPct = (int)n;
    else if (a == "--casts")
      O.casts = (int)n;
    else if (a == "--links")
      O.linkPct = (int)n;
    else if (a == "--asm-target") {
      for (const AsmArch& t : asmArchs)
        if ((" " + Str(t.targets) + " ").find(" " + v + " ") != Str::npos)
          O.asmArch = &t;
      if (!O.asmArch) {
        fprintf(stderr, "rvgen: no --asm for target '%s'\n", v.c_str());
        exit(3);
      }
    } else if (a == "--profile") {
      O.profile = v == "narrow" ? P_NARROW : v == "wide" ? P_WIDE
                                         : v == "vec"    ? P_VEC
                                                         : -1;
      if (O.profile < 0)
        usage();
    } else if (a == "--without") {
      struct {
        const char* name;
        bool* flag;
      } const f[] = {{"floats", &O.floats}, {"calls", &O.calls}, {"vectors", &O.vectors}, {"classes", &O.classes}, {"generics", &O.generics}, {"loops", &O.loops}, {"switches", &O.switches}};
      for (size_t at = 0; at < v.size();) {
        size_t e = v.find(',', at);
        e = e == Str::npos ? v.size() : e;
        bool found = false;
        for (const auto& k : f)
          if (v.substr(at, e - at) == k.name)
            *k.flag = false, found = true;
        if (!found)
          usage();
        at = e + 1;
      }
    } else
      usage();
  }
  if (O.structs < 1)
    O.structs = 3 + O.funcs / 40;
  if (O.isolate < 0)
    O.isolate = O.funcs <= 100;
  if (O.globals < 1)
    O.globals = 2 + O.funcs / 32;
  // a body of many statements needs their budget
  if (O.budget < 4 * O.stmts)
    O.budget = 4 * O.stmts;
  R.s = O.seed * 0x2545f4914f6cdd1dull + 1;
  E.s = O.seed * 0x9e3779b97f4a7c15ull + 7;
  if (O.exhaust) {
    genExhaust(O.exhaust);
    return 0;
  }
  genPrelude();
  genStructs();
  genGlobals();
  genInits();
  for (int i = 0; i < O.funcs; i++)
    genFn(i, O.stmts);
  genAxes();
  genDrivers();
  return 0;
}
