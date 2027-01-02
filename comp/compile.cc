// rivr - shared compilation pipeline of the static and the JIT mode
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "comp/abi.h"
#include "comp/compile.h"
#include "comp/diag.h"
#include "comp/ir_io.h"
#include "comp/pgo.h"
#ifndef RIVR_NO_FRONT
#include "front/ast.h"
#include "front/c/c.h"
#endif
#include "codegen/emit.h"
#include "codegen/cpu.h"
#include "codegen/dwarf.h"
#include "codegen/jit.h"
#include "codegen/spill.h"
#include "codegen/target.h"
#include <algorithm>
#include <limits.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#ifndef RIVR_NO_FRONT
static char* dupStr(const char* p, size_t n) {
  char* s = (char*)malloc(n + 1);
  if (!s)
    fatal("out of memory");
  if (n)
    memcpy(s, p, n);
  s[n] = 0;
  return s;
}
#endif

char* readFile(const char* path, u32& len) {
  bool isStdin = std::string_view(path) == "-";
  FILE* f = isStdin ? stdin : fopen(path, "rb");
  if (!f)
    fatal("cannot open '%s'", path);
  Vec<char> buf;
  for (;;) {
    if (buf.cap - buf.n < 65536)
      buf.reserve(buf.n + 65536);
    size_t n = fread(buf.p + buf.n, 1, buf.cap - buf.n, f);
    buf.n += (u32)n;
    if (!n)
      break;
  }
  bool err = ferror(f) != 0;
  if (!isStdin)
    fclose(f);
  if (err)
    fatal("cannot read '%s'", path);
  len = buf.n;
  buf.push(0);
  char* s = buf.p;
  buf.p = nullptr;
  buf.n = buf.cap = 0;
  return s;
}

#ifndef RIVR_NO_FRONT
// every source's tokens, parsed once all are read (the names of generics
// are known before parsing any file)
static Vec<Vec<Token>> srcToks;
static Vec<u32> srcIds;     // their srcFiles index
static Vec<u8> srcFromLib;  // loaded from compiler's lib/ directory
static void parseSource(Module& m, const char* name, const char* text, u32 len, bool owned = false,
                        bool imported = false, bool fromLib = false) {
  SrcFile sf;
  sf.name = name;
  sf.text = text;
  sf.len = len;
  sf.owned = owned;
  sf.imported = imported;
  srcFiles.push(sf);
  srcIds.push(srcFiles.n - 1);
  srcFromLib.push(fromLib ? 1 : 0);
  lexFile(srcFiles.n - 1, srcToks.add());
}

// Imports (a prototype: the source of each module, compiled with the rest):
// 'import a.b;' loads a/b.rv from the importing file's directory, else
// from the -I directories or the compiler's lib/ directory, each file once
// by its real path; 'import sys;' resolves to sys/<target>.rv
static void defaultLibDir(StrBuf& out) {
  StrBuf probe;
  auto hasStd = [&](std::string_view d) {
    probe.clear();
    probe.put(d).put("/std.rv");
    return access(probe.c_str(), R_OK) == 0;
  };
  auto tryDir = [&](std::string_view dir) {
    out.clear();
    out.put(dir).put("/../lib");
    if (hasStd(out.sv()))
      return true;
    out.clear();
    out.put(dir).put("/lib");
    if (hasStd(out.sv()))
      return true;
    out.clear();
    return false;
  };
  Vec<char> exe;
  exe.resize(256);
#ifdef __APPLE__
  uint32_t sz = exe.n;
  if (_NSGetExecutablePath(exe.p, &sz) != 0) {
    exe.resize(sz);
    if (_NSGetExecutablePath(exe.p, &sz) != 0)
      exe.clear();
  }
  if (exe.n) {
    std::string_view sv(exe.p, strlen(exe.p));
    size_t s = sv.rfind('/');
    if (s != std::string_view::npos && tryDir(svSub(sv, 0, s)))
      return;
  }
#else
  for (;;) {
    ssize_t n = readlink("/proc/self/exe", exe.p, exe.n);
    if (n < 0)
      break;
    if ((size_t)n < exe.n) {
      std::string_view sv(exe.p, (size_t)n);
      size_t s = sv.rfind('/');
      if (s != std::string_view::npos && tryDir(svSub(sv, 0, s)))
        return;
      break;
    }
    exe.resize(exe.n * 2);
  }
#endif
  if (hasStd("/lib/rivr")) {
    out.put("/lib/rivr");
    return;
  }
}
static Vec<u8> loadedPath;  // by the interned real path
static bool loadOnce(Module& m, const char* path, bool imported = false, bool fromLib = false) {
  char resolved[PATH_MAX];
  if (!realpath(path, resolved))
    return false;
  Sym r = strtab.intern(resolved);
  if (loadedPath.n <= r)
    loadedPath.resize(r + 1);
  if (loadedPath[r])
    return true;
  loadedPath[r] = 1;
  u32 len;
  const char* text = readFile(path, len);
  parseSource(m, S(strtab.intern(path)), text, len, true, imported, fromLib);
  return true;
}
static void loadImports(Module& m, const CompileOptions& opt, const char* targetName) {
  StrBuf libDir, rel, path;
  defaultLibDir(libDir);
  std::string_view tn(targetName ? targetName : "");
  size_t dash = tn.rfind('-');
  std::string_view os = dash == std::string_view::npos ? std::string_view() : svSub(tn, dash + 1);
  bool osDir = !libDir.empty() && (os == "krnl" || os == "windows");
  Vec<u8> libModLoaded;  // Sym of import path -> already loaded from lib/
  Vec<Import> ims;
  for (u32 f = 0; f < srcToks.n; f++) {
    const char* from = srcFiles[srcIds[f]].name;
    bool builtin = from[0] == '<';
    ims.clear();
    scanTopLevel(srcToks[f], builtin ? nullptr : &ims);
    if (builtin || !ims.n)
      continue;
    std::string_view dir = from;
    size_t slash = dir.rfind('/');
    dir = slash == std::string_view::npos ? std::string_view() : svSub(dir, 0, slash + 1);
    bool inLib = srcFromLib[f] != 0;
    for (Import& im : ims) {
      bool cachedLib = im.path < libModLoaded.n && libModLoaded[im.path];
      if (inLib && cachedLib)
        continue;
      std::string_view p = S(im.path);
      rel.clear();
      if (p == "sys")
        rel.put("sys/").put(targetName).put(".rv");
      else
        rel.put(p).put(".rv");
      bool found = false;
      // a system's own modules first: lib/krnl/, lib/windows/
      if (osDir) {
        path.clear();
        path.put(libDir.sv()).put('/').put(os).put('/').put(rel.sv());
        if (loadOnce(m, path.c_str(), true, true)) {
          found = true;
          if (libModLoaded.n <= im.path)
            libModLoaded.resize(im.path + 1);
          libModLoaded[im.path] = 1;
        }
      }
      if (!found) {
        path.clear();
        path.put(dir).put(rel.sv());
        found = loadOnce(m, path.c_str(), true, inLib);
      }
      for (u32 k = 0; k < opt.importDirs.n && !found; k++) {
        path.clear();
        path.put(opt.importDirs[k]).put('/').put(rel.sv());
        found = loadOnce(m, path.c_str(), true, false);
      }
      if (!found && !libDir.empty()) {
        if (cachedLib) {
          found = true;
        } else {
          // Respect local and -I overrides before selecting a target-specific module.
          if (svSub(p, 0, 5) == "arch/") {
            path.clear();
            path.put(libDir.sv()).put("/arch/").put(tn).put('/').put(svSub(rel.sv(), 5));
            found = loadOnce(m, path.c_str(), true, true);
          }
          if (!found) {
            path.clear();
            path.put(libDir.sv()).put('/').put(rel.sv());
            found = loadOnce(m, path.c_str(), true, true);
          }
          if (found) {
            if (libModLoaded.n <= im.path)
              libModLoaded.resize(im.path + 1);
            libModLoaded[im.path] = 1;
          }
        }
      }
      if (found)
        continue;
      path.clear();
      path.put(p);
      for (u32 k = 0; k < path.size(); k++)
        if (path.buf[k] == '/')
          path.buf[k] = '.';
      errorAt(im.loc, "cannot find module '%s': no %s next to the importing file, in -I or in lib/", path.c_str(), rel.c_str());
    }
  }
}

void preludeSoft(StrBuf& s, u32 wordBits, bool mul, bool wideMul, bool div, bool recip);
void preludeDiv64(StrBuf& s, bool recip);
void preludeAtomic64(StrBuf& s);
void preludeFloat(StrBuf& s, bool sqrt, bool fma, bool round);
void preludeTls(StrBuf& s, const TlsAbi& t, u32 W);
void preludeSoftFloat(StrBuf& s, bool w64);
#endif

// every virtual register an instruction reads is defined somewhere in the
// function: a read without one would take a physical register's old value.
// And not only behind the read in its block, where it has one definition:
// the selection put an instruction before the code of its operand
RIVR_NOINLINE static void checkDefined(MFunc& mf, Target& T, IRFunc* f) {
  u32 nv = mf.nvregs - VREG0;
  if (!nv)
    return;
  static thread_local Vec<u8> state;
  static thread_local Vec<u32> uses, defs, pending, readIn;
  state.assign(nv, 0);
  readIn.assign(nv, 0);
  pending.clear();
  u8* st = state.p;
  bool clobber;
  // state: 1 defined, 2 read before any definition, 4 defined twice, 8 its
  // first definition follows a read in the same block (readIn: block + 1)
  u32 bi = 0;
  for (MBlock& b : mf.blocks) {
    bi++;
    for (MInst& m : b.insts) {
      if (m.flags & MF_DBG)
        continue;
      InstOpsView ov = instOperandsView(T, mf, m, uses, defs);
      for (u32 j = 0; j < ov.dn; j++) {
        u32 r = ov.dp[j];
        if (isVreg(r) && r - VREG0 < nv) {
          u32 x = r - VREG0;
          st[x] |= (st[x] & 1 ? 4 : 0) | (!(st[x] & 1) && readIn[x] == bi ? 8 : 0) | 1;
        }
      }
      for (u32 j = 0; j < ov.un; j++) {
        u32 r = ov.up[j];
        if (isVreg(r) && r - VREG0 < nv) {
          u32 x = r - VREG0;
          if (!(st[x] & 3)) {
            st[x] = 2;
            pending.push(x);
          }
          readIn[x] = bi;
        }
      }
    }
  }
  for (u32 x = 0; x < nv; x++)
    if ((st[x] & 12) == 8) {
      for (MInst& m : mf.blocks[readIn[x] - 1].insts) {
        if (m.flags & MF_DBG)
          continue;
        uses.clear();
        defs.clear();
        instOperands(T, mf, m, uses, defs, clobber);
        for (u32 r : uses)
          if (r == x + VREG0)
            fatal("internal: '%s' reads v%u before its definition in '%s'", T.opName(m.op), x, S(f->name));
      }
      fatal("internal: v%u is read before its definition in '%s'", x, S(f->name));
    }
  for (u32 x : pending)
    if (!(st[x] & 1))
      for (MBlock& b : mf.blocks)
        for (MInst& m : b.insts) {
          if (m.flags & MF_DBG)
            continue;
          uses.clear();
          defs.clear();
          instOperands(T, mf, m, uses, defs, clobber);
          for (u32 r : uses)
            if (r == x + VREG0)
              fatal("internal: '%s' reads v%u, never defined in '%s'", T.opName(m.op), x, S(f->name));
        }
  if (state.cap > 16384)
    state.reset();
  if (uses.cap > 4096)
    uses.reset();
  if (defs.cap > 4096)
    defs.reset();
  if (pending.cap > 4096)
    pending.reset();
  if (readIn.cap > 16384)
    readIn.reset();
}

// the 64-bit helpers a backend with FT_MULDIV64 selects inline: no call
static bool inlineHelper(IRModule& M, u32 fn) {
  if (!(M.features & FT_MULDIV64))
    return false;
  std::string_view n = S(M.funcs[fn]->name);
  return n == "__muldi3" || n == "__udivdi3" || n == "__divdi3" || n == "__umoddi3" || n == "__moddi3";
}

template <class PushFn>
static void markGlobalLive(IRModule& M, u32 gi, Vec<u8>& liveGlob, Vec<u8>& liveFn, PushFn&& pushFn) {
  if (gi >= M.globals.n)
    return;
  if (liveGlob.n < M.globals.n) {
    u32 old = liveGlob.n;
    liveGlob.resize(M.globals.n);
    memset(liveGlob.p + old, 0, M.globals.n - old);
  }
  if (liveGlob[gi])
    return;
  Vec<u32> gwork;
  liveGlob[gi] = 1;
  gwork.push(gi);
  while (gwork.n) {
    const Global& g = M.globals[gwork.back()];
    gwork.pop();
    for (const GlobalRef& r : g.refs) {
      if (r.func) {
        if (!liveFn[r.index]) {
          liveFn[r.index] = 1;
          pushFn(r.index);
        }
      } else if (r.index < M.globals.n && !liveGlob[r.index]) {
        liveGlob[r.index] = 1;
        gwork.push(r.index);
      }
    }
  }
}

// a program reaches the functions main calls, an object those its pub
// functions call, both those whose addresses are in non-weak data; weak
// globals (e.g. C++ vtables) are traced lazily when live code references them
static void reachRoots(IRModule& M, bool object, bool helpers, Vec<u8>& live, Vec<u8>& liveGlob, Vec<u32>& work) {
  live.assign(M.funcs.n, 0);
  liveGlob.assign(M.globals.n, 0);
  // the runtime function the start code calls (Target::argsFn)
  IRFunc* argsFn = nullptr;
  if (M.argsFn && M.hasMain && (M.hunk || (M.libCalls && !M.pe ? M.imports.n : M.funcs[M.mainIdx]->nparams)))
    for (IRFunc* f : M.funcs)
      if (S(f->name) == std::string_view(M.argsFn))
        argsFn = f;
  for (IRFunc* f : M.funcs)
    if ((M.hasMain && f->index == M.mainIdx) || ((i32)f->index == M.tlsBlock && f->blocks.n != 1) || (object ? f->exported && (!f->weak || f->replaceable) : argsFn && f == argsFn) ||
        (helpers && f->loc.file < srcFiles.n && std::string_view(srcFiles[f->loc.file].name) == "<builtin>")) {
      live[f->index] = 1;
      work.push(f->index);
    }
  auto pushFn = [&](u32 fi) { work.push(fi); };
  for (u32 gi = 0; gi < M.globals.n; gi++)
    if (!M.globals[gi].weak || (object && M.globals[gi].keep))
      markGlobalLive(M, gi, liveGlob, live, pushFn);
}

static void reach(IRModule& M, bool object, bool helpers, Vec<u8>& live) {
  Vec<u32> work;
  Vec<u8> liveGlob;
  reachRoots(M, object, helpers, live, liveGlob, work);
  auto pushFn = [&](u32 fi) { work.push(fi); };
  while (work.n) {
    IRFunc* f = M.funcs[work.back()];
    work.pop();
    for (Block* b : f->blocks)
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        if ((i->op == Op::Call || i->op == Op::Func) && !live[i->imm] && !(i->op == Op::Call && inlineHelper(M, (u32)i->imm))) {
          live[i->imm] = 1;
          work.push((u32)i->imm);
        } else if (i->op == Op::Global) {
          markGlobalLive(M, (u32)i->imm, liveGlob, live, pushFn);
        }
      }
  }
}

// targets without floating point, atomic operations or C++ landing pads: an error
// at the first such operation of each live function, the others with them are not done
RIVR_NOINLINE static void unsupportedOps(IRModule& M, Target& T, const Vec<u8>& live, Vec<u8>& done) {
  bool fpu = T.fpu, atomics = hasAtomics(M.features);
  for (IRFunc* f : M.funcs) {
    bool any = false;
    for (Block* b : f->blocks)
      for (Inst* i : b->insts) {
        if (i->dead || any)
          continue;
        bool fl = !fpu && isFloatTy(i->ty), ld = T.longDouble == RF_64 && i->ty == IT_F128;
        for (Inst* a : i->args) {
          fl |= !fpu && isFloatTy(a->ty);
          ld |= T.longDouble == RF_64 && a->ty == IT_F128;
        }
        bool at = !atomics && i->ty != IT_VOID && (i->op == Op::AtomicRmw || i->op == Op::AtomicCmpXchg);
        bool eh = !T.exceptions && i->op == Op::EhPtr;
        if (!fl && !ld && !at && !eh)
          continue;
        any = true;
        done[f->index] = 0;
        if (live[f->index])
          errorAt(i->loc, "%s not supported on %s yet", fl ? "floating point is" : ld ? "long double is"
                                                                               : at   ? "atomic operations are"
                                                                                      : "C++ exceptions are",
                  T.name);
      }
  }
  exitOnErrors();
}

RIVR_NOINLINE static u64 objSizeKind(const IRModule& M, const IRFunc* f, const Inst* a, const char*& kind) {
  if (a->op == Op::Slot && (u32)a->imm < f->slots.n) {
    kind = "local object";
    return f->slots[(u32)a->imm].size;
  }
  if (a->op == Op::Global && (u32)a->imm < M.globals.n) {
    kind = "global object";
    return M.globals[(u32)a->imm].size;
  }
  return 0;
}

RIVR_NOINLINE static bool warnUniq(SmallVec<u64, 8>& seen, const Loc& l, u8 kind) {
  u64 key = ((u64)l.file << 48) ^ ((u64)l.line << 16) ^ ((u64)l.col << 3) ^ kind;
  for (u64 k : seen)
    if (k == key)
      return false;
  seen.push(key);
  return true;
}

RIVR_NOINLINE static void noteInlineLoc(const IRModule& M, const IRFunc* f, Loc l) {
  while (l.site && l.site <= f->sites.n) {
    const InlineSite& s = f->sites[l.site - 1];
    if (s.callee < M.funcs.n)
      noteAt(s.call, "inlined from call to '%s' here", S(M.funcs[s.callee]->name));
    l = s.call;
  }
}

