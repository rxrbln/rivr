// rivr - where the bytes of x86-64 code go: reads `objdump -d --insn-width=16`
// of an executable or object and prints, for the instructions inside the
// address ranges of a list (ranges=FILE, lines "lo hi" in hex; none: all),
// bytes and counts by cause: padding, prefixes, displacements, jump forms,
// stack and frame code, instruction classes; with profile=FILE (the
// translation blocks of tests/bench/insns.cc) the bytes never executed and
// the bytes by execution count; funcs=FILE writes each function's bytes,
// instructions, padding, executed instructions, bytes that ran and table
// bytes; tables=FILE lists jump tables inside the code ("lo hi").
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct Insn {
  uint64_t addr;
  uint64_t execs = 0;
  uint32_t func;
  uint8_t len;
  bool pad;
};

struct Func {
  std::string name;
  uint64_t bytes = 0, insns = 0, pad = 0, run = 0, live = 0, table = 0;
};

struct Range {
  uint64_t lo, hi;
};

std::vector<Insn> insns;
std::vector<Func> funcs;
std::vector<Range> ranges, tables;
std::map<std::string, uint64_t> bytesOf, countOf;

void add(const std::string& key, uint64_t bytes, uint64_t n = 1) {
  bytesOf[key] += bytes;
  countOf[key] += n;
}

bool inRanges(const std::vector<Range>& rs, uint64_t a) {
  auto it = std::upper_bound(rs.begin(), rs.end(), a, [](uint64_t x, const Range& r) { return x < r.lo; });
  return it != rs.begin() && a < (it - 1)->hi;
}

void readRanges(const char* path, std::vector<Range>& rs) {
  FILE* f = fopen(path, "r");
  uint64_t lo, hi;
  while (f && fscanf(f, "%" SCNx64 " %" SCNx64, &lo, &hi) == 2)
    rs.push_back(Range{lo, hi});
  if (f)
    fclose(f);
  std::sort(rs.begin(), rs.end(), [](const Range& x, const Range& y) { return x.lo < y.lo; });
}

bool starts(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }

bool has(std::string_view s, std::string_view p) { return s.find(p) != std::string_view::npos; }

// the class of a mnemonic, for the table of bytes by instruction kind
std::string classOf(std::string_view m, std::string_view ops) {
  if (starts(m, "nop") || (m == "xchg" && ops == "%ax,%ax") || starts(m, "data16") || m == "int3" || starts(m, "cs"))
    return "pad";
  if (m == "jmp")
    return ops.size() && ops[0] == '*' ? "jmp-indirect" : "jmp";
  if (m[0] == 'j')
    return "jcc";
  if (starts(m, "call"))
    return "call";
  if (starts(m, "ret"))
    return "ret";
  if (starts(m, "push") || starts(m, "pop"))
    return "push-pop";
  if (starts(m, "lea"))
    return "lea";
  if (m == "movabs")
    return "movabs";
  if (starts(m, "movz") || (starts(m, "movs") && m != "movss" && m != "movsd") || m == "cltq" || m == "cwtl" || m == "cltd" || m == "cqto")
    return "extend";
  if (starts(m, "cmov") || starts(m, "set"))
    return "cmov-set";
  if (starts(m, "mov") && !has(ops, "%xmm"))
    return "mov";
  if (starts(m, "cmp") || starts(m, "test"))
    return "cmp-test";
  if (has(ops, "%xmm") || has(ops, "%st") || m[0] == 'f')
    return "float-vector";
  if (starts(m, "add") || starts(m, "sub") || starts(m, "and") || starts(m, "or") || starts(m, "xor") || starts(m, "inc") || starts(m, "dec") ||
      starts(m, "neg") || starts(m, "not") || starts(m, "adc") || starts(m, "sbb"))
    return "alu";
  if (starts(m, "sh") || starts(m, "sa") || starts(m, "ro") || starts(m, "rc"))
    return "shift";
  if (starts(m, "imul") || starts(m, "mul") || starts(m, "div") || starts(m, "idiv"))
    return "mul-div";
  return "other";
}

