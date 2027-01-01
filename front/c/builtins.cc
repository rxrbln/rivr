// rivr - C/C++ front end: the __builtin_ functions: bit counts, floating-point
// classes, rounding, and those of the C library under their names
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "asm_text.h"
#include "comp/abi.h"

namespace rivr_c {

enum BuiltinKind : u8 {
  BK_ELSEWHERE,  // read by primary() and the functions it calls
  BK_COUNT,
  BK_CLRSB,
  BK_TEST,
  BK_CLASSIFY,
  BK_COMPARE,
  BK_ROUND,
  BK_FMA,
  BK_FMINMAX,
  BK_COPYSIGN,
  BK_POWI,
  BK_ABS,
  BK_OBJECT_SIZE,
  BK_ALIGNED,
  BK_COMPLEX,
  BK_TYPE_CLASS,
  BK_VEC,
  BK_CRC,
  BK_SQRT,
  BK_LIB,
};
enum : u8 { COUNT_ONES,
            COUNT_LEAD,
            COUNT_TRAIL };
enum : u8 { TEST_NAN,
            TEST_INF,
            TEST_INF_SIGN,
            TEST_FINITE,
            TEST_NORMAL,
            TEST_SUBNORMAL,
            TEST_ZERO,
            TEST_SIGN };
enum : u8 { ANY_LEN,  // the operands' type
            FLOATS,   // by the name's suffix: none double, 'f' float, 'l' long double
            INTS };   // none int, 'l' long, "ll" long long

struct CBuiltin {
  const char* name;  // without __builtin_ and its suffix
  u8 kind;
  u8 arg = 0;
  u8 suffix = ANY_LEN;
  // BK_LIB: the types of the result and the parameters: v void, i int, l long, L long long,
  // z size_t, p void*, P const void*, s char*, S const char*, V va_list, I int*, '.' any
  // others; m the suffix's float type, M a pointer to it, c the complex one
  const char* sig = nullptr;
};

static const CBuiltin builtins[] = {
    {"elementwise_sqrt", BK_SQRT},
    {"popcountg", BK_COUNT, COUNT_ONES},
    {"clzg", BK_COUNT, COUNT_LEAD},
    {"ctzg", BK_COUNT, COUNT_TRAIL},
    {"clrsb", BK_CLRSB, 0, INTS},
    {"shuffle", BK_VEC, CParser::VEC_SHUFFLE},
    {"shufflevector", BK_VEC, CParser::VEC_SHUFFLE_LIST},
    {"convertvector", BK_VEC, CParser::VEC_CONVERT},
    {"machine_vector", BK_VEC, CParser::VEC_MACHINE},
    {"ia32_crc32qi", BK_CRC, 8},
    {"ia32_crc32hi", BK_CRC, 16},
    {"ia32_crc32si", BK_CRC, 32},
    {"ia32_crc32di", BK_CRC, 64},
    {"abs", BK_ABS, 0},
    {"labs", BK_ABS, 1},
    {"llabs", BK_ABS, 2},
    {"isnan", BK_TEST, TEST_NAN, FLOATS},
    {"isinf", BK_TEST, TEST_INF, FLOATS},
    {"isinf_sign", BK_TEST, TEST_INF_SIGN},
    {"isfinite", BK_TEST, TEST_FINITE, FLOATS},
    {"finite", BK_TEST, TEST_FINITE, FLOATS},
    {"isnormal", BK_TEST, TEST_NORMAL},
    {"issubnormal", BK_TEST, TEST_SUBNORMAL},
    {"iszero", BK_TEST, TEST_ZERO},
    {"signbit", BK_TEST, TEST_SIGN, FLOATS},
    {"fpclassify", BK_CLASSIFY},
    {"isgreater", BK_COMPARE, T_GT},
    {"isgreaterequal", BK_COMPARE, T_GE},
    {"isless", BK_COMPARE, T_LT},
    {"islessequal", BK_COMPARE, T_LE},
    {"islessgreater", BK_COMPARE, T_NE},
    {"isunordered", BK_COMPARE, 0},
    {"trunc", BK_ROUND, FR_TRUNC, FLOATS, "mm"},
    {"floor", BK_ROUND, FR_FLOOR, FLOATS, "mm"},
    {"ceil", BK_ROUND, FR_CEIL, FLOATS, "mm"},
    {"round", BK_ROUND, FR_ROUND, FLOATS, "mm"},
    {"rint", BK_ROUND, FR_EVEN, FLOATS, "mm"},
    {"nearbyint", BK_ROUND, FR_EVEN, FLOATS, "mm"},
    {"fma", BK_FMA, 0, FLOATS, "mmmm"},
    {"fmin", BK_FMINMAX, FMM_NUM, FLOATS, "mmm"},
    {"fmax", BK_FMINMAX, FMM_NUM | 4, FLOATS, "mmm"},
    {"fminimum", BK_FMINMAX, FMM_IEEE, FLOATS, "mmm"},
    {"fmaximum", BK_FMINMAX, FMM_IEEE | 4, FLOATS, "mmm"},
    {"copysign", BK_COPYSIGN, 0, FLOATS, "mmm"},
    {"powi", BK_POWI, 0, FLOATS},
    {"object_size", BK_OBJECT_SIZE},
    {"dynamic_object_size", BK_OBJECT_SIZE},
    {"assume_aligned", BK_ALIGNED},
    {"complex", BK_COMPLEX},
    {"classify_type", BK_TYPE_CLASS},

#define LIB(name, sig) {name, BK_LIB, 0, ANY_LEN, sig},
#define LIBM(name, sig) {name, BK_LIB, 0, FLOATS, sig},
    LIB("abort", "v") LIB("exit", "vi") LIB("_exit", "vi") LIB("malloc", "pz") LIB("calloc", "pzz")
        LIB("realloc", "ppz") LIB("free", "vp")
            LIB("printf", "iS.") LIB("fprintf", "ipS.") LIB("sprintf", "isS.") LIB("snprintf", "iszS.")
                LIB("vprintf", "iSV") LIB("vfprintf", "ipSV") LIB("vsprintf", "isSV") LIB("vsnprintf", "iszSV")
                    LIB("scanf", "iS.") LIB("fscanf", "ipS.") LIB("sscanf", "iSS.") LIB("vscanf", "iSV") LIB("vsscanf", "iSSV")
                        LIB("puts", "iS") LIB("putchar", "ii") LIB("fputs", "iSp") LIB("fputc", "iip") LIB("fwrite", "zPzzp")
                            LIB("memcpy", "ppPz") LIB("memmove", "ppPz") LIB("mempcpy", "ppPz") LIB("memset", "ppiz") LIB("memcmp", "iPPz")
                                LIB("memchr", "pPiz") LIB("bcmp", "iPPz") LIB("bzero", "vpz") LIB("bcopy", "vPpz")
                                    LIB("strlen", "zS") LIB("strnlen", "zSz") LIB("strcmp", "iSS") LIB("strncmp", "iSSz")
                                        LIB("strcasecmp", "iSS") LIB("strncasecmp", "iSSz") LIB("strcpy", "ssS") LIB("strncpy", "ssSz")
                                            LIB("stpcpy", "ssS") LIB("stpncpy", "ssSz") LIB("strcat", "ssS") LIB("strncat", "ssSz") LIB("strlcpy", "zsSz") LIB("strlcat", "zsSz") LIB("memccpy", "ppPiz")
                                                LIB("strchr", "sSi") LIB("strrchr", "sSi") LIB("index", "sSi") LIB("rindex", "sSi") LIB("strstr", "sSS")
                                                    LIB("strpbrk", "sSS") LIB("strspn", "zSS") LIB("strcspn", "zSS") LIB("strdup", "sS") LIB("strndup", "sSz")
                                                        LIB("isalnum", "ii") LIB("isalpha", "ii") LIB("isblank", "ii") LIB("iscntrl", "ii") LIB("isdigit", "ii")
                                                            LIB("isgraph", "ii") LIB("islower", "ii") LIB("isprint", "ii") LIB("ispunct", "ii") LIB("isspace", "ii")
                                                                LIB("isupper", "ii") LIB("isxdigit", "ii") LIB("tolower", "ii") LIB("toupper", "ii")
                                                                    LIB("__memcpy_chk", "ppPzz") LIB("__memmove_chk", "ppPzz") LIB("__mempcpy_chk", "ppPzz") LIB("__memset_chk", "ppizz")
                                                                        LIB("__strcpy_chk", "ssSz") LIB("__stpcpy_chk", "ssSz") LIB("__strcat_chk", "ssSz") LIB("__strncpy_chk", "ssSzz")
                                                                            LIB("__stpncpy_chk", "ssSzz") LIB("__strncat_chk", "ssSzz") LIB("__strlcpy_chk", "zsSzz") LIB("__strlcat_chk", "zsSzz") LIB("__memccpy_chk", "ppPizz")
                                                                                LIB("__sprintf_chk", "isizS.") LIB("__snprintf_chk", "iszizS.") LIB("__vsprintf_chk", "isizSV")
                                                                                    LIB("__vsnprintf_chk", "iszizSV") LIB("__printf_chk", "iiS.") LIB("__fprintf_chk", "ipiS.")
                                                                                        LIB("__vprintf_chk", "iiSV") LIB("__vfprintf_chk", "ipiSV")
                                                                                            LIBM("acos", "mm") LIBM("acosh", "mm") LIBM("asin", "mm") LIBM("asinh", "mm") LIBM("atan", "mm") LIBM("atanh", "mm")
                                                                                                LIBM("cbrt", "mm") LIBM("cos", "mm") LIBM("cosh", "mm") LIBM("erf", "mm") LIBM("erfc", "mm") LIBM("exp", "mm")
                                                                                                    LIBM("exp2", "mm") LIBM("expm1", "mm") LIBM("lgamma", "mm") LIBM("log", "mm") LIBM("log10", "mm") LIBM("log1p", "mm")
                                                                                                        LIBM("log2", "mm") LIBM("logb", "mm") LIBM("roundeven", "mm") LIBM("sin", "mm") LIBM("sinh", "mm") LIBM("tan", "mm")
                                                                                                            LIBM("tanh", "mm") LIBM("tgamma", "mm") LIBM("atan2", "mmm") LIBM("pow", "mmm") LIBM("fmod", "mmm")
                                                                                                                LIBM("hypot", "mmm") LIBM("fdim", "mmm") LIBM("remainder", "mmm")
                                                                                                                    LIBM("nextafter", "mmm") LIBM("ldexp", "mmi") LIBM("scalbn", "mmi") LIBM("scalbln", "mml") LIBM("frexp", "mmI")
                                                                                                                        LIBM("modf", "mmM") LIBM("remquo", "mmmI") LIBM("ilogb", "im") LIBM("lrint", "lm") LIBM("lround", "lm")
                                                                                                                            LIBM("llrint", "Lm") LIBM("llround", "Lm") LIBM("sincos", "vmMM")
                                                                                                                                LIBM("cabs", "mc") LIBM("carg", "mc") LIBM("creal", "mc") LIBM("cimag", "mc") LIBM("conj", "cc") LIBM("cproj", "cc")
                                                                                                                                    LIBM("cexp", "cc") LIBM("clog", "cc") LIBM("csqrt", "cc") LIBM("cpow", "ccc") LIBM("csin", "cc") LIBM("ccos", "cc")
                                                                                                                                        LIBM("ctan", "cc") LIBM("csinh", "cc") LIBM("ccosh", "cc") LIBM("ctanh", "cc") LIBM("casin", "cc") LIBM("cacos", "cc")
                                                                                                                                            LIBM("catan", "cc") LIBM("casinh", "cc") LIBM("cacosh", "cc") LIBM("catanh", "cc")
#undef LIB
#undef LIBM

                                                                                                                                                {"expect", BK_ELSEWHERE},
    {"expect_with_probability", BK_ELSEWHERE},
    {"unreachable", BK_ELSEWHERE},
    {"__clear_cache", BK_ELSEWHERE},
    {"ia32_pause", BK_ELSEWHERE},
    {"trap", BK_ELSEWHERE},
    {"prefetch", BK_ELSEWHERE},
    {"return_address", BK_ELSEWHERE},
    {"constant_p", BK_ELSEWHERE},
    {"is_constant_evaluated", BK_ELSEWHERE},
    {"offsetof", BK_ELSEWHERE},
    {"alloca", BK_ELSEWHERE},
    {"addressof", BK_ELSEWHERE},
    {"source_location", BK_ELSEWHERE},
    {"FUNCTION", BK_ELSEWHERE},
    {"FILE", BK_ELSEWHERE},
    {"LINE", BK_ELSEWHERE},
    {"bit_cast", BK_ELSEWHERE},
    {"va_start", BK_ELSEWHERE},
    {"va_arg", BK_ELSEWHERE},
    {"va_copy", BK_ELSEWHERE},
    {"va_end", BK_ELSEWHERE},
    {"clz", BK_ELSEWHERE, 0, INTS},
    {"ctz", BK_ELSEWHERE, 0, INTS},
    {"popcount", BK_ELSEWHERE, 0, INTS},
    {"ffs", BK_ELSEWHERE, 0, INTS},
    {"parity", BK_ELSEWHERE, 0, INTS},
    {"bswap16", BK_ELSEWHERE},
    {"bswap32", BK_ELSEWHERE},
    {"bswap64", BK_ELSEWHERE},
    {"fabs", BK_ELSEWHERE, 0, FLOATS},
    {"sqrt", BK_ELSEWHERE, 0, FLOATS},
    {"huge_val", BK_ELSEWHERE, 0, FLOATS},
    {"inf", BK_ELSEWHERE, 0, FLOATS},
    {"nan", BK_ELSEWHERE, 0, FLOATS},
    {"nans", BK_ELSEWHERE, 0, FLOATS},
};

// [su]{add,sub,mul}{,l,ll}_overflow and {add,sub,mul}_overflow[_p]
static bool isOverflow(std::string_view n) {
  bool test = n.size() > 2 && n.substr(n.size() - 2) == "_p", typed = n.size() && (n[0] == 's' || n[0] == 'u') && n.substr(0, 4) != "sub_";
  n.remove_suffix(test ? 2 : 0);
  n.remove_prefix(typed);
  std::string_view op = n.substr(0, 3), tail = n.size() < 3 ? n : n.substr(3);
  while (typed && tail.size() && tail[0] == 'l')
    tail.remove_prefix(1);
  return (op == "add" || op == "sub" || op == "mul") && tail == "_overflow" && !(typed && test);
}

// the entry of a name and its suffix (0 none, else 1 or 2), 0 for none
struct BuiltinId {
  const CBuiltin* b = nullptr;
  u32 suffix = 0;
};
static BuiltinId builtinOf(Sym s) {
  static const char* const suffixes[][3] = {{""}, {"", "f", "l"}, {"", "l", "ll"}};
  constexpr u32 n = countof(suffixes[0]);
  static Vec<u16> byName;
  if (!byName.n)
    for (u32 i = 0; i < countof(builtins); i++)
      for (u32 k = 0; k < n && suffixes[builtins[i].suffix][k]; k++) {
        Sym x = strtab.internf("__builtin_%s%s", builtins[i].name, suffixes[builtins[i].suffix][k]);
        if (byName.n <= x)
          byName.resize(x + 1);
        byName[x] = (u16)(i * n + k + 1);
      }
  if (s >= byName.n || !byName[s])
    return {};
  u32 i = byName[s] - 1u;
  return {&builtins[i / n], i % n};
}

// of the C library's functions: C++ finds their overloads
bool cLibBuiltin(Sym s) {
  BuiltinId id = builtinOf(s);
  return id.b && (id.b->kind == BK_LIB || (id.b->sig && id.suffix == 2));
}

static Expr* bitsOf(CParser& p, Expr* x, const Loc& l) {
  Type* ut = x->ty->bits == 16 ? types.tu16 : x->ty->bits == 32 ? types.tu32
                                                                : types.tu64;
  if (x->k == EK::Float)
    return p.num(x->ival, ut, l);
  Expr* e = p.mk(EK::Call, ut, l);
  Vec<Expr*> av;
  av.push(x);
  e->builtin = BI_BITCAST;
  e->args = p.A.slice(av);
  return e;
}

// an argument as a floating-point value, a constant or a variable
Expr* CParser::fpArg(Vec<Stmt*>& ss, Type* t, const Loc& l) {
  Expr* a = rv(assignment());
  if (!t)
    t = a->ty->plain()->isFloat() ? a->ty->plain() : types.tf64;
  checkFloat128(t, l);
  return fpKeep(convert(a, t, "argument"), ss, l);
}

Expr* CParser::fpKeep(Expr* a, Vec<Stmt*>& ss, const Loc& l) {
  if (a->k == EK::Float)
    return a;
  Var* v = newVar(0, a->ty->plain(), l);
  ss.push(let(v, a, l));
  return nameOf(v, l);
}

// a class of the value x (a constant or variable) as an int; min: the
// smallest normal number of its type
Expr* CParser::fpTest(u8 what, Expr* x, const Loc& l) {
  Type *t = x->ty->plain(), *ti = tint;
  auto i = [&](Expr* e) { return cast(e, ti); };
  if (what == TEST_NAN)
    return i(binary(T_NE, x, x, l));
  if (what == TEST_ZERO)
    return i(binary(T_EQ, x, zero(t, l), l));
  if (what == TEST_INF_SIGN)
    return select(fpTest(TEST_INF, x, l), select(fpTest(TEST_SIGN, x, l), num(~0ull, ti, l), num(1, ti, l), l), num(0, ti, l), l);
  if (t->bits > 64) {
    if (what == TEST_SIGN && x->k == EK::Float)
      return num(fval(x).neg, ti, l);
    if (what == TEST_SIGN) {
      Expr* bytes = cast(addrOf(x, types.ptr(t)), types.ptr(types.tu8));
      const u32 at = T.bigEndian ? 0 : T.longDouble == RF_X87 ? 9
                                   : T.longDouble == RF_IBM   ? 7
                                                              : 15;
      return binary(T_SHR, deref(advance(bytes, num(at, tintptr(), l), false, l), l), num(7, ti, l), l);
    }
    auto both = [&](Tok op, Tok join, const Real& v) {
      return i(binary(join, binary(op == T_LT ? T_GT : op, x, fnum(-v, t, l), l), binary(op, x, fnum(v, t, l), l), l));
    };
    const RealFmt fmt = realFmt(t);
    const Real inf = Real::special(Real::Inf), min = Real::parse(fmt == RF_M68K ? "0x1p-16383" : fmt == RF_IBM ? "0x1p-969"
                                                                                                               : "0x1p-16382");
    if (what == TEST_INF)
      return both(T_EQ, T_OROR, inf);
    if (what == TEST_FINITE)
      return both(T_LT, T_ANDAND, inf);
    Expr* tiny = both(T_LT, T_ANDAND, min);
    if (what == TEST_SUBNORMAL)
      return i(binary(T_ANDAND, tiny, binary(T_NE, x, zero(t, l), l), l));
    return i(binary(T_ANDAND, both(T_LT, T_ANDAND, inf), unary(T_BANG, tiny, l), l));
  }
  Expr* b = bitsOf(*this, x, l);
  if (b->ty->bits < 32)
    b = cast(b, tuint);
  Type* ut = b->ty;
  auto k = [&](u64 v) { return num(v, ut, l); };
  auto bin = [&](Tok op, Expr* p, u64 v) { return binary(op, p, k(v), l); };
  const u64 sign = 1ull << (t->bits - 1);
  const u64 min = 1ull << (t->bits == 16 ? 10 : t->bits == 32 ? 23
                                                              : 52);
  const u64 inf = t->bits == 16 ? 0x7c00ull : t->bits == 32 ? 0x7f800000ull
                                                            : 0x7ffull << 52;
  switch (what) {
  case TEST_INF: return i(bin(T_EQ, bin(T_AMP, b, sign - 1), inf));
  case TEST_FINITE: return i(bin(T_NE, bin(T_AMP, b, inf), inf));
  case TEST_NORMAL: return i(bin(T_LT, bin(T_MINUS, bin(T_AMP, b, sign - 1), min), inf - min));
  case TEST_SUBNORMAL: return i(bin(T_LT, bin(T_MINUS, bin(T_AMP, b, sign - 1), 1), min - 1));
  default: return i(bin(T_SHR, b, t->bits - 1));
  }
}

// glibc's __isnan, __isnanf and others, by name: the call, as an int
Expr* CParser::fpClassFn(std::string_view s, const Loc& l) {
  static const struct {
    const char* name;
    u8 what;
  } fns[] = {{"__isnan", TEST_NAN}, {"__isinf", TEST_INF_SIGN}, {"__isfinite", TEST_FINITE}, {"__finite", TEST_FINITE}, {"__signbit", TEST_SIGN}};
  Type* t = types.tf64;
  if (s.back() == 'f' && s != "__isinf")
    s.remove_suffix(1), t = types.tf32;
  for (auto& f : fns)
    if (s == f.name) {
      at++;
      expect(T_LPAREN);
      Vec<Stmt*> ss;
      Expr* x = fpArg(ss, t, l);
      expect(T_RPAREN);
      Expr* e = fpTest(f.what, x, l);
      return ss.n ? seq(ss, e) : e;
    }
  return nullptr;
}

// the ones, or the zeros above or below them, of a value of any integer type; other
// (or null) where there is no one
Expr* CParser::bitCount(u8 what, Expr* a, Expr* other, const Loc& l) {
  Type *ti = tint, *t = a->ty->plain();
  if (!isInt(t) && !wideOf(t))
    cError(a->loc, "%s is no integer", tn(t));
  Vec<Stmt*> ss;
  u32 bits = wideOf(t) ? 128 : t->kind == Type::Bool ? 1
                                                     : t->bits;
  Words w{};
  Type* ut = bits <= 32 ? types.tu32 : types.tu64;
  if (bits == 128) {
    w = wideWords(a, ss);
  } else {
    // (its extension taken off)
    Type* own = bits == 1 ? t : bits == 8 ? types.tu8
                            : bits == 16  ? types.tu16
                                          : ut;
    a = kept(cast(cast(a, own), ut), ss);
  }
  auto count = [&](Expr* x) {
    if (x->k == EK::Int && (x->ival || what == COUNT_ONES))
      return num((u64)(what == COUNT_ONES ? __builtin_popcountll(x->ival) : what == COUNT_TRAIL ? __builtin_ctzll(x->ival)
                                                                                                : (int)__builtin_clzll(x->ival) - (64 - (int)ut->bits)),
                 ti, l);
    Expr* e = mk(EK::Call, ut, l);
    Vec<Expr*> av;
    av.push(x);
    e->builtin = what == COUNT_ONES ? BI_POPCOUNT : what == COUNT_LEAD ? BI_CLZ
                                                                       : BI_CTZ;
    e->noOvf = what != COUNT_ONES;
    e->args = A.slice(av);
    return cast(e, ti);
  };
  auto of = [&](Expr* e) { return A.make<Expr>(*e); };
  Expr *n, *some;
  if (bits < 128) {
    n = count(a);
    if (what == COUNT_LEAD && bits < 32)
      n = binary(T_MINUS, n, num(32 - bits, ti, l), l);
    some = a;
  } else if (what == COUNT_ONES) {
    n = binary(T_PLUS, count(of(w.lo)), count(of(w.hi)), l);
    some = nullptr;
  } else {
    Expr *first = what == COUNT_LEAD ? w.hi : w.lo, *then = what == COUNT_LEAD ? w.lo : w.hi;
    n = select(of(first), count(of(first)), binary(T_PLUS, count(of(then)), num(64, ti, l), l), l);
    some = binary(T_PIPE, of(w.lo), of(w.hi), l);
  }
  if (other) {
    // (evaluated in any case)
    other = kept(convert(other, ti, "argument"), ss);
    n = select(some, n, other, l);
  }
  return ss.n ? seq(ss, n) : n;
}

// va_arg(ap, ty): the next argument of '...' where abiSignature() places one of its
// type, from the registers' save area or the stack (VaDesc)
Expr* CParser::vaArg(Expr* ap, Type* ty, const Loc& l) {
  const bool vec = hasVec(ty);
  if (vec && !vecAbi())
    cError(l, "'va_arg' of %s is not supported yet", tn(ty));
  Type *pu8 = types.ptr(types.tu8), *ut = tuintptr();
  Vec<Stmt*> ss;
  auto let_ = [&](Type* t, Expr* e) {
    Var* v = newVar(0, t, l);
    ss.push(let(v, e, l));
    return nameOf(v, l);
  };
  auto k = [&](i64 v, Type* t) { return num((u64)v, t, l); };
  auto plus = [&](Expr* p, Expr* n) { return advance(cast(p, pu8), n, false, l); };
  auto set = [&](Expr* to, Expr* v) { return exprStmt(assign(to, v, l)); };
  auto block = [&](Vec<Stmt*>& v) {
    Stmt* b = mkS(SK::Block, l);
    b->body = A.slice(v);
    return b;
  };
  Expr *p = let_(ap->ty, ap), *at_ = let_(pu8, nullptr);
  at_->var->mut = true;
  // the next argument on the stack, whose address is in 'next'
  auto fromStack = [&](Vec<Stmt*>& out, Expr* next, u64 size, u32 word, u32 align) {
    Expr* from = cast(next, pu8);
    if (align > word)
      from = cast(binary(T_AMP, binary(T_PLUS, cast(from, ut), k(align - 1, ut), l), k(-(i64)align, ut), l), pu8);
    out.push(set(at_, from));
    out.push(set(next, cast(plus(at_, k((i64)alignUp(size, word), ut)), next->ty)));
  };
  auto result = [&] { return seq(ss, deref(retype(at_, types.ptr(ty)), l)); };
  if (Type* ce = T.cc == CC_ALPHA ? complexElemOf(ty) : nullptr; ce && ce->bits <= 64) {
    // two arguments, floats by reference (varArgs)
    Var* v = newVar(0, ty->plain(), l);
    v->mem = true;
    ss.push(let(v, nullptr, l));
    const bool ref = ce->isFloat() && ce->bits == 32;
    for (u32 j = 0; j < 2; j++) {
      Expr* x = vaArg(p, ref ? types.ptr(ce) : ce->isInt() && ce->bits < tint->bits ? tint
                                                                                    : ce,
                      l);
      ss.push(store(field(nameOf(v, l), ce, j * ce->size(), l), cast(ref ? deref(x, l) : x, ce)));
    }
    return seq(ss, nameOf(v, l));
  }
  AbiPart part;
  Vec<ArgLoc> locs;
  u32 natAlign = ty->plain() == tldouble && T.longDouble == RF_IBM ? 8 : (u32)ty->align();
  if (ty->kind == Type::Struct) {
    IRModule m;
    m.cc = T.cc;
    m.wordBits = T.wordBits();
    m.bigEndian = T.bigEndian;
    AbiSig sig;
    Vec<AbiArg> args;
    AbiArg& a = args.add();
    abiAggregate(ty->plain(), T.cc, a);
    a.dots = vaD->words || T.cc == CC_SYSV_X64;
    if (T.cc == CC_SYSV_X64)
      m.vec = T.vec;
    natAlign = T.cc == CC_AAPCS64 || T.cc == CC_AAPCS32 ? a.natAlign : a.align;
    abiSignature(m, args, AbiArg(), sig, true);
    part = std::move(sig.params[0]);
    locs = std::move(sig.locs);
  }
  if (part.indirect || ((T.cc == CC_SPARC32 || T.cc == CC_ALPHA || (T.cc >= CC_ILP32D && T.cc <= CC_ILP32)) && ty->plain() == tldouble && ty->bits > 64)) {
    ss.push(set(at_, cast(vaArg(p, types.ptr(ty), l), pu8)));
    return result();
  }
  if (T.cc == CC_PA32) {
    // words growing down from *p, narrower values at the end of theirs
    const u32 size = (u32)ty->size(), all = size > 4 ? 8 : 4;
    Expr* next = deref(p, l);
    ss.push(set(next, cast(binary(T_AMP, binary(T_MINUS, cast(next, ut), k(all, ut), l), k(-(i64)all, ut), l), next->ty)));
    ss.push(set(at_, plus(cast(next, pu8), k(all - size, ut))));
    return result();
  }
  if (!tvaTag) {
    // an array of words, on big endian narrower scalars at the end of theirs
    const u32 word = T.cc == CC_AVR ? 1 : T.wordBits() / 8, size = (u32)ty->size(), np = part.pieces.n;
    const bool halves = np > 1 && part.pieces[1].off < word,  // ELFv2: the parts of a _Complex
        words = T.cc == CC_SPARC32 && size > word;            // not aligned to their pair
    if (T.cc == CC_PA64 && size > word)
      natAlign = 16;
    fromStack(ss, deref(p, l), halves ? np * word : size, word, vec && T.cc == CC_I386 && !T.pe && natAlign >= 16 ? natAlign : std::min(natAlign, (u32)vaD->align));
    if (T.bigEndian && size < word && (!np || part.pieces[0].shift || (T.cc == CC_AVR32 && part.pieces[0].size < word)))
      ss.push(set(at_, plus(at_, k(word - size, ut))));
    if (halves || words) {
      Var* v = newVar(0, ty->plain(), l);
      v->mem = true;
      ss.push(let(v, nullptr, l));
      Expr* to = cast(addrOf(nameOf(v, l), types.ptr(ty->plain())), pu8);
      const u32 step = halves ? part.pieces[1].off : word;
      Type* t = types.ptr(step == 1 ? types.tu8 : step == 2 ? types.tu16
                                                            : types.tu32);
      for (u32 j = 0; j < (halves ? np : size / word); j++)
        ss.push(store(deref(retype(plus(to, k(step * j, ut)), t), l),
                      deref(retype(plus(at_, k(j * word + (T.bigEndian ? word - step : 0), ut)), t), l)));
      ss.push(set(at_, to));
    }
    return result();
  }
  auto ap_ = [&](u32 i) { return field(p, tvaTag->sd->fields[i].ty, tvaTag->sd->fields[i].off, l); };
  if (T.cc == CC_ALPHA) {
    // a float below 48 bytes in the area under the integers'
    Expr *off = ap_(1), *o = let_(ut, cast(off, ut));
    if (ty->isFloat())
      o = binary(T_MINUS, o, binary(T_STAR, cast(binary(T_LT, o, k(48, ut), l), ut), k(48, ut), l), l);
    ss.push(set(at_, plus(cast(ap_(0), pu8), o)));
    ss.push(set(off, cast(binary(T_PLUS, off, k((i64)alignUp(ty->size(), 8), tint), l), tint)));
    return result();
  }
  if (T.cc == CC_PPC32) {
    // words in r3 to r10, a pair in an odd one and the next, then doubles in f1 to f8;
    // structures by a pointer
    const bool f = ty->isFloat();
    const u32 size = (u32)alignUp(ty->size(), 4), step = f ? 8 : 4, n = size / step;
    Expr *used = ap_(f), *next = cast(used, ut);
    if (!f && n == 2)
      next = binary(T_AMP, binary(T_PLUS, next, k(1, ut), l), k(-2, ut), l);
    next = let_(ut, next);
    auto count = [&](Expr* c) { return set(used, cast(c, types.tu8)); };
    Vec<Stmt*> reg, stack;
    reg.push(set(at_, plus(ap_(3), binary(T_PLUS, binary(T_STAR, next, k(step, ut), l), k(f ? 32 : 0, ut), l))));
    reg.push(count(binary(T_PLUS, next, k(n, ut), l)));
    stack.push(count(k(8, ut)));
    fromStack(stack, ap_(2), size, 4, f || n == 2 ? 8 : 4);
    Stmt* s = mkS(SK::If, l);
    s->e = isTrue(binary(T_LE, next, k(8 - (i64)n, ut), l));
    s->then_ = block(reg);
    s->else_ = block(stack);
    ss.push(s);
    return result();
  }
  if (T.cc == CC_I860) {
    // the next words of its kind, a pair from an even one, structures on the stack
    const bool f = ty->isFloat(), mem = ty->kind == Type::Struct;
    const u32 size = (u32)alignUp(ty->size(), 4), n = size / 4, align = mem ? std::min(std::max(natAlign, 4u), 16u) : size;
    Vec<Stmt*> stack;
    fromStack(stack, ap_(3), size, 4, align);
    if (mem) {
      for (Stmt* s : stack)
        ss.push(s);
      return result();
    }
    Expr *used = ap_(f), *next = cast(used, ut);
    if (n == 2 && f)
      next = binary(T_AMP, binary(T_PLUS, next, k(1, ut), l), k(-2, ut), l);
    next = let_(ut, next);
    ss.push(set(used, cast(binary(T_PLUS, next, k(n, ut), l), used->ty)));
    Vec<Stmt*> reg;
    reg.push(set(at_, plus(ap_(2), binary(T_PLUS, binary(T_STAR, next, k(4, ut), l), k(f ? 0 : 32, ut), l))));
    Stmt* s = mkS(SK::If, l);
    s->e = isTrue(binary(T_LE, next, k((f ? 8 : 12) - (i64)n, ut), l));
    s->then_ = block(reg);
    s->else_ = block(stack);
    ss.push(s);
    return result();
  }
  if (T.cc == CC_SH4) {
    // the next of its kind, doubles from an even register, where all of it is saved, else on the stack
    const bool f = locs.n ? locs[0].fp : ty->isFloat(), single = f && (part.pieces.n ? part.pieces[0].size : ty->size()) == 4;
    const u32 size = (u32)alignUp(ty->size(), 4);
    Expr *used = ap_(f ? 2 : 0), *next = cast(used, ut);
    if (f && !single)
      next = binary(T_AMP, binary(T_PLUS, next, k(7, ut), l), k(-8, ut), l);
    next = let_(ut, next);
    Vec<Stmt*> reg, stack;
    reg.push(set(used, cast(binary(T_PLUS, next, k(size, ut), l), used->ty)));
    if (single && size == 8) {
      // a _Complex float: sh4Complex's registers, saved as halves of doubles
      Var* v = newVar(0, ty->plain(), l);
      v->mem = true;
      ss.push(let(v, nullptr, l));
      Expr *to = cast(addrOf(nameOf(v, l), types.ptr(ty->plain())), pu8), *odd = let_(ut, binary(T_AMP, next, k(4, ut), l));
      Type* pf = types.ptr(types.tf32);
      reg.push(store(deref(retype(to, pf), l), deref(cast(binary(T_PLUS, next, binary(T_CARET, odd, k(4, ut), l), l), pf), l)));
      reg.push(store(deref(retype(plus(to, k(4, ut)), pf), l), deref(cast(binary(T_PLUS, next, odd, l), pf), l)));
      reg.push(set(at_, to));
    } else {
      reg.push(set(at_, cast(next, pu8)));
    }
    fromStack(stack, ap_(4), size, 4, 4);
    Stmt* s = mkS(SK::If, l);
    s->e = isTrue(binary(T_LE, binary(T_PLUS, next, k(size, ut), l), cast(ap_(f ? 3 : 1), ut), l));
    s->then_ = block(reg);
    s->else_ = block(stack);
    ss.push(s);
    return result();
  }
  const bool arm = T.cc == CC_AAPCS64;
  // the registers it takes
  AbiPiece one{(u8)(ty->isFloat() ? IT_F64 : IT_W), (u8)(ty->isFloat() ? ty->size() : 8), false, 0, 0};
  u32 align = 8;
  bool memory = ty->plain() == tldouble && ty->bits > 64;
  if (memory)
    align = 16;
  memory &= !arm;
  if (ty->kind != Type::Struct) {
    part.pieces.push(one);
  } else {
    for (const ArgLoc& a : locs)
      memory |= a.stack;
    align = natAlign;
  }
  u32 n[2] = {};  // integer and float registers
  // the upper half of a long double is in the register of the lower
  auto inFloat = [&](u32 j) { return locs.n ? locs[j].fp : isFloatTy(part.pieces[j].ty); };
  auto upper = [&](u32 j) { return locs.n && locs[j].high; };
  for (u32 j = 0; j < part.pieces.n; j++)
    n[inFloat(j)] += !upper(j);
  const u32 step[2] = {8, 16}, regs[2] = {arm ? 8u : 6u, 8};
  u64 size = ty->size();
  Vec<Stmt*> reg, stack;
  fromStack(stack, ap_(arm ? 0 : 2), size, 8, align < 8 ? 8 : arm && align > 16 ? 16
                                                                                : align);
  if (memory || !part.pieces.n) {
    for (Stmt* s : stack)
      ss.push(s);
    return result();
  }
  // the offset of the next register of each kind (AArch64: from the end of the save area, below 0)
  Expr *off[2] = {}, *fits = nullptr;
  for (u32 f = 0; f < 2; f++) {
    if (!n[f])
      continue;
    Expr* o = ap_(arm ? 3 + f : f);
    Type* ot = o->ty->plain();
    Expr* from = o;
    if (arm && !f && align >= 16)
      from = binary(T_AMP, binary(T_PLUS, o, k(15, ot), l), k(-16, ot), l);
    off[f] = let_(ot, from);
    Expr *next = binary(T_PLUS, off[f], k(n[f] * step[f], ot), l), *in;
    if (arm) {
      in = binary(T_LT, o, k(0, ot), l);
      if (n[f] > 1) {
        // one that does not fit takes the rest of them
        Stmt* s = mkS(SK::If, l);
        s->e = isTrue(in);
        s->then_ = set(o, next);
        ss.push(s);
        in = binary(T_LE, next, k(0, ot), l);
      } else {
        reg.push(set(o, next));
      }
    } else {
      in = binary(T_LE, off[f], k((f ? regs[0] * step[0] : 0) + (regs[f] - n[f]) * step[f], ot), l);
      reg.push(set(o, next));
    }
    fits = fits ? binary(T_ANDAND, fits, in, l) : in;
  }
  auto saved = [&](u32 f, u32 i) { return plus(ap_(arm ? 1 + f : 3), binary(T_PLUS, off[f], k(i * step[f], off[f]->ty->plain()), l)); };
  if (!n[0] ? n[1] == 1 : !n[1]) {
    reg.push(set(at_, saved(!n[0], 0)));
  } else {
    // together in memory
    Var* v = newVar(0, ty->plain(), l);
    v->mem = true;
    ss.push(let(v, nullptr, l));
    Expr* to = cast(addrOf(nameOf(v, l), types.ptr(ty->plain())), pu8);
    u32 i[2] = {};
    for (u32 j = 0; j < part.pieces.n; j++) {
      const AbiPiece& x = part.pieces[j];
      bool f = inFloat(j), up = upper(j);
      Expr* from = up ? plus(saved(f, i[f] - 1), k(8, ut)) : saved(f, i[f]);
      Type* t = x.ty == IT_F32 ? types.tf32 : x.ty == IT_F64 ? types.tf64
                                                             : types.tu64;
      if (x.off + t->size() <= size) {
        reg.push(store(deref(retype(plus(to, k(x.off, ut)), types.ptr(t)), l), deref(retype(from, types.ptr(t)), l)));
      } else {
        // the last word of an aggregate that ends within it
        for (u32 b = x.off; b < size; b++)
          reg.push(store(deref(plus(to, k(b, ut)), l), deref(plus(from, k(b - x.off, ut)), l)));
      }
      i[f] += !up;
    }
    reg.push(set(at_, to));
  }
  Stmt* s = mkS(SK::If, l);
  s->e = isTrue(fits);
  s->then_ = block(reg);
  s->else_ = block(stack);
  ss.push(s);
  return result();
}

// x to the power of the int n by squaring, 1 / it where n is negative
Expr* CParser::powi(Type* t, const Loc& l) {
  Vec<Stmt*> ss, loop;
  Var* x = newVar(0, t, l);
  ss.push(let(x, convert(assignment(), t, "argument"), l));
  expect(T_COMMA);
  Var *n = newVar(0, tint, l), *u = newVar(0, tuint, l), *y = newVar(0, t, l);
  ss.push(let(n, convert(assignment(), tint, "argument"), l));
  auto of = [&](Var* v) { return nameOf(v, l); };
  auto k = [&](u64 v) { return num(v, tuint, l); };
  Expr* one = fnum(Real::of(1.0), t, l);
  Expr* neg = binary(T_LT, of(n), num(0, tint, l), l);
  Expr* un = cast(of(n), tuint);
  ss.push(let(u, select(neg, unary(T_MINUS, un, l), un, l), l));
  auto odd = [&] { return binary(T_AMP, of(u), k(1), l); };
  ss.push(let(y, select(odd(), of(x), one, l), l));
  Stmt *w = mkS(SK::While, l), *mul = mkS(SK::If, l), *body = mkS(SK::Block, l);
  ss.push(store(of(u), binary(T_SHR, of(u), k(1), l)));
  w->e = isTrue(of(u));
  loop.push(store(of(x), binary(T_STAR, of(x), of(x), l)));
  mul->e = isTrue(odd());
  mul->then_ = store(of(y), binary(T_STAR, of(y), of(x), l));
  loop.push(mul);
  loop.push(store(of(u), binary(T_SHR, of(u), k(1), l)));
  body->body = A.slice(loop);
  w->then_ = body;
  ss.push(w);
  return seq(ss, select(binary(T_LT, of(n), num(0, tint, l), l), binary(T_SLASH, one, of(y), l), of(y), l));
}

// __builtin_object_size: the bytes from p to the end of its object, or with 'part'
// of the member or element's array it is in; false where the declarations do not tell
bool CParser::bytesLeft(Expr* p, bool part, u64& left) {
  while (p->k == EK::Cast && isPtr(p->ty) && isPtr(p->a->ty))
    p = p->a;
  if (p->k == EK::Str) {
    left = strtab.len(p->sym) + 1;
    return true;
  }
  if (p->k != EK::AddrOf)
    return false;
  i64 off = 0;
  for (Expr* e = p->a;; e = e->a) {
    Type* t = e->ty->plain();
    // an array at the end of a struct may be longer
    bool whole = e->k == EK::Name || (part && e->k == EK::Field && t->size() && e->ival + t->size() < (isPtr(e->a->ty) ? e->a->ty->elem : e->a->ty)->size());
    if (whole) {
      Type* last = t;
      while (last->kind == Type::Struct && last->sd->fields.n)
        last = last->sd->fields[last->sd->fields.n - 1].ty->plain();
      if (e->k == EK::Name && (e->fn || !complete(t) || isVla(t) || (last->kind == Type::Array && !last->len)))
        return false;
      left = off < 0 || (u64)off > t->size() ? 0 : t->size() - (u64)off;
      return true;
    }
    i64 i;
    if (e->k == EK::Field && !isBits(e))
      off += (i64)e->ival;
    else if (e->k == EK::Index && evalInt(e->b, i))
      off += i * (i64)t->size();
    else
      return false;
    if (isPtr(e->a->ty)) {
      u64 rest;
      if (!bytesLeft(e->a, part, rest))
        return false;
      left = off < 0 || (u64)off > rest ? 0 : rest - (u64)off;
      return true;
    }
  }
}

// the function of the C library that a builtin stands for
Expr* CParser::libFn(Sym name, const char* sig, Type* ft, const Loc& l) {
  // the program's own declaration
  if (Ent* ge = get(names, name); ge && ge->k == Ent::Func_ && ge->fn->pub)
    return use(ge, name, l);
  auto type = [&](char c) -> Type* {
    switch (c) {
    case 'v': return types.tvoid;
    case 'l': return tlong;
    case 'L': return tllong;
    case 'z': return tuintptr();
    case 'p': return types.ptr(types.tvoid);
    case 'P': return types.ptr(types.constOf(types.tvoid));
    case 's': return types.ptr(tchar);
    case 'S': return types.ptr(types.constOf(tchar));
    case 'V': return tvalist->kind == Type::Array ? types.ptr(tvalist->elem) : tvalist;
    case 'I': return types.ptr(tint);
    case 'm': return ft;
    case 'M': return types.ptr(ft);
    case 'c': return complexType(ft, l);
    case '.': return tdots;
    default: return tint;
    }
  };
  Extern* x = ext(name);
  if (!x->fn) {
    Vec<Type*> ps;
    for (const char* c = sig + 1; *c; c++)
      ps.push(type(*c));
    Func* f = x->fn = A.make<Func>();
    f->name = name;
    f->loc = l;
    f->pub = true;
    f->ty = types.fn(type(sig[0]), ps);
    f->ret = f->ty->elem;
  }
  if (!x->used)
    x->useLoc = l;
  x->used = true;
  addFunc(x->fn);
  Expr* e = mk(EK::Name, x->fn->ty, l);
  e->fn = x->fn;
  return e;
}

// a call of a checked function (__memcpy_chk) whose object has an unknown size,
// or bytes enough for a constant length, calls the plain one
Expr* CParser::unchecked(Expr* f, Vec<Expr*>& args, const Loc& l) {
  std::string_view n = S(f->fn->name), pre = "__", post = "_chk";
  if (n.size() <= pre.size() + post.size() || n.substr(0, pre.size()) != pre || n.substr(n.size() - post.size()) != post)
    return f;
  n = n.substr(pre.size(), n.size() - pre.size() - post.size());
  const CBuiltin* b = builtinOf(strtab.internf("__builtin_%.*s", (int)n.size(), n.data())).b;
  i64 size, len;
  std::string_view sig = b && b->sig ? b->sig : "";
  if (!b || b->kind != BK_LIB || sig.size() != args.n || (!sig.empty() && sig.back() == '.') || !evalInt(args[args.n - 1], size))
    return f;
  u64 mask = ~0ull >> (64 - tuintptr()->bits);
  bool fits = n.substr(0, 3) == "mem" && args.n == 4 && evalInt(args[2], len) && ((u64)len & mask) <= ((u64)size & mask);
  if (!fits && ((u64)size & mask) != mask)
    return f;
  args.pop();
  return libFn(strtab.intern(n), b->sig, nullptr, l);
}

// __builtin_riscv_NAME and NAME_32, NAME_64: one instruction, of the scalar bit manipulation and cryptography extensions
static bool riscvBuiltinOp(const ::Target& T, std::string_view n, u32& op, u32& sources, u32& last, bool& word) {
  constexpr std::string_view pre = "__builtin_riscv_";
  if ((T.cc != CC_LP64D && T.cc != CC_ILP32D && T.cc != CC_ILP32F && T.cc != CC_ILP32) || n.substr(0, pre.size()) != pre)
    return false;
  n.remove_prefix(pre.size());
  const bool w64 = T.wordBits() == 64;
  word = false;
  if (n.size() > 3 && (n.substr(n.size() - 3) == "_64" || n.substr(n.size() - 3) == "_32")) {
    word = w64 && n.back() == '2';
    if (!w64 && n.back() == '4')
      return false;
    n.remove_suffix(3);
  }
  // of 32 bits on a 64-bit processor: the lower halves, clmulh the upper one of clmul's
  if (word && n != "orc_b" && n != "brev8" && n != "clmul")
    n = n == "clz" ? "clzw" : n == "ctz"  ? "ctzw"
                          : n == "cpop"   ? "cpopw"
                          : n == "rol"    ? "rolw"
                          : n == "ror"    ? "rorw"
                          : n == "clmulh" ? "clmul"
                                          : "";
  return riscvOp(n, w64, op, sources, last);
}

Expr* CParser::riscvBuiltin(Sym s, const Loc& l) {
  u32 op, sources, last;
  bool word;
  if (!riscvBuiltinOp(T, S(s), op, sources, last, word))
    return nullptr;
  at += 2;
  // sha256, sm3, sm4: 32 bits
  const std::string_view name = S(s);
  const bool upper = word && name.find("_clmulh") != std::string_view::npos;
  word |= name.find("_sha256") != std::string_view::npos || name.find("_sm") != std::string_view::npos;
  Type* t = word && !upper ? types.tu32 : unitType(tlong);
  constexpr u32 A0 = 10;
  Vec<AsmOp> outs, ins;
  Vec<Stmt*> ss;
  for (u32 k = 0; k < sources; k++) {
    if (k)
      expect(T_COMMA);
    ins.push(AsmOp{0, l, nameOf(wideVar(cast(convert(assignment(), word ? types.tu32 : t, "argument"), t), ss), l), A0 + k});
  }
  if (last) {  // the number of a byte or round
    expect(T_COMMA);
    i64 v;
    if (!evalInt(assignment(), v) || v < 0 || v > last)
      cError(l, "the last argument of '%s' has to be a constant from 0 to %u", S(s), last);
    op |= (u32)v << (sources == 2 ? 30 : 20);
  }
  expect(T_RPAREN);
  Var* r = newVar(0, t, l);
  ss.push(let(r, nullptr, l));
  outs.push(AsmOp{0, l, nameOf(r, l), A0});
  Vec<AsmCode> code;
  op |= A0 << 7 | A0 << 15 | (sources == 2 ? (A0 + 1) << 20 : 0);
  for (u32 k = 0; k < 4; k++)
    code.push(AsmCode{nullptr, op >> 8 * k & 255});
  AsmStmt* a = A.make<AsmStmt>();
  a->code = A.slice(code);
  a->outs = A.slice(outs);
  a->ins = A.slice(ins);
  Stmt* st = mkS(SK::Asm, l);
  st->asm_ = a;
  ss.push(st);
  return seq(ss, upper ? cast(binary(T_SHR, nameOf(r, l), num(32, tint, l), l), types.tu32) : nameOf(r, l));
}

// at a name with '(': the call of a builtin, only the function of one of the C
// library's, null for another name
Expr* CParser::builtin(Sym s, const Loc& l) {
  BuiltinId id = builtinOf(s);
  const CBuiltin* b = id.b;
  if (!b)
    return riscvBuiltin(s, l);
  if (b->kind == BK_ELSEWHERE)
    return nullptr;
  Sym raw = strtab.intern(std::string_view(S(s)).substr(std::string_view("__builtin_").size()));
  Type *ti = tint, *none = nullptr;
  Type* ft = b->suffix != FLOATS || !id.suffix ? types.tf64 : id.suffix == 1 ? types.tf32
                                                                             : tldouble;
  // of the FLOATS kinds that take any type without a suffix
  Type* own = b->suffix == FLOATS && id.suffix ? ft : none;
  if (b->kind == BK_LIB || (b->sig && ft->bits > 64 && b->kind != BK_COPYSIGN)) {
    at++;
    return libFn(raw, b->sig, ft, l);
  }
  at += 2;
  Vec<Stmt*> ss;
  auto end = [&](Expr* e) {
    expect(T_RPAREN);
    return ss.n ? seq(ss, e) : e;
  };
  auto call = [&](u8 bi, Type* t, std::initializer_list<Expr*> args) {
    Vec<Expr*> av;
    for (Expr* a : args)
      av.push(a);
    Expr* e = mk(EK::Call, t, l);
    e->builtin = bi;
    e->args = A.slice(av);
    return e;
  };
  switch (b->kind) {
  case BK_VEC: return end(vecBuiltin(b->arg, l));
  // SSE4.2's crc32, of a value of b->arg bits
  case BK_CRC: {
    auto number = [&](Type* t) {
      Expr* e = rv(assignment());
      if (Type* et = e->ty->plain(); !isInt(et) && !et->isFloat())
        cError(e->loc, "%s is no integer", tn(et));
      return cast(e, t);
    };
    Expr* crc = number(types.tu32);
    expect(T_COMMA);
    Type* t = b->arg == 8 ? types.tu8 : b->arg == 16 ? types.tu16
                                    : b->arg == 32   ? types.tu32
                                                     : types.tu64;
    Expr* v = number(t);
    return end(cast(call(BI_CRC32C, types.tu32, {crc, v}), b->arg == 64 ? types.tu64 : types.tu32));
  }
  // of a scalar or a vector's lanes: without errno
  case BK_SQRT: {
    Expr* a = rv(assignment());
    if (Type* et = vecElemOf(a->ty); et && et->isFloat())
      return end(vecSqrt(a, l));
    if (!a->ty->plain()->isFloat())
      cError(a->loc, "%s is no floating-point type", tn(a->ty));
    return end(call(BI_SQRT, a->ty->plain(), {a}));
  }
  case BK_COUNT: {
    Expr *a = rv(assignment()), *other = nullptr;
    if (b->arg != COUNT_ONES && accept(T_COMMA))
      other = assignment();
    return end(bitCount(b->arg, a, other, l));
  }
  case BK_CLRSB: {
    // the copies of the sign bit are zeros of x ^ sign, with a one below them
    Type* t = !id.suffix ? ti : id.suffix == 1 ? tlong
                                               : types.ti64;
    Type* ut = unitType(t);
    Expr* x = nameOf(wideVar(convert(assignment(), t, "argument"), ss), l);
    Expr* d = cast(binary(T_CARET, x, binary(T_SHR, x, num(t->bits - 1, ti, l), l), l), ut);
    d = binary(T_PIPE, binary(T_SHL, d, num(1, ti, l), l), num(1, ut, l), l);
    return end(bitCount(COUNT_LEAD, d, nullptr, l));
  }
  case BK_ABS: {
    Expr* a = convert(assignment(), !b->arg ? ti : b->arg == 1 ? tlong
                                                               : tllong,
                      "argument");
    if (a->k == EK::Int)
      return end((i64)a->ival < 0 ? unary(T_MINUS, a, l) : a);
    return end(call(BI_ABS, a->ty->plain(), {a}));
  }
  case BK_TEST: return end(fpTest(b->arg, fpArg(ss, own, l), l));
  case BK_CLASSIFY: {
    Expr* c[5];  // nan, infinite, normal, subnormal, zero
    for (Expr*& x : c) {
      x = convert(assignment(), ti, "argument");
      expect(T_COMMA);
    }
    Expr* x = fpArg(ss, nullptr, l);
    Expr* e = select(fpTest(TEST_ZERO, x, l), c[4], select(fpTest(TEST_NORMAL, x, l), c[2], select(fpTest(TEST_NAN, x, l), c[0], select(fpTest(TEST_INF, x, l), c[1], c[3], l), l), l), l);
    return end(e);
  }
  case BK_COMPARE: {
    Expr* a = rv(assignment());
    expect(T_COMMA);
    Expr* c = rv(assignment());
    if (!a->ty->isNum() || !c->ty->isNum() || !(a->ty->isFloat() || c->ty->isFloat()))
      cError(l, "no floating-point comparison of %s and %s", tn(a->ty), tn(c->ty));
    Type* t = common(a->ty, c->ty);
    a = fpKeep(cast(a, t), ss, l), c = fpKeep(cast(c, t), ss, l);
    Expr* e = !b->arg          ? binary(T_OROR, fpTest(TEST_NAN, a, l), fpTest(TEST_NAN, c, l), l)
              : b->arg == T_NE ? binary(T_OROR, binary(T_LT, a, c, l), binary(T_GT, a, c, l), l)
                               : binary((Tok)b->arg, a, c, l);
    return end(cast(e, ti));
  }
  case BK_ROUND: {
    Expr* a = convert(assignment(), ft, "argument");
    if (a->k == EK::Float && b->arg != FR_EVEN) {
      double v = decodeFloat(ft->bits == 32 ? IT_F32 : IT_F64, a->ival);
      return end(fnum(Real::of(b->arg == FR_TRUNC ? trunc(v) : b->arg == FR_FLOOR ? floor(v)
                                                           : b->arg == FR_CEIL    ? ceil(v)
                                                                                  : round(v)),
                      ft, l));
    }
    return end(call(BI_FROUND, ft, {a, num(b->arg, ti, l)}));
  }
  case BK_FMA: {
    Expr* a[3];
    for (Expr*& x : a) {
      if (&x != a)
        expect(T_COMMA);
      x = convert(assignment(), ft, "argument");
    }
    return end(call(BI_FMA, ft, {a[0], a[1], a[2]}));
  }
  case BK_FMINMAX: {
    Expr* a = convert(assignment(), ft, "argument");
    expect(T_COMMA);
    Expr* c = convert(assignment(), ft, "argument");
    return end(call(b->arg & 4 ? BI_MAX : BI_MIN, ft, {a, c, num(b->arg & 3, ti, l)}));
  }
  case BK_COPYSIGN: {
    if (ft == tldouble) {
      Expr* x = fpArg(ss, ft, l);
      expect(T_COMMA);
      Expr* y = fpArg(ss, ft, l);
      return end(select(binary(T_NE, fpTest(TEST_SIGN, x, l), fpTest(TEST_SIGN, y, l), l), unary(T_MINUS, x, l), x, l));
    }
    Expr* x = convert(assignment(), ft, "argument");
    expect(T_COMMA);
    Expr *y = convert(assignment(), ft, "argument"), *xb = bitsOf(*this, x, l), *yb = bitsOf(*this, y, l);
    Type* ut = xb->ty;
    Expr* sign = num(1ull << (ut->bits - 1), ut, l);
    Expr* r = binary(T_PIPE, binary(T_AMP, xb, unary(T_TILDE, sign, l), l), binary(T_AMP, yb, sign, l), l);
    if (r->k == EK::Int) {
      Expr* e = fnum(Real(), ft, l);
      e->ival = r->ival;
      return end(e);
    }
    return end(call(BI_BITCAST, ft, {r}));
  }
  case BK_POWI: return end(powi(ft, l));
  case BK_OBJECT_SIZE: {
    unevalDepth++;
    Expr* p = rv(assignment());
    unevalDepth--;
    expect(T_COMMA);
    i64 mode = constInt("the kind of object size");
    u64 left = 0;
    if (!isPtr(p->ty) || mode < 0 || mode > 3)
      cError(l, "expected a pointer and a kind from 0 to 3");
    if (!bytesLeft(p, mode & 1, left))
      left = mode & 2 ? 0 : ~0ull;
    return end(num(left, tuintptr(), l));
  }
  case BK_ALIGNED: {
    Expr* p = convert(assignment(), types.ptr(types.constOf(types.tvoid)), "argument");
    while (accept(T_COMMA))
      ss.push(effect(assignment()));
    return end(p);
  }
  case BK_COMPLEX: {
    Expr* a = rv(assignment());
    expect(T_COMMA);
    Expr* c = rv(assignment());
    if (a->ty->plain() != c->ty->plain() || !a->ty->isFloat())
      cError(l, "expected two values of one floating-point type");
    Expr* e = zero(complexType(a->ty->plain(), l), l);
    e->args[0] = a;
    e->args[1] = c;
    return end(e);
  }
  default: {
    // GCC's type classes
    unevalDepth++;
    Type* t = rv(assignment())->ty->plain();
    unevalDepth--;
    u32 c = t->kind == Type::Void ? 0 : isInt(t) || wideOf(t) ? 1
                                    : isPtr(t)                ? 5
                                    : t->isFloat()            ? 8
                                    : complexElemOf(t)        ? 9
                                    : t->sd && t->sd->isUnion ? 13
                                                              : 12;
    return end(num(c, ti, l));
  }
  }
}

}  // namespace rivr_c

bool cHasBuiltin(Sym s, const Target& T, bool cxx) {
  std::string_view n = S(s), pre = "__builtin_";
  if (n == "__builtin_return_address")
    return T.cc != CC_BPF;
  u32 op, sources, last;
  bool word;
  return rivr_c::builtinOf(s).b || rivr_c::riscvBuiltinOp(T, n, op, sources, last, word) || rivr_c::CParser::isAtomicBuiltin(n) ||
         (cxx ? rivr_c::CParser::cxxIsTypeTraitName(n) : n == "__builtin_choose_expr" || n == "__builtin_types_compatible_p") ||
         (n.substr(0, pre.size()) == pre && rivr_c::isOverflow(n.substr(pre.size())));
}