RIVR_NOINLINE static void checkIRWarnings(IRModule& M, IRFunc* f) {
  bool chkNull = warnEnabled(W_NULL_DEREFERENCE) && M.wordBits >= 32;
  bool chkBounds = warnEnabled(W_ARRAY_BOUNDS);
  bool chkUaf = warnEnabled(W_USE_AFTER_FREE);
  if ((!chkNull && !chkBounds && !chkUaf) || !f->blocks.n)
    return;
  if (f->loc.file < srcFiles.n && std::string_view(srcFiles[f->loc.file].name) == "<builtin>")
    return;
  if (chkUaf)
    ensureDominators(f);
  else
    markReachable(f);
  auto isReach = [&](Block* b) {
    return chkUaf ? (b->id < f->domOrder.n && f->domOrder[b->id] >= 0) : b->reachable;
  };
  SmallVec<u64, 8> seen;
  struct Deref {
    Inst* p;
    Block* bb;
    u32 idx;
    Loc loc;
  };
  struct FreeSite {
    Inst* p;
    Block* bb;
    u32 idx;
    Loc loc;
  };
  Vec<Deref> derefs;
  Vec<FreeSite> frees;
  Vec<u8> derefHas;
  auto checkAddr = [&](Inst* orig, u64 bytes, Block* bb, u32 idx, const Loc& loc, const char* what) RIVR_NOINLINE {
    if (!bytes)
      return;
    Inst* a = orig;
    i64 off = 0;
    // the extension of a pointer keeps the address
    auto peel = [&] {
      while (M.ptrBits < M.wordBits && (a->op == Op::ZExt || a->op == Op::SExt) && a->imm == M.ptrBits)
        a = a->args[0];
    };
    peel();
    for (u32 hop = 0; hop < 4 && (a->op == Op::Add || a->op == Op::Sub) && a->args.n == 2; hop++) {
      Op op = a->op;
      Inst* c = a->args[1];
      if (c->op != Op::Const)
        if (op == Op::Add && a->args[0]->op == Op::Const) {
          c = a->args[0];
          a = a->args[1];
        } else
          break;
      else
        a = a->args[0];
      if (op == Op::Sub && c->imm == INT64_MIN)
        return;
      i64 delta = op == Op::Sub ? -c->imm : c->imm;
      if (__builtin_add_overflow(off, delta, &off))
        return;
      peel();
    }
    i64 addr = 0;
    if (chkNull && a->op == Op::Const && !__builtin_add_overflow(a->imm, off, &addr) && addr >= 0 && addr < 4096) {
      if (warnUniq(seen, loc, 1)) {
        warnAt(W_NULL_DEREFERENCE, loc, "dereference of null pointer");
        noteInlineLoc(M, f, loc);
      }
      return;
    }
    if (chkUaf && a->op != Op::Const && a->op != Op::Slot && a->op != Op::Global && a->op != Op::Func) {
      derefs.push(Deref{a, bb, idx, loc});
      if (a->id >= derefHas.n)
        derefHas.resize(a->id + 1);
      derefHas[a->id] = 1;
    }
    if (!chkBounds)
      return;
    const char* kind = nullptr;
    if (u64 sz = objSizeKind(M, f, a, kind)) {
      if (off < 0 || (u64)off > sz || bytes > sz - (u64)off) {
        if (warnUniq(seen, loc, 2)) {
          warnAt(W_ARRAY_BOUNDS, loc, "%s of %llu byte%s at offset %lld is out of bounds for %llu-byte %s",
                 what, (unsigned long long)bytes, bytes == 1 ? "" : "s", (long long)off,
                 (unsigned long long)sz, kind);
          noteInlineLoc(M, f, loc);
        }
      }
      return;
    }
    if (bytes <= 0xffffffffu) {
      Inst* rb = nullptr;
      i64 lo = 0, hi = 0;
      if (addrRange(orig, (u32)bytes, rb, lo, hi)) {
        const char* rkind = nullptr;
        u64 rsz = objSizeKind(M, f, rb, rkind);
        if (rsz && (lo >= (i64)rsz || hi <= 0)) {
          if (warnUniq(seen, loc, 2)) {
            warnAt(W_ARRAY_BOUNDS, loc, "%s is out of bounds for %llu-byte %s",
                   what, (unsigned long long)rsz, rkind);
            noteInlineLoc(M, f, loc);
          }
        }
      }
    }
  };
  auto checkMemLen = [&](Inst* i, Block* b, u32 ii, bool copy) {
    if (i->args[2]->op != Op::Const)
      return;
    i64 len = i->args[2]->imm;
    if (len < 0) {
      if (chkBounds && warnUniq(seen, i->loc, 3)) {
        warnAt(W_ARRAY_BOUNDS, i->loc, "negative memory %s length %lld", copy ? "copy" : "fill", (long long)len);
        noteInlineLoc(M, f, i->loc);
      }
    } else if (len == 0) {
      if (!copy && chkBounds && i->args[1]->op == Op::Const && i->args[1]->imm != 0 && warnUniq(seen, i->loc, 3)) {
        warnAt(W_ARRAY_BOUNDS, i->loc, "mem_set with zero length and non-zero fill byte (transposed arguments?)");
        noteInlineLoc(M, f, i->loc);
      }
    } else {
      checkAddr(i->args[0], (u64)len, b, ii, i->loc, copy ? "memory copy write" : "memory fill");
      if (copy)
        checkAddr(i->args[1], (u64)len, b, ii, i->loc, "memory copy read");
    }
  };
  for (Block* b : f->blocks) {
    if (!isReach(b))
      continue;
    for (u32 ii = 0; ii < b->insts.n; ii++) {
      Inst* i = b->insts[ii];
      if (i->dead || i->vol || i->guess)
        continue;
      if (i->op == Op::Load || i->op == Op::VLoad)
        checkAddr(i->args[0], irAccessBytes(i), b, ii, i->loc, "read");
      else if (i->op == Op::Store || i->op == Op::VStore)
        checkAddr(i->args[0], irAccessBytes(i), b, ii, i->loc, "write");
      else if (i->op == Op::MemCopy || i->op == Op::MemSet)
        checkMemLen(i, b, ii, i->op == Op::MemCopy);
      else if (chkUaf && i->op == Op::Call && i->args.n >= 1 && (u32)i->imm < M.funcs.n &&
               std::string_view(S(M.funcs[(u32)i->imm]->name)) == "free" && i->args[0]->op != Op::Const)
        frees.push(FreeSite{i->args[0], b, ii, i->loc});
    }
  }
  if (chkUaf && frees.n) {
    auto domBefore = [&](const FreeSite& fs, Block* bb, u32 idx) {
      return fs.bb == bb ? fs.idx < idx : irDominates(f, fs.bb, bb);
    };
    u32 maxId = derefHas.n;
    for (const FreeSite& fs : frees)
      if (fs.p->id >= maxId)
        maxId = fs.p->id + 1;
    Vec<i32> freeHead, freeTail, freeNext;
    freeHead.assign(maxId, -1);
    freeTail.assign(maxId, -1);
    freeNext.assign(frees.n, -1);
    for (u32 j = 0; j < frees.n; j++) {
      u32 id = frees[j].p->id;
      if (freeTail[id] < 0)
        freeHead[id] = (i32)j;
      else
        freeNext[(u32)freeTail[id]] = (i32)j;
      freeTail[id] = (i32)j;
    }
    Vec<i32> uafHead, uafTail, uafNext;
    if (derefs.n) {
      uafHead.assign(derefHas.n, -1);
      uafTail.assign(derefHas.n, -1);
      uafNext.assign(derefs.n, -1);
      for (u32 di = 0; di < derefs.n; di++) {
        u32 id = derefs[di].p->id;
        if (uafTail[id] < 0)
          uafHead[id] = (i32)di;
        else
          uafNext[(u32)uafTail[id]] = (i32)di;
        uafTail[id] = (i32)di;
      }
    }
    for (u32 j = 0; j < frees.n; j++) {
      const FreeSite& f2 = frees[j];
      for (i32 k = freeHead[f2.p->id]; k >= 0; k = freeNext[(u32)k]) {
        if ((u32)k == j || !domBefore(frees[(u32)k], f2.bb, f2.idx))
          continue;
        if (!f2.loc.site && f2.loc.file == frees[(u32)k].loc.file &&
            (f2.loc.line < f->loc.line) != (frees[(u32)k].loc.line < f->loc.line))
          continue;
        if (warnUniq(seen, f2.loc, 6)) {
          warnAt(W_USE_AFTER_FREE, f2.loc, "double free of pointer");
          noteAt(frees[(u32)k].loc, "pointer previously freed here");
          noteInlineLoc(M, f, f2.loc);
        }
        break;
      }
      if (f2.p->id >= derefHas.n || !derefHas[f2.p->id])
        continue;
      for (i32 di = uafHead[f2.p->id]; di >= 0; di = uafNext[(u32)di]) {
        const Deref& d = derefs[(u32)di];
        if (!domBefore(f2, d.bb, d.idx))
          continue;
        if (!d.loc.site && d.loc.file == f2.loc.file &&
            (d.loc.line < f->loc.line) != (f2.loc.line < f->loc.line))
          continue;
        if (warnUniq(seen, d.loc, 5)) {
          warnAt(W_USE_AFTER_FREE, d.loc, "use of pointer after 'free'");
          noteAt(f2.loc, "pointer freed here");
          noteInlineLoc(M, f, d.loc);
        }
      }
    }
  }
}

// an instruction's immediate (machConsts) is a constant once the functions around it are inlined
static bool machImmediates(const Inst* i) {
  i64 v;
  for (u32 k = i->args.n - machConsts(i); k < i->args.n; k++)
    if (!machConst(i->args[k], v))
      return false;
  return true;
}

// build_error: its message where its operand folded to a constant in code
// that runs, at the outermost call it was inlined from; then it goes
static void buildErrorsFunc(IRModule& M, IRFunc* f, bool active) {
  if (active)
    checkIRWarnings(M, f);
  auto sweep = [&](Block* b, bool report) {
    u32 n = 0;
    for (Inst* i : b->insts) {
      const bool open = report && !i->dead && machConsts(i) && !machImmediates(i);
      if (i->dead || i->op != Op::BuildError) {
        b->insts[n++] = i;
        if (!open)
          continue;
      }
      if (open || (report && i->args[0]->op == Op::Const)) {
        Loc l = i->loc;
        while (l.site)
          l = f->sites[l.site - 1].call;
        errorAt(l, "%s", open ? "the instruction's immediate operand is not a constant" : S((Sym)i->imm));
        if (open)
          continue;
        if (i->loc.site)
          noteAt(i->loc, "build_error in the inlined '%s'", S(M.funcs[f->sites[i->loc.site - 1].callee]->name));
      }
      removeUser(i->args[0], i);
      i->args.clear();
      i->dead = true;
    }
    b->insts.resize(n);
  };
  if (active && f->blocks.n)
    for (Block* b : irRPO(f))
      sweep(b, true);
  for (Block* b : f->blocks)
    sweep(b, false);
}

static void buildErrors(IRModule& M, const Vec<u8>& done) {
  for (IRFunc* f : M.funcs)
    buildErrorsFunc(M, f, done[f->index] && M.reach[f->index]);
  exitOnErrors();
}

// Shared objects: the code reaches exported data through a read-only word
// of its address (a GOT entry, relocated against the symbol), so an
// executable's copy relocation of the data holds for the library too. MIPS
// (got): the words are the global part of the GOT, after its two reserved
// words (the second the GNU marker), one for every exported datum in order;
// returns the reserved words' global. The address of an imported function
// (M.dynamic) is such a word too, not this module's PLT stub: equal in all
// modules; of weak data and functions (weakFns) in an object (weak) as well,
// null where they are absent; in an object for a shared library (pic) of all
// that another module may define
static i32 indirectExported(IRModule& M, bool exported, bool got, bool weak, bool weakFns, bool pic = false) {
  Vec<u32> word, fnWord;  // by global, by function: its address word + 1
  word.assign(M.globals.n, 0);
  fnWord.assign(M.funcs.n, 0);
  u32 W = M.ptrBits / 8, n = M.globals.n;
  StrBuf gname;
  auto add = [&](std::string_view name) -> Global& {
    Global& s = M.globals.add();
    s.name = strtab.intern(name);
    s.sect = Global::RELRO;
    s.align = W;
    s.size = W;
    return s;
  };
  auto addGot = [&](u32 g, bool fn) {
    gname.clear();
    gname.put(".got.").put(S(fn ? M.funcs[g]->name : M.globals[g].name));
    Global& s = add(gname.sv());
    for (u32 j = 0; j < W; j++)
      s.data.push((u8)0);
    s.refs.push(GlobalRef{0, fn, g, 0});
    (fn ? fnWord : word)[g] = M.globals.n;
  };
  i32 hdr = -1;
  if (got) {
    Global& h = add(".got");
    for (u32 j = 0; j < 2 * W; j++)
      h.data.push((u8)0);
    h.size = 2 * W;
    h.data[W + (M.bigEndian ? 0 : W - 1)] = 0x80;
    hdr = (i32)M.globals.n - 1;
    for (u32 g = 0; g < n; g++)
      if (M.globals[g].exported && !M.globals[g].tls)
        addGot(g, false);
  }
  for (IRFunc* f : M.funcs)
    for (Block* b : f->blocks)
      for (u32 k = 0; k < b->insts.n; k++) {
        Inst* i = b->insts[k];
        if (i->dead || (i->op != Op::Global && i->op != Op::Func))
          continue;
        u32 g = (u32)i->imm;
        bool fn = i->op == Op::Func;
        if (fn && g == FUNC_HERE)
          continue;
        const bool undef = fn ? M.funcs[g]->imported : M.globals[g].undef, isWeak = fn ? M.funcs[g]->weak : M.globals[g].weak;
        const bool defined = fn ? M.funcs[g]->exported : M.globals[g].exported;
        if (pic    ? !(undef || defined) || (!fn && M.globals[g].hidden)
            : fn   ? !undef || !(M.dynamic || (weakFns && isWeak))
            : weak ? !undef || !isWeak
                   : !undef && !(exported && defined))
          continue;
        if (!fn && M.globals[g].tls)
          continue;
        const Vec<u32>& words = fn ? fnWord : word;
        if (!words[g])
          addGot(g, fn);
        Inst* a = f->newInst(Op::Global, IT_W, b, i->loc);
        a->imm = words[g] - 1;
        b->insts.insert(k++, a);
        i->op = Op::Load;
        i->imm = 0;
        i->size = (u8)W;
        i->sign = false;
        addArg(i, a);
      }
  return hdr;
}

#ifndef RIVR_NO_FRONT
RIVR_NOINLINE static void loadPreludes(Module& m, Target& T, u64 features, bool& own) {
  u32 W = T.wordBits();
  bool recip = W == 32 && (features & FT_MUL);
  // targets of narrower words get the runtime helpers for 64-bit integers
  StrBuf rt;
  if (W < 64) {
    extern const char *prelude32, *prelude32Lock, *prelude32Locked, *prelude32Float;
    preludeDiv64(rt, recip);
    rt.put(prelude32);
    if (W == 32 && hasAtomics(features)) {  // the lock takes the word exchange
      const char* own64 = T.atomic64();
      rt.put(prelude32Lock).put(own64 ? own64 : prelude32Locked);
      preludeAtomic64(rt);
    }
    if (T.fpu)
      rt.put(prelude32Float);
  }
  if (T.osVersion)
    rt.put("pub const isize OS_VERSION = ").putU64(T.osVersion).put(";\n");
  RuntimeHelpers helpers = T.helpers();
  own = helpers.source != nullptr;
  bool softMul = !(features & FT_MUL) && !(helpers.provides & RH_MUL);
  bool softWide = W < 64 && (!(features & FT_MUL) || (features & FT_MULDIV64)) && !(helpers.provides & RH_MUL64);
  bool softDiv = !(features & FT_DIV) && !(helpers.provides & RH_DIV);
  if (softMul || softWide || softDiv || W < 32)
    preludeSoft(rt, W, softMul, softWide, softDiv, recip);
  auto addSrc = [&](const char* s) { parseSource(m, "<builtin>", s, (u32)std::string_view(s).size()); };
  auto addBuf = [&](const StrBuf& b) { parseSource(m, "<builtin>", dupStr(b.c_str(), b.size()), b.size(), true); };
  if (rt.size())
    addBuf(rt);
  if (own)
    addSrc(helpers.source);
  bool softSqrt = (!(features & FT_FSQRT) || T.softDouble) && !(helpers.provides & RH_SQRT);
  bool softRound = !(features & FT_FROUND) || T.froundModes != 0x1f || T.softDouble;
  if (T.fpu && (softSqrt || !(features & FT_FMA) || softRound)) {
    StrBuf soft;
    preludeFloat(soft, softSqrt, !(features & FT_FMA), softRound);
    addBuf(soft);
  }
  if (T.fpu && (!(features & (FT_F16 | FT_F16CVT)) || !T.halfFromDouble)) {
    extern const char* preludeHalf;
    addSrc(preludeHalf);
  }
  if (T.tls.any()) {
    StrBuf tls;
    preludeTls(tls, T.tls, T.ptrBits());
    addBuf(tls);
  }
  if (T.softFloat || T.softDouble) {
    StrBuf sf;
    preludeSoftFloat(sf, W == 64);
    addBuf(sf);
  }
}

#endif

