// rivr - differential test of the C front end's inline assembler: random lines
// of GNU assembly, as C asm statements through rivr and through GNU as; where
// both accept a line its bytes must agree, a line only rivr accepts is an error
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

typedef std::string Str;
typedef std::vector<Str> Strs;

static uint64_t rs;
static unsigned below(unsigned n) {
  rs ^= rs << 13, rs ^= rs >> 7, rs ^= rs << 17;
  return (unsigned)(rs % n);
}
static bool chance(unsigned pct) { return below(100) < pct; }
static Str pick(const Strs& v) { return v[below((unsigned)v.size())]; }
static Strs words(const char* s) {
  Strs v;
  for (const char* p = s; *p;) {
    while (*p == ' ')
      p++;
    const char* q = p;
    while (*q && *q != ' ')
      q++;
    if (q > p)
      v.push_back(Str(p, q));
    p = q;
  }
  return v;
}
static Str cat(std::initializer_list<Str> parts) {
  Str s;
  for (const Str& p : parts)
    s += p;
  return s;
}

// x86 in AT&T syntax (x64: 64-bit mode)
static bool x64;
static Str xReg(unsigned w) {
  static const Strs r8 = words("al cl dl bl ah ch dh bh"), r8x = words("spl bpl sil dil r8b r9b r12b r15b"),
                    r16 = words("ax cx dx bx sp bp si di"), r32 = words("eax ecx edx ebx esp ebp esi edi"),
                    r64 = words("rax rcx rdx rbx rsp rbp rsi rdi r8 r9 r10 r11 r12 r13 r14 r15"),
                    rx = words("r8 r9 r10 r11 r12 r13 r14 r15");
  if (w == 8)
    return cat({"%", x64 && chance(30) ? pick(r8x) : pick(r8)});
  if (x64 && w != 64 && chance(25))
    return cat({"%", pick(rx), w == 16 ? "w" : "d"});
  return cat({"%", pick(w == 16 ? r16 : w == 32 ? r32
                                                : r64)});
}
static unsigned xWidth() {
  unsigned w = 8u << below(x64 ? 4 : 3);
  return w;
}
static Str num(int64_t v) {
  char b[32];
  if (chance(30) && v >= 0)
    snprintf(b, sizeof b, "0x%llx", (unsigned long long)v);
  else
    snprintf(b, sizeof b, "%lld", (long long)v);
  return b;
}
static int64_t xVal() {
  static const int64_t edge[] = {0, 1, 2, 31, 63, 127, 128, 255, 256, -1, -128, -129, 0x7fff, 0xffff,
                                 0x12345678, 0x7fffffff, 0x80000000LL, 0xffffffffLL, -0x80000000LL};
  if (chance(70))
    return edge[below(sizeof edge / sizeof *edge)];
  return chance(50) ? (int64_t)below(4096) : (int64_t)rs;
}
static Str xMem() {
  Str base = xReg(x64 && chance(85) ? 64 : 32), idx = xReg(base[1] == 'r' ? 64 : 32), s;
  if (idx == "%rsp" || idx == "%esp")
    idx = base[1] == 'r' ? "%rbx" : "%ebx";
  if (chance(60))
    s = num(chance(50) ? (int64_t)below(256) - 128 : xVal());
  if (chance(10))
    return s.empty() ? "0x1000" : s;
  if (chance(30))
    return cat({s, "(", chance(80) ? base : "", ",", idx, chance(70) ? cat({",", num(1 << below(4))}) : "", ")"});
  return cat({s, "(", base, ")"});
}
static Str xOp(unsigned w) {
  unsigned c = below(10);
  return c < 5 ? xReg(w) : c < 7 ? cat({"$", num(xVal())})
                                 : xMem();
}
static Str genX86op() {
  static const Strs zero = words("nop pause cpuid rdtsc rdtscp lfence mfence sfence ud2 hlt cli sti cld std syscall "
                                 "ret int3 leave cltd clc stc cmc cwtl cltq cqto retq retl"),
                    two = words("mov add sub and or xor xchg adc sbb cmp test xadd cmpxchg"), shift = words("rol ror shl shr sar sal"),
                    one = words("not neg inc dec bswap mul div push pop"), bit = words("bsf bsr popcnt lzcnt tzcnt imul lea"),
                    sfx = words("b w l q");
  unsigned c = below(10), w = xWidth();
  Str mn, sf = chance(40) ? (x64 ? pick(sfx) : pick(sfx).substr(0, 1)) : "";
  if (sf == "q" && !x64)
    sf = "l";
  if (c == 0)
    return pick(zero);
  if (c <= 4) {
    mn = pick(two);
    unsigned k = below(10);
    Str src = k < 4 ? xReg(w) : k < 7 ? cat({"$", num(xVal())})
                                      : xMem(),
        dst = k >= 7 || chance(60) ? xReg(w) : xOp(w);
    return cat({mn, sf, " ", src, ", ", dst});
  }
  if (c <= 6) {
    mn = pick(shift);
    Str dst = chance(70) ? xReg(w) : xMem();
    unsigned k = below(4);
    return k == 0 ? cat({mn, sf, " ", dst}) : cat({mn, sf, " ", k == 1 ? "%cl" : cat({"$", num(below(70))}), ", ", dst});
  }
  if (c <= 8) {
    mn = pick(one);
    return cat({mn, sf, " ", chance(80) ? xReg(w) : xMem()});
  }
  mn = pick(bit);
  if (mn == "imul" && chance(40))
    return cat({mn, sf, " $", num(xVal()), ", ", chance(80) ? xReg(w) : xMem(), ", ", xReg(w)});
  return cat({mn, sf, " ", chance(80) ? xReg(w) : xMem(), ", ", xReg(w)});
}
static Str genX86() { return cat({chance(5) ? "lock " : "", genX86op()}); }

