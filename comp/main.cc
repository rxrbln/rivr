// rivr - compiler driver: static executables or in-process JIT execution
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "comp/compile.h"
#include "codegen/jit.h"
#include "codegen/target.h"
#include "comp/diag.h"
#include "codegen/asm.h"
#include "codegen/cpu.h"
#include <cerrno>
#ifdef _MSC_VER
#include <fcntl.h>
#else
#include <sys/resource.h>
#endif

static void usage() {
  fprintf(stderr,
          "usage: rivr [options] file.rv... (or C sources, file.c)\n"
          "       rivr --format [-i | -w | --check] file.rv...: formatted (STYLE.md) to\n"
          "                stdout, in place, or the names of files that differ\n"
          "  -o FILE       output executable (default a.out), object or shared object\n"
          "  -I DIR        look for imports (import a.b; is a/b.rv) in DIR, after the\n"
          "                importing file's directory and before the default lib/;\n"
          "                for C sources the headers; -isystem DIR: after those\n"
          "  -D NAME[=V]   C sources: define a macro (1 without V); -U NAME undefines one\n"
          "  -include FILE C sources: pre-include FILE before each input\n"
          "  -x c|c++      treat inputs (including '-' for stdin) as C or C++ sources\n"
          "  -ffreestanding  C sources: no hosted implementation (__STDC_HOSTED__ is 0)\n"
          "  krnl-cc       compile freestanding x86-64 krnl sources (rivr krnl-cc [options])\n"
          "  -std=STD      C or C++ dialect (c89/c99/c11/c17/c23, c++11 to c++23, gnu*)\n"
          "  -c            relocatable ELF object (default FILE.o of the first input);\n"
          "                all functions are exported, main is optional\n"
          "  -shared       shared object of position-independent code (default FILE.so):\n"
          "                exports the pub functions and globals\n"
          "  -pie          position-independent ELF executable (ET_DYN with PT_INTERP;\n"
          "                implies --pic)\n"
          "  --dynamic-linker PATH  ELF interpreter path (PT_INTERP) for -pie or -l\n"
          "  -lNAME        add shared library (libNAME.so, or libc.so.6 for -lc) to\n"
          "                DT_NEEDED (enables dynamic ELF mode); macOS: libSystem for\n"
          "                -lc, -lm, else /usr/lib/libNAME.dylib or the path of -l:PATH\n"
          "  --soname NAME its DT_SONAME (default: the output file name)\n"
          "  --pic         position-independent code also in executables and objects\n"
          "                where it differs (i386, ppc, sparc, m68k, sh4, hppa, i860,\n"
          "                ia64, mips*; -shared implies it)\n"
          "  -fno-pie      objects (-c) for executables at a fixed address below 2 GiB\n"
          "                (x86-64: jump tables of absolute addresses)\n"
          "  --jit         compile into memory and run main, exits with its result;\n"
          "                the arguments after -- are main's argv[1..], argv[0] its\n"
          "                source file\n"
          "  -g            DWARF debug information (with --jit for gdb's JIT interface)\n"
          "  -O0 .. -O3    optimization level (default -O0): -O1 fast SSA without code\n"
          "                copying or global/loop passes, -O2 (-O) all, -O3 larger budgets\n"
          "  -Os           -O2 for small code: tight inlining, no vectorizing, unrolling,\n"
          "                rotation, path duplication or alignment padding\n"
          "  -Oz           aggressive code size optimization: minimal inlining, denser jump\n"
          "                tables, no load PRE, machine LICM, magic division or slot copies\n"
          "  -ffp-contract=off|fast  fused multiply-adds from a * b + c and its\n"
          "                negated forms on targets with them, from -O2 on (default fast)\n"
          "  -fno-exceptions  C++: no throw and try, no cleanups for exceptions that\n"
          "                pass through\n"
          "  -fno-threadsafe-statics  C++: local statics without a lock for threads\n"
          "  -ffunction-sections, -fdata-sections  ELF objects: a section for each function or object,\n"
          "                so that the linker's --gc-sections leaves out what is unused\n"
          "  -f[no-]wrapv  signed overflow in C wraps around (default: undefined)\n"
          "  -f[no-]associative-math  floating-point sums reassociated (vector\n"
          "                partial sums), from -O3 on (default there); -fno- also\n"
          "                keeps the order of float minima and maxima\n"
          "  -f[no-]fast-math  -fassociative-math (unless -fno-associative-math)\n"
          "                and approximate division and square root: a last-bit\n"
          "                difference, infinities, NaNs, denormals and the sign of\n"
          "                zero not as IEEE (vector lanes of 3DNow!; default off)\n"
          "  -f[no-]math-errno  C's sqrt sets errno for negative arguments (default\n"
          "                on, off with -ffast-math)\n"
          "  -f[no-]strict-aliasing  accesses of different scalar types (integers\n"
          "                and pointers by width, floats by width; not bytes or union\n"
          "                members) never overlap, from -O2 on (default there)\n"
          "  -fprofile-generate[=FILE]  instrument blocks and indirect calls, writing\n"
          "                profile counts to FILE (default rivr.prof) on exit\n"
          "  -fprofile-use[=FILE]  apply profile data from FILE (default rivr.prof)\n"
          "                for branch layout, switch peeling, devirtualization and call clustering\n"
          "  -S            print assembly after register allocation\n"
          "  --emit-ir     write binary SSA IR after lowering (default FILE.rvir);\n"
          "                the output can be passed back as input for AOT or --jit\n"
          "  --dump-ir     print SSA IR\n"
          "  --verify-ir   verify SSA IR invariants between passes\n"
          "  --branch-stats  with -fprofile-use: each branch's weight, taken share and\n"
          "                static evidence on stderr (tests/bench/branchfit.cc)\n"
          "  --verify-mir  check machine IR before and after register allocation\n"
          "  --dump-mir    print machine IR before register allocation\n"
          "  --target T    select a target (default: this host, else rv64)\n"
          "  --os-version V  the oldest system version the program runs on, where a\n"
          "                target has several: i386-windows from 4.0 (95, 98, Me) and\n"
          "                5.1 (XP), default 6.0 (Vista; 10.0 leaves out what makes up for\n"
          "                older consoles); m68k-amigaos from 1.3, default 2.04\n"
          "  --list-targets  print each target, backend and build status\n"
          "  --list-cpus   print CPU models for this target and the extensions they imply\n"
          "  --list-features  print available --cpu extensions and active --no-feature names\n"
          "  --image-base A  load address of the executable image\n"
          "  --win-manifest FILE  Windows targets: the manifest of the executable or\n"
          "                DLL in place of rivr's (an empty file: none)\n"
          "  --win-icon FILE  Windows targets: the icon (.ico) of the executable or DLL\n"
          "  --host-target print the target of this host for --jit\n"
          "  --cpu NAME+EXT-EXT...  a CPU model and optional ISA extensions (NAME\n"
          "                generic or empty: the target's baseline; --cpu +EXT adds to the\n"
          "                model chosen, -EXT removes one of the baseline's, the model's or\n"
          "                added before). A model also selects scheduling costs from -O1.\n"
          "  --unroll N    small loops of unknown trip counts unrolled N times (a power\n"
          "                of two, 0 none; from -O2 on, default 4)\n"
          "  --vec-regs N  the vectorizer's budget of vector registers per loop, where\n"
          "                vectors spill (to test their spills; default: the unit's)\n"
          "  --call-reach N  the bytes a direct call reaches, where a target has call\n"
          "                stubs (to test them; default: the instruction's, hppa 256 KB)\n"
          "  --sched-stats print the CPU model's cycle estimate of each function's blocks\n"
          "                before and after scheduling\n"
          "  --opt-stats   print per-function IR, register allocation and code size and\n"
          "                each pass's calls and those that changed code to stderr\n"
          "  -mlong-double-64  the long double of C and C++ is a double\n"
          "  -mNAME        a target's option: alpha ieee (IEEE results for infinities,\n"
          "                NaN and subnormals by software completion, as GCC's -mieee;\n"
          "                without it they trap, as with GCC's default); m68k ieee\n"
          "                (subnormal double products and quotients rounded once); i386\n"
          "                ieee (x87 results rounded to their type at each operation;\n"
          "                without it they keep the 80-bit registers' precision and\n"
          "                range until stored, converted or cast, as GCC's default);\n"
          "                Windows targets windows (a windowed program, without a\n"
          "                console; console is the default)\n"
          "  --no-feature LIST  use the generic code instead of these target features\n"
          "                (comma separated, or all) to test the fallbacks\n"
          "  --no-pass LIST  leave out these optimizer passes, named as by\n"
          "                --opt-stats (to measure and test them)\n"
          "  --free-at-exit  free the syntax tree, IR and code before exiting (for leak\n"
          "                checkers like valgrind; otherwise the exit frees them)\n"
          "  -Wall         enable all warnings\n"
          "  -WNAME        enable warning NAME, -Wno-NAME disables it\n"
          "  -Werror       treat warnings as errors\n"
          "  -w            disable all warnings\n"
          "  --error-limit N  stop after N errors (default 20, 0 = no limit)\n"
          "warnings:");
  printWarnings(9);
  exit(1);
}