RIVR_NOINLINE static void configureIRModule(IRModule& M, Target& T, const CompileOptions& opt, u64 features, bool own) {
  u32 W = T.wordBits();
  M.wordBits = W;
  M.ptrBits = T.ptrBits();
  M.ptrSigned = T.ptrSigned;
  M.syscallFn = T.syscallFn;
  M.argsFn = T.argsFn;
  M.pe = T.pe;
  M.macho = T.macho;
  M.hunk = T.hunk;
  M.softFloat = T.softFloat;
  M.libCalls = T.pe || (T.libCalls && (!opt.object || (T.macho && T.ptrBits() == 64)));
  M.trap = T.trap;
  M.trapBytes = T.trapBytes;
  M.interpose = opt.object && T.pic && !T.pe && !T.macho;
  M.dynamic = (opt.shared || opt.dynamic) && !T.pe && !(T.macho && (opt.shared || T.jit)) && pltRelocType(T);
  M.bigEndian = T.bigEndian;
  M.debug = opt.debug;
  M.abiExt = T.abiExt;
  M.cc = T.cc;
  M.longDouble = T.longDouble;
  M.regStack = T.regStack;
  M.framePtr = T.framePtr;
  M.raOnStack = T.raOnStack ? (u32)T.cfaEntry : 0;
  M.stackAlign = T.stackAlign;
  M.maxAlign = T.maxAlign;
  M.slotAlign = T.realign ? 1u << 30 : std::max(T.stackAlign, 8u);
  M.features = T.fpu ? features : features & ~(u64)FT_FRINT;
  // IA-64 lowers div/rem/fdiv/fsqrt inline in ISel; in IR-only/JIT mode (without source preludes) keep them inline
  if (!own && T.elfMachine == EM_IA_64)
    M.features |= FT_DIV | FT_REM | FT_FDIV | FT_FSQRT;
  M.fences = T.fences;
  M.vec = T.vec;
  if (!(features & FT_VEC) && T.wordLanes && !(opt.noFeatures & FT_VEC)) {
    M.features |= FT_VEC;
    M.vec.setWords(W / 8, T.wordLanes);
  }
  bool spills = T.vecSpills() || T.scalableSpills();
  M.vec.noSpill = !M.vec.bytes && !spills;
  if (opt.vecRegs && spills)
    M.vec.regs = opt.vecRegs;
  if (opt.noLoopVec)
    M.vec.regs = 0;
  // narrow fixed-width SLP loses to out-of-order scalar FP when the vector
  // unit issues in order (SpacemiT X100 FFT: 257 vs 681 MFLOPS)
  if (opt.noSlp || (opt.cpu && ((opt.cpu->tune & CT_VEC_INORDER) || (!opt.cpu->ooo && !M.vec.bytes))))
    M.vec.slp = false;
  if (opt.cpu && opt.cpu->vecAlign && !M.vec.align && M.vec.bytes >= opt.cpu->vecAlign) {
    M.vec.align = opt.cpu->vecAlign;
    M.vec.alignOpt = true;
  }
  if (opt.cpu && opt.cpu->vecXfer)
    M.vec.xfer = opt.cpu->vecXfer;
  if (opt.cpu && opt.cpu->narrowAvx && M.vec.fpBytes > 16)
    M.vec.fpBytes = T.vec.fpBytes = 0;
  M.size = opt.optSize;
  M.level = opt.tierFast ? 1u : (u8)opt.optLevel;
  M.jitFast = opt.jitFast;
  M.tierFast = opt.tierFast;
  M.verifyIr = opt.verifyIr;
  M.branchStats = opt.branchStats;
  M.contract = opt.contract;
  M.strictAlias = opt.strictAlias < 0 ? opt.optLevel >= 2 : opt.strictAlias != 0;
  M.wrapv = opt.wrapv != 0 || !opt.optLevel;
  M.minMax = opt.assoc != 0;
  M.assoc = opt.assoc < 0 ? opt.fast || (opt.optLevel >= 3 && !opt.optSize) : opt.assoc != 0;
  M.fast = opt.fast;
  M.mathErrno = opt.mathErrno && !opt.fast;
  M.softDouble = T.softDouble;
  T.slowSextLoad = opt.cpu && opt.cpu->slowSextLoad;
  T.slowRecord = opt.cpu && opt.cpu->slowRecord;
  T.slowBitOps = opt.cpu && opt.cpu->slowBitOps;
  T.incDec = opt.cpu && opt.cpu->incDec;
  T.leaAgu = opt.cpu && opt.cpu->leaAgu;
  T.spreadRegs = 0;
  T.spreadFP = opt.cpu && opt.cpu->tune & CT_WAW_FP;
  if (opt.cpu && opt.cpu->cost && opt.optLevel) {
    u8 tn = opt.cpu->tune;
    T.spreadRegs = opt.cpu->ooo && !opt.cpu->group ? ((tn & CT_VEC_INORDER ? 1 << RC_VEC : 0) | (tn & CT_FP_INORDER ? 1 << RC_FP : 0) | (tn & CT_SPREAD ? 1 << RC_INT : 0)) : 0xff;
  }
  M.unroll = opt.unroll >= 0 ? (u8)opt.unroll : 4;
  M.unrollKnown = opt.unroll < 0 && opt.cpu && opt.cpu->tune & CT_NO_UNROLL;
  u8 md = opt.cpu && opt.cpu->cost ? opt.cpu->mulDigits(OC_MUL, T.shAddCls) : 0;
  M.mulDigits = opt.optSize && (features & FT_MUL) ? 0 : T.mulDigits > md ? T.mulDigits
                                                                          : md;
  M.mulImmDigits = opt.optSize && (features & FT_MUL)     ? 0
                   : opt.cpu && opt.cpu->cost && T.mulImm ? opt.cpu->mulDigits(OC_MULI, T.shAddCls)
                                                          : M.mulDigits;
  M.mulImm = T.mulImm;
  M.shAdd = T.shAdd;
  M.shSub = T.shSub;
  M.balance = T.balance;
  M.cost = &T;
  M.latFAdd = T.latFAdd;
  M.latFMA = T.latFMA;
  if (opt.cpu && opt.cpu->cost) {
    const CpuModel& c = *opt.cpu;
    M.width = c.width;
    M.latAlu = c.of(OC_ALU).lat;
    M.latShift = c.of(OC_SHIFT).lat;
    M.latMul = c.of(W == 64 ? OC_MUL64 : OC_MUL).lat;
    M.latDiv = c.of(W == 64 ? OC_DIV64 : OC_DIV).lat;
    M.latFAdd = c.of(OC_FADD).lat;
    // backends class fused multiply-adds as products; a late forwarded addend shortens a chain of them
    M.latFMA = c.fmaAcc ? c.fmaAcc : c.of(OC_FMA).lat;
  }
  M.ownHelpers = own;
  M.prefetchAhead = opt.cpu && opt.cpu->ahead ? opt.cpu->ahead : T.prefetchAhead;
  M.prefetchLine = opt.cpu && opt.cpu->line ? opt.cpu->line : T.prefetchLine;
  M.cloop = T.cloop;
  M.froundModes = T.froundModes;
  M.fminmaxModes = T.fminmaxModes;
  M.halfFromDouble = T.halfFromDouble;
  M.excess = T.excessFloat;
  M.satAbs = T.satAbs;
  M.fpAligned = T.fpAligned;
  M.addr = T.addr;
  M.addr.intRegs = M.addr.fpRegs = 0;
  u8 x87 = 0;
  for (u32 r = 0; r < NPHYS; r++) {
    bool a = T.ri.allocatable.has(r);
    M.addr.intRegs += a && (T.ri.cls[r] == RC_INT || T.ri.cls[r] == RC_ADDR);
    M.addr.fpRegs += a && T.ri.cls[r] == RC_FP;
    x87 += a && T.ri.cls[r] == RC_X87;
  }
  if (!M.addr.fpRegs)
    M.addr.fpRegs = x87;
}

RIVR_NOINLINE static void verifyIR(IRModule& M, const CompileOptions& opt, const char* stage, const Vec<u8>* only = nullptr) {
  if (!opt.verifyIr)
    return;
  for (const Global& g : M.globals)
    if (g.sect != Global::NONE && g.tls != (g.sect == Global::TDATA || g.sect == Global::TBSS))
      fatal("verify-ir (%s): global '%s' tls/section mismatch", stage, S(g.name));
  for (IRFunc* f : M.funcs)
    if (f->blocks.n && (!only || f->index >= only->n || (*only)[f->index]))
      irVerify(M, f, stage);
}

struct IRStats {
  u32 before, after;
};

static u32 irSize(IRFunc* f) {
  u32 n = 0;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      n += !i->dead && i->op != Op::DbgValue;
  return n;
}

// Summarize private functions in emission order. Unknown callees preserve only the ABI set.
static RegSet preservedRegs(Target& T, const MFunc& f, const Vec<RegSet>& known, bool callsOnly) {
  RegSet keep = T.ri.localRegs;
  Vec<u32> uses, defs;
  for (const MBlock& b : f.blocks)
    for (const MInst& m : b.insts) {
      if ((m.flags & MF_DBG) || m.op == T.ri.entry || m.op == OP_TABLE)
        continue;
      if (m.op == OP_ASM || (!callsOnly && m.op == T.ri.tailCall))
        return {};
      if (m.op == T.ri.directCall) {
        if (m.sym >= known.n)
          return {};
        for (u32 w = 0; w < countof(keep.w); w++)
          keep.w[w] &= known[m.sym].w[w];
        continue;
      }
      InstOpsView ops = instOperandsView(T, f, m, uses, defs);
      if (ops.clobber)
        return {};
      if (!callsOnly)
        for (u32 j = 0; j < ops.dn; j++)
          keep.clr(ops.dp[j]);
    }
  return keep;
}

static bool regSetAny(const RegSet& s) {
  for (u32 w = 0; w < countof(s.w); w++)
    if (s.w[w])
      return true;
  return false;
}

static void trimMFunc(MFunc& mf, Vec<MBlock>& blockPool) {
  for (u32 k = 0; k < mf.blocks.n; k++) {
    if (blockPool.n < 128) {
      MBlock b = std::move(mf.blocks[k]);
      b.insts.clear();
      trimVec(b.insts, 32768);
      b.succs.clear();
      trimVec(b.succs, 1024);
      b.weight.clear();
      trimVec(b.weight, 1024);
      b.rem = b.isEhPad = b.isDeopt = false;
      b.ehPad = -1;
      b.ehAction = b.savedIn = b.savedOut = 0;
      blockPool.push(std::move(b));
    }
  }
  mf.blocks.clear();
  if (mf.blocks.cap > 256)
    mf.blocks.reset();
  mf.callKnown = nullptr;
  mf.an.valid = 0;
  trimNestedVec(mf.an.loops, 64, 1024);
  trimNestedVec(mf.an.nest.exits, 64, 1024);
  const TrimVec vecs[] = {
      TRIM_VEC(mf.vclass),
      TRIM_VEC(mf.vsub),
      TRIM_VEC(mf.slots),
      TRIM_VEC(mf.frameAt),
      TRIM_VEC(mf.cfiBody),
      TRIM_VEC(mf.cfiEntry),
      TRIM_VEC(mf.savedSets),
      TRIM_VEC(mf.savedCfi),
      TRIM_VEC(mf.an.preds.off),
      TRIM_VEC(mf.an.preds.data),
      TRIM_VEC(mf.an.doms.idom),
      TRIM_VEC(mf.an.doms.place),
      TRIM_VEC(mf.an.doms.rpo),
      TRIM_VEC(mf.an.doms.in),
      TRIM_VEC(mf.an.doms.out),
      TRIM_VEC(mf.an.freqs.depth),
      TRIM_VEC(mf.an.freqs.freq),
      TRIM_VEC(mf.an.live.inOff),
      TRIM_VEC(mf.an.live.in),
      TRIM_VEC(mf.an.live.outOff),
      TRIM_VEC(mf.an.live.out),
      TRIM_VEC(mf.an.nest.in),
      TRIM_VEC(mf.an.nest.inner),
      TRIM_VEC(mf.an.nest.parent),
      TRIM_VEC(mf.an.nest.pre),
  };
  trimVecs(vecs, countof(vecs));
}

// ld takes the symbol at the start of a Mach-O section for that of all of it, a weak one is never there
static bool weakBehind(const Target& T, const CompileOptions& opt, bool weak) { return weak && T.macho && opt.object; }

RIVR_NOINLINE static void codegenFunc(IRModule& M, Target& T, const CompileOptions& opt, Obj& o, IRFunc* f, const IRStats* stats,
                                      Vec<RegSet>& known, bool baseline = false) {
  u32 expanded = 0, vectors = 0;
  if (stats)
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        if (!i->dead && i->op != Op::DbgValue) {
          expanded++;
          vectors += isVecTy(i->ty);
        }
  if (M.stopped())
    return;
  splitCriticalEdges(M, f);
  static thread_local MFunc mf;
  static thread_local Vec<MBlock> blockPool;
  auto stopped = [&] {
    if (!M.stopped())
      return false;
    trimMFunc(mf, blockPool);
    return true;
  };
  mf.blocks.clear();
  for (u32 k = 0; k < f->blocks.n && blockPool.n; k++) {
    mf.blocks.push(std::move(blockPool.back()));
    blockPool.pop();
  }
  mf.name = 0;
  mf.line = mf.file = mf.index = mf.nparams = 0;
  mf.nvregs = VREG0;
  mf.vclass.clear();
  mf.vsub.clear();
  mf.slots.clear();
  mf.outArgs = mf.argHome = 0;
  mf.hasCalls = mf.hasAlloca = mf.hasEh = mf.returnsTwice = mf.scalableSlots = mf.wideVec = mf.jitCC = mf.hasTraps = mf.hasDbg = mf.hasSafepoints = mf.asmPush = false;
  mf.baseline = baseline;
  mf.window = RegSet{};
  mf.loopAlign = mf.loopPad = mf.fetch = mf.fetchBlock = 0;
  mf.callWord = false;
  mf.usedRegs = RegSet{};
  mf.callPreserved = RegSet{};
  mf.callKnown = nullptr;
  for (u32 c = 0; c < RC_COUNT; c++)
    mf.order[c].clear();
  mf.frameSize = mf.cfaFromSP = 0;
  mf.zero = MInst{};
  mf.frameAt.clear();
  mf.cfiBody.clear();
  mf.cfiEntry.clear();
  mf.savedSets.clear();
  mf.savedCfi.clear();
  mf.an.valid = 0;
  mf.asms = &M.asms;
  mf.size = opt.optSize;
  mf.level = (opt.tierFast || baseline) ? 0 : (u8)opt.optLevel;
  mf.counted = f->pgoEntry > 0;
  mf.verify = opt.verifyMir;
  // Pc: the backends' address of a function, of this one at the
  // instruction computing it (MF_HERE)
  bool hasPc = false;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      if (i->op == Op::Pc) {
        i->op = Op::Func;
        i->imm = FUNC_HERE;
        hasPc = true;
      }
  T.isel(M, *f, mf);
  mf.cfgChanged();
  releaseBody(f);
  if (stopped())
    return;
  if (hasPc)
    for (MBlock& b : mf.blocks)
      for (MInst& m : b.insts) {
        // (a variable holding it: unavailable)
        if (m.flags & MF_DBG) {
          for (u32 k = 0; k < dbgPieces(m); k++)
            if (dbgKind(m, k) == DK_FUNC && (u32)(k ? m.coff : m.imm) == FUNC_HERE)
              setDbgKind(m, k, DK_NONE);
        } else if (m.op != OP_TABLE && m.op != OP_ASM && T.symKind(m.op) == SYM_FUNC && m.sym == FUNC_HERE) {
          m.sym = f->index;
          m.flags |= MF_HERE;
        }
      }
  if (opt.verifyMir)
    verifyMIR(T, M, mf, false);
  if (!baseline)
    deadDefs(mf, T);
  if (!baseline && opt.optLevel >= 2 && opt.optSize < 2 && !opt.jitFast)
    hoistInvariants(mf, T);
  if (opt.dumpMir)
    printMFunc(T, M, mf, stdout);
  if (opt.verifyMir)
    checkDefined(mf, T, f);
  if (!baseline && mf.hasCalls && known.n) {
    mf.callPreserved = preservedRegs(T, mf, known, true);
    mf.callKnown = opt.optLevel >= 2 && regSetAny(T.ri.localRegs) ? &known : nullptr;
  }
  SpillStats spill;
  u32 slots = regalloc(mf, T, stats ? &spill : nullptr);
  if (stopped())
    return;
  T.afterAlloc(mf);
  mf.cfgChanged();
  if (!baseline && opt.optLevel)
    fuseSpills(mf, T, slots);
  if (!baseline && opt.optLevel && !opt.jitFast)
    mergeTails(mf, T);
  clearStale(mf, T, slots);
  if (opt.verifyMir)
    verifyMIR(T, M, mf, true);
  u64 est[2] = {0, 0};
  if (!baseline && opt.cpu && opt.optLevel && schedule(mf, T, *opt.cpu, opt.schedStats ? est : nullptr) && opt.schedStats)
    fprintf(stderr, "%s: %llu -> %llu cycles\n", S(f->name), (unsigned long long)est[0], (unsigned long long)est[1]);
  if (!baseline)
    shareTempSlots(mf);
  if (M.debug)
    markSpillWrites(mf, T);
  T.finalize(mf);
  mf.cfgChanged();
  mf.cfaFromSP = (T.stackUp ? -mf.frameSize : mf.frameSize) + T.cfaEntry;
  if (!baseline && opt.optLevel)
    placeBlocks(mf, T);
  if (!baseline && opt.optLevel >= 2 && !opt.optSize && !opt.jitFast)
    duplicateTails(mf, T);
  if (M.debug)
    debugLocations(mf, T);
  if (opt.dumpAsm)
    printMFunc(T, M, mf, stdout);
  u32 ops = 0, branches = 0;
  if (stats)
    for (const MBlock& b : mf.blocks)
      for (const MInst& m : b.insts)
        if (!(m.flags & MF_DBG) && m.op != OP_TABLE) {
          ops++;
          branches += blockJump(T, m);
        }
  if (opt.cpu) {
    mf.loopAlign = opt.cpu->loopAlign;
    mf.loopPad = opt.cpu->loopPad;
    mf.fetch = opt.cpu->fetch;
    mf.fetchBlock = opt.cpu->fetchBlock;
    mf.callWord = opt.cpu->tune & CT_CALL_WORD;
  }
  if (!f->exported && opt.optLevel >= 2 && T.ri.directCall != OP_DBG) {
    if (!known.n)
      known.resize(M.funcs.n);
    known[f->index] = preservedRegs(T, mf, known, false);
  }
  if (weakBehind(T, opt, f->weak) && !o.text.n)
    o.text.resize(SECT_ALIGN);
  T.emit(mf, o);
  if (stats)
    fprintf(stderr, "opt-stats %s ops=%u branches=%u spills=%u reloads=%u frame=%lld bytes=%u folded=%u ir_in=%u ir_opt=%u ir_out=%u vectors=%u id=%u\n",
            S(f->name), ops, branches, spill.stores, spill.loads, (long long)mf.frameSize, o.funcs[f->index].size, spill.folded,
            stats->before, stats->after, expanded, vectors, f->index);
  o.funcs[f->index].local = !f->exported;
  o.funcs[f->index].weak = f->weak;
  o.funcs[f->index].alias = f->alias;
  o.funcs[f->index].section = f->section;
  if (f->hasEh) {
    for (i32 gi : f->ehTypes)
      o.funcs[f->index].ehTypes.push(gi);
    for (auto a : f->ehActions)
      o.funcs[f->index].ehActions.push(a);
  }
  callIslands(T, o, false);
  trimMFunc(mf, blockPool);
}