static Str genArm64() {
  static const Strs bar = words("sy ish ishst ishld st ld osh oshst oshld nsh nshst nshld #0 #5 #11 #15"),
                    sys = words("cntvct_el0 cntfrq_el0 tpidr_el0 tpidrro_el0 nzcv fpcr fpsr dczid_el0 midr_el1"),
                    zero = words("nop yield isb wfe wfi sev sevl clrex");
  unsigned c = below(10);
  if (c < 3)
    return chance(80) ? pick(zero) : cat({"clrex #", num(below(17))});
  if (c < 7)
    return cat({chance(50) ? "dmb" : "dsb", chance(90) ? cat({" ", pick(bar)}) : ""});
  Str r = chance(85) ? cat({"x", num(below(31))}) : pick(words("xzr w0 w7 sp x30"));
  if (c < 9)
    return cat({"mrs ", r, ", ", pick(sys)});
  return chance(50) ? cat({"isb ", pick(words("sy #15 #3"))}) : cat({"msr ", pick(sys), ", ", r});
}

static Str genRv64() {
  static const Strs set = words("r w rw i o io iorw ir ow"),
                    csr = words("cycle time instret fflags frm fcsr cycleh 0xc00 0xc01 3072"),
                    abi = words("zero ra sp gp tp t0 t1 t2 s0 s1 a0 a1 a2 a3 a4 a5 a6 a7 s2 s11 t3 t6 fp"),
                    zero = words("nop fence fence.i fence.tso pause ecall ebreak");
  unsigned c = below(10);
  Str r = chance(70) ? pick(abi) : cat({"x", num(below(32))});
  if (c < 3)
    return pick(zero);
  if (c < 6)
    return cat({"fence ", pick(set), ", ", pick(set)});
  if (c < 9)
    return cat({"csrr ", r, ", ", pick(csr)});
  if (chance(50))
    return cat({pick(words("csrw csrs csrc")), " ", pick(csr), ", ", r});
  return cat({pick(words("rdcycle rdtime rdinstret")), " ", r});
}

static Str slurp(const Str& path) {
  Str s;
  if (FILE* f = fopen(path.c_str(), "rb")) {
    char b[4096];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)))
      s.append(b, n);
    fclose(f);
  }
  return s;
}
static void spit(const Str& path, const Str& s) {
  FILE* f = fopen(path.c_str(), "wb");
  if (!f || fwrite(s.data(), 1, s.size(), f) != s.size()) {
    fprintf(stderr, "asmdiff: cannot write %s\n", path.c_str());
    exit(2);
  }
  fclose(f);
}

// the source lines FILE:LINE: an error message (not a warning) names, made 0-based
static std::vector<unsigned> errLines(const Str& err, const Str& file) {
  std::vector<unsigned> v;
  for (size_t p = 0; (p = err.find(file + ":", p)) != Str::npos; p += file.size()) {
    unsigned n = (unsigned)atoi(err.c_str() + p + file.size() + 1);
    Str msg = err.substr(p, err.find('\n', p) - p);
    if (n && (p == 0 || err[p - 1] == '\n' || err[p - 1] == '/') &&
        (msg.find(": Error:") != Str::npos || msg.find(": error:") != Str::npos))
      v.push_back(n - 1);
  }
  return v;
}