// a memory operand's displacement and index bytes from its text
void memory(std::string_view ops) {
  size_t p = ops.find('(');
  if (p == std::string_view::npos) {
    // an absolute address without registers (not a branch target)
    return;
  }
  size_t e = ops.find(')', p);
  std::string_view regs = ops.substr(p + 1, e - p - 1);
  size_t s = ops.rfind(',', p);
  s = s == std::string_view::npos || s > p ? 0 : s + 1;
  std::string_view disp = ops.substr(s, p - s);
  while (disp.size() && (disp[0] == ' ' || disp[0] == '*'))
    disp.remove_prefix(1);
  if (size_t c = disp.find(':'); c != std::string_view::npos)
    disp.remove_prefix(c + 1);
  if (starts(regs, "%rip")) {
    add("mem rip-relative (disp32)", 4);
    return;
  }
  bool index = has(regs, ",");
  if (regs.empty() || regs[0] == ',') {
    add("mem absolute, with index (disp32)", 4);
    add("mem index byte", 1);
    return;
  }
  if (index || starts(regs, "%rsp") || starts(regs, "%r12") || starts(regs, "%esp"))
    add("mem index byte", 1);
  if (disp.empty())
    return;
  long long v = strtoll(std::string(disp).c_str(), nullptr, 16);
  if (v >= -128 && v <= 127)
    add(starts(regs, "%rsp") ? "mem disp8 stack" : "mem disp8", 1);
  else
    add(starts(regs, "%rsp") ? "mem disp32 stack" : "mem disp32", 4);
}

void classify(std::string_view m, std::string_view ops, uint8_t len, const uint8_t* raw) {
  std::string c = classOf(m, ops);
  add("class " + c, len);
  if (c == "pad")
    return;
  uint32_t k = 0;
  while (k < len && (raw[k] == 0x66 || raw[k] == 0x67 || raw[k] == 0xf2 || raw[k] == 0xf3 || raw[k] == 0x2e || raw[k] == 0x3e || raw[k] == 0x64 ||
                     raw[k] == 0x65 || raw[k] == 0xf0 || raw[k] == 0x36 || raw[k] == 0x26))
    k++;
  if (k)
    add("prefix legacy (66, f2, f3, segment)", k);
  if (k < len && (raw[k] & 0xf0) == 0x40) {
    if (raw[k] & 8)
      add(raw[k] & 7 ? "prefix REX.W with r8-r15" : "prefix REX.W", 1);
    else
      add(raw[k] & 7 ? "prefix REX for r8-r15 (32-bit operation)" : "prefix REX for a byte register", 1);
  }
  if (c == "jmp")
    add(len == 2 ? "jmp rel8" : "jmp rel32", len);
  else if (c == "jcc")
    add(len == 2 ? "jcc rel8" : "jcc rel32", len);
  else if (has(ops, "("))
    memory(ops);
  else if (c != "call" && c != "lea" && ops.size() && (starts(ops, "0x") || has(ops, ",0x")))
    add("mem absolute (disp32)", 4);
  if (has(ops, "%fs:"))
    add("mem thread-local", len);
  if (c == "push-pop" || ((m == "sub" || m == "add" || m == "lea") && ops.size() >= 5 && ops.substr(ops.size() - 5) == ",%rsp"))
    add("frame: push, pop, stack pointer", len);
  if (has(ops, "(%rsp"))
    add("stack slot accesses", len);
  if (size_t d = ops.find('$'); d != std::string_view::npos && c != "movabs") {
    long long v = strtoll(std::string(ops.substr(d + 1)).c_str(), nullptr, 16);
    add(v >= -128 && v <= 127 ? "immediate fitting 8 bits" : "immediate wider", 1);
  }
}

}  // namespace