int formatMain(int argc, char** argv);

// the stack for walks over long expressions (MAX_CHAIN), which grows up to the soft
// limit; back to the program's own for --jit (Windows: the linker's /STACK, msvc.bat)
static void stackRoom(bool on) {
#ifndef _MSC_VER
  static rlimit was;
  const rlim_t room = 64 << 20;
  if (on && getrlimit(RLIMIT_STACK, &was))
    return;
  rlimit r = was;
  if (on && r.rlim_cur != RLIM_INFINITY && r.rlim_cur < room)
    r.rlim_cur = r.rlim_max == RLIM_INFINITY || r.rlim_max > room ? room : r.rlim_max;
  setrlimit(RLIMIT_STACK, &r);
  // a term's frames: measured below 80 words
  if (on && !getrlimit(RLIMIT_STACK, &r))
    maxChain = std::max<u32>(1, (u32)std::min<u64>(MAX_CHAIN, r.rlim_cur / (80 * sizeof(void*))));
#endif
}

// --os-version MAJOR.MINOR
static void setOsVersion(Target& T, const char* s) {
  std::string_view v = s;
  size_t dot = v.find('.');
  u32 n[2] = {};
  bool ok = dot != std::string_view::npos;
  for (u32 k = 0; k < countof(n) && ok; k++) {
    std::string_view part = k ? svSub(v, dot + 1) : svSub(v, 0, dot);
    ok = !part.empty() && part.size() <= 3;
    for (char c : part) {
      ok &= c >= '0' && c <= '9';
      n[k] = n[k] * 10 + (u32)(c - '0');
    }
    ok &= n[k] < 256;
  }
  if (!ok)
    fatal("--os-version takes MAJOR.MINOR, not '%s'", s);
  if (!T.minOsVersion)
    fatal("target '%s' has no system versions", T.name);
  u32 to = n[0] << 8 | n[1];
  if (to < T.minOsVersion)
    fatal("target '%s' has no code for system versions before %u.%u", T.name, T.minOsVersion >> 8u, T.minOsVersion & 255u);
  T.osVersion = (u16)to;
}