// a function's instructions from objdump -d, up to its symbol's size (not the
// padding after it): their bytes as objdump shows them and their text
struct Insn {
  Str hex, text;
};
typedef std::map<Str, std::vector<Insn>> Funcs;
static Funcs disasm(const Str& pre, const Str& obj, const Str& out) {
  Funcs fs;
  std::map<Str, size_t> size;
  if (system(cat({pre, "nm -S --defined-only ", obj, " > ", out}).c_str()))
    exit(2);
  Str s = slurp(out), cur;
  for (size_t p = 0, e; p < s.size(); p = e + 1) {
    e = s.find('\n', p);
    Strs f = words(s.substr(p, e - p).c_str());
    if (f.size() == 4)
      size[f[3]] = strtoul(f[1].c_str(), nullptr, 16);
    if (e == Str::npos)
      break;
  }
  if (system(cat({pre, "objdump -d --insn-width=16 ", obj, " > ", out}).c_str()))
    exit(2);
  s = slurp(out);
  size_t at = 0;
  for (size_t p = 0, e; p < s.size(); p = e + 1) {
    e = s.find('\n', p);
    if (e == Str::npos)
      e = s.size();
    Str l = s.substr(p, e - p);
    size_t a = l.find(" <"), b = l.find(">:");
    if (a != Str::npos && b != Str::npos && l[0] != ' ') {
      cur = l.substr(a + 2, b - a - 2);
      fs[cur], at = 0;
      continue;
    }
    size_t t1 = l.find(":\t");
    if (cur.empty() || t1 == Str::npos || at >= size[cur])
      continue;
    size_t t2 = l.find('\t', t1 + 2);
    Insn in;
    for (char ch : l.substr(t1 + 2, t2 == Str::npos ? Str::npos : t2 - t1 - 2))
      if (ch != ' ')
        in.hex += ch;
    in.text = t2 == Str::npos ? "" : l.substr(t2 + 1);
    at += in.hex.size() / 2;
    fs[cur].push_back(in);
  }
  return fs;
}
static Str hexOf(const std::vector<Insn>& v, size_t from, size_t to) {
  Str s;
  for (size_t i = from; i < to; i++)
    s += v[i].hex;
  return s;
}
static Str textOf(const std::vector<Insn>& v, size_t from, size_t to) {
  Str s;
  for (size_t i = from; i < to; i++)
    s += cat({i > from ? "; " : "", v[i].text});
  return s;
}

