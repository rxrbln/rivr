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
          "  --target T    target architecture: rv64 (default), arm64, x64, ppc64\n");
  exit(1);
}

int main(int argc, char** argv) {
  const char* out = nullptr;
  const char* target = "rv64";
  bool dumpIr = false, dumpMir = false, dumpAsm = false;
  Vec<const char*> inputs;
  for (int i = 1; i < argc; i++) {
    const char* a = argv[i];
    if (!strcmp(a, "-o") && i + 1 < argc) out = argv[++i];
    else if (!strcmp(a, "-S")) dumpAsm = true;
    else if (!strcmp(a, "--dump-ir")) dumpIr = true;
    else if (!strcmp(a, "--dump-mir")) dumpMir = true;
    else if (!strcmp(a, "--target") && i + 1 < argc) target = argv[++i];
    else if (a[0] == '-') usage();
    else inputs.push(a);
  }
  if (!inputs.n) usage();

  Target* T = targetByName(target);
  if (!T) fatal("unknown target '%s'", target);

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
  sema(m);

  IRModule M;
  lowerModule(m, M);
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