static void checkPureConstFunc(const IRModule& M, IRFunc* f, const Vec<u32>* sccId, u32 sid,
                               Vec<u8>& bcolor, bool& allPure, bool& allConst) {
  auto hasCycle = [&]() -> bool {
    u32 nb = f->blocks.n;
    for (u32 k = 0; k < nb; k++)
      f->blocks[k]->id = k;
    bcolor.assign(nb, 0);
    struct Frame {
      Block* b;
      u32 si;
    };
    Vec<Frame> stk;
    bcolor[f->blocks[0]->id] = 1;
    stk.push(Frame{f->blocks[0], 0});
    while (stk.n) {
      Frame& top = stk.back();
      if (top.si < top.b->succs.n) {
        Block* s = top.b->succs[top.si++];
        if (bcolor[s->id] == 1)
          return true;
        if (!bcolor[s->id]) {
          bcolor[s->id] = 1;
          stk.push(Frame{s, 0});
        }
      } else {
        bcolor[top.b->id] = 2;
        stk.pop();
      }
    }
    return false;
  };
  auto safeInBounds = [&](Inst* ad, u32 sz, bool allowRO) -> bool {
    if (!sz)
      return false;
    i64 off = 0;
    Inst* base = addrBase(ad, off);
    if (off < 0)
      return false;
    if (base->op == Op::Slot)
      return (u64)off + sz <= f->slots[(u32)base->imm].size;
    if (allowRO && readOnlyObject(M, base))
      return (u64)off + sz <= M.globals[(u32)base->imm].size;
    return false;
  };
  u32 nf = M.funcs.n;
  if (allConst && hasCycle())
    allConst = false;
  for (Block* b : f->blocks) {
    for (Inst* i : b->insts) {
      if (i->dead || i->op == Op::DbgValue || i->op == Op::SlotEnd || i->op == Op::Prefetch)
        continue;
      if (i->vol) {
        allPure = false;
        allConst = false;
        return;
      }
      Op o = i->op;
      if (o == Op::Ret) {
        if (i->imm == RET_NEVER) {
          allPure = false;
          allConst = false;
          return;
        }
        continue;
      }
      if (o == Op::Br || o == Op::CondBr || o == Op::Switch || o == Op::JumpTable || o == Op::CountSet ||
          o == Op::CountBr || o == Op::Phi || o == Op::Arg || o == Op::Const || o == Op::Slot ||
          o == Op::Global || o == Op::Func || o == Op::CallRes)
        continue;
      if (o == Op::Load) {
        if (allConst && !safeInBounds(i->args[0], i->size, true))
          allConst = false;
        continue;
      }
      if (o == Op::VLoad) {
        allConst = false;
        continue;
      }
      if (o == Op::Store) {
        Inst* obj = addrObject(i->args[0]);
        if (!obj || obj->op != Op::Slot) {
          allPure = false;
          allConst = false;
          return;
        }
        if (allConst && !safeInBounds(i->args[0], i->size, false))
          allConst = false;
        continue;
      }
      if (o == Op::VStore || o == Op::MemCopy || o == Op::MemSet) {
        Inst* obj = addrObject(i->args[0]);
        if (!obj || obj->op != Op::Slot) {
          allPure = false;
          allConst = false;
          return;
        }
        allConst = false;
        continue;
      }
      if (o == Op::Call) {
        if ((u64)i->imm >= nf) {
          allPure = false;
          allConst = false;
          return;
        }
        u32 gi = (u32)i->imm;
        if (sccId ? (*sccId)[gi] == sid : gi == f->index) {
          allConst = false;
          continue;
        }
        IRFunc* g = M.funcs[gi];
        if (!g->isPure && !g->isConst) {
          allPure = false;
          allConst = false;
          return;
        }
        if (!g->isConst)
          allConst = false;
        continue;
      }
      if (o >= Op::DivS && o <= Op::RemU) {
        if (allConst) {
          Inst* d = i->args[1];
          u32 w = i->imm ? (u32)i->imm : M.wordBits;
          u64 m = lowMask(w);
          u64 dv = d->op == Op::Const ? (u64)d->imm & m : 0;
          if (d->op != Op::Const || !dv || ((o == Op::DivS || o == Op::RemS) && dv == m))
            allConst = false;
        }
        continue;
      }
      if ((o == Op::Clz || o == Op::Ctz) && i->sign) {
        allConst = false;
        continue;
      }
      if (!isPure(o)) {
        allPure = false;
        allConst = false;
        return;
      }
    }
  }
}

// Thread-local variables' addresses, all in one block (layoutTls) or, on Mach-O,
// all of one variable (tlvDescriptors): one call for them, in the nearest block
// that dominates all uses and is in no loop.
static void callTls(IRModule& M, IRFunc* f, Inst** vars, u32 n) {
  auto up = [&](Block* b) { return f->blocks[(u32)f->domIdom[b->id]]; };
  Block* at = nullptr;
  for (u32 v = 0; v < n; v++) {
    Inst*& i = vars[v];
    bool used = false;
    for (const Inst* u : i->users)
      used |= u->op != Op::DbgValue;
    if (!used || f->domIdom[i->bb->id] < 0) {
      if (used) {  // in unreachable code
        i->op = Op::Const;
        i->imm = 0;
      } else {
        killInst(i);
      }
      i = nullptr;
      continue;
    }
    if (!at)
      at = i->bb;
    while (!irDominates(f, at, i->bb))
      at = up(at);
  }
  irEpoch++;
  memEpoch++;
  if (!at)
    return;
  Vec<u8> in;
  for (Block* h = at;; h = up(h)) {
    if (irLoopHeader(f, h)) {
      Vec<Block*> latches;
      for (Block* p : h->preds)
        if (irDominates(f, h, p))
          latches.push(p);
      in.assign(f->blocks.n, 0);
      irLoopBody(f, h, latches, in);
      if (in[at->id] && up(h) != h)
        at = up(h);
    }
    if (up(h) == h)
      break;
  }
  u32 k = 0;
  while (k < at->insts.n) {
    const Inst* i = at->insts[k];
    if (i->op != Op::Phi && i->op != Op::Arg && i->op != Op::EhPtr && i->op != Op::EhSel)
      break;
    k++;
  }
  for (u32 j = k; j < at->insts.n; j++)
    if (const Inst* i = at->insts[j]; !i->dead && i->op == Op::Global && M.globals[(u32)i->imm].tls) {
      k = j;
      break;
    }
  Inst* desc = M.tlsDesc < 0 && !M.tlsEach ? nullptr : f->emitAt(at, k++, Op::Global);
  Inst* block = nullptr;
  if (M.tlsEach) {
    while (!*vars)
      vars++, n--;
    desc->imm = M.tlsAt[(u32)(*vars)->imm];
  } else if (desc)
    desc->imm = M.tlsDesc;
  if (M.tlvSig >= 0) {
    Inst* fn = f->emitAt(at, k++, Op::Load, IT_W, IRFunc::zeroLoc, desc);
    fn->size = (u8)(M.ptrBits / 8);
    block = f->emitAt(at, k++, Op::CallInd, IT_W, IRFunc::zeroLoc, fn);
    addArg(block, desc);
    block->imm = M.tlvSig;
  } else {
    const IRFunc& get = *M.funcs[(u32)M.tlsBlock];
    if (get.blocks.n == 1 && !M.tlsEach) {  // a few instructions, in place of a call
      Vec<Inst*> map;
      map.resize(get.nextId);
      for (Inst* x : get.blocks[0]->insts) {
        if (x->op == Op::Ret)
          block = map[x->args[0]->id];
        else if (x->op == Op::Arg)
          map[x->id] = desc;
        else if (!x->dead && x->op != Op::DbgValue) {
          Inst* c = map[x->id] = irCloneInst(f, x, at);
          c->loc = IRFunc::zeroLoc;
          for (Inst* a : x->args)
            addArg(c, map[a->id]);
          at->insts.insert(k++, c);
        }
      }
    } else {
      block = f->emitAt(at, k++, Op::Call);
      if (desc)
        addArg(block, desc);
      block->imm = M.tlsBlock;
    }
  }
  for (u32 v = 0; v < n; v++) {
    Inst* i = vars[v];
    if (!i)
      continue;
    i64 off = M.tlsEach ? 0 : M.tlsPtr ? i->imm
                                       : M.tlsAt[(u32)i->imm];
    if (!off && !M.tlsPtr) {
      replaceAllUses(i, block);
      killInst(i);
      continue;
    }
    // the variable's instruction in place: a function may have many
    Inst* o = f->emitAt(at, k, M.tlsPtr ? Op::Global : Op::Const);
    o->imm = off;
    i->op = Op::Add;
    i->imm = 0;
    addArg(i, block);
    addArg(i, o);
  }
}

RIVR_NOINLINE static void lowerTls(IRModule& M, IRFunc* f) {
  Vec<Inst*> vars;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      if (!i->dead && i->op == Op::Global && M.globals[(u32)i->imm].tls)
        vars.push(i);
  if (!vars.n)
    return;
  ensureDominators(f);
  if (!M.tlsEach)
    return callTls(M, f, vars.p, vars.n);
  std::stable_sort(vars.p, vars.p + vars.n, [](const Inst* a, const Inst* b) { return a->imm < b->imm; });
  for (u32 k = 0, e; k < vars.n; k = e) {
    for (e = k + 1; e < vars.n && vars[e]->imm == vars[k]->imm;)
      e++;
    callTls(M, f, vars.p + k, e - k);
  }
}

static void expandFast(IRModule& M, IRFunc* f) {
  if (M.tlsBlock >= 0 || M.tlsEach)
    lowerTls(M, f);
  expand(M, f);
  if (M.level && f->slots.n)
    optimize(M, f, 0);  // drops the slot ends of the expansion
  expandProducts(M, f);
  expandLoneSwaps(M, f);
  if (f->hasEh)
    demoteOverPads(M, f);
}

static void expandFunc(IRModule& M, IRFunc* f, u32 optLevel) {
  if (M.tlsBlock >= 0 || M.tlsEach)
    lowerTls(M, f);
  expand(M, f);
  tidyExpanded(M, f, optLevel);
  expandProducts(M, f);
  if (optLevel)
    shrinkConstants(M, f);
  expandLoneSwaps(M, f);
  if (optLevel) {
    formCarries(M, f);
    formWideCompares(M, f);
  }
  if (f->hasEh)
    demoteOverPads(M, f);
}

// the C runtime starts the program: objects for macOS and, without rivr's runtime, for Windows
static bool cRuntime(const IRModule& M, const Target& T, const CompileOptions& opt) {
  if (!opt.object || !(T.pe || T.macho))
    return false;
  for (const IRFunc* f : M.funcs)
    if (T.pe && T.argsFn && S(f->name) == std::string_view(T.argsFn))
      return false;
  return true;
}

static void initObj(IRModule& M, Target& T, const CompileOptions& opt, Obj& o) {
  o.ir = &M;
  for (Sym s : M.imports)
    o.imports.push(s);
  o.funcs.resize(M.funcs.n);
  if (opt.startStub && M.hasMain && !cRuntime(M, T, opt)) {
    o.startOff = o.text.n;
    T.emitStart(o, M.mainIdx, M.funcs[M.mainIdx]->retTy, M.funcs[M.mainIdx]->nparams != 0);
    o.startSize = o.text.n - o.startOff;
  }
}

static void computeMainCalled(IRModule& M, const Vec<u8>& done) {
  if (!M.hasMain)
    return;
  M.mainCalled = 0;
  for (const Global& gl : M.globals)
    for (const GlobalRef& r : gl.refs)
      if (r.func && r.index == M.mainIdx) {
        M.mainCalled = 1;
        return;
      }
  for (IRFunc* g : M.funcs)
    if (done[g->index])
      for (Block* b : g->blocks)
        for (Inst* i : b->insts)
          if (!i->dead && (i->op == Op::Call || i->op == Op::Func) && (u32)i->imm == M.mainIdx) {
            M.mainCalled = 1;
            return;
          }
}

static void updateNoCapture(const IRModule& M, IRFunc* f) {
  if (f->exported || !f->nparams || !f->blocks.n)
    return;
  if (f->noCapture.n < f->nparams)
    f->noCapture.resize(f->nparams);
  bool need = false;
  for (u32 j = 0; j < f->nparams; j++)
    need |= !f->noCapture[j];
  if (!need)
    return;
  SmallVec<u8, 16> prev;
  for (u32 j = 0; j < f->nparams; j++)
    prev.push(f->noCapture[j]);
  for (Block* b : f->blocks)
    for (Inst* a : b->insts)
      if (!a->dead && a->op == Op::Arg && (u32)a->imm < f->nparams) {
        u32 j = (u32)a->imm;
        if (!prev[j]) {
          if (a->aux || a->ty != IT_W || addressEscapes(a, nullptr, &M))
            f->noCapture[j] = 2;
          else if (!f->noCapture[j])
            f->noCapture[j] = 1;
        }
      }
  for (u32 j = 0; j < f->nparams; j++)
    if (!f->noCapture[j])
      f->noCapture[j] = j < f->paramTy.n && f->paramTy[j] == IT_W ? 1 : 2;
}

RIVR_NOINLINE static void compileFused(IRModule& M, Target& T, const CompileOptions& opt, Obj& o, bool lib, const Vec<u8>& done,
                                       Vec<u8>& live) {
  computeMainCalled(M, done);
  Vec<RegSet> known;
  initObj(M, T, opt, o);
  Vec<u8> liveGlob;
  Vec<u32> work;
  reachRoots(M, lib, false, live, liveGlob, work);
  auto pushWork = [&](u32 fi) { work.push(fi); };
  while (work.n) {
    IRFunc* f = M.funcs[work.back()];
    work.pop();
    for (Block* b : f->blocks)
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        if ((i->op == Op::Call || i->op == Op::Func) && !live[i->imm] &&
            !(i->op == Op::Call && inlineHelper(M, (u32)i->imm))) {
          live[i->imm] = 1;
          work.push((u32)i->imm);
        } else if (i->op == Op::Global) {
          markGlobalLive(M, (u32)i->imm, liveGlob, live, pushWork);
        }
      }
  }
  Vec<u32> ord;
  bool useCallOrder = opt.optLevel >= 2 || M.hasPgo;
  if (useCallOrder) {
    orderFunctions(M, live, ord);
  } else {
    for (u32 fi = 0; fi < M.funcs.n; fi++)
      if (live[fi] && done[fi])
        ord.push(fi);
  }
  Vec<u8> bcolor, compiled;
  compiled.assign(M.funcs.n, 0);
  Vec<u32> extra;
  auto pushExtra = [&](u32 fi) { extra.push(fi); };
  const bool fastTier = opt.baseline || opt.tierFast;
  auto compileOne = [&](u32 idx) {
    if (idx >= done.n || !done[idx] || compiled[idx] || M.stopped())
      return;
    compiled[idx] = 1;
    IRFunc* f = M.funcs[idx];
    u32 before = opt.optStats ? irSize(f) : 0;
    if (opt.tierFast)
      optimizeFast(M, f);
    else if (!opt.baseline)
      optimize(M, f, opt.optLevel);
    if (M.stopped())
      return;
    IRStats stats{};
    if (opt.optStats)
      stats = {before, irSize(f)};
    if (opt.verifyIr)
      irVerify(M, f, "opt");
    if (!fastTier && opt.optLevel && !f->exported && f->blocks.n && !f->isConst) {
      bool pure = true, cst = true;
      checkPureConstFunc(M, f, nullptr, 0, bcolor, pure, cst);
      if (pure) {
        f->isPure = true;
        if (cst)
          f->isConst = true;
      }
    }
    buildErrorsFunc(M, f, true);
    if (fastTier)
      expandFast(M, f);
    else
      expandFunc(M, f, opt.optLevel);
    if (opt.verifyIr)
      irVerify(M, f, "expand");
    for (Block* b : f->blocks)
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        if ((i->op == Op::Call || i->op == Op::Func) && !live[i->imm] &&
            !(i->op == Op::Call && inlineHelper(M, (u32)i->imm))) {
          live[i->imm] = 1;
          extra.push((u32)i->imm);
        } else if (i->op == Op::Global) {
          markGlobalLive(M, (u32)i->imm, liveGlob, live, pushExtra);
        }
      }
    if (!fastTier && opt.optLevel)
      updateNoCapture(M, f);
    codegenFunc(M, T, opt, o, f, opt.optStats ? &stats : nullptr, known, fastTier);
  };
  for (u32 idx : ord)
    compileOne(idx);
  for (u32 ei = 0; ei < extra.n; ei++)
    compileOne(extra[ei]);
  exitOnErrors();
  for (IRFunc* f : M.funcs)
    if (!live[f->index])
      releaseBody(f);
}