#ifdef RIVR_HOST_TARGET
extern "C"
#endif
    int
    main(int argc, char** argv) {
#ifdef _MSC_VER
  // the output's bytes as they are: no CR before each LF, in files open()
  // creates (the images) as on stdout
  _set_fmode(_O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  stackRoom(true);
  if (argc > 1 && std::string_view(argv[1]) == "--format")
    return formatMain(argc - 2, argv + 2);
  struct Cli {
    const char *out = nullptr, *soname = nullptr, *interp = nullptr, *manifest = nullptr, *icon = nullptr,
               *target = nullptr, *osVersion = nullptr;
    bool jit = false, object = false, shared = false, pie = false, pic = false, noPic = false, emitIr = false;
    CompileOptions opt;
  } cli;
  bool krnlCC = argc > 1 && std::string_view(argv[1]) == "krnl-cc", dep = false, phony = false;
  if (krnlCC) {
    for (int i = 2; i < argc; i++) {
      std::string_view arg = argv[i];
      if (arg.size() >= 2 && svSub(arg, arg.size() - 2) == ".S")
        return asmMain(argc - 2, argv + 2);
    }
    argc--;
    argv++;
  }
  const char* host = hostTarget();
  cli.target = host ? host : "rv64";
  std::string_view listing;
  bool haveBase = false, freestanding = false;
  u64 base = 0;
  auto& out = cli.out;
  auto& target = cli.target;
  auto& jit = cli.jit;
  auto& object = cli.object;
  auto& shared = cli.shared;
  auto& pie = cli.pie;
  auto& pic = cli.pic;
  auto& soname = cli.soname;
  auto& interp = cli.interp;
  auto& manifest = cli.manifest;
  auto& icon = cli.icon;
  auto& opt = cli.opt;
  u64 callReach = 0;
  Vec<const char*> inputs, mopts, cpuSpecs, needed;
  int progArgs = argc;  // after --: the JIT program's arguments
  auto parseU64 = [](const char* s, int base, const char* flag) -> u64 {
    if (!*s || *s == '-' || *s == '+')
      fatal("invalid number '%s' for %s", s, flag);
    errno = 0;
    char* end = nullptr;
    unsigned long long v = strtoull(s, &end, base);
    if (errno || end == s || *end)
      fatal("invalid number '%s' for %s", s, flag);
    return (u64)v;
  };
  auto parseU32 = [&](const char* s, const char* flag) -> u32 {
    u64 k = parseU64(s, 10, flag);
    if (k > 0xffffffffu)
      fatal("invalid number for %s", flag);
    return (u32)k;
  };
  auto nextItem = [](std::string_view& s) -> std::string_view {
    size_t c = s.find(',');
    std::string_view tok = svSub(s, 0, c);
    s = c == std::string_view::npos ? std::string_view() : svSub(s, c + 1);
    return tok;
  };
  auto defaultOut = [&](StrBuf& dst, const char* ext) {
    if (out) {
      dst.put(out);
      return;
    }
    std::string_view in = inputs[0];
    if (in == "-")
      in = "a";
    if (size_t sl = in.rfind('/'); sl != std::string_view::npos)
      in.remove_prefix(sl + 1);
    if (size_t dot = in.rfind('.'); dot != std::string_view::npos && dot) {
      std::string_view ex = svSub(in, dot);
      if (ex == ".rv" || ex == ".c" || ex == ".cc" || ex == ".cpp" || ex == ".cxx" || ex == ".C")
        in.remove_suffix(in.size() - dot);
    }
    dst.put(in).put(ext);
  };
  enum : u8 { CK_BOOL,
              CK_STR,
              CK_I8,
              CK_OPT };
  struct OptSpec {
    const char* name;
    u8 kind, v1, v2;
    u16 off;
  };
  static const OptSpec optSpecs[] = {
      {"--jit", CK_BOOL, 1, 0, (u16)offsetof(Cli, jit)},
      {"-c", CK_BOOL, 1, 0, (u16)offsetof(Cli, object)},
      {"-shared", CK_BOOL, 1, 0, (u16)offsetof(Cli, shared)},
      {"-pie", CK_BOOL, 1, 0, (u16)offsetof(Cli, pie)},
      {"--pic", CK_BOOL, 1, 0, (u16)offsetof(Cli, pic)},
      {"--emit-ir", CK_BOOL, 1, 0, (u16)offsetof(Cli, emitIr)},
      {"-S", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.dumpAsm)},
      {"--dump-ir", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.dumpIr)},
      {"--verify-ir", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.verifyIr)},
      {"--branch-stats", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.branchStats)},
      {"--dump-mir", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.dumpMir)},
      {"--verify-mir", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.verifyMir)},
      {"--sched-stats", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.schedStats)},
      {"--opt-stats", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.optStats)},
      {"-g", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.debug)},
      {"--free-at-exit", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.freeAtExit)},
      {"-ffp-contract=fast", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.contract)},
      {"-ffp-contract=off", CK_BOOL, 0, 0, (u16)offsetof(Cli, opt.contract)},
      {"-ffast-math", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.fast)},
      {"-fno-fast-math", CK_BOOL, 0, 0, (u16)offsetof(Cli, opt.fast)},
      {"-fmath-errno", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.mathErrno)},
      {"-fno-math-errno", CK_BOOL, 0, 0, (u16)offsetof(Cli, opt.mathErrno)},
      {"-fno-inline", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.noInline)},
      {"-ffunction-sections", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.funcSections)},
      {"-fno-function-sections", CK_BOOL, 0, 0, (u16)offsetof(Cli, opt.funcSections)},
      {"-fdata-sections", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.dataSections)},
      {"-fno-data-sections", CK_BOOL, 0, 0, (u16)offsetof(Cli, opt.dataSections)},
      {"-fno-tree-vectorize", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.noLoopVec)},
      {"-fno-tree-slp-vectorize", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.noSlp)},
      {"-o", CK_STR, 0, 0, (u16)offsetof(Cli, out)},
      {"--soname", CK_STR, 0, 0, (u16)offsetof(Cli, soname)},
      {"--dynamic-linker", CK_STR, 0, 0, (u16)offsetof(Cli, interp)},
      {"--win-manifest", CK_STR, 0, 0, (u16)offsetof(Cli, manifest)},
      {"--win-icon", CK_STR, 0, 0, (u16)offsetof(Cli, icon)},
      {"--target", CK_STR, 0, 0, (u16)offsetof(Cli, target)},
      {"--os-version", CK_STR, 0, 0, (u16)offsetof(Cli, osVersion)},
      {"-fassociative-math", CK_I8, 1, 0, (u16)offsetof(Cli, opt.assoc)},
      {"-fno-associative-math", CK_I8, 0, 0, (u16)offsetof(Cli, opt.assoc)},
      {"-fwrapv", CK_I8, 1, 0, (u16)offsetof(Cli, opt.wrapv)},
      {"-fno-wrapv", CK_I8, 0, 0, (u16)offsetof(Cli, opt.wrapv)},
      {"-fexceptions", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.exceptions)},
      {"-fno-exceptions", CK_BOOL, 0, 0, (u16)offsetof(Cli, opt.exceptions)},
      {"-fthreadsafe-statics", CK_BOOL, 1, 0, (u16)offsetof(Cli, opt.safeLocals)},
      {"-fno-threadsafe-statics", CK_BOOL, 0, 0, (u16)offsetof(Cli, opt.safeLocals)},
      {"-fstrict-aliasing", CK_I8, 1, 0, (u16)offsetof(Cli, opt.strictAlias)},
      {"-fno-strict-aliasing", CK_I8, 0, 0, (u16)offsetof(Cli, opt.strictAlias)},
      {"-O0", CK_OPT, 0, 0, 0},
      {"-O1", CK_OPT, 1, 0, 0},
      {"-O", CK_OPT, 2, 0, 0},
      {"-O2", CK_OPT, 2, 0, 0},
      {"-O3", CK_OPT, 3, 0, 0},
      {"-Os", CK_OPT, 2, 1, 0},
      {"-Oz", CK_OPT, 2, 2, 0},
  };
  Vec<const char*> systemDirs;
  for (int i = 1; i < argc; i++) {
    std::string_view a = argv[i];
    auto need = [&](const char* flag) -> const char* {
      if (i + 1 >= argc)
        fatal("option '%s' requires an argument", flag);
      return argv[++i];
    };
    if (a == "--") {
      progArgs = i + 1;
      break;
    }
    if (krnlCC) {
      if (a == "--target=x86_64-unknown-windows") {
        target = "x86-64-windows";
        continue;
      }
      if (a == "--target=x86_64-unknown-none-elf") {
        target = "x86-64-krnl";
        continue;
      }
      if (a == "-MMD") {
        dep = true;
        continue;
      }
      if (a == "-MP") {
        phony = true;
        continue;
      }
      if (a == "-ftls-model=local-exec") {
        mopts.push("tls-local-exec");
        continue;
      }
      // Both krnl layouts place code and data within RIP-relative range.
      if (a == "-mcmodel=large" || a == "-mcmodel=small" || a == "-ftls-model=initial-exec" ||
          a == "-fno-use-cxa-atexit" || a == "-fno-c++-static-destructors" || a == "-nostdinc++" ||
          a == "-Wall" || a == "-Wextra" || a == "-Werror" || a == "-Wno-error" || a == "-Wno-unused-parameter" ||
          a == "-Wno-missing-field-initializers" || a == "-Wno-unused-function")
        continue;
    }
    bool matched = false;
    for (const OptSpec& o : optSpecs)
      if (a == o.name) {
        char* p = (char*)&cli + o.off;
        if (o.kind == CK_BOOL)
          *(bool*)p = o.v1 != 0;
        else if (o.kind == CK_STR)
          *(const char**)p = need(o.name);
        else if (o.kind == CK_I8)
          *(i8*)p = (i8)o.v1;
        else {
          opt.optLevel = o.v1;
          opt.optSize = o.v2;
        }
        matched = true;
        break;
      }
    if (matched)
      continue;
    if (a == "--list-targets" || a == "--list-cpus" || a == "--list-features") {
      if (!listing.empty())
        fatal("specify only one listing option");
      listing = a;
    } else if (a == "-fPIC" || a == "-fpic" || a == "-fPIE" || a == "-fpie") {
      pic = true;
      cli.noPic = false;
    } else if (a == "-fno-PIC" || a == "-fno-pic" || a == "-fno-PIE" || a == "-fno-pie") {
      pic = false;
      cli.noPic = true;
    } else if (a == "--host-target") {
      if (!host)
        return 1;
      puts(host);
      return 0;
    } else if (a == "-isystem")
      systemDirs.push(need("-isystem"));
    else if (a.size() > 8 && svSub(a, 0, 8) == "-isystem")
      systemDirs.push(argv[i] + 8);
    else if (a == "-ffreestanding") {
      opt.defines.push("__STDC_HOSTED__=0");
      freestanding = true;
    } else if (a == "-I")
      opt.importDirs.push(need("-I"));
    else if (a.size() > 2 && svSub(a, 0, 2) == "-I")
      opt.importDirs.push(argv[i] + 2);
    else if (svSub(a, 0, 2) == "-D")
      opt.defines.push(a.size() > 2 ? argv[i] + 2 : need("-D"));
    else if (svSub(a, 0, 2) == "-U") {
      StrBuf u;
      u.put('-').put(a.size() > 2 ? argv[i] + 2 : need("-U"));
      opt.defines.push(S(u.intern()));
    } else if (a == "-include")
      opt.includes.push(need("-include"));
    else if (a == "-x") {
      std::string_view lang = need("-x");
      if (lang == "c")
        opt.forceC = true, opt.forceCxx = false;
      else if (lang == "c++")
        opt.forceCxx = true, opt.forceC = false;
      else if (lang == "none")
        opt.forceC = opt.forceCxx = false;
      else
        fatal("unsupported language '%.*s' for -x", (int)lang.size(), lang.data());
    } else if (a == "-")
      inputs.push("-");
    else if (a.size() > 5 && svSub(a, 0, 5) == "-std=") {
      std::string_view s = svSub(a, 5);
      if (s == "c89" || s == "c90" || s == "iso9899:1990" || s == "gnu89" || s == "gnu90")
        opt.cStd = 1989;
      else if (s == "c99" || s == "iso9899:1999" || s == "gnu99")
        opt.cStd = 1999;
      else if (s == "c11" || s == "iso9899:2011" || s == "gnu11")
        opt.cStd = 2011;
      else if (s == "c17" || s == "c18" || s == "gnu17" || s == "gnu18")
        opt.cStd = 2017;
      else if (s == "c23" || s == "gnu23")
        opt.cStd = 2023;
      else if (s == "c++98" || s == "c++03" || s == "gnu++98" || s == "gnu++03")
        opt.cxxStd = 1998;
      else if (s == "c++11" || s == "gnu++11")
        opt.cxxStd = 2011;
      else if (s == "c++14" || s == "gnu++14")
        opt.cxxStd = 2014;
      else if (s == "c++17" || s == "gnu++17")
        opt.cxxStd = 2017;
      else if (s == "c++20" || s == "gnu++20" || s == "c++2a" || s == "gnu++2a")
        opt.cxxStd = 2020;
      else if (s == "c++23" || s == "gnu++23" || s == "c++2b" || s == "gnu++2b")
        opt.cxxStd = 2023;
      else
        fatal("unsupported C/C++ standard '%.*s'", (int)s.size(), s.data());
    } else if (a == "-fprofile-generate")
      opt.profileGen = "rivr.prof";
    else if (a.size() > 19 && svSub(a, 0, 19) == "-fprofile-generate=")
      opt.profileGen = argv[i] + 19;
    else if (a == "-fprofile-use")
      opt.profileUse = "rivr.prof";
    else if (a.size() > 14 && svSub(a, 0, 14) == "-fprofile-use=")
      opt.profileUse = argv[i] + 14;
    else if (a == "-pthread") {
      opt.defines.push("_REENTRANT=1");
      continue;
    } else if (a == "-fno-asynchronous-unwind-tables" || a == "-fno-signed-zeros" || a == "-fno-trapping-math" || a == "-fno-rtti")
      continue;
    else if (a == "-l" || (a.size() > 2 && svSub(a, 0, 2) == "-l")) {
      std::string_view name = a.size() > 2 ? svSub(a, 2) : std::string_view(need("-l"));
      if (name.empty())
        fatal("option '-l' requires a library name");
      if (name[0] == ':')
        needed.push(S(strtab.intern(svSub(name, 1))));
      else if (name == "c")
        needed.push("libc.so.6");
      else if (name == "m")
        needed.push("libm.so.6");
      else {
        StrBuf lib;
        lib.put("lib").put(name).put(".so");
        needed.push(S(lib.intern()));
      }
    } else if (a.size() > 4 && svSub(a, 0, 4) == "-Wl,") {
      std::string_view rest = svSub(a, 4);
      while (!rest.empty()) {
        std::string_view tok = nextItem(rest);
        if (tok == "-pie" || tok == "--pie")
          pie = true;
        else if (tok == "-dynamic-linker" || tok == "--dynamic-linker") {
          if (rest.empty())
            fatal("option '%.*s' requires an argument", (int)tok.size(), tok.data());
          interp = S(strtab.intern(nextItem(rest)));
        } else if (tok.size() > 16 && (svSub(tok, 0, 16) == "-dynamic-linker=" || (tok.size() > 17 && svSub(tok, 0, 17) == "--dynamic-linker="))) {
          interp = S(strtab.intern(svSub(tok, tok[1] == '-' ? 17 : 16)));
        } else {
          fatal("unsupported linker option '%.*s' in -Wl", (int)tok.size(), tok.data());
        }
      }
    } else if (a == "--image-base") {
      base = parseU64(need("--image-base"), 0, "--image-base");
      haveBase = true;
    } else if (a == "--no-feature") {
      std::string_view list = need("--no-feature");
      while (!list.empty()) {
        std::string_view n = nextItem(list);
        u64 bit = 0;
        for (u64 b = 1; b <= FT_LAST; b <<= 1)
          if (n == "all" ? b != FT_FDIV && featureName(b)[0] != '?' : n == featureName(b))
            bit |= b;
        if (!bit)
          fatal("unknown feature '%.*s'", (int)n.size(), n.data());
        if (bit == FT_FDIV)
          fatal("no generic code replaces the feature '%.*s'", (int)n.size(), n.data());
        opt.noFeatures |= bit;
      }
    } else if (a == "--no-pass") {
      std::string_view list = need("--no-pass");
      while (!list.empty())
        if (std::string_view n = nextItem(list); !disablePass(n))
          fatal("unknown pass '%.*s' (--opt-stats lists those that ran)", (int)n.size(), n.data());
    } else if (a == "--cpu") {
      cpuSpecs.push(need("--cpu"));
    } else if (a == "--unroll") {
      u64 k = parseU64(need("--unroll"), 10, "--unroll");
      if (k > 16 || (k & (k - 1)))
        fatal("--unroll takes a power of two up to 16, or 0");
      opt.unroll = (i32)k;
    } else if (a == "--call-reach") {
      callReach = parseU64(need("--call-reach"), 10, "--call-reach");
    } else if (a == "--vec-regs") {
      opt.vecRegs = parseU32(need("--vec-regs"), "--vec-regs");
    } else if (a == "--error-limit") {
      setErrorLimit(parseU32(need("--error-limit"), "--error-limit"));
    } else if (diagOption(a))
      continue;
    else if (a.size() > 2 && a[1] == 'm' && a[0] == '-')
      mopts.push(argv[i] + 2);
    else if (a[0] == '-') {
      fprintf(stderr, "rivr: unknown option '%s'\n", argv[i]);
      usage();
    } else
      inputs.push(argv[i]);
  }
  for (const char* d : systemDirs)
    opt.importDirs.push(d);
  if (listing.empty() && !inputs.n)
    usage();
  if (!listing.empty() && (inputs.n || out))
    fatal("listing options take no input or output files");
  if (listing == "--list-targets") {
    listTargets();
    return 0;
  }

  Target* T = targetByName(target);
  if (!T)
    fatal("unknown target '%s'", target);
  if (cli.osVersion)
    setOsVersion(*T, cli.osVersion);