int main(int argc, char** argv) {
  Str target = "x86-64", rivr = "build/rivr", dir = ".", flags = "-O2";
  unsigned count = 500;
  bool verbose = false;
  rs = 1;
  for (int i = 1; i < argc; i++) {
    Str a = argv[i];
    if (a == "-v")
      verbose = true;
    else if (i + 1 < argc && a == "--target")
      target = argv[++i];
    else if (i + 1 < argc && a == "--seed")
      rs = strtoull(argv[++i], nullptr, 0) * 0x9e3779b97f4a7c15ull | 1;
    else if (i + 1 < argc && a == "--count")
      count = (unsigned)atoi(argv[++i]);
    else if (i + 1 < argc && a == "--rivr")
      rivr = argv[++i];
    else if (i + 1 < argc && a == "--dir")
      dir = argv[++i];
    else if (i + 1 < argc && a == "--flags")
      flags = argv[++i];
    else {
      fprintf(stderr, "usage: asmdiff [--target x86-64|i386|arm64|rv64] [--seed N] [--count N] [--rivr PATH]\n"
                      "               [--dir DIR] [--flags RIVR-OPTIONS] [-v]\n");
      return 2;
    }
  }
  Str pre, asFlags;
  Str (*gen)() = genX86;
  x64 = target == "x86-64";
  if (target == "x86-64")
    pre = "x86_64-linux-gnu-";
  else if (target == "i386")
    pre = "i686-linux-gnu-", asFlags = "--32";
  else if (target == "arm64")
    pre = "aarch64-linux-gnu-", gen = genArm64;
  else if (target == "rv64")
    pre = "riscv64-linux-gnu-", gen = genRv64, asFlags = "-march=rv64g";
  else {
    fprintf(stderr, "asmdiff: no target %s\n", target.c_str());
    return 2;
  }

  Strs lines;
  for (unsigned i = 0; i < count; i++)
    lines.push_back(gen());
  std::vector<bool> rvOk(count, true), asOk(count, true);

  // rivr: function fI on line I+1, the empty function fE after them; a
  // rejected line's function becomes empty until the file compiles
  Str c = dir + "/t.c", s = dir + "/t.s";
  for (unsigned round = 0;; round++) {
    Str src;
    for (unsigned i = 0; i < count; i++) {
      Str t;
      for (char ch : lines[i])
        t += ch == '%' ? "%%" : Str(1, ch);
      src += rvOk[i] ? cat({"void f", std::to_string(i), "(void) { __asm__ volatile(\"", t, "\" : :); }\n"})
                     : cat({"void f", std::to_string(i), "(void) {}\n"});
    }
    spit(c, src + "void fE(void) {}\n");
    if (!system(cat({"timeout 120 ", rivr, " --target ", target, " ", flags, " -w -c ", c, " -o ", dir, "/t.o 2> ", dir,
                     "/t.err"})
                    .c_str()))
      break;
    std::vector<unsigned> bad = errLines(slurp(dir + "/t.err"), c);
    bool any = false;
    for (unsigned n : bad)
      if (n < count && rvOk[n])
        rvOk[n] = false, any = true;
    if (!any) {
      fprintf(stderr, "asmdiff: rivr failed without naming a line:\n%s", slurp(dir + "/t.err").c_str());
      return 2;
    }
  }
  // GNU as: line I's instruction on line 4I+4, a rejected one left out
  for (;;) {
    Str src = ".text\n";
    for (unsigned i = 0; i < count; i++)
      src += cat({".globl f", std::to_string(i), "\nf", std::to_string(i), ":\n", asOk[i] ? lines[i] : "", "\n.size f",
                  std::to_string(i), ", .-f", std::to_string(i), "\n"});
    spit(s, src);
    if (!system(cat({pre, "as ", asFlags, " -o ", dir, "/a.o ", s, " 2> ", dir, "/a.err"}).c_str()))
      break;
    bool any = false;
    for (unsigned n : errLines(slurp(dir + "/a.err"), s))
      if (n % 4 == 3 && n / 4 < count && asOk[n / 4])
        asOk[n / 4] = false, any = true;
    if (!any) {
      fprintf(stderr, "asmdiff: as failed without naming a line:\n%s", slurp(dir + "/a.err").c_str());
      return 2;
    }
  }

  Funcs rf = disasm(pre, dir + "/t.o", dir + "/t.dis"), af = disasm(pre, dir + "/a.o", dir + "/a.dis");
  const std::vector<Insn>& emp = rf["fE"];
  unsigned same = 0, alt = 0, bad = 0, rvOnly = 0, asOnly = 0, none = 0;
  std::map<Str, unsigned> missing;
  for (unsigned i = 0; i < count; i++) {
    Str nm = "f" + std::to_string(i);
    if (!rvOk[i]) {
      if (asOk[i])
        asOnly++, missing[lines[i].substr(0, lines[i].find(' '))]++;
      else
        none++;
      if (verbose)
        printf("%s: %s\n", asOk[i] ? "unsupported" : "invalid", lines[i].c_str());
      continue;
    }
    const std::vector<Insn>&r = rf[nm], &a = af[nm];
    if (!asOk[i]) {
      rvOnly++;
      printf("ACCEPTS INVALID: %s\n  rivr: %s\n", lines[i].c_str(), textOf(r, 0, r.size()).c_str());
      continue;
    }
    // the asm's instructions between the empty function's first k and its rest
    bool ok = false;
    size_t n = r.size() >= emp.size() ? r.size() - emp.size() : 0, k = 0;
    for (; r.size() >= emp.size() && k <= emp.size() && !ok; k++)
      ok = hexOf(r, 0, k) == hexOf(emp, 0, k) && hexOf(r, k + n, r.size()) == hexOf(emp, k, emp.size()) &&
           hexOf(r, k, k + n) == hexOf(a, 0, a.size());
    if (ok) {
      same++;
      if (verbose)
        printf("same: %s\n", lines[i].c_str());
      continue;
    }
    k = 0;
    while (k < emp.size() && k < r.size() && r[k].hex == emp[k].hex)
      k++;
    Str rt = textOf(r, k, k + n), at = textOf(a, 0, a.size());
    if (rt == at && hexOf(r, k + n, r.size()) == hexOf(emp, k, emp.size())) {
      alt++;
      printf("other encoding: %s\n  rivr: %s\n  as:   %s\n", lines[i].c_str(), hexOf(r, k, k + n).c_str(),
             hexOf(a, 0, a.size()).c_str());
      continue;
    }
    bad++;
    printf("MISMATCH: %s\n  rivr: %s  [%s]\n  as:   %s  [%s]\n", lines[i].c_str(), textOf(r, 0, r.size()).c_str(),
           hexOf(r, 0, r.size()).c_str(), at.c_str(), hexOf(a, 0, a.size()).c_str());
  }
  printf("%s: %u lines: %u same, %u other encoding, %u MISMATCH, %u ACCEPTS INVALID, %u unsupported, %u invalid\n",
         target.c_str(), count, same, alt, bad, rvOnly, asOnly, none);
  if (!missing.empty()) {
    printf("unsupported:");
    for (auto& m : missing)
      printf(" %s(%u)", m.first.c_str(), m.second);
    printf("\n");
  }
  return bad || rvOnly ? 1 : 0;
}
