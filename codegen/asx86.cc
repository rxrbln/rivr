// rivr - AT&T operands and x86 instruction formats (Intel SDM, volume 2)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/asm.h"
namespace asx {
namespace {
struct Op {
  enum Kind { Mem,
              Reg,
              Imm,
              Seg,
              Control } kind = Mem;
  int reg = -1, index = -1, scale = 0, width = 0, seg = 0;
  Expr disp;
  bool rip = false;
};
Op reg(Text name) {
  static constexpr Text sets[] = {"alcldlbl", "axcxdxbxspbpsidi", "eaxecxedxebxespebpesiedi", "raxrcxrdxrbxrsprbprsirdi"};
  Op r;
  r.kind = Op::Reg;
  for (u32 i = 0; i < countof(sets); i++) {
    u32 n = i < 2 ? 2 : 3;
    if (name.size() != n)
      continue;
    auto p = sets[i].find(name);
    if (p != Text::npos && !(p % n)) {
      r.reg = p / n;
      r.width = 1 << i;
      return r;
    }
  }
  static constexpr Text segments[] = {"es", "cs", "ss", "ds", "fs", "gs"};
  for (u32 i = 0; i < countof(segments); i++)
    if (name == segments[i]) {
      r.kind = Op::Seg;
      r.reg = i;
      r.width = 2;
      return r;
    }
  if (name.size() == 3 && svSub(name, 0, 2) == "cr" && name[2] >= '0' && name[2] <= '7') {
    r.kind = Op::Control;
    r.reg = name[2] - '0';
    return r;
  }
  if (name.size() > 1 && name[0] == 'r') {
    name.remove_prefix(1);
    r.width = 8;
    if (name.back() == 'd' || name.back() == 'w' || name.back() == 'b') {
      r.width = name.back() == 'd' ? 4 : name.back() == 'w' ? 2
                                                            : 1;
      name.remove_suffix(1);
    }
    if (name == "8" || name == "9" || (name.size() == 2 && name[0] == '1' && name[1] >= '0' && name[1] <= '5')) {
      r.reg = name.back() - '0' + (name.size() == 2 ? 10 : 0);
      return r;
    }
  }
  bad("unknown register");
}
Op operand(Assembly& a, Cursor& c) {
  Op x;
  if (c.eat("$")) {
    x.kind = Op::Imm;
    x.disp = a.expr(c);
    return x;
  }
  if (c.eat("%")) {
    Op r = reg(c.word());
    if (!c.eat(":"))
      return r;
    if (r.kind != Op::Seg)
      bad("expected segment");
    x.seg = r.reg < 4 ? 0x26 + r.reg * 8 : 0x64 + (r.reg - 4);
  }
  Cursor probe = c;
  if (!(probe.eat("(") && probe.eat("%")))
    x.disp = a.expr(c);
  if (c.eat("(")) {
    c.need("%");
    if (c.eat("rip"))
      x.rip = true;
    else {
      Op base = reg(c.word());
      if (base.kind != Op::Reg || base.width * 8 != (int)a.mode)
        bad("invalid address register");
      x.reg = base.reg;
      if (c.eat(",")) {
        c.need("%");
        Op index = reg(c.word());
        if (index.kind != Op::Reg || index.width != base.width || index.reg == 4 || a.mode == 16)
          bad("invalid index register");
        x.index = index.reg;
        if (c.eat(",")) {
          u64 scale = a.number(c);
          if (!isPow2(scale) || scale > 8)
            bad("invalid address scale");
          while (scale > 1) {
            x.scale++;
            scale >>= 1;
          }
        }
      }
    }
    c.need(")");
  }
  return x;
}
bool fits8(Expr x) { return !x.sym && x.value + 128 < 256; }
}  // namespace

void Assembly::instruction(Text name, Cursor c) {
  auto op = [&](u32 code) {
    if (code > 0xffff)
      byte(code >> 16);
    if (code > 255)
      byte(code >> 8);
    byte(code);
  };
  if (name == "rep") {
    byte(0xf3);
    name = c.word();
    if (svSub(name, 0, 4) != "stos" && svSub(name, 0, 4) != "movs" && name != "lodsb")
      bad("invalid repeat prefix");
  }
  static constexpr struct {
    Text name;
    u32 code;
  } fixed[] = {
      {"cld", 0xfc}, {"cli", 0xfa}, {"sti", 0xfb}, {"hlt", 0xf4}, {"ret", 0xc3}, {"retq", 0xc3}, {"nop", 0x90}, {"int3", 0xcc}, {"swapgs", 0x0f01f8}, {"pushfq", 0x9c}, {"popfq", 0x9d}, {"lretq", 0x48cb}, {"iretq", 0x48cf}, {"sysretq", 0x480f07}, {"syscall", 0x0f05}, {"lfence", 0x0faee8}, {"pause", 0xf390}, {"wbinvd", 0x0f09}, {"rdmsr", 0x0f32}, {"wrmsr", 0x0f30}, {"rdpmc", 0x0f33}, {"vmlaunch", 0x0f01c2}, {"vmresume", 0x0f01c3}, {"stosb", 0xaa}, {"lodsb", 0xac}, {"movsb", 0xa4}, {"pushaw", 0x60}, {"popaw", 0x61}};
  for (auto& f : fixed)
    if (f.name == name) {
      if (!c.next().empty())
        bad("unexpected operand");
      op(f.code);
      return;
    }
  if (name == "jmpq" || name == "jmpl")
    name = "jmp";
  if (name == "callq" || name == "calll")
    name = "call";
  bool ind = c.eat("*");
  if (ind && name != "jmp" && name != "call")
    bad("unexpected indirection");
  if (!ind && (name == "call" || name == "loop" || name.front() == 'j')) {
    Expr d = expr(c);
    if (!c.next().empty() || !d.sym)
      bad("branch needs a label");
    auto& s = symbols[d.sym];
    bool shortForm = (!s.section && first) || (s.section == current && s.value + d.value - offset() - 2 + 128 < 256);
    u32 width = mode == 16 ? 2 : 4;
    if (name == "call") {
      byte(0xe8);
      field(d, width, true);
      return;
    }
    if (name == "loop") {
      byte(0xe2);
      field(d, 1, true);
      return;
    }
    if (name == "jmp")
      byte(shortForm ? 0xeb : 0xe9);
    else {
      static constexpr Text cc[] = {"jo", "jno", "jb", "jae", "je", "jne", "jbe", "ja", "js", "jns", "jp", "jnp", "jl", "jge", "jle", "jg"};
      if (name == "jc")
        name = "jb";
      if (name == "jz")
        name = "je";
      if (name == "jnz")
        name = "jne";
      u32 i = 0;
      while (i < countof(cc) && name != cc[i])
        i++;
      if (i == countof(cc))
        bad("unknown condition");
      op((shortForm ? 0x70 : 0x0f80) + i);
    }
    field(d, shortForm ? 1 : width, true);
    return;
  }
  bool zx = name == "movzwl" || name == "movzbw" || name == "movzbl";
  u32 w = 0;
  // Some unsuffixed mnemonics already end in a width letter.
  if (name != "call" && name != "fnstcw" && name != "fldcw" && name != "shl" && name != "imul" &&
      name != "verw" && name != "sub" && name != "sbb") {
    auto i = Text("bwlq").find(name.back());
    if (i != Text::npos) {
      w = 1u << i;
      name.remove_suffix(1);
    }
  }
  auto prefix = [&](u32 width, int r, int b, int idx = -1) {
    if ((width == 2 && mode != 16) || (width == 4 && mode == 16))
      byte(0x66);
    int rex = (width == 8 ? 8 : 0) | (r >= 8 ? 4 : 0) | (idx >= 8 ? 2 : 0) | (b >= 8 ? 1 : 0);
    if (rex) {
      if (mode != 64)
        bad("invalid REX prefix");
      byte(0x40 + rex);
    }
  };
  if (name == "stos" || name == "movs") {
    if (!c.next().empty())
      bad("unexpected operand");
    prefix(w, 0, 0);
    byte(name == "stos" ? 0xab : 0xa5);
    return;
  }
  Op a = operand(*this, c), b;
  bool pair = c.eat(",");
  if (pair)
    b = operand(*this, c);
  if (!c.next().empty())
    bad("trailing input");
  if (!w)
    w = b.width ? b.width : a.width;
  if (name != "in" && name != "out") {
    if ((!zx && a.kind == Op::Reg && a.width != (int)w) || (b.kind == Op::Reg && b.width != (int)w))
      bad("operand width mismatch");
    if (zx && a.kind == Op::Reg && a.width != (name == "movzw" ? 2 : 1))
      bad("invalid zero extension");
  }
  if (name != "mov" && (a.kind == Op::Control || b.kind == Op::Control))
    bad("invalid control register");
  if (name != "mov" && name != "push" && name != "pop" && (a.kind == Op::Seg || b.kind == Op::Seg))
    bad("invalid segment register");
  if (pair && a.kind == Op::Mem && b.kind == Op::Mem)
    bad("two memory operands");
  if (pair && b.kind == Op::Imm && name != "ljmp" && name != "out")
    bad("immediate destination");
  if (a.seg || b.seg)
    byte(a.seg ? a.seg : b.seg);
  auto rm = [&](u32 code, u32 size, int r, const Op& x, u32 tail = 0) {
    if (r < 0 || (x.kind != Op::Reg && x.kind != Op::Mem))
      bad("expected register or memory");
    prefix(size, r, x.reg, x.index);
    op(code);
    int bits = (r & 7) << 3;
    if (x.kind == Op::Reg) {
      byte(0xc0 + bits + (x.reg & 7));
      return;
    }
    if (x.rip) {
      if (mode != 64)
        bad("invalid RIP operand");
      byte(bits + 5);
      field(x.disp, 4, x.disp.sym != 0, tail);
      return;
    }
    if (x.reg < 0) {
      if (mode == 64) {
        byte(bits + 4);
        byte(0x25);
      } else
        byte(bits + (mode == 16 ? 6 : 5));
      field(x.disp, mode == 16 ? 2 : 4);
      return;
    }
    int base = x.reg & 7;
    if (mode == 16) {
      base = base == 6 ? 4 : base == 7 ? 5
                         : base == 5   ? 6
                         : base == 3   ? 7
                                       : -1;
      if (base < 0)
        bad("invalid 16-bit address");
    }
    int mod = !x.disp.value && !x.disp.sym && base != (mode == 16 ? 6 : 5) ? 0 : fits8(x.disp) ? 1
                                                                                               : 2;
    bool sib = mode != 16 && (base == 4 || x.index >= 0);
    byte((mod << 6) + bits + (sib ? 4 : base));
    if (sib)
      byte((x.scale << 6) + ((x.index < 0 ? 4 : x.index & 7) << 3) + base);
    if (mod)
      field(x.disp, mod == 1 ? 1 : mode == 16 ? 2
                                              : 4);
  };
  if (name == "jmp" || name == "call") {
    if (!ind || pair)
      bad("invalid indirect branch");
    rm(0xff, 0, name == "jmp" ? 4 : 2, a);
    return;
  }
  if (name == "ljmp") {
    if (a.kind != Op::Imm || b.kind != Op::Imm)
      bad("far jump requires two immediates");
    if (!w)
      w = mode / 8;
    prefix(w, 0, 0);
    byte(0xea);
    field(b.disp, w);
    field(a.disp, 2);
    return;
  }
  if (name == "int" && a.kind == Op::Imm && !pair) {
    byte(0xcd);
    field(a.disp, 1);
    return;
  }
  if (name == "vmrun" && a.kind == Op::Reg && a.reg == 0 && !pair) {
    op(0x0f01d8);
    return;
  }
  if (name == "push" || name == "pop") {
    if (pair)
      bad("extra operand");
    bool pop = name == "pop";
    if (!w)
      w = mode / 8;
    if (a.kind == Op::Seg) {
      if ((a.reg < 4 && mode == 64) || (a.reg == 1 && pop))
        bad("invalid segment stack operation");
      if (a.reg < 4)
        byte(6 + a.reg * 8 + pop);
      else
        op(0x0fa0 + 8 * (a.reg - 4) + pop);
    } else if (w == 1 || (mode == 64 && w == 4) || (mode != 64 && w == 8))
      bad("invalid stack operand size");
    else if (a.kind == Op::Reg) {
      prefix(w == 8 ? 0 : w, 0, a.reg);
      byte((pop ? 0x58 : 0x50) + (a.reg & 7));
    } else if (a.kind == Op::Imm && !pop) {
      bool tiny = fits8(a.disp);
      prefix(w == 8 ? 0 : w, 0, 0);
      byte(tiny ? 0x6a : 0x68);
      field(a.disp, tiny ? 1 : w == 2 ? 2
                                      : 4);
    } else
      rm(pop ? 0x8f : 0xff, w == 8 ? 0 : w, pop ? 0 : 6, a);
    return;
  }
  if (!pair) {
    if (name == "inc" || name == "dec") {
      if (!w)
        bad("missing operand width");
      bool dec = name == "dec";
      if (a.kind == Op::Reg && mode != 64 && w != 1) {
        prefix(w, 0, 0);
        byte((dec ? 0x48 : 0x40) + a.reg);
      } else
        rm(w == 1 ? 0xfe : 0xff, w, dec, a);
      return;
    }
    static constexpr struct {
      Text name;
      u32 code;
      int ext;
    } system[] = {
        {"lgdt", 0x0f01, 2}, {"lidt", 0x0f01, 3}, {"sgdt", 0x0f01, 0}, {"sidt", 0x0f01, 1}, {"verw", 0x0f00, 5}, {"stmxcsr", 0x0fae, 3}, {"ldmxcsr", 0x0fae, 2}, {"fnstcw", 0xd9, 7}, {"fldcw", 0xd9, 5}};
    for (auto& s : system)
      if (name == s.name) {
        rm(s.code, w, s.ext, a);
        return;
      }
    bad("unsupported single-operand instruction");
  }
  if (name == "in" || name == "out") {
    bool input = name == "in";
    auto& port = input ? a : b;
    auto& acc = input ? b : a;
    if (acc.reg != 0 || acc.kind != Op::Reg || (port.kind != Op::Imm && !(port.kind == Op::Reg && port.reg == 2)))
      bad("invalid port operands");
    prefix(w, 0, 0);
    byte((port.kind == Op::Imm ? 0xe4 : 0xec) + (input ? 0 : 2) + (w > 1));
    if (port.kind == Op::Imm)
      field(port.disp, 1);
    return;
  }
  if (name == "vmwrite") {
    if (b.kind != Op::Reg)
      bad("expected register");
    rm(0x0f79, 0, b.reg, a);
    return;
  }
  if (zx) {
    if (b.kind != Op::Reg)
      bad("expected register");
    rm(name == "movzw" ? 0x0fb7 : 0x0fb6, w, b.reg, a);
    return;
  }
  if (name == "lea") {
    if (a.kind != Op::Mem || b.kind != Op::Reg)
      bad("invalid address operands");
    rm(0x8d, w, b.reg, a);
    return;
  }
  if (name == "xchg") {
    bool store = a.kind == Op::Reg;
    rm(w == 1 ? 0x86 : 0x87, w, store ? a.reg : b.reg, store ? b : a);
    return;
  }
  if (name == "mov" || name == "movabs") {
    if (a.kind == Op::Control || b.kind == Op::Control) {
      bool load = a.kind == Op::Control;
      if ((load ? b : a).kind != Op::Reg)
        bad("expected general register");
      rm(load ? 0x0f20 : 0x0f22, 0, load ? a.reg : b.reg, load ? b : a);
      return;
    }
    if (a.kind == Op::Seg || b.kind == Op::Seg) {
      bool load = a.kind == Op::Seg;
      rm(load ? 0x8c : 0x8e, load ? b.width : 0, load ? a.reg : b.reg, load ? b : a);
      return;
    }
    if (a.kind == Op::Imm) {
      if (b.kind == Op::Reg && (w != 8 || name == "movabs" || a.disp.sym || (i32)a.disp.value != (i64)a.disp.value)) {
        prefix(w, 0, b.reg);
        byte((w == 1 ? 0xb0 : 0xb8) + (b.reg & 7));
        field(a.disp, w);
      } else {
        if (!w)
          bad("missing operand width");
        u32 n = w == 8 ? 4 : w;
        rm(w == 1 ? 0xc6 : 0xc7, w, 0, b, n);
        field(a.disp, n);
      }
      return;
    }
    bool store = a.kind == Op::Reg;
    auto& m = store ? b : a;
    int r = store ? a.reg : b.reg;
    if (mode != 64 && r == 0 && m.kind == Op::Mem && m.reg < 0) {
      prefix(w, 0, 0);
      byte(0xa0 + 2 * store + (w > 1));
      field(m.disp, mode / 8);
    } else
      rm((store ? 0x88 : 0x8a) + (w > 1), w, r, m);
    return;
  }
  if (name == "shr" || name == "shl" || name == "imul") {
    if (a.kind != Op::Imm)
      bad("expected immediate");
    if (!w)
      bad("missing operand width");
    if (name == "imul") {
      if (b.kind != Op::Reg)
        bad("expected register");
      bool tiny = fits8(a.disp);
      rm(tiny ? 0x6b : 0x69, w, b.reg, b);
      field(a.disp, tiny ? 1 : w == 8 ? 4
                                      : w);
    } else {
      bool one = !a.disp.sym && a.disp.value == 1;
      rm((one ? 0xd0 : 0xc0) + (w > 1), w, name == "shl" ? 4 : 5, b, !one);
      if (!one)
        field(a.disp, 1);
    }
    return;
  }
  static constexpr Text alu[] = {"add", "or", "adc", "sbb", "and", "sub", "xor", "cmp", "test"};
  for (u32 f = 0; f < countof(alu); f++)
    if (name == alu[f]) {
      bool test = f == 8;
      if (!w)
        bad("missing operand width");
      if (a.kind == Op::Imm) {
        bool tiny = !test && w != 1 && fits8(a.disp);
        u32 n = tiny ? 1 : w == 8 ? 4
                                  : w;
        if (!tiny && b.kind == Op::Reg && b.reg == 0) {
          prefix(w, 0, 0);
          byte((test ? 0xa8 : f * 8 + 4) + (w > 1));
        } else
          rm((test ? 0xf6 : tiny ? 0x82
                                 : 0x80) +
                 (w > 1),
             w, test ? 0 : f, b, n);
        field(a.disp, n);
      } else {
        bool store = a.kind == Op::Reg;
        rm((test ? 0x84 : f * 8 + (store ? 0 : 2)) + (w > 1), w, store ? a.reg : b.reg, store ? b : a);
      }
      return;
    }
  bad("unsupported instruction");
}
}  // namespace asx