#ifdef RIVR_HOST_OS_VERSION
  else if (std::string_view(T->name) == host)
    setOsVersion(*T, RIVR_HOST_OS_VERSION);
#endif
  if (listing == "--list-cpus") {
    listCpus(T->name);
    delete T;
    return 0;
  }
  StrBuf why;
  std::string_view cpuName;
  // each --cpu: NAME up to the first + (or the first - after a model name:
  // x86-64-v3 contains one), then +EXT and -EXT in order
  Vec<std::string_view> ops;
  for (std::string_view s : cpuSpecs) {
    size_t p = 0;
    for (; p < s.size(); p++)
      if (s[p] == '+' || (s[p] == '-' && (!p || svSub(s, 0, p) == "generic" || cpuModel(svSub(s, 0, p), T->name, why))))
        break;
    if (p)
      cpuName = svSub(s, 0, p);
    for (size_t q; p < s.size(); p = q) {
      q = s.find_first_of("+-", p + 1);
      if (q == std::string_view::npos)
        q = s.size();
      ops.push(svSub(s, p, q - p));
    }
  }
  if (!cpuName.empty()) {
    opt.cpu = cpuModel(cpuName, T->name, why);
    if (!opt.cpu && cpuName != "generic")
      fatal("%s", why.c_str());
  }
  const CpuModel* named = opt.cpu;
  // without a model the target's default schedules, its extensions not implied;
  // its costs also from a model of the other byte order (ppc64: the 970's)
  if (cpuName.empty() && T->schedModel && !(opt.cpu = cpuModel(T->schedModel, T->name, why)))
    opt.cpu = cpuModel(T->schedModel, "", why);
  // the baseline's extensions, the model's, then the --cpu additions and removals
  Vec<std::string_view> exts;
  auto find = [&](std::string_view n) {
    u32 k = 0;
    while (k < exts.n && exts[k] != n)
      k++;
    return k;
  };
  for (std::string_view e : {std::string_view(T->baseExts), std::string_view(named ? named->exts : "")})
    for (std::string_view list = e; !list.empty();) {
      std::string_view n = nextItem(list);
      if (find(n) == exts.n)
        exts.push(n);
    }
  for (std::string_view o : ops) {
    std::string_view n = svSub(o, 1);
    u32 k = find(n);
    if (o[0] == '+' && k == exts.n)
      exts.push(n);
    else if (o[0] == '-') {
      if (k == exts.n)
        fatal("extension '%.*s' is not enabled", (int)n.size(), n.data());
      exts.erase(k);
    }
  }
  for (std::string_view n : exts)
    if (!T->enableExt({n}))
      fatal("target '%s' has no extension '%.*s'", target, (int)n.size(), n.data());
  for (std::string_view o : ops)
    if (const char* needs = o[0] == '+' ? T->extNeeds(svSub(o, 1)) : nullptr)
      fatal("--cpu %.*s needs the extension '%s'", (int)o.size(), o.data(), needs);
  for (const char* o : mopts)
    if (std::string_view(o) == "long-double-64") {
      T->longDouble64 = true;
      T->longDouble = RF_64;
    } else if (!T->machineOption(o))
      fatal("target '%s' has no option '-m%s'", target, o);
  if (listing == "--list-features") {
    Vec<const char*> names;
    T->enableExt({{}, &names});
    for (const char* n : names)
      printf("--cpu\t+%s\n", n);
    for (u64 b = 1; b <= FT_LAST; b <<= 1)
      if ((T->features & ~opt.noFeatures & ~(u64)FT_FDIV & b) && featureName(b)[0] != '?')
        printf("--no-feature\t%s\n", featureName(b));
    delete T;
    return 0;
  }
  if (jit && !host)
    fatal("--jit is not supported on this host");
  if (jit && std::string_view(target) != host)
    fatal("--jit runs code on this host, target '%s' is not '%s'", target, host);
  if (!jit && progArgs < argc)
    fatal("program arguments after -- need --jit");
  if (jit && (out || haveBase || object))
    fatal("--jit writes no file, -o, -c and --image-base do not apply");
  if (cli.emitIr && (jit || haveBase))
    fatal("--emit-ir writes binary IR, --jit and --image-base do not apply");
  if (object && haveBase)
    fatal("--image-base does not apply to objects, the linker places them");
  if (shared && (jit || object || haveBase))
    fatal("-shared writes a shared object at address 0, --jit, -c and --image-base do not apply");
  if (pie && (jit || object || shared || haveBase))
    fatal("-pie writes a position-independent executable at address 0, --jit, -c, -shared and --image-base do not apply");
  if (interp && (jit || object))
    fatal("--dynamic-linker does not apply to --jit or -c");
  if (needed.n && object)
    fatal("-l does not apply to -c");
  if ((manifest || icon) && (!T->pe || object))
    fatal("--win-manifest and --win-icon are for the executables and DLLs of the Windows targets");
  u32 bytes = 0;
  if (manifest) {
    const char* p = readFile(manifest, bytes);
    T->peManifest = std::string_view(p, bytes);
    T->peOwnManifest = true;
  }
  if (icon) {
    const char* p = readFile(icon, bytes);
    T->peIcon = std::string_view(p, bytes);
  }
  if ((shared || pie) && T->syscallFn && !T->pe && !T->macho)
    fatal("target '%s' is freestanding, its ABI has no dynamic loader: %s is not supported", target,
          shared ? "-shared" : "-pie");
  if ((shared || pie) && !T->pe && !(T->macho ? T->is64 : T->elfRelative))
    fatal("target '%s': no position-independent code yet, %s is not supported", target, shared ? "-shared" : "-pie");
  if (object && pic && !T->picObjects)
    fatal("target '%s': --pic objects are not supported yet (their code needs the system linker's GOT)", target);
  bool dynElf = !T->macho && !T->pe && (pie || needed.n || interp);
  // a DLL's addresses are moved by the loader (base relocations)
  T->pic = ((shared || pie) && !T->pe) || pic;
  T->object = object;
  if (callReach > 0xffffffffu)
    fatal("--call-reach %llu is too large", (unsigned long long)callReach);
  if (callReach && T->callReach) {
    if (callReach > T->callReach)
      fatal("--call-reach %llu exceeds target limit %u", (unsigned long long)callReach, T->callReach);
    T->callReach = (u32)callReach;
  }
  if ((T->dos || T->hunk) && (haveBase || needed.n || interp))
    fatal("target '%s': programs are static: no --image-base, -l or --dynamic-linker", target);
  if (!haveBase)
    base = T->baseAddr;
  if (base % T->pageSize)
    fatal("image base must be aligned to the page size %llu", (unsigned long long)T->pageSize);
  T->loadAddr = jit ? ~0ull : base;
  T->jit = jit;
  const u64 LOW = 1u << 30;  // code from below here is in reach of 31-bit addresses
  T->fixedLow = !T->pic && !T->pe && !T->macho && !T->hunk && !jit && !shared && (object ? cli.noPic && !krnlCC : base < LOW);

  // destroyed only with --free-at-exit: the exit frees them faster than
  // their destructors (as clang's -disable-free)
  IRModule& M = *new IRModule;
  Obj& o = *new Obj;
  auto done = [&](int r) {
    if (opt.freeAtExit) {
      delete &M;
      delete &o;
      delete T;
      clearSrcFiles();
    }
    return r;
  };
  opt.startStub = (!jit || T->hunk) && !shared && !(object && freestanding);  // there main is any function
  opt.object = object;
  opt.shared = shared;
  if (T->macho && needed.n && !T->is64)
    fatal("target '%s': -l is not supported yet", target);
  if (T->macho)  // -lNAME: the system's libraries, of which one is several of other systems
    for (const char*& n : needed) {
      const std::string_view so(n);
      if (so == "libc.so.6" || so == "libm.so.6" || so == "libpthread.so" || so == "libdl.so" || so == "libSystem.so")
        n = MACHO_LIBC;
      else if (so.size() > 3 && so[0] != '/' && svSub(so, so.size() - 3) == ".so")
        n = S(StrBuf().put("/usr/lib/").put(svSub(so, 0, so.size() - 3)).put(".dylib").intern());
    }
  opt.dynamic = (dynElf && !shared) || (jit && needed.n && !T->pe) || (T->macho && needed.n && !shared);
  std::string_view tn(T->name ? T->name : "");
  if (tn.size() > 5 && svSub(tn, tn.size() - 5) == "-krnl" && needed.n) {
    bool hasLibc = false;
    u32 w = 0;
    for (u32 k = 0; k < needed.n; k++) {
      std::string_view n(needed[k]);
      if (n == "libc.so.6" || n == "libm.so.6" || n == "libc.so") {
        if (!hasLibc) {
          needed[w++] = "libc.so";
          hasLibc = true;
        }
      } else {
        needed[w++] = needed[k];
      }
    }
    needed.n = w;
  }
  for (std::string_view n : needed)
    opt.cxxLib |= n.find("libstdc++.") != n.npos || n.find("libc++.") != n.npos || n.find("libsupc++.") != n.npos;
  for (const char* n : needed)
    if (svSub(n, 0, 7) == "libc.so" || std::string_view(n) == MACHO_LIBC)
      opt.threads = true, opt.libc = opt.dynamic || jit;
  StrBuf irPath;
  if (cli.emitIr) {
    defaultOut(irPath, ".rvir");
    opt.emitIr = irPath.c_str();
  }
  compile(inputs, *T, opt, M, o);
  if (cli.emitIr)
    return done(0);

  if (jit) {
    // until the process ends: libc's exit() calls the program's hooks
    JitImage& img = *new JitImage;
    img.load(o, *T, opt.debug, &needed);
    // the program writes with system calls, ours must be out first
    fflush(stdout);
    fflush(stderr);
#ifdef __AMIGA__
    // as the shell starts it: a command line, * escapes in quotes
    StrBuf line;
    for (int i = progArgs; i < argc; i++) {
      line.put(" \"");
      for (const char* p = argv[i]; *p; p++) {
        if (*p == '"' || *p == '*' || *p == '\n')
          line.put('*');
        line.put(*p == '\n' ? 'n' : *p);
      }
      line.put('"');
    }
    line.put('\n');
    return done(__rv_start((uintptr_t)img.base + o.startOff, line.c_str(), line.size()));
#endif
    // argv[0] main's source file, then the arguments after --, null last;
    // behind it the environment, as the kernel places it
    const IRFunc* mf = M.funcs[M.mainIdx];
    Vec<char*> args;
    args.push((char*)(mf->loc.file < srcFiles.n ? srcFiles[mf->loc.file].name : inputs[0]));
    for (int i = progArgs; i < argc; i++)
      args.push(argv[i]);
    args.push(nullptr);
    const intptr_t nargs = (intptr_t)args.n - 1;
#ifndef _WIN32
    // (not by environ: a reference here would give rivr its own copy, and a
    // program that looks it up in the C library the unused one there)
    for (char** e = argv + argc + 1; *e; e++)
      args.push(*e);
#endif
    args.push(nullptr);
    stackRoom(false);
    i64 r = jitCallMain(img, o, M.mainIdx, mf->retTy, T->is64, mf->nparams != 0, nargs, args.p);
    return done((int)r);
  }
  if (object || shared) {
    StrBuf path;
    defaultOut(path, shared  ? (T->macho ? ".dylib" : T->pe ? ".dll"
                                                            : ".so")
                     : T->pe ? ".obj"
                             : ".o");
    size_t sl = path.sv().rfind('/');
    const char* so = soname ? soname : (sl != std::string_view::npos ? path.c_str() + sl + 1 : path.c_str());
    bool ok = T->macho ? (shared ? writeMachoShared(path.c_str(), o, *T, so, opt.debug, needed)
                                 : writeMachoObject(path.c_str(), o, *T, opt.debug))
              : T->pe  ? (shared ? writePeShared(path.c_str(), o, *T, opt.debug) : writePeObject(path.c_str(), o, *T, opt.debug))
                       : (shared ? writeElfShared(path.c_str(), o, *T, so, opt.debug, needed.n ? &needed : nullptr)
                                 : writeElfObject(path.c_str(), o, *T, opt.debug));
    if (!ok)
      fatal("cannot write '%s'", path.c_str());
    if (dep)
      writeDependencies(path.c_str(), phony);
  } else if (out || !(opt.dumpIr || opt.dumpMir || opt.dumpAsm)) {
    if (!out)
      out = "a.out";
    bool ok = T->macho  ? writeMachoExec(out, o, *T, base, opt.debug, needed)
              : T->pe   ? writePeExec(out, o, *T, base, opt.debug, haveBase)
              : T->hunk ? writeHunk(out, o, *T)
              : dynElf  ? writeElfDynamic(out, o, *T,
                                          ElfDynOpts{pie, false, pie ? 0 : base, nullptr, interp,
                                                     needed.n ? &needed : nullptr},
                                          opt.debug)
                        : writeElfExec(out, o, *T, base, opt.debug);
    if (!ok)
      fatal("cannot write '%s'", out);
  }
  return done(0);
}