int main(int argc, char** argv) {
  const char *profile = nullptr, *funcsOut = nullptr;
  for (int k = 1; k < argc; k++) {
    std::string_view a = argv[k];
    if (starts(a, "ranges="))
      readRanges(argv[k] + 7, ranges);
    else if (starts(a, "tables="))
      readRanges(argv[k] + 7, tables);
    else if (starts(a, "profile="))
      profile = argv[k] + 8;
    else if (starts(a, "funcs="))
      funcsOut = argv[k] + 6;
  }
  char* line = nullptr;
  size_t cap = 0;
  ssize_t n;
  funcs.push_back(Func{"?"});
  while ((n = getline(&line, &cap, stdin)) > 0) {
    std::string_view l(line, (size_t)n);
    while (l.size() && (l.back() == '\n' || l.back() == ' '))
      l.remove_suffix(1);
    if (l.size() > 18 && l[0] != ' ' && l.back() == ':') {
      size_t a = l.find('<');
      if (a != std::string_view::npos)
        funcs.push_back(Func{std::string(l.substr(a + 1, l.size() - a - 3))});
      continue;
    }
    size_t colon = l.find(":\t");
    if (l.empty() || l[0] != ' ' || colon == std::string_view::npos)
      continue;
    uint64_t addr = strtoull(line, nullptr, 16);
    std::string_view rest = l.substr(colon + 2);
    size_t tab = rest.find('\t');
    std::string_view bytes = rest.substr(0, tab), text = tab == std::string_view::npos ? std::string_view() : rest.substr(tab + 1);
    uint8_t raw[16], len = 0;
    while (bytes.size() && bytes.back() == ' ')
      bytes.remove_suffix(1);
    for (size_t k = 0; k + 1 < bytes.size() && len < sizeof raw; k += 3)
      raw[len++] = (uint8_t)strtoul(std::string(bytes.substr(k, 2)).c_str(), nullptr, 16);
    if (!ranges.empty() && !inRanges(ranges, addr))
      continue;
    // jump tables in the code: their bytes, not the instructions objdump reads into them
    if (inRanges(tables, addr)) {
      add("all", len);
      add("class jump tables in the code", len);
      funcs.back().bytes += len;
      funcs.back().table += len;
      continue;
    }
    // prefixes objdump prints as words of their own
    while (starts(text, "rep ") || starts(text, "repz ") || starts(text, "repnz ") || starts(text, "lock ") || starts(text, "notrack ") ||
           starts(text, "bnd "))
      text.remove_prefix(text.find(' ') + 1);
    size_t sp = text.find(' ');
    std::string_view m = text.substr(0, sp), ops = sp == std::string_view::npos ? std::string_view() : text.substr(sp + 1);
    while (ops.size() && ops[0] == ' ')
      ops.remove_prefix(1);
    if (size_t c = ops.find(" <"); c != std::string_view::npos)
      ops = ops.substr(0, c);
    if (size_t c = ops.find(" #"); c != std::string_view::npos)
      ops = ops.substr(0, c);
    if (m.empty())
      m = "(bad)";
    bool pad = classOf(m, ops) == "pad";
    classify(m, ops, len, raw);
    add("all", len);
    Func& f = funcs.back();
    f.bytes += len;
    f.insns += !pad;
    f.pad += pad ? len : 0;
    insns.push_back(Insn{addr, 0, (uint32_t)funcs.size() - 1, len, pad});
  }
  free(line);
  if (profile) {
    FILE* f = fopen(profile, "r");
    uint64_t va, total, cnt;
    while (f && fscanf(f, "%" SCNx64 " %" SCNu64 " %" SCNu64, &va, &total, &cnt) == 3) {
      auto it = std::lower_bound(insns.begin(), insns.end(), va, [](const Insn& i, uint64_t a) { return i.addr < a; });
      for (uint64_t k = 0; k < cnt && it != insns.end() && (k || it->addr == va); k++, ++it)
        it->execs += total / cnt;
    }
    if (f)
      fclose(f);
    uint64_t most = 0, sum = 0;
    for (const Insn& i : insns)
      if (!i.pad) {
        most = std::max(most, i.execs);
        sum += i.execs;
      }
    for (const Insn& i : insns) {
      Func& fn = funcs[i.func];
      fn.run += i.pad ? 0 : i.execs;
      fn.live += i.execs ? i.len : 0;
    }
    for (const Insn& i : insns) {
      if (i.pad) {
        add(i.execs ? "run: padding executed" : "run: padding not executed", i.len);
        continue;
      }
      const Func& fn = funcs[i.func];
      const char* band = !fn.run            ? "run: never, in functions never called"
                         : !i.execs         ? "run: never, in functions that ran"
                         : i.execs < 100    ? "run: under 100 times"
                         : i.execs < 100000 ? "run: 100 to 100000 times"
                                            : "run: over 100000 times";
      add(band, i.len);
    }
    printf("%-44s %12" PRIu64 "\n", "executed instructions in the ranges", sum);
  }
  for (auto& [key, b] : bytesOf)
    printf("%-44s %12" PRIu64 " bytes %10" PRIu64 "\n", key.c_str(), b, countOf[key]);
  if (funcsOut) {
    FILE* f = fopen(funcsOut, "w");
    for (const Func& fn : funcs)
      if (f && fn.bytes)
        fprintf(f, "%s %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 "\n", fn.name.c_str(), fn.bytes, fn.insns, fn.pad, fn.run,
                fn.live, fn.table);
    if (f)
      fclose(f);
  }
  return 0;
}