RIVR_NOINLINE static void compileBatch(IRModule& M, Target& T, const CompileOptions& opt, Obj& o, bool lib, const Vec<u8>& done,
                                       Vec<u8>& live) {
  computeMainCalled(M, done);
  Vec<u32> ord;
  bool useCallOrder = opt.optLevel >= 2 || M.hasPgo;
  if (useCallOrder)
    orderFunctions(M, done, ord);
  Vec<IRStats> stats;
  if (opt.optStats)
    stats.resize(M.funcs.n);
  Vec<u8> bcolor;
  const bool fastTier = opt.baseline || opt.tierFast;
  for (IRFunc* f : M.funcs)
    if (done[f->index]) {
      if (opt.optStats)
        stats[f->index].before = irSize(f);
      if (opt.tierFast)
        optimizeFast(M, f);
      else if (!opt.baseline)
        optimize(M, f, opt.optLevel);
      if (opt.optStats)
        stats[f->index].after = irSize(f);
      if (!fastTier && opt.optLevel && !f->exported && f->blocks.n && !f->isConst) {
        bool pure = true, cst = true;
        checkPureConstFunc(M, f, nullptr, 0, bcolor, pure, cst);
        if (pure) {
          f->isPure = true;
          if (cst)
            f->isConst = true;
        }
      }
      if (!fastTier && opt.optLevel)
        updateNoCapture(M, f);
    }
  verifyIR(M, opt, "opt", &done);
  reach(M, lib, false, M.reach);
  buildErrors(M, done);
  for (IRFunc* f : M.funcs)
    if (done[f->index]) {
      if (fastTier)
        expandFast(M, f);
      else
        expandFunc(M, f, opt.optLevel);
    }
  verifyIR(M, opt, "expand", &done);
  if (opt.dumpIr)
    irPrint(M, stdout, &done);
  reach(M, lib, false, live);
  if (M.cc == CC_I386 && opt.optLevel && !fastTier)
    i386Regparm(M);

  Vec<RegSet> known;
  initObj(M, T, opt, o);
  for (IRFunc* f : M.funcs)
    if (!live[f->index])
      releaseBody(f);
  if (useCallOrder) {
    Vec<u8> emitted;
    emitted.assign(M.funcs.n, 0);
    for (u32 fi : ord)
      if (fi < M.funcs.n && live[fi] && M.funcs[fi]->blocks.n) {
        emitted[fi] = 1;
        codegenFunc(M, T, opt, o, M.funcs[fi], opt.optStats ? &stats[fi] : nullptr, known, fastTier);
      }
    for (IRFunc* f : M.funcs)
      if (live[f->index] && !emitted[f->index] && f->blocks.n)
        codegenFunc(M, T, opt, o, f, opt.optStats ? &stats[f->index] : nullptr, known, fastTier);
  } else {
    for (IRFunc* f : M.funcs)
      if (live[f->index] && f->blocks.n)
        codegenFunc(M, T, opt, o, f, opt.optStats ? &stats[f->index] : nullptr, known, fastTier);
  }
}

// the small writable globals the code uses are placed around gp, the
// smallest first, as many as the window holds
RIVR_NOINLINE static void nearGlobals(IRModule& M, const Target& T, const Vec<u8>& done, Obj& o) {
  Vec<u8> used;
  used.assign(M.globals.n, 0);
  for (const IRFunc* f : M.funcs)
    if (done[f->index])
      for (const Block* b : f->blocks)
        for (const Inst* i : b->insts)
          if (!i->dead && i->op != Op::DbgValue)
            for (const Inst* a : i->args)
              if (a->op == Op::Global)
                used[(u32)a->imm] = 1;
  // the padding before the first one and what is between data and zeroed data
  u64 gap = SECT_ALIGN, al = 0;
  for (const Global& g : M.globals)
    if (g.sect == Global::TDATA)
      gap += alignUp(g.size, g.align) + g.align;
    else if (g.sect == Global::BSS && g.align > SECT_ALIGN)
      al = std::max<u64>(al, g.align);
  gap += al;
  const bool zeroed = gap <= T.gpWindow / 2;
  Vec<Pair<u64, u32>> small;
  for (u32 g = 0; g < M.globals.n; g++) {
    const Global& gl = M.globals[g];
    if (used[g] && !gl.section && (gl.sect == Global::DATA || (gl.sect == Global::BSS && zeroed)) && gl.align <= SECT_ALIGN)
      small.push(Pair<u64, u32>{alignUp(gl.size, gl.align), g});
  }
  std::sort(small.p, small.p + small.n, [](const Pair<u64, u32>& a, const Pair<u64, u32>& b) {
    return a.first != b.first ? a.first < b.first : a.second < b.second;
  });
  u64 room = T.gpWindow - SECT_ALIGN - (zeroed ? gap : 0);
  for (const Pair<u64, u32>& s : small) {
    if (s.first > room)
      break;
    room -= s.first;
    M.globals[s.second].near = o.nearGp = true;
  }
}

// the near globals end the data and begin the zeroed data, by falling
// alignment: no padding between them
static void dataOrder(const IRModule& M, Vec<u32>& order) {
  Vec<u32> near, zeroed;
  for (u32 g = 0; g < M.globals.n; g++)
    (M.globals[g].near ? near : M.globals[g].sect == Global::BSS ? zeroed
                                                                 : order)
        .push(g);
  std::stable_sort(near.p, near.p + near.n, [&](u32 a, u32 b) {
    const Global &x = M.globals[a], &y = M.globals[b];
    return x.sect != y.sect ? y.sect == Global::BSS : x.align > y.align;
  });
  for (u32 g : near)
    order.push(g);
  for (u32 g : zeroed)
    order.push(g);
}

RIVR_NOINLINE static void emitDataSections(IRModule& M, Target& T, const CompileOptions& opt, Obj& o, bool lib) {
  // the data neither the code nor the data kept refers to is left out
  // (constants used by value); libraries keep what they export
  Vec<u8> keep;
  keep.assign(M.globals.n, 0);
  Vec<u32> work;
  auto use = [&](u32 g) {
    if (!keep[g]) {
      keep[g] = 1;
      work.push(g);
    }
  };
  u32 nexport = 0;
  if (lib)
    for (u32 gi = 0; gi < M.globals.n; gi++)
      if ((M.globals[gi].exported && (!M.globals[gi].weak || M.globals[gi].keep)) || M.globals[gi].section || M.globals[gi].sect == Global::INITS)
        use(gi);
  if (M.tlsDir >= 0)
    use((u32)M.tlsDir);
  // the MIPS GOT: its reserved words and the words of all exported data after them
  if (o.got >= 0) {
    for (const Global& g : M.globals)
      nexport += g.exported && !g.tls;
    for (u32 gi = (u32)o.got; gi <= (u32)o.got + nexport; gi++)
      use(gi);
  }
  for (i32 g : {o.initArray, o.finiArray})
    if (g >= 0)
      use((u32)g);
  for (const Reloc& r : o.relocs)
    if (r.skind == RS_DATA)
      use(r.sym);
  for (const ObjFunc& of : o.funcs)
    for (i32 gi : of.ehTypes)
      if (gi >= 0)
        use((u32)gi);
  o.emitEhFrame = M.emitEhFrame;
  o.funcSections = opt.funcSections, o.dataSections = opt.dataSections;
  while (work.n) {
    const Global& g = M.globals[work.back()];
    work.pop();
    for (const GlobalRef& r : g.refs)
      if (!r.func)
        use(r.index);
  }
  // the frame table where code refers to it, its words of code addresses
  // relocated; Harvard targets: an empty one, code is no data there
  Vec<Pair<u32, u32>> ehStarts;
  if (M.ehFrame >= 0 && keep[(u32)M.ehFrame]) {
    Global& g = M.globals[(u32)M.ehFrame];
    if (T.dataVA)
      g.data.assign(4, 0);
    else
      buildEhFrame(o, T, g.data, ehStarts);
    g.size = g.data.n;
  }
  if (M.ehTable >= 0) {
    Global& g = M.globals[(u32)M.ehTable];
    Vec<u8> except;
    Vec<EhReloc> frameRefs, exceptRefs;
    g.data.clear();
    buildObjEh(o, T, g.data, frameRefs, except, exceptRefs, nullptr, true);
    g.data.resize(alignUp(g.data.n + 4, 8));  // zero: the end of the frames
    u32 at = g.data.n;
    for (const EhReloc& r : frameRefs)
      g.refs.push(r.kind == 1 ? GlobalRef{r.off, false, (u32)M.ehTable, (i64)at + r.addend}
                              : GlobalRef{r.off, true, r.kind ? M.ehPersonality : r.sym, 0});
    for (const EhReloc& r : exceptRefs)
      g.refs.push(GlobalRef{at + r.off, false, r.sym, 0});
    appendBytes(g.data, except);
    g.size = g.data.n;
  }
  for (Global& g : M.globals)
    if ((g.sect == Global::DATA || g.sect == Global::TDATA) && !g.section && !g.refs.n && g.data.n == g.size) {
      bool zero = true;
      for (u32 k = 0; zero && k < g.data.n; k++)
        zero = !g.data[k];
      if (zero)
        g.sect = g.sect == Global::TDATA ? Global::TBSS : Global::BSS;
    }
  o.dataSec.resize(M.globals.n);
  o.dataName.resize(M.globals.n);
  o.dataSection.resize(M.globals.n);
  o.dataExport.resize(M.globals.n);
  o.dataTls.assign(M.globals.n, 0);
  o.dataHidden.assign(M.globals.n, 0);
  o.dataOff.assign(M.globals.n, 0);
  o.dataSize.assign(M.globals.n, 0);
  Vec<u32> order;
  dataOrder(M, order);
  bool first = true;
  for (u32 gi : order) {
    Global& g = M.globals[gi];
    if (g.near && first) {
      first = false;
      o.nearOff = (g.sect == Global::BSS ? alignUp(o.data.n, SECT_ALIGN) : o.data.n) + T.gpWindow / 2;
    }
    keep[gi] &= !g.undef;
    o.dataSec[gi] = keep[gi] ? g.sect : (u8)Global::NONE;
    o.dataName[gi] = g.name;
    bool small = opt.object && keep[gi] && !g.section && (g.sect == Global::BSS || g.sect == Global::DATA) && g.size <= T.smallData;
    o.dataSection[gi] = !small ? g.section : strtab.intern(g.sect == Global::BSS ? ".sbss" : ".sdata");
    o.dataExport[gi] = g.exported ? (g.weak ? 2 : 1) : 0;
    o.dataTls[gi] = g.tls;
    o.dataHidden[gi] = g.hidden;
    if (!keep[gi])
      continue;
    if (g.tls && g.align > o.tlsAlign)
      o.tlsAlign = g.align;
    if (g.sect == Global::INITS) {
      o.initFn = (i32)g.refs[0].index;
      o.dataSec[gi] = Global::NONE;
      continue;
    }
    if (g.sect == Global::TLV) {
      o.dataOff[gi] = o.tlvs.n * g.size;
      o.dataSize[gi] = g.size;
      o.tlvs.push(g.refs[0].index);
      continue;
    }
    const bool behind = weakBehind(T, opt, g.weak);
    if (g.sect == Global::BSS || g.sect == Global::TBSS) {
      u64& cur = g.sect == Global::BSS ? o.bss : o.tbss;
      cur += behind && !cur;
      cur = alignUp(cur, g.align);
      o.dataOff[gi] = cur;
      o.dataSize[gi] = g.size;
      cur += g.size;
      continue;
    }
    Vec<u8>& sec = g.sect == Global::RODATA ? o.rodata : g.sect == Global::RELRO ? o.relro
                                                     : g.sect == Global::TDATA   ? o.tdata
                                                                                 : o.data;
    padTo(sec, alignUp(sec.n + (behind && !sec.n), g.align));
    o.dataOff[gi] = sec.n;
    o.dataSize[gi] = g.data.n;
    for (const GlobalRef& r : g.refs)
      o.dataRelocs.push(DataReloc{g.sect, sec.n + r.off, r.func ? (u8)(T.funcDesc ? RS_FDESC : RS_FUNC) : (u8)RS_DATA, r.index, r.addend});
    appendBytes(sec, g.data);
  }
  for (auto& s : ehStarts)
    o.dataRelocs.push(DataReloc{Global::RELRO, o.dataOff[(u32)M.ehFrame] + s.first, RS_FUNC, s.second, 0});
  if (ehStarts.n)
    o.ehSyms = (i64)(o.dataOff[(u32)M.ehFrame] + o.dataSize[(u32)M.ehFrame]) - M.ptrBits / 8;
  // an executable's descriptors of the functions whose values are taken:
  // the entry, and gp 0 (rivr code does not use it; LS_GP with pic, the
  // loader's DT_PLTGOT); objects get the linker's
  o.fdesc.assign(M.funcs.n, -1);
  if (!T.funcDesc || opt.object)
    return;
  auto desc = [&](u8 skind, u32 sym) {
    if (skind != RS_FDESC || o.fdesc[sym] >= 0)
      return;
    padTo(o.relro, alignUp(o.relro.n, 16));
    o.fdesc[sym] = (i64)o.relro.n;
    o.dataRelocs.push(DataReloc{Global::RELRO, o.relro.n + T.fdescEntry, RS_FUNC, sym, 0});
    if (T.pic || T.dynGp)
      o.dataRelocs.push(DataReloc{Global::RELRO, o.relro.n + T.fdescEntry + 8, RS_LAYOUT, LS_GP, 0});
    padTo(o.relro, o.relro.n + T.fdescEntry + 16);
  };
  for (u32 k = 0, n = o.dataRelocs.n; k < n; k++)
    desc(o.dataRelocs[k].skind, o.dataRelocs[k].sym);
  for (const Reloc& r : o.relocs)
    desc(r.skind, r.sym);
  if (T.jit)
    for (u32 k = 0; k < M.funcs.n; k++)
      if (o.funcs[k].emitted)
        desc(RS_FDESC, k);
}

// Bottom-up interprocedural isConst / isPure inference over private functions
// using Tarjan's SCC algorithm (callees before callers).
RIVR_NOINLINE static void inferPureConst(IRModule& M, const Vec<u8>& done) {
  u32 nf = M.funcs.n;
  if (!nf)
    return;
  Vec<Vec<u32>> adj;
  adj.resize(nf);
  for (u32 fi = 0; fi < nf; fi++) {
    IRFunc* f = M.funcs[fi];
    if (!done[fi] || f->exported || !f->blocks.n)
      continue;
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        if (!i->dead && i->op == Op::Call && (u64)i->imm < nf)
          adj[fi].push((u32)i->imm);
  }
  Vec<u32> idx, low, st, sccId;
  Vec<u8> onSt;
  idx.assign(nf, 0);
  low.assign(nf, 0);
  onSt.assign(nf, 0);
  sccId.assign(nf, ~0u);
  u32 nextIdx = 1, curScc = 0;
  Vec<u32> comp;
  Vec<u8> bcolor;
  auto processScc = [&]() {
    u32 sid = curScc++;
    for (u32 fi : comp)
      sccId[fi] = sid;
    bool rec = comp.n > 1;
    if (!rec) {
      u32 fi = comp[0];
      for (u32 cal : adj[fi])
        if (cal == fi) {
          rec = true;
          break;
        }
    }
    bool allPure = true, allConst = !rec;
    for (u32 fi : comp) {
      IRFunc* f = M.funcs[fi];
      if (!done[fi] || f->exported || !f->blocks.n) {
        allPure = false;
        allConst = false;
        break;
      }
      checkPureConstFunc(M, f, &sccId, sid, bcolor, allPure, allConst);
      if (!allPure)
        break;
    }
    if (allPure)
      for (u32 fi : comp) {
        M.funcs[fi]->isPure = true;
        if (allConst)
          M.funcs[fi]->isConst = true;
      }
  };
  struct TFrame {
    u32 v, ei;
  };
  Vec<TFrame> callSt;
  for (u32 start = 0; start < nf; start++) {
    if (idx[start] || !done[start] || M.funcs[start]->exported || !M.funcs[start]->blocks.n)
      continue;
    idx[start] = low[start] = nextIdx++;
    st.push(start);
    onSt[start] = 1;
    callSt.push(TFrame{start, 0});
    while (callSt.n) {
      TFrame& fr = callSt.back();
      u32 v = fr.v;
      if (fr.ei < adj[v].n) {
        u32 w = adj[v][fr.ei++];
        if (!idx[w]) {
          idx[w] = low[w] = nextIdx++;
          st.push(w);
          onSt[w] = 1;
          callSt.push(TFrame{w, 0});
        } else if (onSt[w]) {
          if (idx[w] < low[v])
            low[v] = idx[w];
        }
      } else {
        if (low[v] == idx[v]) {
          comp.clear();
          for (;;) {
            u32 w = st.back();
            st.pop();
            onSt[w] = 0;
            comp.push(w);
            if (w == v)
              break;
          }
          processScc();
        }
        callSt.pop();
        if (callSt.n) {
          u32 p = callSt.back().v;
          if (low[v] < low[p])
            low[p] = low[v];
        }
      }
    }
  }
}

struct Hook {
  u64 prio;
  u32 fn;
};
// the functions in .init_array (C constructors, C++ global objects) and
// .fini_array, as ld orders them: .init_array.N (lower N first) before .init_array;
// take: they are no hooks any more
RIVR_NOINLINE static void collectHooks(IRModule& M, Vec<Hook>& init, Vec<Hook>& fini, bool take = false) {
  for (Global& g : M.globals) {
    std::string_view s = g.section ? S(g.section) : std::string_view();
    std::string_view kind = svSub(s, 0, 11), num = svSub(s, 12);
    if ((kind != ".init_array" && kind != ".fini_array") || (s.size() > 11 && (s[11] != '.' || num.empty())))
      continue;
    u64 prio = num.empty() ? ~0ull : 0;
    for (char c : num)
      prio = c >= '0' && c <= '9' && prio < 1ull << 32 ? prio * 10 + (u64)(c - '0') : ~0ull;
    Vec<Hook>& to = kind == ".init_array" ? init : fini;
    for (u32 k = 0; k < g.refs.n; k++) {
      if (!g.refs[k].func)
        continue;
      u32 at = to.n;
      while (at && to[at - 1].prio > prio)
        at--;
      to.insert(at, Hook{prio, g.refs[k].index});
    }
    if (take) {
      g.section = 0;
      g.refs.clear();
    }
  }
}

// a shared object's hooks in one array each, for the dynamic loader
RIVR_NOINLINE static void hookArrays(IRModule& M, Obj& o) {
  Vec<Hook> init, fini;
  collectHooks(M, init, fini, true);
  u32 W = M.ptrBits / 8;
  auto make = [&](const Vec<Hook>& hooks, const char* name) -> i32 {
    if (!hooks.n)
      return -1;
    Global& g = M.globals.add();
    g.name = strtab.intern(name);
    g.sect = Global::RELRO;
    g.align = W;
    g.size = hooks.n * W;
    g.data.assign((u32)g.size, 0);
    for (u32 k = 0; k < hooks.n; k++)
      g.refs.push(GlobalRef{k * W, true, hooks[k].fn, 0});
    return (i32)M.globals.n - 1;
  };
  o.initArray = make(init, "__rivr_init_array");
  o.finiArray = make(fini, "__rivr_fini_array");
}

