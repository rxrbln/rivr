// rivr - executed instructions by function and by instruction kind, of two
// builds of one program: from the block profiles of tests/bench/insns.cc
// (profile=FILE) and `llvm-objdump -d --no-show-raw-insn` listings.
//   insnkinds A.dis A.raw B.dis B.raw            functions by difference, kinds overall
//   insnkinds A.dis A.raw B.dis B.raw FUNC...    kinds within the functions
//   insnkinds -a A.dis A.raw FUNC                the function's listing with counts
// A kind is the mnemonic and the form of its memory operand ([sp], register
// offset, pre/post index) or of a move (register, constant).
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

struct Insn {
  uint64_t addr;
  std::string func, text;
  uint64_t execs = 0;
};

struct Build {
  std::vector<Insn> insns;
  std::map<std::string, uint64_t> byFunc, byKind;
  uint64_t total = 0;
};

std::string kindOf(const std::string& text) {
  size_t e = text.find_first_of(" \t");
  std::string m = text.substr(0, e), ops = e == std::string::npos ? "" : text.substr(e);
  size_t lb = ops.find('['), rb = ops.find(']');
  if (lb != std::string::npos && rb != std::string::npos) {
    std::string in = ops.substr(lb + 1, rb - lb - 1);
    size_t c = in.find(',');
    if (ops.find("]!") != std::string::npos)
      m += " pre";
    else if (rb + 1 < ops.size() && ops[rb + 1] == ',')
      m += " post";
    else if (in.rfind("sp", 0) == 0)
      m += " [sp]";
    else if (c != std::string::npos) {
      size_t r = in.find_first_not_of(' ', c + 1);
      if (r != std::string::npos && (in[r] == 'x' || in[r] == 'w'))
        m += in.find(',', r) == std::string::npos ? " [r,r]" : " [r,r<<]";
    }
  } else if (m == "mov") {
    m += ops.find('#') != std::string::npos ? " #" : ops.find("sp") != std::string::npos ? " sp"
                                                                                         : " r";
  } else if ((m == "add" || m == "sub") && ops.find("sp") != std::string::npos) {
    m += " sp";
  } else if (m == "add" || m == "sub" || m == "and" || m == "orr" || m == "eor" || m == "cmp") {
    if (ops.find("lsl") != std::string::npos || ops.find("lsr") != std::string::npos || ops.find("asr") != std::string::npos ||
        ops.find("xt") != std::string::npos)
      m += " shifted";
    else if (ops.find('#') != std::string::npos)
      m += " #";
  }
  return m;
}

bool load(Build& b, const char* dis, const char* raw) {
  std::ifstream d(dis), r(raw);
  if (!d || !r)
    return false;
  std::unordered_map<uint64_t, size_t> at;
  std::string line, func;
  while (std::getline(d, line)) {
    size_t lt = line.find(" <"), gt = line.rfind(">:");
    if (!line.empty() && line[0] != ' ' && lt != std::string::npos && gt != std::string::npos) {
      func = line.substr(lt + 2, gt - lt - 2);
      continue;
    }
    size_t colon = line.find(':');
    if (line.empty() || line[0] != ' ' || colon == std::string::npos)
      continue;
    char* end;
    uint64_t a = strtoull(line.c_str(), &end, 16);
    if (*end != ':')
      continue;
    size_t s = line.find_first_not_of(" \t", colon + 1);
    if (s == std::string::npos)
      continue;
    std::string text = line.substr(s);
    size_t cm = text.find(" <");
    if (cm != std::string::npos)
      text.resize(cm);
    for (char& c : text)
      if (c == '\t')
        c = ' ';
    at[a] = b.insns.size();
    b.insns.push_back({a, func, text});
  }
  uint64_t va, n, len;
  while (r >> std::hex >> va >> std::dec >> n >> len) {
    auto it = at.find(va);
    if (it == at.end() || !len)
      continue;
    for (uint64_t k = 0; k < len && it->second + k < b.insns.size(); k++)
      b.insns[it->second + k].execs += n / len;
  }
  return true;
}

void sum(Build& b, const std::set<std::string>& funcs) {
  for (const Insn& i : b.insns) {
    if (!i.execs)
      continue;
    b.byFunc[i.func] += i.execs;
    if (funcs.empty() || funcs.count(i.func)) {
      b.byKind[kindOf(i.text)] += i.execs;
      b.total += i.execs;
    }
  }
}

void table(const char* title, const std::map<std::string, uint64_t>& a, const std::map<std::string, uint64_t>& b, size_t rows) {
  struct Row {
    std::string name;
    int64_t a, b;
  };
  std::vector<Row> v;
  std::set<std::string> names;
  for (auto& p : a)
    names.insert(p.first);
  for (auto& p : b)
    names.insert(p.first);
  for (const std::string& n : names) {
    auto ia = a.find(n), ib = b.find(n);
    v.push_back({n, ia == a.end() ? 0 : (int64_t)ia->second, ib == b.end() ? 0 : (int64_t)ib->second});
  }
  std::sort(v.begin(), v.end(), [](const Row& x, const Row& y) {
    int64_t dx = llabs(x.b - x.a), dy = llabs(y.b - y.a);
    return dx != dy ? dx > dy : x.name < y.name;
  });
  printf("%14s %14s %14s  %s\n", "A", "B", "B-A", title);
  for (size_t k = 0; k < v.size() && k < rows; k++)
    printf("%14" PRId64 " %14" PRId64 " %+14" PRId64 "  %s\n", v[k].a, v[k].b, v[k].b - v[k].a, v[k].name.c_str());
}

}  // namespace

int main(int argc, char** argv) {
  std::string first = argc > 1 ? argv[1] : "";
  if (first == "-a" && argc >= 5) {
    Build b;
    if (!load(b, argv[2], argv[3]))
      return 1;
    std::string f = argv[4];
    for (const Insn& i : b.insns)
      if (i.func == f)
        printf("%12" PRIu64 "  %" PRIx64 ":  %s\n", i.execs, i.addr, i.text.c_str());
    return 0;
  }
  if (argc < 5) {
    fprintf(stderr, "usage: insnkinds A.dis A.raw B.dis B.raw [FUNC...] | -a A.dis A.raw FUNC\n");
    return 1;
  }
  Build a, b;
  if (!load(a, argv[1], argv[2]) || !load(b, argv[3], argv[4]))
    return 1;
  std::set<std::string> funcs;
  for (int k = 5; k < argc; k++)
    funcs.insert(argv[k]);
  sum(a, funcs);
  sum(b, funcs);
  size_t rows = getenv("ROWS") ? strtoul(getenv("ROWS"), nullptr, 10) : 40;
  printf("total A %" PRIu64 " B %" PRIu64 " (%+.2f %%)\n", a.total, b.total, a.total ? 100.0 * ((double)b.total - (double)a.total) / (double)a.total : 0.0);
  if (funcs.empty())
    table("function", a.byFunc, b.byFunc, rows);
  table("kind", a.byKind, b.byKind, rows);
  return 0;
}
