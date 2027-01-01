// rivr - C front end: tokens and the preprocessor's interface
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "comp/real.h"
#include "front/ast.h"
#include <setjmp.h>

struct IRModule;
struct Target;
// long double in the target's C ABI (align 0: its size)
struct LongDouble {
  u8 bits;
  u32 align;
};
LongDouble cLongDouble(const Target& T);
bool lateLongDouble(const Target& T);  // of 128 bits where the ABI had one of 64 bits before
// C's integer types by rank, each followed by its unsigned one
enum CInt : u8 { C_SCHAR,
                 C_UCHAR,
                 C_SHORT,
                 C_USHORT,
                 C_INT,
                 C_UINT,
                 C_LONG,
                 C_ULONG,
                 C_LLONG,
                 C_ULLONG };
inline CInt cUnsigned(CInt t) { return (CInt)(t | 1); }
u32 cIntBits(const Target& T, CInt t);
// the types behind the standard names, for the predefined macros and the front end
struct CIntTypes {
  CInt size, diff, intptr, intmax, wchar, wint, int16, int32, int64, fast8, fast16, fast32, sigAtomic;
};
CIntTypes cIntTypes(const Target& T);
u32 cMaxAlign(const Target& T);  // the largest alignment of a scalar type
u32 cNewAlign(const Target& T);  // the alignment of what malloc and so C++'s operator new give

// C's own tokens after those it shares with rivr (Tok)
enum CTokKind : u16 {
  C_NUM = T_COUNT,  // a preprocessing number
  C_CHAR,
  C_ARROW,
  C_INC,
  C_DEC,
  C_QUEST,
  C_HASH,
  C_PASTE,
  C_DCOLON,
  C_SPACESHIP,
  C_OTHER,  // a character that is no token
  C_EMBED,  // the bytes s of #embed as a list of numbers, between the braces and commas of C's initializers
};

struct CTok {
  u16 k = T_EOF;
  bool nl = false;     // first of its line
  bool sp = false;     // white space before it
  bool noexp = false;  // a macro's name met within its own expansion, 'try' of a function-try-block
  Sym s = 0;           // its spelling
  Loc loc;
};

int cPrec(u16 k);  // of a binary operator, 0 for none
bool cIntSuffix(const char* s, bool& uns, u32* longs = nullptr);
// a character of the source's UTF-8, or an escape sequence
u32 cWideChar(const char*& p);
// the value of a character constant from after its opening quote
i64 cCharValue(const char* p, bool wide, bool unsignedChar);
void cPutUtf8(StrBuf& b, u32 c);
u32 cEscape(const char*& p);  // the character of an escape sequence at p, p after it

// #pragma pack's alignment (0 none) from token 'tok' on
struct PackAt {
  u32 tok, al;
};

// the tokens of a file and the headers it includes, directives carried out
// and macros expanded; defs: "NAME VALUE" (or "- NAME" to undef) lines defined
// before the file; includes: headers pre-included in order before path
void cPreprocess(const char* path, std::string_view defs, const Vec<const char*>& dirs,
                 const Vec<const char*>& includes, Vec<CTok>& out, Vec<PackAt>& packs, const Target& T, bool c23, bool cxx);

// C sources (and the headers they name, looked for in dirs), typed and
// checked, with defines (NAME or NAME=VALUE, -NAME to undef) and pre-includes,
// appended to m after sema, which never sees them; rivr's pub
// functions and globals are visible to them; what the sources declare but
// nothing defines is an error, for an object a symbol the linker finds
void cCompile(const Vec<const char*>& paths, const Target& T, const Vec<const char*>& dirs,
              const Vec<const char*>& defines, const Vec<const char*>& includes, bool object, Module& m,
              bool allowUndef = false, u32 cStd = 2011, const Vec<u8>* isCxx = nullptr, u32 cxxStd = 1998);
// the macros defined before a source's first line
void cPredefine(const Target& T, StrBuf& out, u32 cStd = 2011, bool cxx = false, u32 cxxStd = 1998);
bool cUnsignedChar(const Target& T);
bool cHasBuiltin(Sym s, const Target& T, bool cxx);  // __has_builtin
bool cHasAttribute(std::string_view s, const Target& T, bool cxx);

// parser state to restore, also when an error leaves its scope for a CTry
struct CSaved {
  CSaved* up;
  void (*undo)(CSaved*) = nullptr;
  CSaved();
};
extern CSaved* cSaved;  // the innermost
inline CSaved::CSaved() : up(cSaved) { cSaved = this; }
// what may fail: an error jumps to buf after undoing what was saved since
struct CTry {
  jmp_buf buf;
  CSaved* saved = cSaved;
};
extern CTry* cSfinaeJmp;
[[noreturn]] void cError(const Loc& l, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
