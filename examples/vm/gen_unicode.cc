// rivr - generates vm_unicode.h from the files of the Unicode character database that ICU has in source/data/unidata
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// c++ -std=c++17 -o gen_unicode gen_unicode.cc && ./gen_unicode ICU/source/data/unidata > vm_unicode.h
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <vector>

static constexpr uint32_t kMax = 0x110000;

// The binary properties of ECMA-262, in the notation of ppucd.txt
static const char* const kBinary[] = {
    "AHex", "Alpha", "Bidi_C", "Bidi_M", "CI", "Cased", "CWCF", "CWCM", "CWKCF", "CWL", "CWT",
    "CWU", "Dash", "DI", "Dep", "Dia", "Emoji", "EComp", "EMod", "EBase", "EPres", "ExtPict",
    "Ext", "Gr_Base", "Gr_Ext", "Hex", "IDSB", "IDST", "IDC", "IDS", "Ideo", "Join_C",
    "LOE", "Lower", "Math", "NChar", "Pat_Syn", "Pat_WS", "QMark", "Radical", "RI", "STerm",
    "SD", "Term", "UIdeo", "Upper", "VS", "WSpace", "XIDC", "XIDS"};

struct Props {
  std::map<std::string, bool> bin;
  std::string gc = "Cn", sc = "Zzzz", scx;
  uint32_t suc = kMax, slc = kMax, scf = kMax;
  std::string uc, lc, dm, dt;
  uint32_t ccc = 0;
};

[[noreturn]] static void fail(const std::string& what) {
  fprintf(stderr, "gen_unicode: %s\n", what.c_str());
  exit(1);
}

static std::vector<std::string> split(const std::string& s, char sep) {
  std::vector<std::string> out;
  size_t b = 0;
  for (size_t e; (e = s.find(sep, b)) != s.npos; b = e + 1)
    out.push_back(s.substr(b, e - b));
  out.push_back(s.substr(b));
  return out;
}

static std::vector<uint32_t> cps(const std::string& s) {
  std::vector<uint32_t> out;
  for (const auto& w : split(s, ' '))
    if (!w.empty())
      out.push_back((uint32_t)strtoul(w.c_str(), nullptr, 16));
  return out;
}

static std::vector<uint8_t> data;

static void putNum(uint32_t v) {
  for (; v >= 128; v >>= 7)
    data.push_back((uint8_t)(v | 128));
  data.push_back((uint8_t)v);
}

struct Set {
  std::string expr;
  size_t off = 0, n = 0;
};
static std::vector<Set> sets;

// The places where a set begins and ends, each as the distance to the one before
template <class Fn>
static size_t putSet(Fn in) {
  Set s;
  s.off = data.size();
  uint32_t last = 0;
  bool cur = false;
  for (uint32_t c = 0; c <= kMax; c++) {
    const bool now = c < kMax && in(c);
    if (now != cur) {
      putNum(c - last);
      last = c;
      cur = now;
      s.n++;
    }
  }
  sets.push_back(s);
  return sets.size() - 1;
}

struct Seqs {
  std::string name;
  size_t off = 0, n = 0;
};