static bool fillDefaultAbi(const IRModule& M, IRFunc* f);

// a function of the C library by name, of words
static IRFunc* cFunction(IRModule& M, const char* name, u32 nparams, u8 ret) {
  Vec<AbiArg> ps;
  for (u32 k = 0; k < nparams; k++)
    ps.add().ty = IT_W;
  AbiArg r;
  r.ty = ret;
  AbiSig sig;
  abiSignature(M, ps, r, sig);
  CallSig want;
  want.locs = std::move(sig.locs);
  want.rets = std::move(sig.rets);
  want.locFirst = std::move(sig.locFirst);
  if (ret != IT_VOID)
    want.retTy.push(ret);
  want.argStack = sig.argStack;
  want.pop = M.cc == CC_I386 && M.pe ? 0 : sig.pop;  // __cdecl
  for (IRFunc* f : M.funcs) {
    if (std::string_view(S(f->name)) != name || f->blocks.n || f->sret || f->variadic || f->abi.variadic)
      continue;
    if (f->nparams) {
      if (f->nparams != nparams || f->paramTy.n != nparams)
        continue;
      bool ok = true;
      for (u32 k = 0; ok && k < nparams; k++)
        ok = f->paramTy[k] == IT_W;
      if (!ok)
        continue;
    }
    if (f->abi.locFirst.n != nparams || f->abi.locs.n != want.locs.n || f->abi.argStack != want.argStack ||
        f->abi.pop != want.pop)
      continue;
    bool ok = true;
    for (u32 k = 0; ok && k < want.locs.n; k++)
      ok = f->abi.locs[k] == want.locs[k];
    if (ok)
      return f;
  }
  IRFunc* f = M.A.make<IRFunc>();
  f->name = strtab.intern(name);
  f->index = M.funcs.n;
  f->cConv = true;
  f->nparams = nparams;
  for (u32 k = 0; k < nparams; k++)
    f->paramTy.push(IT_W);
  f->retVal = ret != IT_VOID;
  f->retTy = ret;
  f->abi = std::move(want);
  M.funcs.push(f);
  return f;
}

// calls a hook with as many of argc, argv, envp as it takes, zeros where nothing passes them
static void callHook(IRModule& M, IRFunc* f, Block* b, u32 hook, const Vec<Inst*>& args) {
  const IRFunc* h = M.funcs[hook];
  Vec<Inst*> as;
  for (u32 k = 0; k < h->nparams; k++)
    as.push(k < args.n ? args[k] : f->emitConstEnd(b, 0));
  Inst* c = f->emitEnd(b, Op::Call, h->retTy);
  c->imm = hook;
  for (Inst* a : as)
    addArg(c, a);
}

// gives f before main (or a library's constructors) at least n parameters, those of orig first
static void wrapArgs(IRModule& M, IRFunc* f, const IRFunc* orig, u32 n, Block* b, Vec<Inst*>& args) {
  f->nparams = orig ? std::max(orig->nparams, n) : n;
  if (orig)
    copyCallSig(f->abi, orig->abi);
  Vec<AbiArg> ps;
  for (u32 k = 0; k < f->nparams; k++) {
    f->paramTy.push(orig && k < orig->nparams ? orig->paramTy[k] : (u8)IT_W);
    ps.add().ty = f->paramTy[k];
  }
  if (!orig || orig->nparams < f->nparams) {
    AbiSig sig;
    abiSignature(M, ps, AbiArg{}, sig);
    f->abi.locs = std::move(sig.locs);
    f->abi.locFirst = std::move(sig.locFirst);
    f->abi.argStack = sig.argStack;
  }
  for (u32 k = 0; k < f->nparams; k++) {
    args.push(f->emitEnd(b, Op::Arg, f->paramTy[k]));
    args[k]->imm = k;
  }
}

// how many of argc, argv, envp the hooks take
static u32 hookParams(const IRModule& M, const Vec<Hook>& hooks) {
  u32 n = 0;
  for (const Hook& h : hooks)
    n = std::max(n, M.funcs[h.fn]->nparams);
  return std::min(n, 3u);
}

// Objects of the formats without .init_array and .fini_array: one function
// registers the destructors and calls the constructors, the C runtime calls it
RIVR_NOINLINE static void objectHooks(IRModule& M) {
  Vec<Hook> init, fini;
  collectHooks(M, init, fini, true);
  if (!init.n && !fini.n)
    return;
  IRFunc* f = M.A.make<IRFunc>();
  f->name = strtab.intern("__rivr_init");
  f->index = M.funcs.n;
  Block* b = f->newBlock(nullptr);
  Vec<Inst*> args;
  wrapArgs(M, f, nullptr, M.macho ? hookParams(M, init) : 0, b, args);  // (dyld passes them)
  M.funcs.push(f);
  if (fini.n) {
    IRFunc* atExit = M.macho ? cFunction(M, "__cxa_atexit", 3, IT_VOID) : cFunction(M, "atexit", 1, IT_VOID);
    const u32 image = M.globals.n;
    if (M.macho) {
      Global& g = M.globals.add();
      g.name = strtab.intern("__dso_handle");
      g.undef = g.hidden = true;
      g.size = g.align = 1;
    }
    for (const Hook& h : fini) {
      Inst* fn = f->emitEnd(b, Op::Func);
      fn->imm = h.fn;
      Inst* call = nullptr;
      if (M.macho) {
        Inst *none = f->emitConstEnd(b, 0), *self = f->emitEnd(b, Op::Global);
        self->imm = image;
        call = f->emitEnd(b, Op::Call, IT_VOID, Loc{}, fn, none);
        addArg(call, self);
      } else {
        call = f->emitEnd(b, Op::Call, IT_VOID, Loc{}, fn);
      }
      call->imm = atExit->index;
    }
  }
  for (const Hook& h : init) {
    if (M.pe && h.prio < 65535 && !M.funcs[h.fn]->nparams) {
      // the linker orders the words by the names of their sections (these are clang's), that of f follows
      const u32 prio = (u32)h.prio;
      const char* c = prio < 200 ? "A" : prio < 400 ? "C"
                                     : prio == 400  ? "L"
                                                    : "T";
      Global& g = M.globals.add();
      g.name = strtab.internf("__rivr_init_%u", h.fn);
      g.section = prio == 200 || prio == 400 ? strtab.internf(".CRT$XC%s", c) : strtab.internf(".CRT$XC%s%05u", c, prio);
      g.sect = Global::RELRO;
      g.size = g.align = M.ptrBits / 8;
      g.data.resize((u32)g.size);
      g.refs.push(GlobalRef{0, true, h.fn, 0});
      continue;
    }
    callHook(M, f, b, h.fn, args);
  }
  f->emitEnd(b, Op::Ret, IT_VOID);
  Global& g = M.globals.add();
  g.sect = Global::INITS;
  g.size = g.align = M.ptrBits / 8;
  g.refs.push(GlobalRef{0, true, f->index, 0});
}

// a DLL's hooks are called at its entry, i32 (handle, u32 reason, reserved),
// for the reasons 1, loaded into the process, and 0, unloaded or its end
RIVR_NOINLINE static void dllHooks(IRModule& M, Obj& o) {
  Vec<Hook> hooks[2];
  collectHooks(M, hooks[1], hooks[0], true);
  if (!hooks[0].n && !hooks[1].n)
    return;
  IRFunc* f = M.A.make<IRFunc>();
  f->name = strtab.intern("__rivr_dll_main");
  f->index = M.funcs.n;
  f->nparams = 3;
  for (u32 k = 0; k < f->nparams; k++)
    f->paramTy.push(IT_W);
  f->retTy = IT_W;
  f->retVal = true;
  fillDefaultAbi(M, f);
  M.funcs.push(f);
  Block* b = f->newBlock(nullptr);
  Inst* reason = nullptr;
  for (u32 k = 0; k < f->nparams; k++) {
    Inst* a = f->emitEnd(b, Op::Arg);
    a->imm = k;
    if (k == 1)
      reason = a;
  }
  reason = f->emitEnd(b, Op::And, IT_W, Loc{}, reason, f->emitConstEnd(b, 0xFFFFFFFF));
  auto branch = [](Block* from, Block* to) {
    from->succs.push(to);
    to->preds.push(from);
  };
  for (u32 r = 0; r < countof(hooks); r++) {
    Block *run = f->newBlock(nullptr), *next = f->newBlock(nullptr);
    Inst* br = f->emitEnd(b, Op::CondBr, IT_VOID, Loc{}, f->emitEnd(b, Op::Eq, IT_W, Loc{}, reason, f->emitConstEnd(b, r)));
    br->tgt[0] = run;
    br->tgt[1] = next;
    branch(b, run);
    branch(b, next);
    for (u32 k = 0; k < hooks[r].n; k++)
      callHook(M, f, run, hooks[r][r ? k : hooks[r].n - 1 - k].fn, Vec<Inst*>());
    f->emitEnd(run, Op::Br, IT_VOID)->tgt[0] = next;
    branch(run, next);
    b = next;
  }
  f->emitEnd(b, Op::Ret, IT_VOID, Loc{}, f->emitConstEnd(b, 1));
  o.dllMain = (i32)f->index;
  // its address in data: it stays, with the convention of its callers
  Global& g = M.globals.add();
  g.name = strtab.intern("__rivr_dll_entry");
  g.sect = Global::RELRO;
  g.size = g.align = M.ptrBits / 8;
  g.data.assign((u32)g.size, 0);
  g.refs.push(GlobalRef{0, true, f->index, 0});
}

// The setup of the thread-local storage before main (preludeTls) with the stack
// pointer of the program's start: at argc, below argv
RIVR_NOINLINE static void tlsMain(IRModule& M) {
  M.tlsStart = (i32)helperFunc(M, "__rv_tls_start");
  IRFunc* orig = M.funcs[M.mainIdx];
  orig->noinline = true;  // nothing of it before the setup
  IRFunc* w = M.A.make<IRFunc>();
  w->name = strtab.intern("__rivr_tls_main");
  w->index = M.funcs.n;
  w->loc = orig->loc;
  w->retVal = orig->retVal;
  w->retTy = orig->retTy;
  Block* b = w->newBlock(nullptr);
  Vec<Inst*> args;
  wrapArgs(M, w, orig, 2, b, args);
  Inst* sp = w->emitEnd(b, Op::Sub, IT_W, Loc{}, args[1], w->emitConstEnd(b, M.ptrBits / 8));
  w->emitEnd(b, Op::Call, IT_VOID, Loc{}, sp)->imm = (u32)M.tlsStart;
  Inst* call = w->emitEnd(b, Op::Call, orig->retTy);
  call->imm = orig->index;
  for (u32 k = 0; k < orig->nparams; k++)
    addArg(call, args[k]);
  Inst* ret = w->emitEnd(b, Op::Ret, IT_VOID);
  if (orig->retTy != IT_VOID)
    addArg(ret, call);
  M.funcs.push(w);
  M.mainIdx = w->index;
}

// C++ exceptions where no system linker makes .eh_frame_hdr: a first hook
// passes the tables, which emitDataSections() fills in, to the unwinder (libgcc_s)
RIVR_NOINLINE static void registerFrames(IRModule& M, bool shared) {
  Vec<u8> live;
  reach(M, shared, true, live);
  bool used = false;
  for (IRFunc* f : M.funcs)
    used |= live[f->index] && (f->hasEh || std::string_view(S(f->name)) == "__cxa_throw");
  if (!used)
    return;
  auto add = [&](const char* name, u32 nparams) {
    IRFunc* f = M.A.make<IRFunc>();
    f->name = strtab.intern(name);
    f->index = M.funcs.n;
    f->nparams = nparams;
    for (u32 k = 0; k < nparams; k++)
      f->paramTy.push(IT_W);
    f->retTy = IT_VOID;
    fillDefaultAbi(M, f);
    M.funcs.push(f);
    return f;
  };
  u32 W = M.ptrBits / 8;
  M.ehPersonality = add("__gxx_personality_v0", 0)->index;
  M.ehTable = (i32)M.globals.n;
  Global& t = M.globals.add();
  t.name = strtab.intern("__rivr_eh_table");
  t.sect = Global::RELRO;
  t.align = 8;
  t.size = 8;
  t.data.assign(8, 0);
  auto hook = [&](const char* name, const char* fn, const char* section) {
    IRFunc *ext = add(fn, 1), *f = add(name, 0);
    Block* b = f->newBlock(nullptr);
    Inst* p = f->emitEnd(b, Op::Global, IT_W);
    p->imm = M.ehTable;
    Inst* c = f->emitEnd(b, Op::Call, IT_VOID);
    c->imm = ext->index;
    addArg(c, p);
    f->emitEnd(b, Op::Ret, IT_VOID);
    Global& g = M.globals.add();
    g.name = strtab.internf("%s_hook", name);
    g.section = strtab.intern(section);
    g.sect = Global::RELRO;
    g.align = W;
    g.size = W;
    g.data.assign(W, 0);
    g.refs.push(GlobalRef{0, true, f->index, 0});
  };
  hook("__rivr_eh_register", "__register_frame", ".init_array.0");
  if (shared)
    hook("__rivr_eh_deregister", "__deregister_frame", ".fini_array.0");
}

// a word in, a word out
static void wordSignature(const IRModule& M, IRFunc& f) {
  f.nparams = 1;
  f.paramTy.push(IT_W);
  f.retVal = true;
  f.retTy = IT_W;
  fillDefaultAbi(M, &f);
}

// Mach-O: the name of a thread-local variable is its descriptor's, whose first
// word is the function that takes it and returns the variable's address
RIVR_NOINLINE static void tlvDescriptors(IRModule& M) {
  M.tlsAt.assign(M.globals.n, 0);
  for (u32 v = 0, n = M.globals.n; v < n; v++) {
    if (!M.globals[v].tls)
      continue;
    M.tlsEach = true;
    if (M.tlvSig < 0) {
      M.tlvSig = (i32)M.sigs.n;
      IRFunc sig;
      wordSignature(M, sig);
      copyCallSig(M.sigs.add(), sig.abi);
    }
    M.tlsAt[v] = M.globals.n;
    Global d;
    Global& g = M.globals[v];
    d.name = g.name;
    d.exported = g.exported, d.weak = g.weak, d.keep = g.keep, d.hidden = g.hidden, d.undef = g.undef;
    d.align = 8;
    d.size = 24;
    d.sect = Global::TLV;
    if (!g.undef) {
      d.refs.push(GlobalRef{16, false, v, 0});
      StrBuf init;
      g.name = init.put(S(g.name)).put("$tlv$init").intern();
      g.exported = g.weak = false;
    }
    M.globals.push(std::move(d));
  }
}

// GCC's emulation of thread-local variables: the description __emutls_v.NAME of
// each (its bytes and alignment, a word of the runtime's, the template or null)
RIVR_NOINLINE static void emulatedTls(IRModule& M) {
  const u32 W = M.ptrBits / 8;
  M.tlsEach = true;
  M.tlsAt.assign(M.globals.n, 0);
  for (u32 v = 0, n = M.globals.n; v < n; v++) {
    const Global& g = M.globals[v];
    if (!g.tls)
      continue;
    M.tlsAt[v] = M.globals.n;
    Global d, init;
    auto named = [&](const char* pre) {
      StrBuf s;
      return s.put(pre).put(S(g.name)).intern();
    };
    d.name = named("__emutls_v.");
    d.exported = g.exported, d.weak = g.weak, d.keep = g.keep, d.hidden = g.hidden, d.undef = g.undef;
    d.align = W;
    d.size = 4 * W;
    d.sect = g.undef ? Global::NONE : Global::DATA;
    if (!g.undef) {
      d.section = named(".data.__emutls_v.");
      for (u64 w : {g.size, (u64)g.align, (u64)0, (u64)0})
        putN(d.data, w, W, M.bigEndian);
      if (g.data.n) {
        d.refs.push(GlobalRef{3 * W, false, M.globals.n + 1, 0});
        init.name = named("__emutls_t.");
        init.sect = g.refs.n ? Global::RELRO : Global::RODATA;
        init.align = g.align;
        init.size = g.size;
        appendBytes(init.data, g.data);
        init.data.resize((u32)g.size);
        for (const GlobalRef& r : g.refs)
          init.refs.push(r);
      }
    }
    M.globals.push(std::move(d));
    if (init.size)
      M.globals.push(std::move(init));
  }
  for (IRFunc* f : M.funcs)  // the runtime's own object
    if (std::string_view(S(f->name)) == "__emutls_get_address" && f->blocks.n)
      M.tlsBlock = (i32)f->index;
  if (M.tlsBlock < 0) {
    IRFunc* f = cFunction(M, "__emutls_get_address", 1, IT_W);
    f->isConst = f->nothrow = true;
    M.tlsBlock = (i32)f->index;
  }
}

static bool isBuiltin(const IRFunc* f) {
  return f->loc.file < srcFiles.n && std::string_view(srcFiles[f->loc.file].name) == "<builtin>";
}

// FT_ATOMIC_LIB: objects call the functions of the program or its libraries, this
// one's own where it has them; the bodies here are for programs linked by rivr
RIVR_NOINLINE static void atomicsOutside(IRModule& M) {
  Vec<u32> to;
  for (IRFunc* f : M.funcs)
    to.push(f->index);
  for (IRFunc* f : M.funcs) {
    if (!isBuiltin(f) || std::string_view(S(f->name)).substr(0, 9) != "__atomic_")
      continue;
    f->blocks.clear();
    for (IRFunc* g : M.funcs)
      if (g != f && g->name == f->name && g->blocks.n)
        to[f->index] = g->index;
    if (to[f->index] != f->index)
      f->name = strtab.internf("%s.builtin", S(f->name));
  }
  for (IRFunc* f : M.funcs)
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        if (i->op == Op::Call)
          i->imm = to[(u32)i->imm];
}

