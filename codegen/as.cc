// rivr - preprocessed x86 assembly, AT&T syntax and GNU directives
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/asm.h"
#include "codegen/link.h"
#include "codegen/target.h"
#include "front/c/c.h"
#include "comp/compile.h"
#include <sys/stat.h>
namespace asx {
static Text line;
[[noreturn]] void bad(const char* reason) { fatal("as: %s: %.*s", reason, (int)line.size(), line.data()); }
static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool id(char c) { return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.'; }
static Text trim(Text t) {
  while (!t.empty() && t.front() == ' ')
    t.remove_prefix(1);
  while (!t.empty() && t.back() == ' ')
    t.remove_suffix(1);
  return t;
}
Text Cursor::next() {
  rest = trim(rest);
  if (rest.empty())
    return {};
  u32 n = 1;
  if (id(rest[0]))
    while (n < rest.size() && id(rest[n]))
      n++;
  else if (rest[0] == '"' || rest[0] == '\'') {
    while (n < rest.size() && rest[n] != rest[0]) {
      if (rest[n] == '\\')
        n++;
      n++;
    }
    if (n >= rest.size())
      bad("unterminated string");
    n++;
  } else if (rest.size() > 1 && ((rest[1] == rest[0] && Text("=<>|&").find(rest[0]) != Text::npos) ||
                                 (rest[1] == '=' && Text("!<>").find(rest[0]) != Text::npos)))
    n++;
  return svSub(rest, 0, n);
}
Text Cursor::word() {
  Text t = next();
  if (t.empty())
    bad("missing token");
  rest.remove_prefix(t.size());
  return t;
}
bool Cursor::eat(Text s) {
  if (next() != s)
    return false;
  word();
  return true;
}
void Cursor::need(Text s) {
  if (!eat(s))
    bad("unexpected token");
}

u32 Assembly::symbol(Text name) {
  for (u32 i = 1; i < symbols.n; i++)
    if (symbols[i].name == name)
      return i;
  symbols.add().name = name;
  return symbols.n - 1;
}
static Text local(Text num, u32 index) { return S(StrBuf().put(".L").put(num).put('.').putU64(index).intern()); }
Expr Assembly::expr(Cursor& c, u32 prec, u32 depth) {
  if (depth >= 128)
    bad("expression nested too deeply");
  Text t = c.word();
  Expr x;
  if (t == "(") {
    x = expr(c, 0, depth + 1);
    c.need(")");
  } else if (t == "-" || t == "!" || t == "~") {
    x = expr(c, 10, depth + 1);
    if (x.sym)
      bad("unary operator on label");
    x.value = t == "-" ? -x.value : t == "!" ? !x.value
                                             : ~x.value;
  } else if (t == ".")
    x.value = offset();
  else if (t.front() == '\'' && t.size() == 3)
    x.value = (u8)t[1];
  else if (digit(t[0])) {
    const char* p = S(strtab.intern(t));
    char* end;
    x.value = strtoull(p, &end, 0);
    if (*end) {
      if ((*end != 'f' && *end != 'b') || end[1])
        bad("invalid number");
      t.remove_suffix(1);
      u32 key = strtab.intern(t);
      if (key >= seq.n)
        seq.resize(key + 1);
      x.sym = symbol(local(t, seq[key] + (*end == 'f')));
      x.value = 0;
    }
  } else if (id(t[0])) {
    u32 i = symbol(t);
    if (symbols[i].constant)
      x.value = symbols[i].value;
    else
      x.sym = i;
  } else
    bad("invalid expression");
  for (;;) {
    Text op = c.next();
    u32 p = op == "||" ? 1 : op == "&&"                                       ? 2
                         : op == "|"                                          ? 3
                         : op == "&"                                          ? 4
                         : op == "==" || op == "!="                           ? 5
                         : op == "<=" || op == ">=" || op == "<" || op == ">" ? 6
                         : op == "<<" || op == ">>"                           ? 7
                         : op == "+" || op == "-"                             ? 8
                         : op == "*"                                          ? 9
                                                                              : 0;
    if (p <= prec)
      break;
    c.word();
    Expr b = expr(c, p, depth + 1);
    if (op == "+" && (!x.sym || !b.sym)) {
      x.sym |= b.sym;
      x.value += b.value;
      continue;
    }
    if (op == "-") {
      if (b.sym) {
        auto& l = symbols[x.sym];
        auto& r = symbols[b.sym];
        if (final && (!r.section || r.section != (x.sym ? l.section : current)))
          bad("invalid label difference");
        x.value += (x.sym ? l.value : 0) - r.value;
        x.sym = 0;
      }
      x.value -= b.value;
      continue;
    }
    if (x.sym || b.sym)
      bad("operator on label");
    u64 a = x.value, v = b.value;
    x.value = op == "||" ? (a || v) : op == "&&" ? (a && v)
                                  : op == "|"    ? a | v
                                  : op == "&"    ? a & v
                                  : op == "=="   ? a == v
                                  : op == "!="   ? a != v
                                  : op == "<="   ? a <= v
                                  : op == ">="   ? a >= v
                                  : op == "<"    ? a < v
                                  : op == ">"    ? a > v
                                  : op == "<<"   ? (v < 64 ? a << v : 0)
                                  : op == ">>"   ? (v < 64 ? a >> v : 0)
                                                 : a * v;
  }
  return x;
}
u64 Assembly::number(Cursor& c) {
  Expr e = expr(c);
  if (e.sym)
    bad("constant required");
  return e.value;
}
void Assembly::field(Expr x, u32 bytes, bool pc, u32 tail) {
  if (pc && x.sym && symbols[x.sym].section == current) {
    x.value += symbols[x.sym].value - (offset() + bytes + tail);
    x.sym = 0;
    if (final && bytes < 8 && ((x.value + (1ull << (bytes * 8 - 1))) >> (bytes * 8)))
      bad("branch out of range");
  }
  if (x.sym && final) {
    if (svSub(symbols[x.sym].name, 0, 2) == ".L" && !symbols[x.sym].section)
      bad("undefined local label");
    if (pc)
      x.value -= tail + (coff ? 0 : bytes);
    sec().rel.push(Reloc{offset(), x.sym, bytes, (i64)x.value, pc});
    if (!small && !coff)
      x.value = 0;
  }
  putN(sec().data, x.value, bytes, false);
}

namespace {
struct Macro {
  static constexpr bool relocatable = true;
  Text name;
  Vec<Text> params;
  u32 first, last;
};
struct Pass {
  Assembly& a;
  const Vec<Text>& lines;
  Vec<Macro> macros;
  void section(Text name, Text flags) {
    for (u32 i = 1; i < a.sections.n; i++)
      if (a.sections[i].name == name) {
        a.current = i;
        return;
      }
    a.current = a.sections.n;
    Section& s = a.sections.add();
    s.name = name;
    s.exec = name == ".text" || flags.find('x') != Text::npos;
    s.bss = name == ".bss";
    s.write = s.bss || name == ".data" || flags.find('w') != Text::npos;
    s.align = s.exec ? 4 : 1;
  }
  void binary(Text name) {
    if (name.size() < 2 || name[0] != '"')
      bad("expected filename");
    name.remove_prefix(1);
    name.remove_suffix(1);
    struct stat st;
    for (u32 i = 0; i <= a.dirs.n; i++) {
      StrBuf path;
      if (i)
        path.put(a.dirs[i - 1]).put('/');
      path.put(name);
      if (stat(path.c_str(), &st))
        continue;
      if (st.st_size < 0 || (u64)st.st_size > UINT32_MAX - a.offset())
        bad("large binary");
      Vec<u8>& b = a.sec().data;
      u32 start = b.n;
      b.resize(start + st.st_size);
      if (a.final) {
        a.binaries.push(S(path.intern()));
        FILE* f = fopen(path.c_str(), "rb");
        if (!f || fread(b.p + start, 1, st.st_size, f) != (size_t)st.st_size || fclose(f))
          bad("cannot read binary");
      }
      return;
    }
    bad("binary file not found");
  }
  void statement(Cursor c, u32 depth) {
    Text name = c.word();
    if (c.eat(":")) {
      if (digit(name[0])) {
        u32 key = strtab.intern(name);
        if (key >= a.seq.n)
          a.seq.resize(key + 1);
        name = local(name, ++a.seq[key]);
      }
      Symbol& s = a.symbols[a.symbol(name)];
      if (s.seen || s.constant)
        bad("duplicate label");
      s.seen = true;
      a.changed |= s.section != a.current || s.value != a.offset();
      s.section = a.current;
      s.value = a.offset();
      if (c.next().empty())
        return;
      name = c.word();
    }
    for (auto& m : macros)
      if (name == m.name) {
        Vec<Text> values;
        if (!c.next().empty())
          do {
            values.push(c.word());
          } while (c.eat(","));
        if (!c.next().empty() || m.params.n != values.n)
          bad("macro argument count");
        for (u32 k = m.first; k < m.last; k++) {
          Text s = lines[k];
          StrBuf b;
          while (!s.empty()) {
            auto n = s.find('\\');
            b.put(svSub(s, 0, n));
            if (n == Text::npos)
              break;
            Cursor sub{svSub(s, n + 1)};
            Text p = sub.word();
            u32 j = 0;
            while (j < m.params.n && m.params[j] != p)
              j++;
            if (j == m.params.n)
              bad("unknown macro parameter");
            b.put(values[j]);
            s = sub.rest;
          }
          if (depth >= 64)
            bad("recursive macro");
          statement({S(b.intern())}, depth + 1);
        }
        return;
      }
    if (name == ".section") {
      Text s = c.word(), flags;
      if (c.eat(",")) {
        flags = c.word();
        if (c.eat(",")) {
          if (!c.eat("%"))
            c.need("@");
          c.need("progbits");
        }
      }
      section(s, flags);
    } else if (name == ".text" || name == ".data" || name == ".bss")
      section(name, {});
    else if (name == ".global" || name == ".globl" || name == ".extern") {
      do {
        a.symbols[a.symbol(c.word())].global = true;
      } while (c.eat(","));
    } else if (name == ".type") {
      u32 sym = a.symbol(c.word());
      c.need(",");
      if (!c.eat("%"))
        c.need("@");
      c.need("function");
      a.symbols[sym].fn = true;
    } else if (name == ".code16" || name == ".code32" || name == ".code64")
      a.mode = name == ".code16" ? 16 : name == ".code32" ? 32
                                                          : 64;
    else if (name == ".set" || name == ".size") {
      u32 sym = a.symbol(c.word());
      c.need(",");
      u64 value = a.number(c);
      if (name == ".set") {
        if (a.symbols[sym].section)
          bad("cannot redefine label");
        a.symbols[sym].value = value;
        a.symbols[sym].constant = true;
      } else
        a.symbols[sym].size = value;
    } else if (name == ".byte" || name == ".word" || name == ".long" || name == ".quad") {
      do {
        a.field(a.expr(c), name == ".byte" ? 1 : name == ".word" ? 2
                                             : name == ".long"   ? 4
                                                                 : 8);
      } while (c.eat(","));
    } else if (name == ".incbin")
      binary(c.word());
    else if (name == ".ascii" || name == ".asciz") {
      Text s = c.word();
      if (s[0] != '"')
        bad("expected string");
      const char* p = S(strtab.intern(s)) + 1;
      while (*p && *p != '"')
        if (*p == '\\') {
          p++;
          a.byte(cEscape(p));
        } else
          a.byte(*p++);
      if (name == ".asciz")
        a.byte(0);
    } else if (name == ".org" || name == ".space" || name == ".zero" || name == ".align" || name == ".balign" || name == ".p2align") {
      u64 n = a.number(c);
      u8 fill = 0;
      if (name == ".space" || name == ".zero")
        n += a.offset();
      else if (name != ".org") {
        if (name == ".p2align")
          n = n < 32 ? 1ull << n : 0;
        if (!isPow2(n) || n > UINT32_MAX)
          bad("invalid alignment");
        if (n > a.sec().align)
          a.sec().align = n;
        n = alignUp(a.offset(), n);
        if (a.sec().exec)
          fill = 0x90;
      }
      if (c.eat(","))
        fill = a.number(c);
      if (n > UINT32_MAX || n < a.offset())
        bad("invalid section offset");
      u32 start = a.offset();
      a.sec().data.resize(n);
      if (n > start)
        memset(a.sec().data.p + start, fill, n - start);
    } else {
      a.instruction(name, c);
      return;
    }
    if (!c.next().empty())
      bad("trailing input");
  }
  void range(u32 first, u32 last, u32 depth = 0) {
    if (depth >= 64)
      bad("directives nested too deeply");
    for (u32 i = first; i < last; i++) {
      line = lines[i];
      Cursor c{line};
      Text op = c.next();
      if (op == ".macro" || op == ".rept" || op == ".if") {
        c.word();
        Text end = op == ".macro" ? ".endm" : op == ".rept" ? ".endr"
                                                            : ".endif";
        u32 j = i + 1, alt = last, level = 0;
        for (; j < last; j++) {
          Text cmd = Cursor{lines[j]}.next();
          if (cmd == op)
            level++;
          if (cmd == end) {
            if (!level)
              break;
            level--;
          }
          if (!level && cmd == ".else")
            alt = j;
        }
        if (j == last)
          bad("unterminated directive");
        if (op == ".macro") {
          auto& m = macros.add();
          m.name = c.word();
          m.first = i + 1;
          m.last = j;
          if (!c.next().empty())
            do {
              m.params.push(c.word());
            } while (c.eat(","));
        } else if (op == ".rept") {
          u64 n = a.number(c);
          if (n > UINT32_MAX)
            bad("invalid repeat count");
          while (n--)
            range(i + 1, j, depth + 1);
        } else if (a.number(c))
          range(i + 1, alt < j ? alt : j, depth + 1);
        else if (alt < j)
          range(alt + 1, j, depth + 1);
        if (!c.next().empty())
          bad("trailing directive input");
        i = j;
      } else
        statement(c, 0);
    }
  }
};
}  // namespace

void Assembly::assemble(const Vec<Text>& lines) {
  sections.add();
  symbols.add();
  // Start with short branches, recompute labels until layout stops changing.
  for (u32 pass = 0;; pass++) {
    if (pass > lines.n + 1)
      fatal("as: assembly did not converge");
    mode = small ? 32 : 64;
    changed = false;
    seq.resize(0);
    for (auto& s : symbols)
      s.seen = false;
    for (auto& s : sections) {
      s.data.resize(0);
      s.rel.resize(0);
    }
    Pass p{*this, lines, {}};
    p.section(".text", {});
    p.range(0, lines.n);
    first = false;
    if (final) {
      for (auto& s : sections)
        if (s.bss) {
          if (s.rel.n)
            bad("relocation in .bss");
          for (u8 v : s.data)
            if (v)
              bad("nonzero value in .bss");
        }
      if (changed)
        fatal("as: unstable final layout");
      break;
    }
    final = !changed;
  }
}
}  // namespace asx

int asmMain(int argc, char** argv) {
  using namespace asx;
  const char *src = nullptr, *output = nullptr;
  Assembly a;
  StrBuf defs;
  bool dep = false, phony = false;
  for (int i = 0; i < argc; i++) {
    Text opt = argv[i];
    if (opt == "-o" && i + 1 < argc)
      output = argv[++i];
    else if (opt == "-I" && i + 1 < argc)
      a.dirs.push(argv[++i]);
    else if (svSub(opt, 0, 2) == "-I")
      a.dirs.push(argv[i] + 2);
    else if (svSub(opt, 0, 6) == "-Wa,-I")
      a.dirs.push(argv[i] + 6);
    else if (svSub(opt, 0, 2) == "-D") {
      Text d = svSub(opt, 2);
      auto eq = d.find('=');
      defs.put(svSub(d, 0, eq)).put(' ').put(eq == Text::npos ? "1" : svSub(d, eq + 1)).put('\n');
    } else if (svSub(opt, 0, 9) == "--target=" || (opt == "--target" && i + 1 < argc)) {
      Text target = opt == "--target" ? Text(argv[++i]) : svSub(opt, 9);
      a.small = target == "i686-unknown-none-elf" || target == "i386";
      a.coff = target == "x86_64-unknown-windows" || target == "x86-64-windows";
      if (!a.coff && !a.small && target != "x86_64-unknown-none-elf" && target != "x86-64" && target != "x86-64-krnl")
        fatal("as: unknown target %s", argv[i]);
    } else if (opt == "-MMD")
      dep = true;
    else if (opt == "-MP")
      phony = true;
    else if (opt == "-m32" || opt == "-m64") {
      a.small = opt == "-m32";
      if (a.small)
        a.coff = false;
    } else if (svSub(opt, 0, 2) == "-m" || svSub(opt, 0, 2) == "-W" || opt == "-c" || opt == "-ffreestanding" || opt == "-fPIC")
      continue;
    else if (!src && !opt.empty() && opt[0] != '-')
      src = argv[i];
    else
      fatal("as: unexpected argument %s", argv[i]);
  }
  if (!src || !output)
    fatal("usage: rivr as --target=TARGET -c input.S -o file.o");
  defs.put("__ASSEMBLER__ 1\n").put(a.small ? "__i386__ 1\n" : "__x86_64__ 1\n");
  if (a.coff)
    defs.put("_WIN32 1\n_WIN64 1\n");
  auto* t = targetByName(a.small ? "i386" : a.coff ? "x86-64-windows"
                                                   : "x86-64");
  if (!t)
    fatal("as: x86 backend unavailable");
  Vec<CTok> tokens;
  Vec<PackAt> packs;
  cPreprocess(src, defs.sv(), a.dirs, {}, tokens, packs, *t, false, false, true);
  StrBuf buf;
  Vec<Text> lines;
  auto flush = [&]() {
    if (!buf.empty()) {
      lines.push(Text(S(buf.intern())));
      buf.clear();
    }
  };
  for (auto& token : tokens) {
    Text s = S(token.s);
    if (token.nl || s == ";")
      flush();
    if (s == ";")
      continue;
    if (token.sp && !buf.empty())
      buf.put(' ');
    buf.put(s);
  }
  flush();
  a.assemble(lines);
  Vec<u8> file;
  a.object(file);
  if (!writeFile(output, file, false))
    fatal("as: cannot write %s", output);
  if (dep)
    writeDependencies(output, phony, a.binaries);
  return 0;
}

void writeDependencies(const char* output, bool phony, const Vec<const char*>& binaries) {
  std::string_view out = output;
  StrBuf path;
  path.put(svSub(out, 0, out.rfind('.'))).put(".d");
  FILE* f = fopen(path.c_str(), "w");
  if (!f)
    fatal("cannot open %s", path.c_str());
  fprintf(f, "%s:", output);
  for (auto& sf : srcFiles)
    if (sf.owned && sf.name[0] != '<')
      fprintf(f, " %s", sf.name);
  for (auto* b : binaries)
    fprintf(f, " %s", b);
  fputc('\n', f);
  if (phony)
    for (auto& sf : srcFiles)
      if (sf.owned && sf.imported && sf.name[0] != '<')
        fprintf(f, "%s:\n", sf.name);
  bool failed = ferror(f);
  if (fclose(f) || failed)
    fatal("cannot write dependencies");
}