int main(int argc, char** argv) {
  if (argc != 2)
    fail("usage: gen_unicode UNIDATA");
  const std::string dir = argv[1];
  std::ifstream in(dir + "/ppucd.txt");
  if (!in)
    fail("cannot read ppucd.txt");
  std::string line, version;
  std::map<std::string, std::vector<std::string>> binNames, gcNames, scNames;
  std::vector<Props> cp(kMax);
  Props defaults, block;
  auto parse = [&](Props& p, const std::vector<std::string>& f, size_t from) {
    for (size_t i = from; i < f.size(); i++) {
      const std::string& x = f[i];
      const size_t eq = x.find('=');
      if (eq == x.npos) {
        if (x[0] == '-')
          p.bin[x.substr(1)] = false;
        else
          p.bin[x] = true;
        continue;
      }
      const std::string k = x.substr(0, eq), v = x.substr(eq + 1);
      const bool same = v == "<code point>";
      if (k == "gc")
        p.gc = v;
      else if (k == "sc")
        p.sc = v;
      else if (k == "scx")
        p.scx = v == "<script>" ? "" : v;
      else if (k == "suc")
        p.suc = same ? kMax : cps(v)[0];
      else if (k == "slc")
        p.slc = same ? kMax : cps(v)[0];
      else if (k == "scf")
        p.scf = same ? kMax : cps(v)[0];
      else if (k == "uc")
        p.uc = same ? "" : v;
      else if (k == "lc")
        p.lc = same ? "" : v;
      else if (k == "dm")
        p.dm = same ? "" : v;
      else if (k == "dt")
        p.dt = v;
      else if (k == "ccc")
        p.ccc = (uint32_t)strtoul(v.c_str(), nullptr, 10);
    }
  };
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#')
      continue;
    const auto f = split(line, ';');
    if (f[0] == "ucd")
      version = f[1];
    else if (f[0] == "property" && f[1] == "Binary")
      binNames[f[2]] = {f.begin() + (f[2].empty() ? 3 : 2), f.end()};
    else if (f[0] == "value" && (f[1] == "gc" || f[1] == "sc"))
      (f[1] == "gc" ? gcNames : scNames)[f[2]] = {f.begin() + 2, f.end()};
    else if (f[0] == "defaults")
      parse(defaults, f, 2);
    else if (f[0] == "block" || f[0] == "cp" || f[0] == "unassigned") {
      const uint32_t lo = (uint32_t)strtoul(f[1].c_str(), nullptr, 16);
      const size_t dots = f[1].find("..");
      const uint32_t hi = dots == f[1].npos ? lo : (uint32_t)strtoul(f[1].c_str() + dots + 2, nullptr, 16);
      if (hi >= kMax || lo > hi)
        fail("range in " + line);
      Props p = f[0] == "cp" ? block : defaults;
      parse(p, f, 2);
      if (f[0] == "block")
        block = p;
      for (uint32_t c = lo; c <= hi; c++)
        cp[c] = p;
    }
  }
  if (version.empty() || scNames.empty() || gcNames.empty())
    fail("ppucd.txt has no names");

  // Values of the general category first, their number is the bit in the masks of the groups
  std::map<std::string, size_t> gcIdx, binIdx, scIdx, scxIdx;
  static const char* const kGc[] = {"Cc", "Cf", "Cn", "Co", "Cs", "Ll", "Lm", "Lo", "Lt", "Lu", "Mc", "Me", "Mn", "Nd", "Nl",
                                    "No", "Pc", "Pd", "Pe", "Pf", "Pi", "Po", "Ps", "Sc", "Sk", "Sm", "So", "Zl", "Zp", "Zs"};
  for (const char* g : kGc)
    gcIdx[g] = putSet([&](uint32_t c) { return cp[c].gc == g; });
  for (const char* b : kBinary) {
    if (!binNames.count(b))
      fail(std::string("no property ") + b);
    binIdx[b] = putSet([&](uint32_t c) {
      auto it = cp[c].bin.find(b);
      return it != cp[c].bin.end() && it->second;
    });
  }
  std::map<std::string, std::vector<bool>> scMem, scxMem;
  for (uint32_t c = 0; c < kMax; c++) {
    auto add = [&](std::map<std::string, std::vector<bool>>& m, const std::string& s) {
      auto& v = m[s];
      if (v.empty())
        v.resize(kMax);
      v[c] = true;
    };
    add(scMem, cp[c].sc);
    for (const auto& s : split(cp[c].scx.empty() ? cp[c].sc : cp[c].scx, ' '))
      add(scxMem, s);
  }
  for (const auto& [name, m] : scMem) {
    scIdx[name] = putSet([&](uint32_t c) { return (bool)m[c]; });
    const auto& x = scxMem[name];
    scxIdx[name] = x == m ? scIdx[name] : putSet([&](uint32_t c) { return !x.empty() && x[c]; });
  }

  // Sequences of the emoji properties
  std::map<std::string, std::vector<std::vector<uint32_t>>> seqs;
  for (const char* fn : {"/emoji-sequences.txt", "/emoji-zwj-sequences.txt"}) {
    std::ifstream e(dir + fn);
    if (!e)
      fail(std::string("cannot read ") + fn);
    while (std::getline(e, line)) {
      line = line.substr(0, line.find('#'));
      const auto f = split(line, ';');
      if (f.size() < 2)
        continue;
      const std::string name = split(f[1].substr(f[1].find_first_not_of(' ')), ' ')[0];
      const size_t dots = f[0].find("..");
      if (dots != f[0].npos) {
        const uint32_t hi = (uint32_t)strtoul(f[0].c_str() + dots + 2, nullptr, 16);
        for (uint32_t c = (uint32_t)strtoul(f[0].c_str(), nullptr, 16); c <= hi; c++)
          seqs[name].push_back({c});
      } else
        seqs[name].push_back(cps(f[0]));
    }
  }
  std::vector<Seqs> seqTab;
  for (const auto& [name, list] : seqs) {
    seqTab.push_back({name, data.size(), list.size()});
    for (const auto& s : list) {
      putNum((uint32_t)s.size());
      for (uint32_t c : s)
        putNum(c);
    }
  }

  printf("// rivr - tables of the Unicode character database %s, generated by gen_unicode.cc\n"
         "// Copyright (C) 2026 René Rebe <rene@exactco.de>\n"
         "// SPDX-License-Identifier: GPL-2.0-only\n"
         "// The data: Copyright (C) 1991-2025 Unicode, Inc., https://www.unicode.org/terms_of_use.html\n"
         "#pragma once\n\n#include <cstdint>\n\n",
         version.c_str());
  printf("struct UniSetRef {\n  uint32_t off, n;\n};\nstruct UniName {\n  const char* name;\n  uint32_t v;\n};\n"
         "struct UniSeqs {\n  const char* name;\n  uint32_t off, n;\n};\n"
         "// count characters from lo on, step apart, map to themselves + delta\n"
         "struct UniCaseRun {\n  uint32_t lo;\n  uint16_t count, step;\n  int32_t delta;\n};\n"
         "struct UniCaseFull {\n  uint32_t cp;\n  uint16_t to[3];\n};\n"
         "// count characters from lo on have this combining class\n"
         "struct UniCccRun {\n  uint32_t lo;\n  uint16_t count, ccc;\n};\n"
         "// Full decompositions in kUniDecompTo: canonical at off with n characters, compatible at koff with kn\n"
         "struct UniDecomp {\n  uint32_t cp;\n  uint16_t off, koff;\n  uint8_t n, kn;\n};\n"
         "struct UniCompose {\n  uint32_t a, b, to;\n};\n\n");
  printf("// Sets: places where one begins or ends, as differences, 7 bits in a byte. Sequences: length, code points\n"
         "inline constexpr uint8_t kUniData[] = {");
  for (size_t i = 0; i < data.size(); i++)
    printf("%s%d,", i % 32 ? "" : "\n    ", data[i]);
  printf("\n};\n\ninline constexpr UniSetRef kUniSets[] = {");
  for (size_t i = 0; i < sets.size(); i++)
    printf("%s{%zu, %zu},", i % 8 ? " " : "\n    ", sets[i].off, sets[i].n);
  printf("\n};\n");

  auto names = [&](const char* tab, const std::map<std::string, std::vector<std::string>>& all, auto val) {
    std::map<std::string, size_t> out;
    for (const auto& [k, list] : all) {
      size_t v = 0;
      if (val(k, v))
        for (const auto& n : list)
          out[n] = v;
    }
    printf("\ninline constexpr UniName %s[] = {", tab);
    size_t i = 0;
    for (const auto& [n, v] : out)
      printf("%s{\"%s\", %zu},", i++ % 4 ? " " : "\n    ", n.c_str(), v);
    printf("\n};\n");
  };
  auto byIdx = [](const std::map<std::string, size_t>& m) {
    return [&m](const std::string& k, size_t& v) {
      auto it = m.find(k);
      if (it != m.end())
        v = it->second;
      return it != m.end();
    };
  };
  printf("\n// General category: bits of the sets it consists of");
  names("kUniGcNames", gcNames, [&](const std::string& k, size_t& v) {
    for (const auto& [g, i] : gcIdx)
      if (k == g || (k.size() == 1 && g[0] == k[0]) || (k == "LC" && (g == "Ll" || g == "Lt" || g == "Lu")))
        v |= (size_t)1 << i;
    return true;
  });
  printf("\n// Binary properties, scripts and script extensions: number of the set");
  names("kUniBinNames", binNames, byIdx(binIdx));
  names("kUniScNames", scNames, byIdx(scIdx));
  names("kUniScxNames", scNames, byIdx(scxIdx));
  printf("\ninline constexpr UniSeqs kUniSeqs[] = {\n");
  for (const auto& s : seqTab)
    printf("    {\"%s\", %zu, %zu},\n", s.name.c_str(), s.off, s.n);
  printf("};\n\ninline constexpr uint32_t kUniCased = %zu, kUniCaseIgnorable = %zu, kUniSoftDotted = %zu, kUniIdStart = %zu, kUniIdContinue = %zu;\n",
         binIdx["Cased"], binIdx["CI"], binIdx["SD"], binIdx["IDS"], binIdx["IDC"]);

  auto runs = [&](const char* tab, uint32_t Props::*m) {
    printf("\ninline constexpr UniCaseRun %s[] = {", tab);
    auto to = [&](uint32_t c) { return c < kMax && cp[c].*m != kMax && cp[c].*m != c ? (int32_t)(cp[c].*m - c) : 0; };
    size_t i = 0;
    for (uint32_t c = 0; c < kMax; c++) {
      const int32_t d = to(c);
      if (!d)
        continue;
      const uint32_t step = to(c + 1) != d && to(c + 2) == d ? 2 : 1;
      uint32_t n = 1;
      while (to(c + n * step) == d && (step == 1 || !to(c + n * step - 1)))
        n++;
      printf("%s{0x%x, %u, %u, %d},", i++ % 6 ? " " : "\n    ", c, n, step, d);
      c += (n - 1) * step;
    }
    printf("\n};\n");
  };
  runs("kUniUpper", &Props::suc);
  runs("kUniLower", &Props::slc);
  runs("kUniFold", &Props::scf);
  auto full = [&](const char* tab, std::string Props::*m, uint32_t Props::*simple) {
    printf("\ninline constexpr UniCaseFull %s[] = {", tab);
    size_t i = 0;
    for (uint32_t c = 0; c < kMax; c++) {
      const auto v = cps(cp[c].*m);
      if (v.empty() || (v.size() == 1 && v[0] == (cp[c].*simple == kMax ? c : cp[c].*simple)))
        continue;
      if (v.size() > 3 || *std::max_element(v.begin(), v.end()) > 0xffff)
        fail("case mapping is too long");
      printf("%s{0x%x, {", i++ % 5 ? " " : "\n    ", c);
      for (size_t k = 0; k < v.size(); k++)
        printf("%s0x%x", k ? ", " : "", v[k]);
      printf("}},");
    }
    printf("\n};\n");
  };
  printf("\n// Mappings to more than one character, those that depend on nothing else");
  full("kUniUpperFull", &Props::uc, &Props::suc);
  full("kUniLowerFull", &Props::lc, &Props::slc);

  // Normalization, without the syllables of Hangul that are composed by a formula
  auto hangul = [](uint32_t c) { return c >= 0xac00 && c < 0xac00 + 11172; };
  printf("\ninline constexpr UniCccRun kUniCcc[] = {");
  size_t col = 0;
  for (uint32_t c = 0, n; c < kMax; c += n) {
    for (n = 1; c + n < kMax && cp[c + n].ccc == cp[c].ccc && n < 0xffff;)
      n++;
    if (cp[c].ccc)
      printf("%s{0x%x, %u, %u},", col++ % 8 ? " " : "\n    ", c, n, cp[c].ccc);
  }
  printf("\n};\n");
  auto expand = [&](auto& self, uint32_t c, bool compat, std::vector<uint32_t>& out) -> void {
    if (cp[c].dm.empty() || hangul(c) || (!compat && cp[c].dt != "Can"))
      return out.push_back(c);
    for (uint32_t d : cps(cp[c].dm))
      self(self, d, compat, out);
  };
  std::vector<uint32_t> pool;
  auto place = [&](const std::vector<uint32_t>& v) {
    auto it = std::search(pool.begin(), pool.end(), v.begin(), v.end());
    const size_t at = (size_t)(it - pool.begin());
    if (it == pool.end())
      pool.insert(pool.end(), v.begin(), v.end());
    return at;
  };
  std::map<std::pair<uint32_t, uint32_t>, uint32_t> pairs;
  std::string rows;
  col = 0;
  for (uint32_t c = 0; c < kMax; c++) {
    if (cp[c].dm.empty() || hangul(c))
      continue;
    std::vector<uint32_t> can, com;
    expand(expand, c, false, can);
    expand(expand, c, true, com);
    const size_t a = place(can), b = place(com);
    if (std::max(a, b) > 0xffff || std::max(can.size(), com.size()) > 255)
      fail("decomposition is too long");
    char row[80];
    snprintf(row, sizeof(row), "%s{0x%x, %zu, %zu, %zu, %zu},", col++ % 5 ? " " : "\n    ", c, a, b, can.size(), com.size());
    rows += row;
    const auto two = cps(cp[c].dm);
    if (cp[c].dt == "Can" && two.size() == 2 && !cp[c].bin["Comp_Ex"])
      pairs[{two[0], two[1]}] = c;
  }
  printf("\ninline constexpr uint32_t kUniDecompTo[] = {");
  for (size_t i = 0; i < pool.size(); i++)
    printf("%s0x%x,", i % 16 ? " " : "\n    ", pool[i]);
  printf("\n};\n\ninline constexpr UniDecomp kUniDecomp[] = {%s\n};\n\ninline constexpr UniCompose kUniCompose[] = {", rows.c_str());
  col = 0;
  for (const auto& [ab, c] : pairs)
    printf("%s{0x%x, 0x%x, 0x%x},", col++ % 6 ? " " : "\n    ", ab.first, ab.second, c);
  printf("\n};\n");
  return 0;
}
