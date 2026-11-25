// rivr - compiler driver
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "front/ast.h"
#include "codegen/target.h"
#include "codegen/emit.h"

static char* readFile(const char* path, u32& len) {
  FILE* f = fopen(path, "rb");
  if (!f) fatal("cannot open '%s'", path);
  Vec<char> buf;
  char tmp[65536];
  size_t n;
  while ((n = fread(tmp, 1, sizeof tmp, f)) > 0)
    for (size_t i = 0; i < n; i++) buf.push(tmp[i]);
  fclose(f);
  len = buf.n;
  char* s = (char*)malloc(buf.n + 1);
  if (buf.n) memcpy(s, buf.p, buf.n);
  s[buf.n] = 0;
  return s;
}

static void usage() {
  fprintf(stderr,
          "usage: rivr [options] file.rv...\n"
          "  -o FILE       output executable (default a.out)\n"
          "  -S            print assembly after register allocation\n"
          "  --dump-ir     print SSA IR\n"
          "  --dump-mir    print machine IR before register allocation\n"
          "  --target T    target architecture: rv64 (default), arm64, x64, ppc64, ppc64be\n"
          "  -Wall         enable all warnings\n"
          "  -WNAME        enable warning NAME, -Wno-NAME disables it\n"
          "  -Werror       treat warnings as errors\n"
          "  -w            disable all warnings\n"
          "  --error-limit N  stop after N errors (default 20, 0 = no limit)\n"
          "warnings: unused-variable, unused-parameter, unused-function, unused-value,\n"
          "  unreachable-code, tautological-compare, shift-count-overflow,\n"
          "  division-by-zero, shadow\n");
  exit(1);
}

int main(int argc, char** argv) {
  const char* out = nullptr;
  std::string target = "rv64";
  bool dumpIr = false, dumpMir = false, dumpAsm = false;
  Vec<const char*> inputs;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "-o" && i + 1 < argc) out = argv[++i];
    else if (a == "-S") dumpAsm = true;
    else if (a == "--dump-ir") dumpIr = true;
    else if (a == "--dump-mir") dumpMir = true;
    else if (a == "--target" && i + 1 < argc) target = argv[++i];
    else if (a == "--error-limit" && i + 1 < argc) setErrorLimit((u32)strtoul(argv[++i], nullptr, 10));
    else if (diagOption(a)) continue;
    else if (a[0] == '-') { fprintf(stderr, "rivr: unknown option '%s'\n", a.c_str()); usage(); }
    else inputs.push(argv[i]);
  }
  if (!inputs.n) usage();

  Target* T = targetByName(target);
  if (!T) fatal("unknown target '%s'", target.c_str());

  Module m;
  for (const char* path : inputs) {
    SrcFile sf;
    sf.name = path;
    sf.text = readFile(path, sf.len);
    srcFiles.push(sf);
    Vec<Token> toks;
    lexFile(srcFiles.n - 1, toks);
    parseTokens(toks, m);
  }
  exitOnErrors();
  sema(m);
  exitOnErrors();

  IRModule M;
  lowerModule(m, M);
  exitOnErrors();
  if (dumpIr) irPrint(M, stdout);

  Obj o;
  o.funcs.resize(M.funcs.n);
  T->emitStart(o, M.mainIdx, M.mainRet);
  for (IRFunc* f : M.funcs) {
    MFunc mf;
    T->isel(M, *f, mf);
    if (dumpMir) printMFunc(*T, M, mf, stdout);
    regalloc(mf, *T);
    T->finalize(mf);
    if (dumpAsm) printMFunc(*T, M, mf, stdout);
    T->emit(mf, o);
  }
  for (Global& g : M.globals) {
    padTo(o.rodata, alignUp(o.rodata.n, g.align));
    o.dataOff.push(o.rodata.n);
    o.dataName.push(g.name);
    for (u8 c : g.data) o.rodata.push(c);
  }

  if (out || !(dumpIr || dumpMir || dumpAsm)) {
    if (!out) out = "a.out";
    if (!writeElfExec(out, o, *T)) fatal("cannot write '%s'", out);
  }
  delete T;
  return 0;
}