static bool hasTls(const IRModule& M) {
  for (const Global& g : M.globals)
    if (g.tls)
      return true;
  return false;
}

static bool callsLibraries(const IRModule& M, const Vec<u8>& live) {
  for (IRFunc* f : M.funcs)
    if (M.imports.n && live[f->index])
      for (Block* b : f->blocks)
        for (Inst* i : b->insts)
          if (!i->dead && i->op == Op::Syscall && i->ptr)
            return true;
  return false;
}

// the number of a PE module's block, which the loader sets; an object's is the C runtime's
static u32 tlsIndex(IRModule& M, bool undef) {
  Global g;
  g.name = strtab.intern("_tls_index");
  g.size = g.align = 4;
  g.sect = undef ? Global::NONE : Global::BSS;
  g.undef = g.exported = undef;
  M.globals.push(std::move(g));
  return M.globals.n - 1;
}

// PE format, 6.7: the TLS directory of the template init and zeroed bytes up to size, in
// the image too: Windows 10 ignores the directory's number of them. A block is a heap's
// allocation; what needs more alignment moves in it (__rv_tp_aligned, preludeTls).
RIVR_NOINLINE static void tlsDirectory(IRModule& M, Global& init, u64 size, u32 align) {
  const u32 W = M.ptrBits / 8, index = tlsIndex(M, false), from = M.globals.n;
  const bool moves = align > 2 * W;
  if (moves) {
    Global& g = M.globals[index];
    g.sect = Global::DATA;
    g.align = W;
    g.size = 3 * W;
    for (u64 w : {(u64)0, size, (u64)align})
      putN(g.data, w, W, false);
    if (init.data.n) {
      Vec<u8> data;
      data.assign(W, 0);
      appendBytes(data, init.data);
      init.data = std::move(data);
    }
    for (GlobalRef& r : init.refs)
      r.off += W;
    size += W + align;
    align = 2 * W;
  }
  Global t;
  t.sect = Global::RELRO;
  t.align = W;
  t.size = 4 * W + 8;
  t.data.assign(4 * W, 0);
  putN(t.data, 0, 4, false);
  putN(t.data, (u64)(log2u(align) + 1) << 20, 4, false);  // IMAGE_SCN_ALIGN
  init.sect = init.data.n ? Global::RELRO : Global::BSS;
  if (init.data.n)
    init.data.resize((u32)size);
  init.align = align;
  init.size = size;
  M.globals.push(std::move(init));
  t.refs.push(GlobalRef{0, false, from, 0});
  t.refs.push(GlobalRef{W, false, from, (i64)size});
  t.refs.push(GlobalRef{2 * W, false, index, 0});
  M.tlsDir = (i32)M.globals.n;
  M.globals.push(std::move(t));
  M.tlsDesc = (i32)index;
  M.tlsBlock = (i32)helperFunc(M, moves ? "__rv_tp_aligned" : "__rv_tp");
}

// The JIT's code cannot place its thread-local variables in the static blocks
// of the threads of this process, PE images and Mac OS X on PowerPC have no other kind: those the
// program uses become parts of one block a thread, whose address a function returns (lowerTls).
RIVR_NOINLINE static void layoutTls(IRModule& M, bool lib, bool jit) {
  Vec<u8> live, used;
  reach(M, lib, true, live);
  if (M.libCalls && !M.pe && M.ptrBits == 32 && !callsLibraries(M, live)) {  // no threads without libSystem's
    for (Global& g : M.globals)
      if (g.tls) {
        g.tls = false;
        g.sect = g.sect == Global::TDATA ? Global::DATA : Global::BSS;
      }
    return;
  }
  used.assign(M.globals.n, 0);
  for (const IRFunc* f : M.funcs)
    for (const Block* b : f->blocks)
      for (const Inst* i : b->insts)
        if (live[f->index] && !i->dead && i->op == Op::Global)
          used[(u32)i->imm] = 1;
  u64 size = 0;
  u32 W = M.ptrBits / 8, align = 1;
  bool any = false;
  Global init;
  M.tlsAt.assign(M.globals.n, 0);
  for (u8 sect : {Global::TDATA, Global::TBSS, Global::NONE})
    for (u32 v = 0; v < used.n; v++) {
      const Global& g = M.globals[v];
      if (!g.tls || !used[v] || g.sect != sect)
        continue;
      if (g.undef || sect == Global::NONE)
        fatal("thread-local variable '%s' of a library is not supported", S(g.name));
      any = true;
      M.tlsAt[v] = (i64)alignUp(size, g.align);
      size = (u64)M.tlsAt[v] + g.size;
      align = std::max(align, g.align);
      if (sect == Global::TBSS)
        continue;
      init.data.resize((u32)M.tlsAt[v]);
      appendBytes(init.data, g.data);
      init.data.resize((u32)size);
      for (const GlobalRef& r : g.refs)
        init.refs.push(GlobalRef{(u32)M.tlsAt[v] + r.off, r.func, r.index, r.addend});
    }
  if (!any)
    return;
  if (M.pe && !jit)
    return tlsDirectory(M, init, size, align);
  M.tlsDesc = (i32)M.globals.n;
  Global t;
  t.name = strtab.intern(JIT_TLS);
  t.sect = Global::DATA;
  t.align = W;
  for (u64 w : {(u64)0, (u64)init.data.n, size, (u64)align, (u64)0})
    putN(t.data, w, W, M.bigEndian);
  t.size = t.data.n;
  if (init.data.n)
    t.refs.push(GlobalRef{0, false, (u32)M.tlsDesc + 1, 0});
  M.globals.push(std::move(t));
  init.name = strtab.intern(JIT_TLS "_init");
  init.sect = Global::RELRO;
  init.align = align;
  init.size = init.data.n;
  if (init.size)
    M.globals.push(std::move(init));
  if (!jit) {
    M.tlsBlock = (i32)helperFunc(M, "__rv_tp");
    return;
  }
  IRFunc* f = cFunction(M, JIT_TLS_BLOCK, 1, IT_W);
  f->isConst = f->nothrow = true;
  M.tlsBlock = (i32)f->index;
}

// a program started by rivr's _start or the JIT calls the hooks before main
// and, last first, after it or from its own exit(); with -lc main's result goes
// to libc's exit(), which flushes stdio buffers
RIVR_NOINLINE static void wrapMain(IRModule& M, bool libc, bool libcExit) {
  Vec<Hook> init, fini;
  collectHooks(M, init, fini);
  if (!libcExit && !init.n && !fini.n && M.funcs[M.mainIdx]->nparams < 3)
    return;
  // the hooks after main, once: one may call exit() itself
  IRFunc* after = nullptr;
  if (fini.n) {
    Global& done = M.globals.add();
    done.name = strtab.intern("__rivr_exiting");
    done.sect = Global::BSS;
    done.size = 1;
    after = M.A.make<IRFunc>();
    after->name = strtab.intern("__rivr_exit_hooks");
    after->index = M.funcs.n;
    M.funcs.push(after);
    Block *b = after->newBlock(nullptr), *run = after->newBlock(nullptr), *ret = after->newBlock(nullptr);
    Inst* p = after->emitEnd(b, Op::Global);
    p->imm = M.globals.n - 1;
    Inst* v = after->emitEnd(b, Op::Load, IT_W, Loc{}, p);
    v->size = 1;
    Inst* br = after->emitEnd(b, Op::CondBr, IT_VOID, Loc{}, v);
    br->tgt[0] = ret;
    br->tgt[1] = run;
    for (Block* s : {ret, run}) {
      b->succs.push(s);
      s->preds.push(b);
    }
    Inst* one = after->emitEnd(run, Op::Const);
    one->imm = 1;
    after->emitEnd(run, Op::Store, IT_VOID, Loc{}, p, one)->size = 1;
    for (u32 k = fini.n; k-- > 0;)
      callHook(M, after, run, fini[k].fn, Vec<Inst*>());
    after->emitEnd(run, Op::Br, IT_VOID)->tgt[0] = ret;
    run->succs.push(ret);
    ret->preds.push(run);
    after->emitEnd(ret, Op::Ret, IT_VOID);
    for (IRFunc* f : M.funcs)
      if (std::string_view(S(f->name)) == "exit" && f->blocks.n) {
        u32 at = 0;
        while (f->blocks[0]->insts[at]->op == Op::Arg)
          at++;
        f->emitAt(f->blocks[0], at, Op::Call, IT_VOID)->imm = after->index;
      }
  }
  IRFunc* orig = M.funcs[M.mainIdx];
  IRFunc* exitFn = libcExit ? cFunction(M, "exit", 1, IT_VOID) : nullptr;
  IRFunc* atExit = libc && after ? cFunction(M, "__cxa_atexit", 3, IT_VOID) : nullptr;
  IRFunc* w = M.A.make<IRFunc>();
  w->name = strtab.intern("__rivr_start_main");
  w->index = M.funcs.n;
  w->loc = orig->loc;
  Block* b = w->newBlock(nullptr);
  Vec<Inst*> args;
  wrapArgs(M, w, orig, hookParams(M, init), b, args);
  if (libcExit) {
    w->abi.rets.clear();
    w->abi.retTy.clear();
  } else {
    w->retVal = orig->retVal;
    w->retTy = orig->retTy;
  }
  auto emit = [&](Op op, u8 ty, Inst* a = nullptr) {
    Inst* i = w->newInst(op, ty, b, Loc{}, a);
    b->insts.push(i);
    return i;
  };
  auto call = [&](u32 fi, u8 ty) {
    Inst* c = emit(Op::Call, ty);
    c->imm = fi;
    return c;
  };
  if (args.n > 2 && args[0]->ty == IT_W && args[1]->ty == IT_W && args[2]->ty == IT_W) {
    // the environment lies behind argv's null
    auto constant = [&](i64 v) {
      Inst* c = emit(Op::Const, IT_W);
      c->imm = v;
      return c;
    };
    Inst* n = args[0];
    if (M.wordBits == 64) {
      n = emit(Op::SExt, IT_W, n);
      n->imm = 32;
    }
    auto bin = [&](Op op, Inst* a, Inst* b) {
      Inst* r = emit(op, IT_W, a);
      addArg(r, b);
      return r;
    };
    const i64 word = M.ptrBits / 8;
    args[2] = bin(Op::Add, args[1], bin(Op::Mul, bin(Op::Add, n, constant(1)), constant(word)));
  }
  // libc's exit() runs them wherever it is called
  if (atExit) {
    Inst *fn = emit(Op::Func, IT_W), *zero = emit(Op::Const, IT_W);
    fn->imm = after->index;
    Inst* c = call(atExit->index, IT_VOID);
    for (Inst* a : {fn, zero, zero})
      addArg(c, a);
  }
  for (const Hook& h : init)
    callHook(M, w, b, h.fn, args);
  Inst* callMain = call(orig->index, orig->retTy);
  for (u32 k = 0; k < orig->nparams; k++)
    addArg(callMain, args[k]);
  if (after && !libcExit)
    call(after->index, IT_VOID);
  if (libcExit) {
    Inst* code = callMain;
    if (orig->retTy == IT_VOID) {
      code = emit(Op::Const, IT_W);
      code->imm = 0;
    } else if (orig->retTy == IT_I64 && M.wordBits < 64) {
      code = emit(Op::Trunc64, IT_W, callMain);
    }
    addArg(call(exitFn->index, IT_VOID), code);
    emit(Op::Ret, IT_VOID);
  } else {
    Inst* r = emit(Op::Ret, IT_VOID);
    if (orig->retTy != IT_VOID)
      addArg(r, callMain);
  }
  M.funcs.push(w);
  M.mainIdx = w->index;
}

static bool fillDefaultAbi(const IRModule& M, IRFunc* f) {
  if (f->abi.locFirst.n >= f->nparams && (!f->retVal || f->abi.rets.n))
    return false;
  auto scalarArg = [&](AbiArg& a, u8 ty) {
    a.ty = ty;
    if (ty == IT_VOID)
      a.size = 0;
    else if (isFloatTy(ty))
      a.size = floatBits(ty) / 8;
    else if (ty == IT_I64)
      a.size = 8;
    else if (ty == IT_I32)
      a.size = 4;
    else if (isVecTy(ty))
      a.size = 16;
    else
      a.size = M.wordBits / 8;
  };
  Vec<AbiArg> params;
  params.resize(f->nparams);
  for (u32 k = 0; k < f->nparams; k++)
    scalarArg(params[k], f->paramTy[k]);
  AbiArg ret;
  scalarArg(ret, f->retTy);
  AbiSig sig;
  abiSignature(M, params, ret, sig, f->variadic, f->abi.cc);
  bool floatAsWord = false;
  for (u32 k = 0; k < f->nparams; k++)
    if (const Vec<AbiPiece>& x = sig.params[k].pieces; isFloatTy(f->paramTy[k]) && x.n == 1) {
      if (!isFloatTy(x[0].ty))
        floatAsWord = true;
      f->paramTy[k] = x[0].ty;
    }
  f->abi.locs = std::move(sig.locs);
  f->abi.rets = std::move(sig.rets);
  f->abi.locFirst = std::move(sig.locFirst);
  f->abi.retTy.clear();
  if (f->retTy != IT_VOID)
    f->abi.retTy.push(f->retTy);
  f->abi.argStack = sig.argStack;
  f->abi.pop = sig.pop;
  return floatAsWord;
}

// floats that the default signatures pass as words (MIPS o32 after an integer, SPARC V8, RISC-V after the eighth)
static void floatsAsWords(IRModule& M, IRFunc* f) {
  auto word = [](u8 ty, u8 param) { return isFloatTy(ty) && !isFloatTy(param); };
  for (Block* b : f->blocks) {
    bool need = false;
    for (Inst* i : b->insts) {
      if (i->dead)
        continue;
      if (i->op == Op::Arg && (u32)i->imm < f->paramTy.n && word(i->ty, f->paramTy[(u32)i->imm])) {
        need = true;
        break;
      }
      if (i->op == Op::Call) {
        const Vec<u8>& params = M.funcs[(u32)i->imm]->paramTy;
        for (u32 k = 0; k < i->args.n && k < params.n; k++)
          if (word(i->args[k]->ty, params[k])) {
            need = true;
            break;
          }
        if (need)
          break;
      }
    }
    if (!need)
      continue;
    Vec<Inst*> out;
    out.reserve(b->insts.n + 4);
    for (Inst* i : b->insts) {
      if (i->op == Op::Arg && !i->dead && (u32)i->imm < f->paramTy.n && word(i->ty, f->paramTy[(u32)i->imm])) {
        Inst* w = f->newInst(Op::Arg, f->paramTy[(u32)i->imm], b, i->loc);
        w->imm = i->imm;
        out.push(w);
        i->op = Op::Bitcast;
        i->imm = 0;
        addArg(i, w);
      } else if (i->op == Op::Call && !i->dead) {
        const Vec<u8>& params = M.funcs[(u32)i->imm]->paramTy;
        for (u32 k = 0; k < i->args.n && k < params.n; k++)
          if (Inst* x = i->args[k]; word(x->ty, params[k])) {
            Inst* w = f->newInst(Op::Bitcast, params[k], b, i->loc, x);
            out.push(w);
            removeUser(x, i);
            i->args[k] = w;
            w->users.push(i);
          }
      }
      out.push(i);
    }
    b->insts = std::move(out);
  }
}

void compileIR(IRModule& M, Target& T, const CompileOptions& opt, Obj& o, bool configured) {
  irResetUserPlaces();
  M.stop = opt.stop;
  irEpoch++;
  memEpoch++;
  for (IRFunc* f : M.funcs) {
    f->cleanEpoch = 0;
    f->cleanDbg = 0;
  }
  u64 features = T.features & ~opt.noFeatures;
  u32 W = T.wordBits();
  bool lib = opt.object || opt.shared || !M.hasMain;
  if (!configured) {
    configureIRModule(M, T, opt, features, false);
    bool anyFloatWord = false;
    if (opt.dumpIr) {
      for (IRFunc* f : M.funcs)
        anyFloatWord |= fillDefaultAbi(M, f);
    } else {
      for (IRFunc* f : M.funcs) {
        if (!f->blocks.n && !f->exported && f->index != M.mainIdx)
          continue;
        anyFloatWord |= fillDefaultAbi(M, f);
        for (Block* b : f->blocks)
          for (Inst* i : b->insts)
            if (!i->dead && (i->op == Op::Call || i->op == Op::Func) && (u32)i->imm < M.funcs.n)
              anyFloatWord |= fillDefaultAbi(M, M.funcs[(u32)i->imm]);
      }
      for (const Global& g : M.globals)
        for (const GlobalRef& r : g.refs)
          if (r.func && r.index < M.funcs.n)
            anyFloatWord |= fillDefaultAbi(M, M.funcs[r.index]);
    }
    if (anyFloatWord)
      for (IRFunc* f : M.funcs)
        if (f->blocks.n)
          floatsAsWords(M, f);
  }
  M.wholeProgram = M.hasMain && !opt.object && !opt.shared && !opt.dynamic && !M.interpose && !M.dynamic && !T.jit;
  if (opt.profileGen && opt.profileUse)
    fatal("cannot combine -fprofile-generate and -fprofile-use");
  if (opt.profileGen && std::string_view(T.name).find("-krnl") != std::string_view::npos)
    fatal("-fprofile-generate is not supported on this target yet");  // its dump calls Linux
  if (opt.profileGen)
    pgoInstrument(M, opt.profileGen);
  else if (opt.profileUse)
    pgoApply(M, opt.profileUse);
  if (M.emitEhFrame && !opt.object && !T.pe && !T.macho && (opt.shared || opt.dynamic || opt.libc))
    registerFrames(M, opt.shared);
  if (M.hasMain && !opt.shared && (opt.startStub || !opt.object) && !cRuntime(M, T, opt)) {
    bool libc = opt.libc && !T.pe && !(T.macho && T.jit);
    wrapMain(M, libc, libc && opt.dynamic && opt.startStub);
  }
  if (opt.object && (features & FT_ATOMIC_LIB))
    atomicsOutside(M);
  if (T.macho && T.ptrBits() == 32 && opt.object && hasTls(M))
    fatal("thread-local variables in objects are not supported on target '%s'", T.name);
  if (T.jit || (T.pe && !opt.object) || (T.macho && T.ptrBits() == 32))
    layoutTls(M, lib, T.jit);
  else if (T.macho)
    tlvDescriptors(M);
  else if (T.emuTls && hasTls(M))
    emulatedTls(M);
  else if (T.tls.any() && hasTls(M)) {
    if ((M.tlsPtr = T.tls.get != nullptr))
      M.tlsBlock = (i32)helperFunc(M, "__rv_tp");
    if (T.pe)
      M.tlsDesc = (i32)tlsIndex(M, true);
    else if (opt.startStub && M.hasMain && !opt.shared && !opt.libc && !opt.dynamic) {
      if (!T.tls.start())
        fatal("thread-local variables in an object with a start code (without -ffreestanding) are not supported on target '%s'", T.name);
      tlsMain(M);
    }
  }
  if (opt.shared && T.pe)
    dllHooks(M, o);
  else if (opt.shared && !T.macho)
    hookArrays(M, o);
  else if (cRuntime(M, T, opt))
    objectHooks(M);
  if (!opt.object)
    for (Global& g : M.globals)
      if (g.hidden)
        g.exported = g.weak = false;
  o.importWords = M.dynamic;
  for (IRFunc* f : M.funcs)
    f->imported = !f->blocks.n && f->text < 0;
  if ((opt.shared || opt.dynamic) && !T.pe)
    o.got = indirectExported(M, opt.shared, T.pic && T.mipsDynamic, false, false);
  else if (opt.object)
    indirectExported(M, false, false, true, !T.gotFuncs, M.interpose && !T.gotFuncs);
  verifyIR(M, opt, "lower");
  Vec<u8> live, done;
  // a library may define the functions without a body
  auto drop = [&](IRFunc* f) {
    f->dropped |= f->blocks.n || !(lib || opt.dynamic);
    releaseBody(f);
  };
  if (!opt.dumpIr) {
    reach(M, lib, true, live);
    for (u32 k = 0; k < live.n; k++)
      if (!live[k])
        drop(M.funcs[k]);
  }
  for (IRFunc* f : M.funcs)
    if (f->blocks.n)
      for (const auto& n : f->nullChecks) {
        warnAt(W_NULL_DEREFERENCE, n.first, "pointer dereferenced before null check");
        noteAt(n.second, "null check is here");
      }
  // A PIC object's exported calls may resolve to another definition at load time.
  if (M.interpose)
    for (IRFunc* f : M.funcs)
      if (f->exported && !f->alwaysInline)
        f->noinline = true;
  const bool fastTier = opt.baseline || opt.tierFast;
  if (!fastTier && opt.optLevel)
    for (IRFunc* f : M.funcs)
      if (f->blocks.n)
        signedSteps(M, f);
  const bool inliner = !fastTier && opt.optLevel && !opt.noInline;
  bool didInline = false;
  if (!inliner && std::any_of(M.funcs.begin(), M.funcs.end(), [](const IRFunc* f) { return f->alwaysInline; })) {
    inlineAlways(M);
    verifyIR(M, opt, "inline", opt.dumpIr ? nullptr : &live);
    didInline = true;
  }
  if (inliner) {
    u32 firstNew = M.funcs.n;
    inlineCalls(M, !lib, !opt.dumpIr);
    promoteArgs(M, firstNew);
    verifyIR(M, opt, "inline", opt.dumpIr ? nullptr : &live);
    didInline = true;
  }
  if (!fastTier && opt.optLevel)
    escapeAnalysis(M, !lib && !opt.dynamic);
  // without floating point, functions with float operations that nothing
  // reaches are left out (the runtime's printing), the others are errors
  if (opt.dumpIr || didInline)
    reach(M, lib, true, live);
  for (IRFunc* f : M.funcs)
    if (f->undef && live[f->index])
      errorAt(f->loc, "'%s' is not defined in the files given", S(f->name));
  exitOnErrors();
  done.resize(M.funcs.n);
  if (opt.dumpIr)
    for (u32 k = 0; k < M.funcs.n; k++)
      done[k] = M.funcs[k]->blocks.n ? 1 : 0;
  else
    for (u32 k = 0; k < live.n; k++) {
      done[k] = live[k] && M.funcs[k]->blocks.n;  // not those other objects define
      if (!live[k])
        drop(M.funcs[k]);
    }
  if (!M.pe && !callsLibraries(M, done))  // needs no dynamic linker
    M.imports.clear();
  for (IRFunc* f : M.funcs)
    if (done[f->index])
      alignSlots(M, f);
  if (!T.fpu || T.longDouble == RF_64 || !hasAtomics(M.features) || !T.exceptions)
    unsupportedOps(M, T, live, done);
  if (T.longDouble >= RF_QUAD) {
    for (IRFunc* f : M.funcs)
      if (done[f->index])
        legalizeQuad(M, f);
    verifyIR(M, opt, "quad", &done);
  }
  if (T.softFloat || T.softDouble) {
    for (IRFunc* f : M.funcs)
      if (done[f->index]) {
        expandHalf(M, f);
        lowerSoftFloat(M, f, T.softDouble);
      }
    softFloatSigs(M, T.softDouble);
    verifyIR(M, opt, "softfp", &done);
  }
  if (T.fpAligned || !(M.features & FT_MISALIGNED))
    for (IRFunc* f : M.funcs)
      if (done[f->index])
        misalignedFloats(M, f);
  if (W < 64) {
    for (IRFunc* f : M.funcs)
      if (done[f->index])
        legalize(M, f);
    verifyIR(M, opt, "legalize", &done);
  }
  if (!fastTier && opt.optLevel)
    inferPureConst(M, done);
  if (T.gpWindow && opt.startStub && M.hasMain && !opt.object)
    nearGlobals(M, T, done, o);
  // Fuse optimize -> expand -> isel -> releaseBody -> emit per function so
  // each function's IR arena is freed before the next function expands it.
  bool fuse = !opt.dumpIr && M.cc != CC_I386 && (M.features & FT_DIV);
  if (fuse)
    compileFused(M, T, opt, o, lib, done, live);
  else
    compileBatch(M, T, opt, o, lib, done, live);
  if (M.stopped())
    return;
  if (opt.optStats)
    printPassStats(stderr);
  Vec<u32> textAt;
  for (const Vec<u8>& t : M.texts) {
    while (o.text.n % SECT_ALIGN)
      o.text.push(o.padByte);
    textAt.push(o.text.n);
    appendBytes(o.text, t);
  }
  for (u32 k = 0; k < M.funcs.n; k++)
    if (ObjFunc& of = o.funcs[k]; !of.emitted) {
      const IRFunc* f = M.funcs[k];
      of.name = f->name;
      of.weak = f->weak;
      if (f->text < 0)
        continue;
      of.off = textAt[(u32)f->text] + f->textOff;
      of.size = f->textSize;
      of.align = SECT_ALIGN;
      of.local = !f->exported;
      of.emitted = true;
    }
  callIslands(T, o, true);
  T.finishText(o);
  // the block has them, the image none of its own
  if (T.jit || (T.pe && !opt.object) || (T.macho && T.ptrBits() == 32) || T.emuTls)
    for (Global& g : M.globals)
      if (g.tls) {
        g.tls = g.exported = g.keep = false;
        g.sect = Global::NONE;
      }
  emitDataSections(M, T, opt, o, lib);
}

bool jitCompileFunc(IRModule& M, IRFunc* f, Target& T, Obj& out, int optLevel) {
  if (!f || !f->blocks.n)
    return false;
  struct Guard {
    Target& T;
    bool jit;
    ~Guard() {
      T.jit = jit;
      clearFatalTrap();
    }
  } guard{T, T.jit};
  T.jit = true;
  resetDiagErrors();
  jmp_buf jb;
  setFatalTrap(&jb, nullptr);
  if (setjmp(jb) != 0)
    return false;

  irEpoch++;
  memEpoch++;
  f->cleanEpoch = 0;
  f->cleanDbg = 0;

  CompileOptions opt;
  bool tierFast = (optLevel == -2);
  bool baseline = (optLevel == -1);
  bool fastTier = baseline || tierFast;
  opt.tierFast = tierFast;
  opt.baseline = baseline;
  opt.optLevel = optLevel > 0 ? 2u : (tierFast ? 1u : 0u);
  opt.jitFast = (optLevel == 1);
  opt.startStub = false;

  u64 features = T.features & ~opt.noFeatures;
  configureIRModule(M, T, opt, features, false);
  M.wholeProgram = false;
  M.hostHelpers = true;
  bool anyFloatWord = false;
  auto prepFn = [&](IRFunc* g) {
    anyFloatWord |= fillDefaultAbi(M, g);
    g->imported = !g->blocks.n && g->text < 0;
  };
  auto prepRefs = [&]() {
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        if (!i->dead && (i->op == Op::Call || i->op == Op::Func) && (u32)i->imm < M.funcs.n)
          prepFn(M.funcs[(u32)i->imm]);
  };
  prepFn(f);
  prepRefs();
  if (anyFloatWord)
    floatsAsWords(M, f);

  lowerVec16(M, f);
  if (f->slots.n)
    alignSlots(M, f);
  if (T.longDouble >= RF_QUAD)
    legalizeQuad(M, f);
  if (T.softFloat || T.softDouble) {
    expandHalf(M, f);
    lowerSoftFloat(M, f, T.softDouble);
    softFloatSigs(M, T.softDouble);
  }
  if (T.fpAligned || !(M.features & FT_MISALIGNED))
    misalignedFloats(M, f);
  if (T.wordBits() < 64)
    legalize(M, f);

  if (tierFast) {
    optimizeFast(M, f);
  } else if (optLevel > 0) {
    signedSteps(M, f);
    optimize(M, f, opt.optLevel);
  }
  if (fastTier)
    expandFast(M, f);
  else
    expandFunc(M, f, opt.optLevel);
  if (T.softFloat || T.softDouble || T.wordBits() < 64 || optLevel > 0 || M.funcBySymN > 0)
    prepRefs();

  out.ir = &M;
  for (Sym s : M.imports)
    out.imports.push(s);
  if (out.funcs.n < M.funcs.n)
    out.funcs.resize(M.funcs.n);
  Vec<RegSet> known;
  codegenFunc(M, T, opt, out, f, nullptr, known, fastTier);
  for (u32 k = 0; k < M.funcs.n; k++)
    if (ObjFunc& of = out.funcs[k]; !of.emitted) {
      of.name = M.funcs[k]->name;
      of.weak = M.funcs[k]->weak;
    }
  callIslands(T, out, true);
  T.finishText(out);
  if (M.globals.n)
    emitDataSections(M, T, opt, out, true);
  return true;
}

#ifndef RIVR_NO_FRONT
void compile(const Vec<const char*>& inputs, Target& T, const CompileOptions& opt, IRModule& M, Obj& o) {
  // the syntax tree is freed by the exit, with --free-at-exit on return
  Module& m = *new Module;
  m.wrapv = opt.wrapv != 0;
  m.exceptions = opt.exceptions;
  m.foreignThrows = opt.object || opt.cxxLib;
  if (opt.safeLocals && !T.dos && !T.hunk && hasAtomics(T.features) && (m.foreignThrows || opt.threads))
    m.statics = m.foreignThrows && !T.pe ? Module::LibLock : Module::OwnLock;
  struct Owner {
    Module* m;
    bool on;
    ~Owner() {
      if (on)
        delete m;
    }
  } owner{&m, opt.freeAtExit};
  u64 features = T.features & ~opt.noFeatures;
  bool lib = opt.object || opt.shared, own = false;
  if (inputs.n && isIRFile(inputs[0])) {
    if (inputs.n > 1)
      fatal("cannot combine a binary IR file with other inputs");
    if (opt.emitIr)
      fatal("--emit-ir takes source files, not binary IR");
    bool hasDbg = false;
    readIR(inputs[0], M, T, lib, features, opt.debug, own, hasDbg);
    configureIRModule(M, T, opt, features, own);
    if (M.imports.n && !M.libCalls)
      fatal("IR file '%s' calls functions of shared libraries, which this output cannot import", inputs[0]);
    M.debug = opt.debug && hasDbg;
  } else {
    loadedPath.clear();
    clearGenerics();
    loadPreludes(m, T, features, own);
    Vec<const char*> cFiles;
    Vec<u8> cIsCxx;
    auto isCxxExt = [](std::string_view p) {
      return (p.size() > 3 && svSub(p, p.size() - 3) == ".cc") ||
             (p.size() > 4 && (svSub(p, p.size() - 4) == ".cpp" || svSub(p, p.size() - 4) == ".cxx")) ||
             (p.size() > 2 && svSub(p, p.size() - 2) == ".C");
    };
    for (u32 i = 0; i < inputs.n; i++) {
      const char* path = inputs[i];
      if (isIRFile(path))
        fatal("cannot combine a binary IR file with other inputs");
      std::string_view p = path;
      u8 lang = i < opt.inputLang.n ? opt.inputLang[i] : 0;
      bool forceC = lang == 1, cxxFile = lang == 2 || (lang == 0 && isCxxExt(p));
      if (cxxFile || forceC || p == "-" || (p.size() > 2 && svSub(p, p.size() - 2) == ".c")) {
        cFiles.push(path);
        cIsCxx.push(cxxFile ? 1 : 0);
        continue;
      }
      if (!loadOnce(m, path))
        fatal("cannot open '%s'", path);
    }
    if (cFiles.n && T.longDouble >= RF_QUAD) {
      extern const char *preludeQuad, *preludeDoubles;
      const char* src = T.longDouble == RF_IBM ? preludeDoubles : preludeQuad;
      parseSource(m, "<builtin>", src, (u32)std::string_view(src).size());
    }
    if (cFiles.n) {
      extern const char *preludeDiv21, *preludeWide, *preludeWideFloat;
      StrBuf b;
      b.put(T.div21 ? T.div21 : preludeDiv21).put(preludeWide).put(T.fpu ? preludeWideFloat : "");
      parseSource(m, "<builtin>", dupStr(b.c_str(), b.size()), b.size(), true);
    }
    loadImports(m, opt, T.name);
    for (Vec<Token>& t : srcToks) {
      parseTokens(t, m);
      t.reset();
    }
    srcToks.reset();
    srcIds.reset();
    srcFromLib.reset();
    loadedPath.reset();
    exitOnErrors();
    // main may be in C, which uses the pub functions
    sema(m, T.ptrBits() / 8, T.maxAlign, !lib && !cFiles.n, T.syscallFn && !T.argsFn && !T.macho, &T, opt.dumpIr);
    exitOnErrors();
    if (cFiles.n) {
      Vec<const char*> dirs;
      for (const char* d : opt.importDirs)
        dirs.push(d);
      StrBuf inc;
      defaultLibDir(inc);
      inc.put("/c");
      dirs.push(S(inc.intern()));
      const char* host = hostTarget();
      if (host && std::string_view(host) == T.name) {
#ifdef RIVR_MULTIARCH
        dirs.push("/usr/include/" RIVR_MULTIARCH);
#endif
#ifdef __APPLE__
        const char* sdk = getenv("SDKROOT");  // xcrun's, else the command line tools'
        dirs.push(S(StrBuf().put(sdk ? sdk : "/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk").put("/usr/include").intern()));
#else
        dirs.push("/usr/include");
#endif
      }
#ifdef _WIN32
      // the C runtime's and the SDK's headers, as Microsoft's compiler finds them
      if (const char* p = T.pe ? getenv("INCLUDE") : nullptr)
        for (std::string_view s = p; s.size();) {
          size_t n = std::min(s.find(';'), s.size());
          if (n)
            dirs.push(S(strtab.intern(svSub(s, 0, n))));
          s.remove_prefix(std::min(n + 1, s.size()));
        }
#endif
      // a default directory named by -I keeps its place, for #include_next
      auto name = [](std::string_view d) { return svSub(d, 0, d.find_last_not_of("/") + 1); };
      u32 n = 0;
      for (u32 k = 0; k < dirs.n; k++) {
        bool again = false;
        for (u32 j = opt.importDirs.n; k < opt.importDirs.n && j < dirs.n; j++)
          again |= name(dirs[k]) == name(dirs[j]);
        if (!again)
          dirs[n++] = dirs[k];
      }
      dirs.n = n;
      Vec<const char*> defines;
      if (!T.pe) {  // GNU C's, for inline functions in the C library's headers
        defines.push(opt.optLevel ? "__OPTIMIZE__=1" : "__NO_INLINE__=1");
        if (opt.optSize)
          defines.push("__OPTIMIZE_SIZE__=1");
      }
      if (!opt.exceptions)
        for (const char* d : {"-__EXCEPTIONS", "-__cpp_exceptions"})
          defines.push(d);
      if (m.statics == Module::NoLock)
        defines.push("-__cpp_threadsafe_static_init");
      for (const char* d : opt.defines)
        defines.push(d);
      cCompile(cFiles, T, dirs, defines, opt.includes, lib, m, opt.dynamic, opt.cStd, &cIsCxx, opt.cxxStd);
      exitOnErrors();
    }

    // the helpers' variables (locks) are one for the program, not one an
    // object, their constants no symbols; synthesized globals have no line
    for (Stmt* s : m.globals)
      if (s->var && s->loc.line && std::string_view(srcFiles[s->loc.file].name) == "<builtin>")
        s->var->pub = s->var->weak = s->var->mut;
    configureIRModule(M, T, opt, features, own);
    if (T.oneThread())
      for (Stmt* s : m.globals)
        if (s->var)
          s->var->tls = false;
    lowerModule(m, M);
    exitOnErrors();
    m.funcs.reset();
    m.structs.reset();
    m.enums.reset();
    m.globals.reset();
    m.generics.reset();
    m.A.reset();
    if (opt.emitIr) {
      verifyIR(M, opt, "lower");
      Vec<u8> live;
      if (!opt.dumpIr)
        reach(M, lib, true, live);
      if (!writeIR(opt.emitIr, M, lib, opt.dumpIr ? nullptr : &live))
        fatal("cannot write '%s'", opt.emitIr);
      return;
    }
  }
  compileIR(M, T, opt, o, true);
}
#endif
