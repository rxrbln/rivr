// rivr - embedded self-tests and .class builder for the example JVM
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

// --- Compact standard .class binary builder for built-in self-tests ---

struct ByteBuf {
  std::vector<uint8_t> b;
  __attribute__((noinline, cold)) ~ByteBuf() = default;
  __attribute__((noinline, cold)) void u1(uint8_t v) { b.push_back(v); }
  __attribute__((noinline, cold)) void u2(uint16_t v) {
    b.push_back((uint8_t)(v >> 8));
    b.push_back((uint8_t)v);
  }
  __attribute__((noinline, cold)) void u4(uint32_t v) {
    u2((uint16_t)(v >> 16));
    u2((uint16_t)v);
  }
  __attribute__((noinline, cold)) void u8(uint64_t v) {
    u4((uint32_t)(v >> 32));
    u4((uint32_t)v);
  }
  __attribute__((noinline, cold)) void put(std::initializer_list<uint8_t> xs) { b.insert(b.end(), xs); }
  __attribute__((noinline, cold)) void op2(uint8_t op, uint16_t idx) {
    b.push_back(op);
    b.push_back((uint8_t)(idx >> 8));
    b.push_back((uint8_t)idx);
  }
  __attribute__((noinline, cold)) void u1op(uint8_t a, uint8_t op, uint16_t idx) {
    b.push_back(a);
    op2(op, idx);
  }
  __attribute__((noinline, cold)) void op2u1(uint8_t op, uint16_t idx, uint8_t a) {
    op2(op, idx);
    b.push_back(a);
  }
  __attribute__((noinline, cold)) void newObj(uint16_t cls, uint16_t init) {
    op2(0xbb, cls);
    b.push_back(0x59);
    op2(0xb7, init);
  }
  __attribute__((noinline, cold)) void iv(uint16_t idx) { op2(0xb6, idx); }
  __attribute__((noinline, cold)) void isp(uint16_t idx) { op2(0xb7, idx); }
  __attribute__((noinline, cold)) void is(uint16_t idx) { op2(0xb8, idx); }
  __attribute__((noinline, cold)) void ii(uint16_t idx, uint8_t cnt) {
    op2(0xb9, idx);
    u1(cnt);
    u1(0);
  }
  __attribute__((noinline, cold)) void gf(uint16_t idx) { op2(0xb4, idx); }
  __attribute__((noinline, cold)) void pf(uint16_t idx) { op2(0xb5, idx); }
  __attribute__((noinline, cold)) void gs(uint16_t idx) { op2(0xb2, idx); }
  __attribute__((noinline, cold)) void ps(uint16_t idx) { op2(0xb3, idx); }
  __attribute__((noinline, cold)) void nw(uint16_t idx) { op2(0xbb, idx); }
  __attribute__((noinline, cold)) void anew(uint16_t idx) { op2(0xbd, idx); }
  __attribute__((noinline, cold)) void ldc(uint16_t idx) { op2(0x13, idx); }
  __attribute__((noinline, cold)) void ldc2(uint16_t idx) { op2(0x14, idx); }
  size_t pos() const { return b.size(); }
  __attribute__((noinline, cold)) void patchI2(size_t at, int16_t v) {
    b[at] = (uint8_t)((uint16_t)v >> 8);
    b[at + 1] = (uint8_t)v;
  }
  __attribute__((noinline, cold)) void patchI4(size_t at, int32_t v) {
    b[at] = (uint8_t)((uint32_t)v >> 24);
    b[at + 1] = (uint8_t)((uint32_t)v >> 16);
    b[at + 2] = (uint8_t)((uint32_t)v >> 8);
    b[at + 3] = (uint8_t)v;
  }
  __attribute__((noinline, cold)) size_t br(uint8_t op) {
    size_t pc = b.size();
    u1(op);
    u2(0);
    return pc;
  }
  __attribute__((noinline, cold)) void patchBr(size_t brPc, size_t tgt) { patchI2(brPc + 1, (int16_t)((intptr_t)tgt - (intptr_t)brPc)); }
  __attribute__((noinline, cold)) void patchBrHere(size_t brPc) { patchBr(brPc, b.size()); }
  __attribute__((noinline, cold)) void condBit(uint8_t scoreLoc, uint8_t cmpOp, int32_t bit) {
    size_t skip = br(cmpOp);
    put({0x15, scoreLoc, 0x11, (uint8_t)(bit >> 8), (uint8_t)bit, 0x80, 0x36, scoreLoc});
    patchBrHere(skip);
  }
};

struct ClassWriter {
  struct RawCp {
    uint8_t tag;
    uint16_t a = 0, b = 0;
    uint64_t v = 0;
    std::string s;
  };
  struct RawF {
    uint16_t fl, n, d, constVal = 0;
  };
  struct RawEx {
    uint16_t startPc, endPc, handlerPc, catchType;
  };
  struct RawAnnoPair {
    uint16_t nameIdx;
    uint8_t tag;
    uint16_t valIdx;
  };
  struct RawAnno {
    uint16_t typeIdx;
    std::vector<RawAnnoPair> pairs;
  };
  struct RawM {
    uint16_t fl, n, d, ms, ml;
    std::vector<uint8_t> code;
    std::vector<RawEx> ex;
    std::vector<JLineNum> lines;
    std::vector<RawAnno> annos;
  };
  struct RawBm {
    uint16_t mh;
    std::vector<uint16_t> args;
  };
  std::vector<RawCp> cp;
  uint16_t accessFlags = 0x0021;
  uint16_t thisCls, superCls, codeName, constValName = 0, bsmName = 0, srcFileAttr = 0, srcFileIdx = 0, lntAttr = 0, rvaAttr = 0;
  std::vector<uint16_t> ifaces;
  std::vector<RawF> fields;
  std::vector<RawM> methods;
  std::vector<RawBm> bsms;
  std::vector<RawAnno> clsAnnos;

  __attribute__((noinline, cold)) ClassWriter(const char* nm, const char* sup = "java/lang/Object", uint16_t fl = 0x0021)
      : accessFlags(fl) {
    thisCls = addClass(nm);
    superCls = addClass(sup);
    codeName = addUtf8("Code");
  }
  __attribute__((noinline, cold)) ~ClassWriter() = default;
  __attribute__((noinline, cold)) uint16_t addUtf8(const char* s) {
    for (size_t i = 0; i < cp.size(); i++)
      if (cp[i].tag == CP_Utf8 && cp[i].s == s)
        return (uint16_t)(i + 1);
    cp.push_back({CP_Utf8, 0, 0, 0, std::string(s)});
    return (uint16_t)cp.size();
  }
  __attribute__((noinline, cold)) uint16_t addClass(const char* s) {
    uint16_t u = addUtf8(s);
    cp.push_back({CP_Class, u, 0, 0, ""});
    return (uint16_t)cp.size();
  }
  __attribute__((noinline, cold)) uint16_t addString(const char* s) {
    uint16_t u = addUtf8(s);
    cp.push_back({CP_String, u, 0, 0, ""});
    return (uint16_t)cp.size();
  }
  __attribute__((noinline, cold)) uint16_t addInt(int32_t v) {
    cp.push_back({CP_Integer, 0, 0, (uint32_t)v, ""});
    return (uint16_t)cp.size();
  }
  __attribute__((noinline, cold)) uint16_t addFloat(float f) {
    uint32_t bits = 0;
    memcpy(&bits, &f, 4);
    cp.push_back({CP_Float, 0, 0, bits, ""});
    return (uint16_t)cp.size();
  }
  __attribute__((noinline, cold)) uint16_t addMember(uint8_t tg, const char* c, const char* n, const char* d) {
    uint16_t ci = addClass(c), nu = addUtf8(n), du = addUtf8(d);
    cp.push_back({CP_NameAndType, nu, du, 0, ""});
    uint16_t nt = (uint16_t)cp.size();
    cp.push_back({tg, ci, nt, 0, ""});
    return (uint16_t)cp.size();
  }
  __attribute__((noinline, cold)) uint16_t addSpec(uint8_t tg, const char* spec) {
    const char* dot = strchr(spec, '.');
    const char* col = strchr(dot + 1, ':');
    std::string c(spec, (size_t)(dot - spec));
    std::string n(dot + 1, (size_t)(col - dot - 1));
    return addMember(tg, c.c_str(), n.c_str(), col + 1);
  }
  __attribute__((noinline, cold)) uint16_t m(const char* spec) { return addSpec(CP_Methodref, spec); }
  __attribute__((noinline, cold)) uint16_t im(const char* spec) { return addSpec(CP_InterfaceMethodref, spec); }
  __attribute__((noinline, cold)) uint16_t f(const char* spec) { return addSpec(CP_Fieldref, spec); }
  __attribute__((noinline, cold)) uint16_t mref(const char* c, const char* n, const char* d) { return addMember(CP_Methodref, c, n, d); }
  __attribute__((noinline, cold)) uint16_t imref(const char* c, const char* n, const char* d) { return addMember(CP_InterfaceMethodref, c, n, d); }
  __attribute__((noinline, cold)) uint16_t fref(const char* c, const char* n, const char* d) { return addMember(CP_Fieldref, c, n, d); }
  __attribute__((noinline, cold)) uint16_t addMethodHandle(uint8_t kind, uint16_t refIdx) {
    cp.push_back({CP_MethodHandle, kind, refIdx, 0, ""});
    return (uint16_t)cp.size();
  }
  __attribute__((noinline, cold)) uint16_t addMethodType(const char* desc) {
    uint16_t du = addUtf8(desc);
    cp.push_back({CP_MethodType, du, 0, 0, ""});
    return (uint16_t)cp.size();
  }
  __attribute__((noinline, cold)) uint16_t addInvokeDynamic(uint16_t bsmIdx, const char* nm, const char* desc) {
    uint16_t nu = addUtf8(nm), du = addUtf8(desc);
    cp.push_back({CP_NameAndType, nu, du, 0, ""});
    uint16_t nt = (uint16_t)cp.size();
    cp.push_back({CP_InvokeDynamic, bsmIdx, nt, 0, ""});
    return (uint16_t)cp.size();
  }
  __attribute__((noinline, cold)) uint16_t addBootstrapMethod(uint16_t mh, std::vector<uint16_t> args) {
    if (!bsmName)
      bsmName = addUtf8("BootstrapMethods");
    uint16_t idx = (uint16_t)bsms.size();
    bsms.push_back({mh, std::move(args)});
    return idx;
  }
  __attribute__((noinline, cold)) uint16_t addDouble(double d) {
    cp.push_back({CP_Double, 0, 0, vmF64Bits(d), ""});
    uint16_t idx = (uint16_t)cp.size();
    cp.push_back({0, 0, 0, 0, ""});
    return idx;
  }
  __attribute__((noinline, cold)) uint16_t addLong(int64_t v) {
    cp.push_back({CP_Long, 0, 0, (uint64_t)v, ""});
    uint16_t idx = (uint16_t)cp.size();
    cp.push_back({0, 0, 0, 0, ""});
    return idx;
  }
  __attribute__((noinline, cold)) void addInterface(const char* s) { ifaces.push_back(addClass(s)); }
  __attribute__((noinline, cold)) void addDefaultCtor() {
    uint16_t oi = m("java/lang/Object.<init>:()V");
    ByteBuf c;
    c.u1(0x2a);
    c.isp(oi);
    c.u1(0xb1);
    addMethod(0x0001, "<init>", "()V", 2, 1, c);
  }
  __attribute__((noinline, cold)) void addField(uint16_t fl, const char* n, const char* d, uint16_t cv = 0) {
    if (cv && !constValName)
      constValName = addUtf8("ConstantValue");
    fields.push_back({fl, addUtf8(n), addUtf8(d), cv});
  }
  __attribute__((noinline, cold)) void setSourceFile(const char* sf) {
    srcFileAttr = addUtf8("SourceFile");
    srcFileIdx = addUtf8(sf);
  }
  __attribute__((noinline, cold)) void addClassAnno(const char* typeDesc, std::vector<RawAnnoPair> pairs = {}) {
    if (!rvaAttr)
      rvaAttr = addUtf8("RuntimeVisibleAnnotations");
    clsAnnos.push_back({addUtf8(typeDesc), std::move(pairs)});
  }
  __attribute__((noinline, cold)) void addMethodAnno(size_t mIdx, const char* typeDesc, std::vector<RawAnnoPair> pairs = {}) {
    if (!rvaAttr)
      rvaAttr = addUtf8("RuntimeVisibleAnnotations");
    methods[mIdx].annos.push_back({addUtf8(typeDesc), std::move(pairs)});
  }
  __attribute__((noinline, cold)) void addMethod(uint16_t fl, const char* n, const char* d, uint16_t ms, uint16_t ml,
                                                 std::vector<uint8_t> c, std::vector<RawEx> ex = {}, std::vector<JLineNum> lines = {}) {
    if (!lines.empty() && !lntAttr)
      lntAttr = addUtf8("LineNumberTable");
    methods.push_back({fl, addUtf8(n), addUtf8(d), ms, ml, std::move(c), std::move(ex), std::move(lines), {}});
  }
  __attribute__((noinline, cold)) void addMethod(uint16_t fl, const char* n, const char* d, uint16_t ms, uint16_t ml, ByteBuf& c, std::vector<RawEx> ex = {}) {
    methods.push_back({fl, addUtf8(n), addUtf8(d), ms, ml, std::move(c.b), std::move(ex), {}, {}});
  }
  __attribute__((noinline, cold)) bool loadInto(JvmRuntime& rt) const {
    auto b = finish();
    return rt.loadBytes(b.data(), b.size());
  }
  __attribute__((noinline, cold)) std::vector<uint8_t> finish() const {
    ByteBuf o;
    o.u4(0xCAFEBABEu);
    o.u2(0);
    o.u2(55);
    o.u2((uint16_t)(cp.size() + 1));
    for (const RawCp& e : cp) {
      if (!e.tag)
        continue;
      o.u1(e.tag);
      if (e.tag == CP_Utf8) {
        o.u2((uint16_t)e.s.size());
        for (char ch : e.s)
          o.u1((uint8_t)ch);
      } else if (e.tag == CP_Class || e.tag == CP_String || e.tag == CP_MethodType)
        o.u2(e.a);
      else if (e.tag == CP_Integer || e.tag == CP_Float)
        o.u4((uint32_t)e.v);
      else if (e.tag == CP_Double || e.tag == CP_Long)
        o.u8(e.v);
      else if (e.tag == CP_MethodHandle) {
        o.u1((uint8_t)e.a);
        o.u2(e.b);
      } else {
        o.u2(e.a);
        o.u2(e.b);
      }
    }
    o.u2(accessFlags);
    o.u2(thisCls);
    o.u2(superCls);
    o.u2((uint16_t)ifaces.size());
    for (uint16_t ic : ifaces)
      o.u2(ic);
    o.u2((uint16_t)fields.size());
    for (const RawF& f : fields) {
      o.u2(f.fl);
      o.u2(f.n);
      o.u2(f.d);
      if (f.constVal) {
        o.u2(1);
        o.u2(constValName);
        o.u4(2);
        o.u2(f.constVal);
      } else
        o.u2(0);
    }
    auto emitRva = [&](const std::vector<RawAnno>& anns) {
      o.u2(rvaAttr);
      uint32_t alen = 2;
      for (const RawAnno& a : anns)
        alen += 4 + (uint32_t)a.pairs.size() * 5;
      o.u4(alen);
      o.u2((uint16_t)anns.size());
      for (const RawAnno& a : anns) {
        o.u2(a.typeIdx);
        o.u2((uint16_t)a.pairs.size());
        for (const RawAnnoPair& p : a.pairs) {
          o.u2(p.nameIdx);
          o.u1(p.tag);
          o.u2(p.valIdx);
        }
      }
    };
    o.u2((uint16_t)methods.size());
    for (const RawM& m : methods) {
      o.u2(m.fl);
      o.u2(m.n);
      o.u2(m.d);
      uint16_t nmAttr = (uint16_t)((!m.code.empty() ? 1 : 0) + (!m.annos.empty() ? 1 : 0));
      o.u2(nmAttr);
      if (!m.code.empty()) {
        o.u2(codeName);
        uint32_t subLen = m.lines.empty() ? 0 : (uint32_t)(8 + m.lines.size() * 4);
        o.u4((uint32_t)(12 + m.code.size() + m.ex.size() * 8 + subLen));
        o.u2(m.ms);
        o.u2(m.ml);
        o.u4((uint32_t)m.code.size());
        for (uint8_t x : m.code)
          o.u1(x);
        o.u2((uint16_t)m.ex.size());
        for (const RawEx& eh : m.ex) {
          o.u2(eh.startPc);
          o.u2(eh.endPc);
          o.u2(eh.handlerPc);
          o.u2(eh.catchType);
        }
        if (!m.lines.empty()) {
          o.u2(1);
          o.u2(lntAttr);
          o.u4((uint32_t)(2 + m.lines.size() * 4));
          o.u2((uint16_t)m.lines.size());
          for (const JLineNum& ln : m.lines) {
            o.u2(ln.startPc);
            o.u2(ln.line);
          }
        } else
          o.u2(0);
      }
      if (!m.annos.empty())
        emitRva(m.annos);
    }
    uint16_t nClsAttr = (uint16_t)((!bsms.empty() ? 1 : 0) + (srcFileAttr ? 1 : 0) + (!clsAnnos.empty() ? 1 : 0));
    o.u2(nClsAttr);
    if (srcFileAttr) {
      o.u2(srcFileAttr);
      o.u4(2);
      o.u2(srcFileIdx);
    }
    if (!clsAnnos.empty())
      emitRva(clsAnnos);
    if (!bsms.empty()) {
      o.u2(bsmName);
      uint32_t blen = 2;
      for (const RawBm& bm : bsms)
        blen += 4 + (uint32_t)bm.args.size() * 2;
      o.u4(blen);
      o.u2((uint16_t)bsms.size());
      for (const RawBm& bm : bsms) {
        o.u2(bm.mh);
        o.u2((uint16_t)bm.args.size());
        for (uint16_t a : bm.args)
          o.u2(a);
      }
    }
    return o.b;
  }
};

__attribute__((noinline, cold)) static bool runInterpAndJit(JvmRuntime& rt, JClass* cls, const char* mn, const char* md, int32_t expected) {
  JMethod* m = rt.findMethod(cls, mn, md);
  if (!m || !m->jitFn)
    return fprintf(stderr, "FAIL %s.%s not JIT-compiled\n", cls->name.c_str(), mn), false;
  bool saved = rt.jitEnabled;
  rt.jitEnabled = false;
  int32_t iv = interpret(rt, *cls, *m, {}).i();
  rt.jitEnabled = saved;
  int32_t jv = (int32_t)((intptr_t (*)())m->jitFn)();
  if (iv != expected || jv != expected)
    return fprintf(stderr, "FAIL %s.%s: interp=%d jit=%d expected=%d\n", cls->name.c_str(), mn, iv, jv, expected), false;
  return true;
}

// --- Built-in Self-Test Classes ---

__attribute__((noinline, cold)) static std::vector<uint8_t> buildPointClass() {
  ClassWriter w("Point");
  w.addField(0x0001, "x", "I");
  w.addField(0x0001, "y", "I");
  uint16_t fx = w.f("Point.x:I"), fy = w.f("Point.y:I");
  uint16_t oi = w.m("java/lang/Object.<init>:()V");
  {
    ByteBuf c;
    c.u1op(0x2a, 0xb7, oi);
    c.put({0x2a, 0x1b});
    c.pf(fx);
    c.put({0x2a, 0x1c});
    c.op2u1(0xb5, fy, 0xb1);
    w.addMethod(0x0001, "<init>", "(II)V", 2, 3, c);
  }
  {
    ByteBuf c;
    c.put({0x1b, 0x06, 0x7e});  // dir & 3
    size_t swPc = c.b.size();
    c.u1(0xaa);
    while (c.b.size() & 3)
      c.u1(0);
    size_t defAt = c.b.size();
    c.u4(0);
    c.u4(0);
    c.u4(3);
    size_t t[4];
    for (int i = 0; i < 4; i++) {
      t[i] = c.b.size();
      c.u4(0);
    }
    auto emitD = [&](uint16_t fld, uint8_t op, uint8_t k) {
      size_t p = c.b.size();
      c.put({0x2a, 0x59});
      c.gf(fld);
      c.put({k, op});
      c.op2u1(0xb5, fld, 0xb1);
      return p;
    };
    size_t cs[4] = {emitD(fx, 0x60, 0x06), emitD(fy, 0x60, 0x08), emitD(fx, 0x64, 0x04), emitD(fy, 0x64, 0x05)};
    size_t cDef = c.b.size();
    c.u1(0xb1);
    c.patchI4(defAt, (int32_t)(cDef - swPc));
    for (int i = 0; i < 4; i++)
      c.patchI4(t[i], (int32_t)(cs[i] - swPc));
    w.addMethod(0x0001, "step", "(I)V", 3, 2, c);
  }
  return w.finish();
}

// Abstract Shape base + 3 subclasses (Circle, Square, Tri) for inheritance, vtable, PIC devirt, instanceof, checkcast.
__attribute__((noinline, cold)) static std::vector<uint8_t> buildShapeBase() {
  ClassWriter w("Shape", "java/lang/Object", 0x0421);
  w.addField(0x0001, "scale", "I");
  uint16_t fScale = w.f("Shape.scale:I");
  uint16_t oi = w.m("java/lang/Object.<init>:()V");
  {
    ByteBuf c;
    c.u1op(0x2a, 0xb7, oi);
    c.put({0x2a, 0x1b});
    c.op2u1(0xb5, fScale, 0xb1);
    w.addMethod(0x0001, "<init>", "(I)V", 2, 2, c);
  }
  w.addMethod(0x0401, "eval", "(I)I", 0, 0, {});
  return w.finish();
}

__attribute__((noinline, cold)) static std::vector<uint8_t> buildShapeSub(const std::string& nm, int32_t mul, int32_t add) {
  ClassWriter w(nm.c_str(), "Shape");
  uint16_t supInit = w.m("Shape.<init>:(I)V");
  uint16_t fScale = w.fref(nm.c_str(), "scale", "I");
  {
    ByteBuf c;
    c.put({0x2a, 0x1b});
    c.op2u1(0xb7, supInit, 0xb1);
    w.addMethod(0x0001, "<init>", "(I)V", 2, 2, c);
  }
  {  // eval(int x) { return this.scale * mul + x + add; }
    ByteBuf c;
    c.u1op(0x2a, 0xb4, fScale);
    c.put({0x10, (uint8_t)mul, 0x68, 0x1b, 0x60, 0x10, (uint8_t)add, 0x60, 0xac});
    w.addMethod(0x0001, "eval", "(I)I", 3, 2, c);
  }
  return w.finish();
}

// TreeNode class for GC stress test (BinaryTrees)
__attribute__((noinline, cold)) static std::vector<uint8_t> buildTreeNodeClass() {
  ClassWriter w("TreeNode");
  w.addField(0x0001, "left", "LTreeNode;");
  w.addField(0x0001, "right", "LTreeNode;");
  w.addField(0x0001, "item", "I");
  uint16_t fL = w.f("TreeNode.left:LTreeNode;");
  uint16_t fR = w.f("TreeNode.right:LTreeNode;");
  uint16_t fI = w.f("TreeNode.item:I");
  uint16_t oi = w.m("java/lang/Object.<init>:()V");
  uint16_t tnCls = w.addClass("TreeNode");
  uint16_t tnInit = w.m("TreeNode.<init>:(LTreeNode;LTreeNode;I)V");
  uint16_t mkRef = w.m("TreeNode.make:(II)LTreeNode;");
  uint16_t chkRef = w.m("TreeNode.check:()I");
  {
    ByteBuf c;
    c.u1op(0x2a, 0xb7, oi);
    c.put({0x2a, 0x2b});
    c.pf(fL);
    c.put({0x2a, 0x2c});
    c.pf(fR);
    c.put({0x2a, 0x1d});
    c.op2u1(0xb5, fI, 0xb1);
    w.addMethod(0x0001, "<init>", "(LTreeNode;LTreeNode;I)V", 2, 4, std::move(c.b));
  }
  {  // static TreeNode make(int item, int depth)
    ByteBuf c;
    c.u1(0x1b);
    size_t brLeaf = c.br(0x9e);  // ifle leaf
    c.op2u1(0xbb, tnCls, 0x59);
    c.put({0x1a, 0x05, 0x68, 0x04, 0x64, 0x1b, 0x04, 0x64});
    c.is(mkRef);
    c.put({0x1a, 0x05, 0x68, 0x1b, 0x04, 0x64});
    c.is(mkRef);
    c.u1op(0x1a, 0xb7, tnInit);
    c.u1(0xb0);
    c.patchBrHere(brLeaf);
    c.op2(0xbb, tnCls);
    c.put({0x59, 0x01, 0x01, 0x1a});
    c.op2u1(0xb7, tnInit, 0xb0);
    w.addMethod(0x0009, "make", "(II)LTreeNode;", 6, 2, std::move(c.b));
  }
  {  // int check()
    ByteBuf c;
    c.u1op(0x2a, 0xb4, fL);
    size_t brNull = c.br(0xc6);
    c.u1op(0x2a, 0xb4, fI);
    c.u1op(0x2a, 0xb4, fL);
    c.op2u1(0xb6, chkRef, 0x60);
    c.u1op(0x2a, 0xb4, fR);
    c.iv(chkRef);
    c.put({0x64, 0xac});
    c.patchBrHere(brNull);
    c.u1op(0x2a, 0xb4, fI);
    c.u1(0xac);
    w.addMethod(0x0001, "check", "()I", 3, 1, c);
  }
  return w.finish();
}

// Enum class Color { RED, GREEN, BLUE } for testing java/lang/Enum & array.clone()
__attribute__((noinline, cold)) static std::vector<uint8_t> buildColorEnumClass() {
  ClassWriter w("Color", "java/lang/Enum");
  w.addField(0x4019, "RED", "LColor;");
  w.addField(0x4019, "GREEN", "LColor;");
  w.addField(0x4019, "BLUE", "LColor;");
  w.addField(0x101a, "$VALUES", "[LColor;");
  uint16_t cCls = w.addClass("Color");
  uint16_t cInit = w.m("Color.<init>:(Ljava/lang/String;I)V");
  uint16_t eInit = w.m("java/lang/Enum.<init>:(Ljava/lang/String;I)V");
  uint16_t fRed = w.f("Color.RED:LColor;");
  uint16_t fGrn = w.f("Color.GREEN:LColor;");
  uint16_t fBlu = w.f("Color.BLUE:LColor;");
  uint16_t fVals = w.f("Color.$VALUES:[LColor;");
  uint16_t arrClone = w.m("[LColor;.clone:()Ljava/lang/Object;");
  uint16_t arrCls = w.addClass("[LColor;");
  uint16_t sRed = w.addString("RED"), sGrn = w.addString("GREEN"), sBlu = w.addString("BLUE");
  {
    ByteBuf c;
    c.put({0x2a, 0x2b, 0x1c});
    c.op2u1(0xb7, eInit, 0xb1);
    w.addMethod(0x0002, "<init>", "(Ljava/lang/String;I)V", 3, 3, std::move(c.b));
  }
  {
    ByteBuf c;
    c.op2(0xbb, cCls);
    c.u1op(0x59, 0x13, sRed);
    c.u1op(0x03, 0xb7, cInit);
    c.op2(0xb3, fRed);
    c.op2(0xbb, cCls);
    c.u1op(0x59, 0x13, sGrn);
    c.u1op(0x04, 0xb7, cInit);
    c.op2(0xb3, fGrn);
    c.op2(0xbb, cCls);
    c.u1op(0x59, 0x13, sBlu);
    c.u1op(0x05, 0xb7, cInit);
    c.op2(0xb3, fBlu);
    c.u1op(0x06, 0xbd, cCls);
    c.put({0x59, 0x03});
    c.op2(0xb2, fRed);
    c.put({0x53, 0x59, 0x04});
    c.op2(0xb2, fGrn);
    c.put({0x53, 0x59, 0x05});
    c.op2(0xb2, fBlu);
    c.u1op(0x53, 0xb3, fVals);
    c.u1(0xb1);
    w.addMethod(0x0008, "<clinit>", "()V", 5, 0, c);
  }
  {
    ByteBuf c;
    c.op2(0xb2, fVals);
    c.iv(arrClone);
    c.op2u1(0xc0, arrCls, 0xb0);
    w.addMethod(0x0009, "values", "()[LColor;", 2, 0, std::move(c.b));
  }
  return w.finish();
}

__attribute__((noinline, cold)) static std::vector<uint8_t> buildBenchClass() {
  ClassWriter w("Bench");
  uint16_t cv42 = w.addInt(42);
  w.addField(0x0019, "CONST_VAL", "I", cv42);
  w.addField(0x0009, "INIT_VAL", "I");
  uint16_t fConst = w.f("Bench.CONST_VAL:I");
  uint16_t fInit = w.f("Bench.INIT_VAL:I");

  uint16_t fibRef = w.m("Bench.fib:(I)I");
  uint16_t ptCls = w.addClass("Point");
  uint16_t ptInit = w.m("Point.<init>:(II)V");
  uint16_t ptStep = w.m("Point.step:(I)V");
  uint16_t ptX = w.f("Point.x:I"), ptY = w.f("Point.y:I");
  uint16_t halfConst = w.addDouble(0.5);

  uint16_t shapeCls = w.addClass("Shape");
  uint16_t shA = w.addClass("ShapeA"), shB = w.addClass("ShapeB"), shC = w.addClass("ShapeC");
  uint16_t shAInit = w.m("ShapeA.<init>:(I)V");
  uint16_t shBInit = w.m("ShapeB.<init>:(I)V");
  uint16_t shCInit = w.m("ShapeC.<init>:(I)V");
  uint16_t shEval = w.m("Shape.eval:(I)I");

  uint16_t sbCls = w.addClass("java/lang/StringBuilder");
  uint16_t sbInit = w.m("java/lang/StringBuilder.<init>:()V");
  uint16_t sbAppS = w.m("java/lang/StringBuilder.append:(Ljava/lang/String;)Ljava/lang/StringBuilder;");
  uint16_t sbAppI = w.m("java/lang/StringBuilder.append:(I)Ljava/lang/StringBuilder;");
  uint16_t sbToStr = w.m("java/lang/StringBuilder.toString:()Ljava/lang/String;");
  uint16_t strLen = w.m("java/lang/String.length:()I");
  uint16_t strEq = w.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
  uint16_t strHello = w.addString("val=");
  uint16_t strExpect = w.addString("val=123");
  uint16_t strNum = w.addString("456");
  uint16_t parseIntRef = w.m("java/lang/Integer.parseInt:(Ljava/lang/String;)I");
  uint16_t sqrtRef = w.m("java/lang/Math.sqrt:(D)D");
  uint16_t floorRef = w.m("java/lang/Math.floor:(D)D");
  uint16_t ceilRef = w.m("java/lang/Math.ceil:(D)D");
  uint16_t absIRef = w.m("java/lang/Math.abs:(I)I");
  uint16_t minIRef = w.m("java/lang/Math.min:(II)I");
  uint16_t maxIRef = w.m("java/lang/Math.max:(II)I");
  uint16_t maxDRef = w.m("java/lang/Math.max:(DD)D");
  uint16_t matCls = w.addClass("[[I");
  uint16_t fillBRef = w.m("java/util/Arrays.fill:([ZZ)V");
  uint16_t tnMake = w.m("TreeNode.make:(II)LTreeNode;");
  uint16_t tnCheck = w.m("TreeNode.check:()I");
  uint16_t reCls = w.addClass("java/lang/RuntimeException");
  uint16_t aeCls = w.addClass("java/lang/ArithmeticException");
  uint16_t reInit = w.m("java/lang/RuntimeException.<init>:(Ljava/lang/String;)V");
  uint16_t strBoom = w.addString("boom");
  uint16_t divHelperRef = w.m("Bench.divHelper:(II)I");

  // Bootstrap method for invokedynamic StringConcatFactory.makeConcatWithConstants
  uint16_t scfRef = w.m("java/lang/invoke/StringConcatFactory.makeConcatWithConstants:(Ljava/lang/invoke/MethodHandles$Lookup;Ljava/lang/String;Ljava/lang/invoke/MethodType;Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/invoke/CallSite;");
  uint16_t scfMh = w.addMethodHandle(6, scfRef);
  uint16_t recipeStr = w.addString("x=\x01,y=\x01");
  uint16_t bsmIdx = w.addBootstrapMethod(scfMh, {recipeStr});
  uint16_t indyConcat = w.addInvokeDynamic(bsmIdx, "makeConcatWithConstants", "(ILjava/lang/String;)Ljava/lang/String;");
  uint16_t strOk = w.addString("ok");
  uint16_t strIndyExpect = w.addString("x=7,y=ok");

  {  // <clinit>: INIT_VAL = CONST_VAL + 58 (= 100)
    ByteBuf c;
    c.op2(0xb2, fConst);
    c.put({0x10, 58, 0x60});
    c.op2u1(0xb3, fInit, 0xb1);
    w.addMethod(0x0008, "<clinit>", "()V", 2, 0, c);
  }
  {  // (a) fib(int n)
    ByteBuf c;
    c.put({0x1a, 0x05});
    size_t br = c.br(0xa2);
    c.put({0x1a, 0xac});
    c.patchBrHere(br);
    c.put({0x1a, 0x04, 0x64});
    c.is(fibRef);
    c.put({0x1a, 0x05, 0x64});
    c.is(fibRef);
    c.put({0x60, 0xac});
    w.addMethod(0x0009, "fib", "(I)I", 4, 1, c);
  }
  {  // (b) sieve(int n)
    ByteBuf c;
    c.put({0x1a, 0x04, 0x60, 0xbc, 8, 0x4c, 0x05, 0x3d});
    size_t l1 = c.b.size();
    c.put({0x1c, 0x1c, 0x68, 0x1a});
    size_t br1 = c.br(0xa3);
    c.put({0x2b, 0x1c, 0x33});
    size_t brS = c.br(0x9a);
    c.put({0x1c, 0x1c, 0x68, 0x3e});
    size_t l2 = c.b.size();
    c.put({0x1d, 0x1a});
    size_t br2 = c.br(0xa3);
    c.put({0x2b, 0x1d, 0x04, 0x54, 0x1d, 0x1c, 0x60, 0x3e});
    c.patchBr(c.br(0xa7), l2);
    c.patchBrHere(br2);
    c.patchBrHere(brS);
    c.put({0x84, 2, 1});
    c.patchBr(c.br(0xa7), l1);
    c.patchBrHere(br1);
    c.put({0x03, 0x36, 4, 0x05, 0x3d});
    size_t l3 = c.b.size();
    c.put({0x1c, 0x1a});
    size_t br3 = c.br(0xa3);
    c.put({0x2b, 0x1c, 0x33});
    size_t brC = c.br(0x9a);
    c.put({0x84, 4, 1});
    c.patchBrHere(brC);
    c.put({0x84, 2, 1});
    c.patchBr(c.br(0xa7), l3);
    c.patchBrHere(br3);
    c.put({0x15, 4, 0xac});
    w.addMethod(0x0009, "sieve", "(I)I", 4, 5, c);
  }
  {  // (c) dot(double[] a, double[] b, int n)
    ByteBuf c;
    c.put({0x0e, 0x4a, 0x03, 0x36, 5});
    size_t lp = c.b.size();
    c.put({0x15, 5, 0x1c});
    size_t br = c.br(0xa2);
    c.put({0x29, 0x2a, 0x15, 5, 0x31, 0x2b, 0x15, 5, 0x31, 0x6b, 0x63, 0x4a, 0x84, 5, 1});
    c.patchBr(c.br(0xa7), lp);
    c.patchBrHere(br);
    c.put({0x29, 0xaf});
    w.addMethod(0x0009, "dot", "([D[DI)D", 6, 6, c);
  }
  {  // (d) walk(int n)
    ByteBuf c;
    c.op2(0xbb, ptCls);
    c.put({0x59, 0x04, 0x05});
    c.isp(ptInit);
    c.put({0x4c, 0x03, 0x3d});
    size_t lp = c.b.size();
    c.put({0x1c, 0x1a});
    size_t br = c.br(0xa2);
    c.put({0x2b, 0x1c});
    c.iv(ptStep);
    c.put({0x84, 2, 1});
    c.patchBr(c.br(0xa7), lp);
    c.patchBrHere(br);
    c.u1op(0x2b, 0xb4, ptX);
    c.put({0x10, 31, 0x68, 0x2b});
    c.gf(ptY);
    c.put({0x60, 0xac});
    w.addMethod(0x0009, "walk", "(I)I", 4, 3, c);
  }
  {  // (e) arithTest(int x)
    ByteBuf c;
    c.put({0x1a, 0x85, 0x1a, 0x85, 0x69, 0x0a, 0x61, 0x8a});
    c.op2(0x14, halfConst);
    c.put({0x6b, 0x8e, 0x1a, 0x05, 0x7c, 0x82, 0x10, 7, 0x70, 0xac});
    w.addMethod(0x0009, "arithTest", "(I)I", 6, 1, c);
  }
  {  // (f) polyTest(int n): Shape[] anewarray + 3 subclasses invokevirtual PIC + instanceof + checkcast
    ByteBuf c;
    c.u1op(0x06, 0xbd, shapeCls);
    c.u1(0x4c);  // loc1 = new Shape[3]
    c.put({0x2b, 0x03});
    c.op2(0xbb, shA);
    c.put({0x59, 0x05});
    c.op2u1(0xb7, shAInit, 0x53);  // arr[0] = new ShapeA(2)
    c.put({0x2b, 0x04});
    c.op2(0xbb, shB);
    c.put({0x59, 0x06});
    c.op2u1(0xb7, shBInit, 0x53);  // arr[1] = new ShapeB(3)
    c.put({0x2b, 0x05});
    c.op2(0xbb, shC);
    c.put({0x59, 0x07});
    c.op2u1(0xb7, shCInit, 0x53);  // arr[2] = new ShapeC(4)
    // Verify instanceof & checkcast: (arr[0] instanceof ShapeA) + (arr[1] instanceof ShapeA) + ((ShapeB)arr[1]).eval(1)
    c.put({0x2b, 0x03, 0x32});
    c.op2(0xc1, shA);  // 1
    c.put({0x2b, 0x04, 0x32});
    c.op2(0xc1, shA);  // 0
    c.u1(0x60);
    c.put({0x2b, 0x04, 0x32});
    c.op2(0xc0, shB);
    c.u1op(0x04, 0xb6, shEval);
    c.put({0x60, 0x3d});  // loc2 = sum
    c.put({0x03, 0x3e});  // loc3 = i = 0
    size_t lp = c.b.size();
    c.put({0x1d, 0x1a});
    size_t br = c.br(0xa2);
    c.put({0x1c, 0x2b, 0x1d, 0x06, 0x70, 0x32, 0x1d});
    c.iv(shEval);
    c.put({0x60, 0x3d, 0x84, 3, 1});
    c.patchBr(c.br(0xa7), lp);
    c.patchBrHere(br);
    c.put({0x1c, 0xac});
    w.addMethod(0x0009, "polyTest", "(I)I", 6, 4, c);
  }
  {  // (g) featureTest(): clinit + StringBuilder + invokedynamic + Math + Arrays.fill + Integer.parseInt
    ByteBuf c;
    c.op2(0xb2, fInit);  // 100
    // StringBuilder: "val=" + 123 equals "val=123" -> +1, length -> +7
    c.newObj(sbCls, sbInit);
    c.ldc(strHello);
    c.iv(sbAppS);
    c.put({0x10, 123});
    c.iv(sbAppI);
    c.iv(sbToStr);
    c.u1op(0x59, 0x13, strExpect);
    c.iv(strEq);
    c.u1op(0x5f, 0xb6, strLen);
    c.put({0x60, 0x60});  // + 8
    // invokedynamic: "x=" + 7 + ",y=" + "ok" equals "x=7,y=ok" -> +1
    c.put({0x10, 7});
    c.ldc(strOk);
    c.op2u1(0xba, indyConcat, 0);
    c.u1op(0, 0x13, strIndyExpect);
    c.op2u1(0xb6, strEq, 0x60);  // + 1
    // Integer.parseInt("456") -> +456
    c.ldc(strNum);
    c.op2u1(0xb8, parseIntRef, 0x60);
    // Math: (int)(floor(sqrt(81.0)) + ceil(2.1) + max(3.5, 5.5)) + abs(-11) = 9 + 3 + 5 + 11 = 28
    c.put({0x10, 81, 0x87});
    c.is(sqrtRef);
    c.op2u1(0xb8, floorRef, 0x8e);
    c.u1(0x60);
    c.op2(0x14, w.addDouble(2.1));
    c.op2u1(0xb8, ceilRef, 0x8e);
    c.u1(0x60);
    c.op2(0x14, w.addDouble(3.5));
    c.op2(0x14, w.addDouble(5.5));
    c.op2u1(0xb8, maxDRef, 0x8e);
    c.u1(0x60);
    c.put({0x10, (uint8_t)-11});
    c.op2u1(0xb8, absIRef, 0x60);
    // Arrays.fill(boolean[10], true) -> arr[9] == 1 -> +1
    c.put({0x10, 10, 0xbc, 4, 0x59, 0x04});
    c.is(fillBRef);
    c.put({0x10, 9, 0x33, 0x60});
    // Math.min(8, 3) + Math.max(4, 9) = 3 + 9 = 12
    c.put({0x10, 8, 0x06});
    c.op2u1(0xb8, minIRef, 0x60);
    c.put({0x07, 0x10, 9});
    c.op2u1(0xb8, maxIRef, 0x60);
    // multianewarray int[2][3]: m[1][2] = 5 -> +5
    c.put({0x05, 0x06, 0xc5});
    c.u2(matCls);
    c.put({2, 0x59, 0x04, 0x32, 0x05, 0x08, 0x4f, 0x04, 0x32, 0x05, 0x2e, 0x60, 0xac});
    w.addMethod(0x0009, "featureTest", "()I", 8, 1, c);
  }
  {  // (h) divHelper(int a, int b) -> JITted callee that throws ArithmeticException on b==0
    ByteBuf c;
    c.put({0x1a, 0x1b, 0x6c, 0xac});
    w.addMethod(0x0009, "divHelper", "(II)I", 2, 2, c);
  }
  {  // (i) tryCatchTest(): catches ArithmeticException thrown from JITted divHelper + explicit athrow RuntimeException
    ByteBuf c;
    c.put({0x03, 0x3b});  // loc0 = acc = 0
    // try { divHelper(10, 0); } catch (ArithmeticException e) { acc += 17; }
    uint16_t t1Start = (uint16_t)c.b.size();
    c.put({0x10, 10, 0x03});
    c.op2u1(0xb8, divHelperRef, 0x57);
    uint16_t t1End = (uint16_t)c.b.size();
    size_t skip1 = c.br(0xa7);
    uint16_t h1Pc = (uint16_t)c.b.size();
    c.put({0x57, 0x84, 0, 17});
    c.patchBrHere(skip1);
    // try { throw new RuntimeException("boom"); } catch (RuntimeException e) { acc += 25; }
    uint16_t t2Start = (uint16_t)c.b.size();
    c.op2(0xbb, reCls);
    c.u1op(0x59, 0x13, strBoom);
    c.op2u1(0xb7, reInit, 0xbf);
    uint16_t t2End = (uint16_t)c.b.size();
    uint16_t h2Pc = (uint16_t)c.b.size();
    c.put({0x57, 0x84, 0, 25, 0x1a, 0xac});
    w.addMethod(0x0009, "tryCatchTest", "()I", 4, 1, std::move(c.b),
                {{t1Start, t1End, h1Pc, aeCls}, {t2Start, t2End, h2Pc, reCls}});
  }
  {  // (j) gcStress(int iters): allocates many depth-10 TreeNodes across GC cycles and returns sum of checks
    ByteBuf c;
    c.put({0x03, 0x3c, 0x03, 0x3d});  // loc1=sum=0, loc2=i=0
    size_t lp = c.b.size();
    c.put({0x1c, 0x1a});
    size_t br = c.br(0xa2);
    c.put({0x1b, 0x1c, 0x10, 10});
    c.is(tnMake);
    c.iv(tnCheck);
    c.put({0x60, 0x3c, 0x84, 2, 1});
    c.patchBr(c.br(0xa7), lp);
    c.patchBrHere(br);
    c.put({0x1b, 0xac});
    w.addMethod(0x0009, "gcStress", "(I)I", 4, 3, c);
  }
  {  // (k) lambdaBody(int cap, int x) { return cap * x + 1; }
    ByteBuf c;
    c.put({0x1a, 0x1b, 0x68, 0x04, 0x60, 0xac});
    w.addMethod(0x000a, "lambdaBody", "(II)I", 2, 2, c);
  }
  {  // (l) round2Test(): LambdaMetafactory + ArrayList + Iterator + HashMap + HashSet + Arrays.sort + Enum + String + Random
    uint16_t lmfRef = w.m("java/lang/invoke/LambdaMetafactory.metafactory:(Ljava/lang/invoke/MethodHandles$Lookup;Ljava/lang/String;Ljava/lang/invoke/MethodType;Ljava/lang/invoke/MethodType;Ljava/lang/invoke/MethodHandle;Ljava/lang/invoke/MethodType;)Ljava/lang/invoke/CallSite;");
    uint16_t lmfMh = w.addMethodHandle(6, lmfRef);
    uint16_t lamTargetRef = w.m("Bench.lambdaBody:(II)I");
    uint16_t lamTargetMh = w.addMethodHandle(6, lamTargetRef);
    uint16_t samMt = w.addMethodType("(I)I");
    uint16_t lmfBsm = w.addBootstrapMethod(lmfMh, {samMt, lamTargetMh, samMt});
    uint16_t indyLam = w.addInvokeDynamic(lmfBsm, "applyAsInt", "(I)Ljava/util/function/IntUnaryOperator;");
    uint16_t applyRef = w.im("java/util/function/IntUnaryOperator.applyAsInt:(I)I");

    uint16_t alCls = w.addClass("java/util/ArrayList");
    uint16_t alInit = w.m("java/util/ArrayList.<init>:()V");
    uint16_t alAdd = w.m("java/util/ArrayList.add:(Ljava/lang/Object;)Z");
    uint16_t alItr = w.m("java/util/ArrayList.iterator:()Ljava/util/Iterator;");
    uint16_t itrHas = w.im("java/util/Iterator.hasNext:()Z");
    uint16_t itrNext = w.im("java/util/Iterator.next:()Ljava/lang/Object;");
    uint16_t intCls = w.addClass("java/lang/Integer");
    uint16_t intBox = w.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t intUnbox = w.m("java/lang/Integer.intValue:()I");

    uint16_t hmCls = w.addClass("java/util/HashMap");
    uint16_t hmInit = w.m("java/util/HashMap.<init>:()V");
    uint16_t hmPut = w.m("java/util/HashMap.put:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t hmGet = w.m("java/util/HashMap.get:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t hsCls = w.addClass("java/util/HashSet");
    uint16_t hsInit = w.m("java/util/HashSet.<init>:()V");
    uint16_t hsAdd = w.m("java/util/HashSet.add:(Ljava/lang/Object;)Z");
    uint16_t hsSize = w.m("java/util/HashSet.size:()I");
    uint16_t sortI = w.m("java/util/Arrays.sort:([I)V");
    uint16_t colVals = w.m("Color.values:()[LColor;");
    uint16_t enumOrd = w.m("java/lang/Enum.ordinal:()I");
    uint16_t sKey = w.addString("k1");
    uint16_t sDirty = w.addString("  hi,rivr  ");
    uint16_t sComma = w.addString(",");
    uint16_t sTrim = w.m("java/lang/String.trim:()Ljava/lang/String;");
    uint16_t sSplit = w.m("java/lang/String.split:(Ljava/lang/String;)[Ljava/lang/String;");

    ByteBuf c;
    // loc0 = acc = 0
    c.put({0x03, 0x3b});
    // 1. Capturing lambda: fn = x -> 3 * x + 1; acc += fn.applyAsInt(10) (= 31)
    c.u1op(0x06, 0xba, indyLam);
    c.put({0, 0, 0x10, 10});
    c.op2(0xb9, applyRef);
    c.put({2, 0, 0x1a, 0x60, 0x3b});
    // 2. ArrayList + Iterator: [10, 20] -> sum = 30
    c.newObj(alCls, alInit);
    c.u1(0x4c);  // loc1 = list
    c.put({0x2b, 0x10, 10});
    c.is(intBox);
    c.iv(alAdd);
    c.put({0x57, 0x2b, 0x10, 20});
    c.is(intBox);
    c.iv(alAdd);
    c.put({0x57, 0x2b});
    c.op2u1(0xb6, alItr, 0x4d);  // loc2 = itr
    size_t lp = c.b.size();
    c.u1op(0x2c, 0xb9, itrHas);
    c.put({1, 0});
    size_t brEnd = c.br(0x99);
    c.put({0x1a, 0x2c});
    c.op2(0xb9, itrNext);
    c.put({1, 0});
    c.op2(0xc0, intCls);
    c.iv(intUnbox);
    c.put({0x60, 0x3b});
    c.patchBr(c.br(0xa7), lp);
    c.patchBrHere(brEnd);
    // 3. HashMap: put("k1", 40) -> get("k1") = 40
    c.newObj(hmCls, hmInit);
    c.u1(0x4e);  // loc3 = map
    c.u1op(0x2d, 0x13, sKey);
    c.put({0x10, 40});
    c.is(intBox);
    c.iv(hmPut);
    c.put({0x57, 0x1a, 0x2d});
    c.ldc(sKey);
    c.iv(hmGet);
    c.op2(0xc0, intCls);
    c.iv(intUnbox);
    c.put({0x60, 0x3b});
    // 4. HashSet: add(1), add(1), add(2) -> size = 2
    c.newObj(hsCls, hsInit);
    c.put({0x59, 0x04});
    c.is(intBox);
    c.iv(hsAdd);
    c.put({0x57, 0x59, 0x04});
    c.is(intBox);
    c.iv(hsAdd);
    c.put({0x57, 0x59, 0x05});
    c.is(intBox);
    c.iv(hsAdd);
    c.u1op(0x57, 0xb6, hsSize);
    c.put({0x1a, 0x60, 0x3b});
    // 5. Arrays.sort([9, 2, 5]) -> a[0] = 2
    c.put({0x06, 0xbc, 10, 0x59, 0x03, 0x10, 9, 0x4f, 0x59, 0x04, 0x05, 0x4f, 0x59, 0x05, 0x08, 0x4f, 0x59});
    c.is(sortI);
    c.put({0x03, 0x2e, 0x1a, 0x60, 0x3b});
    // 6. Enum Color.values()[2].ordinal() = 2
    c.is(colVals);
    c.put({0x05, 0x32});
    c.iv(enumOrd);
    c.put({0x1a, 0x60, 0x3b});
    // 7. String trim + split: "  hi,rivr  ".trim().split(",")[1].length() = 4
    c.ldc(sDirty);
    c.iv(sTrim);
    c.ldc(sComma);
    c.iv(sSplit);
    c.put({0x04, 0x32});
    c.iv(strLen);
    c.put({0x1a, 0x60, 0xac});
    // Total = 31 + 30 + 40 + 2 + 2 + 2 + 4 = 111
    w.addMethod(0x0009, "round2Test", "()I", 8, 5, c);
  }
  return w.finish();
}

// --- Self-Test Helpers: Minimal ZIP/DEFLATE Writer & Core Feature Tests ---

__attribute__((cold)) static uint32_t revBits(uint32_t v, int n) {
  uint32_t r = 0;
  for (int i = 0; i < n; i++) {
    r = (r << 1) | (v & 1u);
    v >>= 1;
  }
  return r;
}

struct BitWriter {
  std::vector<uint8_t> out;
  uint32_t buf = 0;
  int cnt = 0;
  void writeBits(uint32_t v, int n) {
    buf |= v << cnt;
    cnt += n;
    while (cnt >= 8) {
      out.push_back((uint8_t)(buf & 0xffu));
      buf >>= 8;
      cnt -= 8;
    }
  }
  void flush() {
    if (cnt > 0) {
      out.push_back((uint8_t)(buf & 0xffu));
      buf = 0;
      cnt = 0;
    }
  }
};

// RFC 1951 fixed Huffman DEFLATE encoder (literals + simple LZ77 backrefs) for self-test JARs.
__attribute__((noinline, cold)) static std::vector<uint8_t> deflateFixed(const uint8_t* data, size_t len) {
  BitWriter bw;
  bw.writeBits(1, 1);  // BFINAL=1
  bw.writeBits(1, 2);  // BTYPE=01 (fixed Huffman)
  auto emitLit = [&](uint32_t sym) {
    if (sym <= 143)
      bw.writeBits(revBits(0x30u + sym, 8), 8);
    else if (sym <= 255)
      bw.writeBits(revBits(0x190u + (sym - 144), 9), 9);
    else if (sym <= 279)
      bw.writeBits(revBits(sym - 256, 7), 7);
    else
      bw.writeBits(revBits(0xc0u + (sym - 280), 8), 8);
  };
  for (size_t i = 0; i < len;) {
    // Look for a short repeat match (dist 1..4, len 3..10) to exercise LZ77 backrefs too.
    size_t bestLen = 0, bestDist = 0;
    for (size_t d = 1; d <= 4 && d <= i; d++) {
      size_t ml = 0;
      while (ml < 10 && i + ml < len && data[i + ml] == data[i + ml - d])
        ml++;
      if (ml >= 3 && ml > bestLen) {
        bestLen = ml;
        bestDist = d;
      }
    }
    if (bestLen >= 3) {
      emitLit(257u + (uint32_t)(bestLen - 3));
      bw.writeBits(revBits((uint32_t)(bestDist - 1), 5), 5);
      i += bestLen;
    } else {
      emitLit(data[i++]);
    }
  }
  emitLit(256);  // EOB
  bw.flush();
  return bw.out;
}

// RFC 1951 dynamic Huffman DEFLATE encoder (BTYPE=10, 9-bit flat tree for 0..256) for self-test JARs.
__attribute__((noinline, cold)) static std::vector<uint8_t> deflateDynamic(const uint8_t* data, size_t len) {
  BitWriter bw;
  bw.writeBits(1, 1);  // BFINAL=1
  bw.writeBits(2, 2);  // BTYPE=10 (dynamic Huffman)
  // HLIT = 257 (codes 0..256, all length 9 -> 257 * 2^-9 < 1, valid Kraft inequality, wait: must sum to 1?
  // Exact Kraft sum = 1: symbols 0..254 have len 8 (255/256), symbols 255 and 256 have len 9 (2/512 = 1/256) => sum = 1!).
  bw.writeBits(0, 5);   // HLIT = 257 - 257 = 0
  bw.writeBits(0, 5);   // HDIST = 1 - 1 = 0
  bw.writeBits(15, 4);  // HCLEN = 19 - 4 = 15
  // Code-length alphabet order: {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15}
  // Assign 2-bit codes to symbols 8 (code 00), 9 (code 01), 16 (code 10), 1 (code 11) -> Kraft sum = 4/4 = 1!
  uint8_t clLen[19] = {};
  clLen[0] = 2;   // sym 16 -> code 00 (wait: canonical assigns shortest symbols first: 1->00, 8->01, 9->10, 16->11)
  clLen[4] = 2;   // sym 8
  clLen[6] = 2;   // sym 9
  clLen[17] = 2;  // sym 1 (for dist[0]=1)
  for (int i = 0; i < 19; i++)
    bw.writeBits(clLen[i], 3);
  // Canonical 2-bit codes for sorted symbols {1, 8, 9, 16}: 1=00, 8=01, 9=10, 16=11
  auto emitCl = [&](uint32_t code2) { bw.writeBits(revBits(code2, 2), 2); };
  // Emit 255 copies of length 8: one '8' + 42 * (rep 6) + 1 * (rep 2? min is 3) -> 1 + 42*6 = 253, then two more '8' = 255!
  emitCl(1);  // sym 8 (count=1)
  for (int r = 0; r < 42; r++) {
    emitCl(3);           // sym 16 (repeat prev)
    bw.writeBits(3, 2);  // 3 + 3 = 6 copies
  }
  emitCl(1);  // sym 8 (count=254)
  emitCl(1);  // sym 8 (count=255, syms 0..254)
  emitCl(2);  // sym 9 (sym 255)
  emitCl(2);  // sym 9 (sym 256 = EOB)
  emitCl(0);  // sym 1 (dist[0] = 1)
  // Now emit data using canonical lit codes: 0..254 are 8-bit 0..254, 255 is 9-bit 510, 256 is 9-bit 511.
  for (size_t i = 0; i < len; i++) {
    uint32_t b = data[i];
    if (b < 255)
      bw.writeBits(revBits(b, 8), 8);
    else
      bw.writeBits(revBits(510u, 9), 9);
  }
  bw.writeBits(revBits(511u, 9), 9);  // EOB
  bw.flush();
  return bw.out;
}

struct ZipBuildEntry {
  std::string name;
  std::vector<uint8_t> raw;
  uint16_t method;  // 0=STORED, 8=DEFLATE (fixed), 9=DEFLATE (dynamic)
};

__attribute__((noinline, cold)) static bool writeZipFile(const std::string& path, const std::vector<ZipBuildEntry>& items) {
  std::vector<uint8_t> out;
  auto wr16 = [&](uint16_t v) {
    out.push_back((uint8_t)(v & 0xff));
    out.push_back((uint8_t)(v >> 8));
  };
  auto wr32 = [&](uint32_t v) {
    wr16((uint16_t)(v & 0xffff));
    wr16((uint16_t)(v >> 16));
  };
  struct CdInfo {
    std::string name;
    uint16_t method;
    uint32_t crc, compSz, uncompSz, localOff;
  };
  std::vector<CdInfo> cds;
  for (const auto& it : items) {
    uint32_t crc = flate::crc32(0, it.raw.data(), it.raw.size());
    std::vector<uint8_t> comp;
    uint16_t zipMethod = it.method == 0 ? 0 : 8;
    if (it.method == 0)
      comp = it.raw;
    else if (it.method == 8)
      comp = deflateFixed(it.raw.data(), it.raw.size());
    else
      comp = deflateDynamic(it.raw.data(), it.raw.size());
    uint32_t off = (uint32_t)out.size();
    wr32(0x04034b50u);
    wr16(20);
    wr16(0);
    wr16(zipMethod);
    wr16(0);
    wr16(0);
    wr32(crc);
    wr32((uint32_t)comp.size());
    wr32((uint32_t)it.raw.size());
    wr16((uint16_t)it.name.size());
    wr16(0);
    out.insert(out.end(), it.name.begin(), it.name.end());
    out.insert(out.end(), comp.begin(), comp.end());
    cds.push_back({it.name, zipMethod, crc, (uint32_t)comp.size(), (uint32_t)it.raw.size(), off});
  }
  uint32_t cdStart = (uint32_t)out.size();
  for (const auto& cd : cds) {
    wr32(0x02014b50u);
    wr16(20);
    wr16(20);
    wr16(0);
    wr16(cd.method);
    wr16(0);
    wr16(0);
    wr32(cd.crc);
    wr32(cd.compSz);
    wr32(cd.uncompSz);
    wr16((uint16_t)cd.name.size());
    wr16(0);
    wr16(0);
    wr16(0);
    wr16(0);
    wr32(0);
    wr32(cd.localOff);
    out.insert(out.end(), cd.name.begin(), cd.name.end());
  }
  uint32_t cdSize = (uint32_t)out.size() - cdStart;
  wr32(0x06054b50u);
  wr16(0);
  wr16(0);
  wr16((uint16_t)cds.size());
  wr16((uint16_t)cds.size());
  wr32(cdSize);
  wr32(cdStart);
  wr16(0);
  FILE* f = fopen(path.c_str(), "wb");
  if (!f)
    return false;
  bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
  fclose(f);
  return ok;
}

static int runJarTarget(const std::string& jarPath, const std::vector<std::string>& extraClassPaths,
                        const std::vector<std::string>& cliArgs, bool useJit, bool verifyIr, bool dumpIr, bool lazyJit);

// Text of class files, streams and character sets; the results are those of OpenJDK
static int runJvmTextTests() {
  const auto hex = [](const auto& bytes) {
    std::string out;
    char b[3];
    for (auto c : bytes)
      snprintf(b, sizeof b, "%02x", (uint8_t)c), out += b;
    return out;
  };
  const auto bytes = [&](std::string_view s) { return charsetDecodeBytesToUtf8("UTF-8", (const uint8_t*)s.data(), s.size()); };
  const std::string smile = "\xf0\x9f\x98\x80x", halves = "\xed\xa0\xbd\xed\xb8\x80x", nul("\0z", 2);
  const struct {
    const char* what;
    std::string got, want;
  } cases[] = {
      {"constant beyond U+FFFF", jvmFromModifiedUtf8(halves), smile},
      {"constant with U+0000", jvmFromModifiedUtf8("\xc0\x80z"), nul},
      {"writeUTF", hex(encodeModifiedUtf8(smile + nul)), "eda0bdedb88078c0807a"},
      {"UTF-16LE", hex(charsetEncodeBytes("UTF-16LE", smile)), "3dd800de7800"},
      {"US-ASCII", hex(charsetEncodeBytes("US-ASCII", smile)), "3f78"},
      {"ISO-8859-1", hex(charsetEncodeBytes("ISO-8859-1", "\xc3\xa9\xe2\x82\xac")), "e93f"},
      {"lone half", hex(charsetEncodeBytes("UTF-8", "\xed\xa0\xbdx")), "3f78"},
      {"damaged byte", hex(bytes("a\xff""b")), "61efbfbd62"},
      {"cut character", hex(bytes("\xe2\x82""a")), "efbfbd61"},
      {"longer than needed", hex(bytes("\xc1\xb1")), "efbfbdefbfbd"},
  };
  for (const auto& c : cases)
    if (c.got != c.want)
      return fprintf(stderr, "FAIL JVM text, %s: %s\n", c.what, hex(c.got).c_str()), 1;
  return 0;
}

__attribute__((noinline, cold)) static int runCoreFeatureTests(bool verifyIr, bool dumpIr = false) {
  // 1. Test JAR (STORED + DEFLATE fixed + DEFLATE dynamic + MANIFEST.MF + -jar & -cp).
  {
    ClassWriter wh("JarHelper");
    {
      ByteBuf c;
      c.put({0x1a, 0x10, 10, 0x68, 0x05, 0x60, 0xac});  // x * 10 + 2
      wh.addMethod(0x0009, "calc", "(I)I", 2, 1, c);
    }
    auto helperBytes = wh.finish();

    ClassWriter wa("JarApp");
    wa.addField(0x0009, "RESULT", "I");
    uint16_t fRes = wa.f("JarApp.RESULT:I");
    uint16_t hCalc = wa.m("JarHelper.calc:(I)I");
    {
      ByteBuf c;
      c.u1(0x07);  // 4
      c.is(hCalc);
      c.op2u1(0xb3, fRes, 0xb1);
      wa.addMethod(0x0009, "main", "([Ljava/lang/String;)V", 2, 1, std::move(c.b));
    }
    {
      ByteBuf c;
      c.u1op(0x07, 0xb8, hCalc);
      c.u1(0xac);
      wa.addMethod(0x0009, "getVal", "()I", 2, 0, c);
    }
    auto appBytes = wa.finish();
    std::string mf = "Manifest-Version: 1.0\r\nMain-Class: JarApp\r\n";
    std::vector<uint8_t> mfBytes(mf.begin(), mf.end());

    std::string jarPath = "tmp/jvm_self_test.jar";
    mkdir("tmp", 0755);
    if (!writeZipFile(jarPath, {{"META-INF/MANIFEST.MF", mfBytes, 0},
                                {"JarHelper.class", helperBytes, 8},
                                {"JarApp.class", appBytes, 9}}))
      return fprintf(stderr, "FAIL jar: failed to write %s\n", jarPath.c_str()), 1;

    // Test loading via -cp jar and running both interp & JIT.
    {
      JvmRuntime rt;
      initRuntimeStreams(rt);
      rt.addClassPath(jarPath);
      JClass* ac = rt.resolveClass("JarApp");
      if (!ac)
        return unlink(jarPath.c_str()), fprintf(stderr, "FAIL jar: resolveClass JarApp\n"), 1;
      rt.loadTransitive();
      JvmJit jit;
      if (!jit.compile(rt, verifyIr, false))
        return unlink(jarPath.c_str()), 1;
      JMethod* mGet = rt.findMethod(ac, "getVal", "()I");
      int32_t jv = (int32_t)((intptr_t (*)())mGet->jitFn)();
      if (jv != 42)
        return unlink(jarPath.c_str()), fprintf(stderr, "FAIL jar -cp: got %d expected 42\n", jv), 1;
      gHeap.freeAll();
    }
    // Test executing via -jar path (reads META-INF/MANIFEST.MF Main-Class).
    int rc = runJarTarget(jarPath, {}, {}, true, verifyIr, false);
    unlink(jarPath.c_str());
    if (rc != 0)
      return fprintf(stderr, "FAIL -jar execution\n"), 1;
  }

  // 2. Test Reflection + LineNumberTable Stack Traces + IO + Expanded JDK Collections/BigInteger/Regex.
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);

    // Build ReflDemo class with SourceFile="ReflDemo.java" and LineNumberTable!
    ClassWriter wr("ReflDemo");
    wr.setSourceFile("ReflDemo.java");
    wr.addField(0x0001, "secret", "I");
    uint16_t oi = wr.m("java/lang/Object.<init>:()V");
    uint16_t reCls = wr.addClass("java/lang/RuntimeException");
    uint16_t reInit = wr.m("java/lang/RuntimeException.<init>:(Ljava/lang/String;)V");
    uint16_t sMsg = wr.addString("trace-test");
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb7, oi);
      c.u1(0xb1);
      wr.addMethod(0x0001, "<init>", "()V", 2, 1, std::move(c.b), {}, {{0, 10}});
    }
    {
      ByteBuf c;
      c.put({0x1b, 0x1c, 0x60, 0xac});
      wr.addMethod(0x0001, "add", "(II)I", 2, 3, std::move(c.b), {}, {{0, 20}});
    }
    {  // static void boom() { throw new RuntimeException("trace-test"); } at line 77
      ByteBuf c;
      c.op2(0xbb, reCls);
      c.u1op(0x59, 0x13, sMsg);
      c.op2u1(0xb7, reInit, 0xbf);
      wr.addMethod(0x0009, "boom", "()V", 3, 0, std::move(c.b), {}, {{0, 77}});
    }
    uint16_t boomRef = wr.m("ReflDemo.boom:()V");
    uint16_t getStRef = wr.m("java/lang/Throwable.getStackTrace:()[Ljava/lang/StackTraceElement;");
    uint16_t steToStr = wr.m("java/lang/StackTraceElement.toString:()Ljava/lang/String;");
    uint16_t nfeCls = wr.addClass("java/lang/NumberFormatException");
    uint16_t parseRef = wr.m("java/lang/Integer.parseInt:(Ljava/lang/String;)I");
    {  // static int safeParse(String s) { int r=0; try { r=Integer.parseInt(s); } catch(NumberFormatException e){ r=7; } finally { r+=1; } return r; }
      ByteBuf c;
      c.put({0x03, 0x3c});  // loc1 = r = 0
      uint16_t tStart = (uint16_t)c.b.size();
      c.u1op(0x2a, 0xb8, parseRef);
      c.u1(0x3c);
      uint16_t tEnd = (uint16_t)c.b.size();
      c.put({0x84, 1, 1});  // finally normal
      size_t skip = c.br(0xa7);
      uint16_t cStart = (uint16_t)c.b.size();
      c.put({0x4d, 0x10, 7, 0x3c});  // catch NFE: r = 7
      uint16_t cEnd = (uint16_t)c.b.size();
      c.put({0x84, 1, 1});  // finally after catch
      size_t skip2 = c.br(0xa7);
      uint16_t fAny = (uint16_t)c.b.size();
      c.put({0x4e, 0x84, 1, 1, 0x2d, 0xbf});  // finally-any: r += 1; athrow
      size_t retPc = c.b.size();
      c.put({0x1b, 0xac});
      c.patchBr(skip, retPc);
      c.patchBr(skip2, retPc);
      wr.addMethod(0x0009, "safeParse", "(Ljava/lang/String;)I", 3, 4, std::move(c.b),
                   {{tStart, tEnd, cStart, nfeCls}, {tStart, tEnd, fAny, 0}, {cStart, cEnd, fAny, 0}}, {{0, 50}});
    }
    {  // static String catchTrace() -> calls boom(), catches RuntimeException, returns e.getStackTrace()[0].toString()
      ByteBuf c;
      uint16_t ts = (uint16_t)c.b.size();
      c.is(boomRef);
      uint16_t te = (uint16_t)c.b.size();
      c.put({0x01, 0xb0});  // return null
      uint16_t hp = (uint16_t)c.b.size();
      c.iv(getStRef);
      c.put({0x03, 0x32});
      c.op2u1(0xb6, steToStr, 0xb0);
      wr.addMethod(0x0009, "catchTrace", "()Ljava/lang/String;", 3, 1, std::move(c.b), {{ts, te, hp, reCls}}, {{0, 88}});
    }
    if (!wr.loadInto(rt))
      return fprintf(stderr, "FAIL ReflDemo load\n"), 1;

    JvmJit jit;
    if (!jit.compile(rt, verifyIr, false))
      return 1;

    // 2a. Verify Reflection API: Class.forName, newInstance, Field.setInt/getInt, Method.invoke!
    void* clsObj = jvmClassForName(jvmNewString("ReflDemo", 8));
    JVal out;
    std::vector<char> emptyRaw;
    tryBuiltinCall(rt, "java/lang/Class", "newInstance", "()Ljava/lang/Object;", {JVal::ofRef(clsObj)}, emptyRaw, out);
    void* inst = out.p();
    tryBuiltinCall(rt, "java/lang/Class", "getDeclaredField", "(Ljava/lang/String;)Ljava/lang/reflect/Field;",
                   {JVal::ofRef(clsObj), JVal::ofRef(jvmNewString("secret", 6))}, {'L'}, out);
    void* fld = out.p();
    jvmReflectFieldSetInt(fld, inst, 99);
    if (jvmReflectFieldGetInt(fld, inst) != 99)
      return fprintf(stderr, "FAIL reflection Field.getInt/setInt\n"), 1;
    JHeader* ptArr = (JHeader*)jvmNewRefArray(rt.resolveArrayClass("[Ljava/lang/Class;"), 2);
    ((JHeader**)(ptArr + 1))[0] = jvmClassObj(rt.clsPrimInt);
    ((JHeader**)(ptArr + 1))[1] = jvmClassObj(rt.clsPrimInt);
    tryBuiltinCall(rt, "java/lang/Class", "getMethod", "(Ljava/lang/String;[Ljava/lang/Class;)Ljava/lang/reflect/Method;",
                   {JVal::ofRef(clsObj), JVal::ofRef(jvmNewString("add", 3)), JVal::ofRef(ptArr)}, {'L', '['}, out);
    void* mObj = out.p();
    JHeader* invokeArgs = (JHeader*)jvmNewRefArray(rt.resolveArrayClass("[Ljava/lang/Object;"), 2);
    ((void**)(invokeArgs + 1))[0] = jvmBoxInt(19);
    ((void**)(invokeArgs + 1))[1] = jvmBoxInt(23);
    void* invRes = jvmReflectMethodInvoke(mObj, inst, invokeArgs);
    if (jvmUnboxInt(invRes) != 42)
      return fprintf(stderr, "FAIL reflection Method.invoke: got %d\n", jvmUnboxInt(invRes)), 1;

    // 2b. Verify LineNumberTable stack trace in BOTH interpreter and JIT!
    JClass* rdc = rt.findClass("ReflDemo");
    JMethod* mTrace = rt.findMethod(rdc, "catchTrace", "()Ljava/lang/String;");
    if (!mTrace->jitFn)
      return fprintf(stderr, "FAIL JIT try/catch: ReflDemo.catchTrace was not JIT-compiled!\n"), 1;
    void* jTr = ((void* (*)())mTrace->jitFn)();
    std::string jTrStr = objectToStdString(jTr);
    if (jTrStr != "ReflDemo.boom(ReflDemo.java:77)")
      return fprintf(stderr, "FAIL JIT stack trace: got '%s'\n", jTrStr.c_str()), 1;
    bool savedJit = rt.jitEnabled;
    rt.jitEnabled = false;
    std::string iTrStr = objectToStdString(interpret(rt, *rdc, *mTrace, {}).p());
    rt.jitEnabled = savedJit;
    if (iTrStr != "ReflDemo.boom(ReflDemo.java:77)")
      return fprintf(stderr, "FAIL Interp stack trace: got '%s'\n", iTrStr.c_str()), 1;

    // 2b2. Verify JIT try/catch/finally (safeParse with host-throwing Integer.parseInt + catchType==0 finally)!
    JMethod* mSp = rt.findMethod(rdc, "safeParse", "(Ljava/lang/String;)I");
    if (!mSp->jitFn)
      return fprintf(stderr, "FAIL JIT try/catch/finally: safeParse not JIT-compiled!\n"), 1;
    auto jitSp = (intptr_t (*)(void*))mSp->jitFn;
    if ((int32_t)jitSp(jvmNewString("12", 2)) != 13 || (int32_t)jitSp(jvmNewString("nope", 4)) != 8)
      return fprintf(stderr, "FAIL JIT safeParse try/catch/finally!\n"), 1;

    // 2c. Verify java/io/* FileWriter + BufferedReader temp file round-trip & ByteArrayOutputStream!
    rt.resolveClass("java/io/FileWriter");
    mkdir("tmp", 0755);
    std::string ioPath = "tmp/jvm_io_test.txt";
    {
      JHeader* fw = jvmNewObjRaw(rt.clsFileWriter);
      JHeader* pStr = jvmNewString(ioPath.data(), ioPath.size());
      tryBuiltinCall(rt, "java/io/FileWriter", "<init>", "(Ljava/lang/String;)V", {JVal::ofRef(fw), JVal::ofRef(pStr)}, {'L'}, out);
      tryBuiltinCall(rt, "java/io/FileWriter", "write", "(Ljava/lang/String;)V",
                     {JVal::ofRef(fw), JVal::ofRef(jvmNewString("line1\nline2\n", 12))}, {'L'}, out);
      tryBuiltinCall(rt, "java/io/FileWriter", "close", "()V", {JVal::ofRef(fw)}, {}, out);

      JHeader* fr = jvmNewObjRaw(rt.clsFileReader);
      tryBuiltinCall(rt, "java/io/FileReader", "<init>", "(Ljava/lang/String;)V", {JVal::ofRef(fr), JVal::ofRef(pStr)}, {'L'}, out);
      JHeader* br = jvmNewObjRaw(rt.clsBufferedReader);
      tryBuiltinCall(rt, "java/io/BufferedReader", "<init>", "(Ljava/io/Reader;)V", {JVal::ofRef(br), JVal::ofRef(fr)}, {'L'}, out);
      std::string l1 = objectToStdString(jvmBufferedReaderReadLine(br));
      std::string l2 = objectToStdString(jvmBufferedReaderReadLine(br));
      void* l3 = jvmBufferedReaderReadLine(br);
      tryBuiltinCall(rt, "java/io/BufferedReader", "close", "()V", {JVal::ofRef(br)}, {}, out);
      if (l1 != "line1" || l2 != "line2" || l3 != nullptr)
        return unlink(ioPath.c_str()), fprintf(stderr, "FAIL FileWriter/BufferedReader: '%s' '%s'\n", l1.c_str(), l2.c_str()), 1;

      JHeader* jf = jvmNewObjRaw(rt.clsFile);
      tryBuiltinCall(rt, "java/io/File", "<init>", "(Ljava/lang/String;)V", {JVal::ofRef(jf), JVal::ofRef(pStr)}, {'L'}, out);
      tryBuiltinCall(rt, "java/io/File", "exists", "()Z", {JVal::ofRef(jf)}, {}, out);
      if (!out.i())
        return unlink(ioPath.c_str()), fprintf(stderr, "FAIL File.exists\n"), 1;
      tryBuiltinCall(rt, "java/io/File", "delete", "()Z", {JVal::ofRef(jf)}, {}, out);
      tryBuiltinCall(rt, "java/io/File", "exists", "()Z", {JVal::ofRef(jf)}, {}, out);
      if (out.i())
        return fprintf(stderr, "FAIL File.delete\n"), 1;

      JHeader* baos = jvmNewObjRaw(rt.clsByteArrayOutputStream);
      tryBuiltinCall(rt, "java/io/ByteArrayOutputStream", "<init>", "()V", {JVal::ofRef(baos)}, {}, out);
      for (char ch : std::string("rivr-io"))
        tryBuiltinCall(rt, "java/io/ByteArrayOutputStream", "write", "(I)V", {JVal::ofRef(baos), JVal::ofInt(ch)}, {'I'}, out);
      tryBuiltinCall(rt, "java/io/ByteArrayOutputStream", "toString", "()Ljava/lang/String;", {JVal::ofRef(baos)}, {}, out);
      if (objectToStdString(out.p()) != "rivr-io")
        return fprintf(stderr, "FAIL ByteArrayOutputStream\n"), 1;
    }

    // 2d. Verify PriorityQueue, TreeMap, LinkedList, ArrayDeque, Collections.sort, Optional, StringTokenizer!
    rt.resolveClass("java/util/PriorityQueue");
    rt.resolveClass("java/math/BigInteger");
    {
      JHeader* pq = jvmNewObjRaw(rt.clsPriorityQueue);
      jvmPqInit(pq, 11, nullptr);
      for (int v : {30, 10, 50, 20, 40})
        jvmPqOffer(pq, jvmBoxInt(v));
      for (int exp : {10, 20, 30, 40, 50})
        if (jvmUnboxInt(jvmPqPoll(pq)) != exp)
          return fprintf(stderr, "FAIL PriorityQueue\n"), 1;

      JHeader* tm = jvmNewObjRaw(rt.clsTreeMap);
      for (const char* k : {"delta", "alpha", "charlie", "bravo"})
        jvmTmPut(tm, jvmNewString(k, strlen(k)), jvmBoxInt((int32_t)strlen(k)));
      if (objectToStdString(jvmTmFirstKey(tm)) != "alpha" || objectToStdString(jvmTmLastKey(tm)) != "delta" || tmBody(tm)->size != 4)
        return fprintf(stderr, "FAIL TreeMap first/last/size\n"), 1;
      void* ks = jvmTmExtractList(tm, false);
      if (objectToStdString(jvmAlGet(ks, 1)) != "bravo" || objectToStdString(jvmAlGet(ks, 2)) != "charlie")
        return fprintf(stderr, "FAIL TreeMap keySet order\n"), 1;
      jvmTmRemove(tm, jvmNewString("bravo", 5));
      if (tmBody(tm)->size != 3)
        return fprintf(stderr, "FAIL TreeMap remove\n"), 1;

      JHeader* ll = jvmNewObjRaw(rt.clsLinkedList);
      jvmDqInit(ll, 4);
      jvmDqAddLast(ll, jvmBoxInt(2));
      jvmDqAddFirst(ll, jvmBoxInt(1));
      jvmDqAddLast(ll, jvmBoxInt(3));
      if (jvmUnboxInt(jvmDqRemoveFirst(ll)) != 1 || jvmUnboxInt(jvmDqRemoveLast(ll)) != 3 || jvmUnboxInt(jvmDqGet(ll, 0)) != 2)
        return fprintf(stderr, "FAIL LinkedList\n"), 1;

      JHeader* ad = jvmNewObjRaw(rt.clsArrayDeque);
      jvmDqInit(ad, 4);
      jvmDqAddFirst(ad, jvmBoxInt(10));
      jvmDqAddFirst(ad, jvmBoxInt(20));
      if (jvmUnboxInt(jvmDqPeekFirst(ad)) != 20 || jvmUnboxInt(jvmDqRemoveFirst(ad)) != 20 || jvmUnboxInt(jvmDqRemoveFirst(ad)) != 10)
        return fprintf(stderr, "FAIL ArrayDeque\n"), 1;

      JHeader* list = jvmNewObjRaw(rt.clsArrayList);
      jvmAlInit(list, 5);
      for (int v : {4, 1, 5, 2, 3})
        jvmAlAdd(list, jvmBoxInt(v));
      jvmCollectionsSort(list, nullptr);
      for (int i = 0; i < 5; i++)
        if (jvmUnboxInt(jvmAlGet(list, i)) != i + 1)
          return fprintf(stderr, "FAIL Collections.sort\n"), 1;

      tryBuiltinCall(rt, "java/util/Optional", "of", "(Ljava/lang/Object;)Ljava/util/Optional;", {JVal::ofRef(jvmBoxInt(77))}, {'L'}, out);
      void* opt1 = out.p();
      tryBuiltinCall(rt, "java/util/Optional", "get", "()Ljava/lang/Object;", {JVal::ofRef(opt1)}, {}, out);
      if (jvmUnboxInt(out.p()) != 77)
        return fprintf(stderr, "FAIL Optional.of/get\n"), 1;
      tryBuiltinCall(rt, "java/util/Optional", "empty", "()Ljava/util/Optional;", {}, {}, out);
      void* optE = out.p();
      tryBuiltinCall(rt, "java/util/Optional", "orElse", "(Ljava/lang/Object;)Ljava/lang/Object;", {JVal::ofRef(optE), JVal::ofRef(jvmBoxInt(99))}, {'L'}, out);
      if (jvmUnboxInt(out.p()) != 99)
        return fprintf(stderr, "FAIL Optional.empty/orElse\n"), 1;
    }

    // 2e. Verify BigInteger (2^128, Knuth D div/rem, gcd, hex toString)!
    {
      JHeader* two = jvmBigIntValueOf(2);
      JHeader* p128 = jvmBigIntPow(two, 128);
      if (jvmBigIntToStdString(p128, 10) != "340282366920938463463374607431768211456")
        return fprintf(stderr, "FAIL BigInteger 2^128: got %s\n", jvmBigIntToStdString(p128, 10).c_str()), 1;
      if (jvmBigIntToStdString(p128, 16) != "100000000000000000000000000000000")
        return fprintf(stderr, "FAIL BigInteger hex\n"), 1;
      JHeader* a = jvmNewObjRaw(rt.clsBigInteger);
      JHeader* b = jvmNewObjRaw(rt.clsBigInteger);
      jvmBigIntInitStr(a, jvmNewString("123456789012345678901234567890", 30), 10);
      jvmBigIntInitStr(b, jvmNewString("987654321098765432109876543210", 30), 10);
      JHeader* g = jvmBigIntGcd(a, b);
      if (jvmBigIntToStdString(g, 10) != "9000000000900000000090")
        return fprintf(stderr, "FAIL BigInteger gcd: got %s\n", jvmBigIntToStdString(g, 10).c_str()), 1;
      JHeader* q = jvmBigIntDiv(b, a);
      JHeader* r = jvmBigIntRem(b, a);
      JHeader* chk = jvmBigIntAdd(jvmBigIntMul(q, a), r);
      if (jvmBigIntCompareTo(chk, b) != 0)
        return fprintf(stderr, "FAIL BigInteger div/rem identity\n"), 1;
    }

    // 2f. Verify Pattern / Matcher (groups, find, matches, replaceAll)!
    {
      void* pat = jvmPatternCompile(jvmNewString("(\\w+)=(\\d+)", 11), 0);
      void* mat = jvmPatternMatcher(pat, jvmNewString("a=10, foo=42, bar=99", 20));
      if (!jvmMatcherFind(mat, -1) || objectToStdString(jvmMatcherGroup(mat, 1)) != "a" || objectToStdString(jvmMatcherGroup(mat, 2)) != "10")
        return fprintf(stderr, "FAIL Pattern/Matcher find #1\n"), 1;
      if (!jvmMatcherFind(mat, -1) || objectToStdString(jvmMatcherGroup(mat, 1)) != "foo" || objectToStdString(jvmMatcherGroup(mat, 2)) != "42")
        return fprintf(stderr, "FAIL Pattern/Matcher find #2\n"), 1;
      void* rep = jvmMatcherReplace(mat, jvmNewString("$1:$2", 5), true);
      if (objectToStdString(rep) != "a:10, foo:42, bar:99")
        return fprintf(stderr, "FAIL Pattern/Matcher replaceAll: got '%s'\n", objectToStdString(rep).c_str()), 1;
    }

    gHeap.freeAll();
  }

  // 3. Test Multi-Threading: 4 threads * 10,000 synchronized increments == 40,000 + wait/notify producer-consumer!
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);

    // Counter class with ACC_SYNCHRONIZED inc() and wait/notify producer-consumer methods.
    ClassWriter wc("SyncCounter");
    wc.addField(0x0001, "count", "I");
    wc.addField(0x0001, "slot", "I");
    wc.addField(0x0001, "full", "Z");
    uint16_t oi = wc.m("java/lang/Object.<init>:()V");
    uint16_t fCnt = wc.f("SyncCounter.count:I");
    uint16_t fSlot = wc.f("SyncCounter.slot:I");
    uint16_t fFull = wc.f("SyncCounter.full:Z");
    uint16_t objWait = wc.m("java/lang/Object.wait:()V");
    uint16_t objNotify = wc.m("java/lang/Object.notifyAll:()V");
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb7, oi);
      c.u1(0xb1);
      wc.addMethod(0x0001, "<init>", "()V", 2, 1, c);
    }
    {  // synchronized void inc() { this.count++; } (flags = ACC_PUBLIC | ACC_SYNCHRONIZED = 0x0021)
      ByteBuf c;
      c.put({0x2a, 0x59});
      c.gf(fCnt);
      c.put({0x04, 0x60});
      c.op2u1(0xb5, fCnt, 0xb1);
      wc.addMethod(0x0021, "inc", "()V", 3, 1, c);
    }
    {  // synchronized void put(int v) { while (full) wait(); slot = v; full = true; notifyAll(); }
      ByteBuf c;
      size_t lp = c.b.size();
      c.u1op(0x2a, 0xb4, fFull);
      size_t brDone = c.br(0x99);  // ifeq
      c.u1op(0x2a, 0xb6, objWait);
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(brDone);
      c.put({0x2a, 0x1b});
      c.pf(fSlot);
      c.put({0x2a, 0x04});
      c.pf(fFull);
      c.u1op(0x2a, 0xb6, objNotify);
      c.u1(0xb1);
      wc.addMethod(0x0021, "put", "(I)V", 3, 2, c);
    }
    {  // synchronized int take() { while (!full) wait(); int v = slot; full = false; notifyAll(); return v; }
      ByteBuf c;
      size_t lp = c.b.size();
      c.u1op(0x2a, 0xb4, fFull);
      size_t brReady = c.br(0x9a);  // ifne
      c.u1op(0x2a, 0xb6, objWait);
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(brReady);
      c.u1op(0x2a, 0xb4, fSlot);
      c.u1(0x3c);  // loc1 = v
      c.put({0x2a, 0x03});
      c.pf(fFull);
      c.u1op(0x2a, 0xb6, objNotify);
      c.put({0x1b, 0xac});
      wc.addMethod(0x0021, "take", "()I", 3, 2, c);
    }
    auto scBytes = wc.finish();

    // WorkerThread extends Thread: run() calls counter.inc() 10,000 times!
    ClassWriter wt("WorkerThread", "java/lang/Thread");
    wt.addField(0x0001, "ctr", "LSyncCounter;");
    uint16_t thInit = wt.m("java/lang/Thread.<init>:()V");
    uint16_t fCtr = wt.f("WorkerThread.ctr:LSyncCounter;");
    uint16_t mInc = wt.m("SyncCounter.inc:()V");
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb7, thInit);
      c.put({0x2a, 0x2b});
      c.op2u1(0xb5, fCtr, 0xb1);
      wt.addMethod(0x0001, "<init>", "(LSyncCounter;)V", 2, 2, std::move(c.b));
    }
    {
      ByteBuf c;
      c.put({0x03, 0x3c});  // i = 0
      size_t lp = c.b.size();
      c.u1(0x1b);
      c.put({0x11, 0x27, 0x10});  // sipush 10000
      size_t brEnd = c.br(0xa2);  // if_icmpge
      c.u1op(0x2a, 0xb4, fCtr);
      c.iv(mInc);
      c.put({0x84, 1, 1});
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(brEnd);
      c.u1(0xb1);
      wt.addMethod(0x0001, "run", "()V", 3, 2, c);
    }
    auto wtBytes = wt.finish();

    // ProducerThread extends Thread: puts 1..50 into SyncCounter!
    ClassWriter wp("ProdThread", "java/lang/Thread");
    wp.addField(0x0001, "ctr", "LSyncCounter;");
    uint16_t ptInit = wp.m("java/lang/Thread.<init>:()V");
    uint16_t pfCtr = wp.f("ProdThread.ctr:LSyncCounter;");
    uint16_t mPut = wp.m("SyncCounter.put:(I)V");
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb7, ptInit);
      c.put({0x2a, 0x2b});
      c.op2u1(0xb5, pfCtr, 0xb1);
      wp.addMethod(0x0001, "<init>", "(LSyncCounter;)V", 2, 2, std::move(c.b));
    }
    {
      ByteBuf c;
      c.put({0x04, 0x3c});  // i = 1
      size_t lp = c.b.size();
      c.put({0x1b, 0x10, 50});
      size_t brEnd = c.br(0xa3);  // if_icmpgt
      c.u1op(0x2a, 0xb4, pfCtr);
      c.u1op(0x1b, 0xb6, mPut);
      c.put({0x84, 1, 1});
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(brEnd);
      c.u1(0xb1);
      wp.addMethod(0x0001, "run", "()V", 3, 2, c);
    }
    auto wpBytes = wp.finish();

    if (!rt.loadBytes(scBytes.data(), scBytes.size()) || !rt.loadBytes(wtBytes.data(), wtBytes.size()) ||
        !rt.loadBytes(wpBytes.data(), wpBytes.size()))
      return fprintf(stderr, "FAIL thread test class load\n"), 1;

    JvmJit jit;
    if (!jit.compile(rt, verifyIr, false))
      return 1;

    JClass* scc = rt.findClass("SyncCounter");
    JClass* wtc = rt.findClass("WorkerThread");
    JClass* wpc = rt.findClass("ProdThread");
    JHeader* ctr = jvmNewObjRaw(scc);
    invokeMethod(rt, *scc, *rt.findMethod(scc, "<init>", "()V"), {JVal::ofRef(ctr)});

    // Spawn 4 worker threads, each doing 10,000 synchronized increments!
    JHeader* threads[4];
    for (int t = 0; t < 4; t++) {
      threads[t] = jvmNewObjRaw(wtc);
      invokeMethod(rt, *wtc, *rt.findMethod(wtc, "<init>", "(LSyncCounter;)V"), {JVal::ofRef(threads[t]), JVal::ofRef(ctr)});
      jvmThreadStart(threads[t]);
    }
    for (int t = 0; t < 4; t++)
      jvmThreadJoin(threads[t], 0);
    int32_t finalCnt = 0;
    JField* cntFld = rt.findField(scc, "count");
    memcpy(&finalCnt, (uint8_t*)ctr + cntFld->offset, 4);
    if (finalCnt != 40000)
      return fprintf(stderr, "FAIL multi-thread synchronized counter: got %d expected 40000\n", finalCnt), 1;

    // Producer-Consumer wait()/notifyAll() test!
    JHeader* prod = jvmNewObjRaw(wpc);
    invokeMethod(rt, *wpc, *rt.findMethod(wpc, "<init>", "(LSyncCounter;)V"), {JVal::ofRef(prod), JVal::ofRef(ctr)});
    jvmThreadStart(prod);
    JMethod* mTake = rt.findMethod(scc, "take", "()I");
    int32_t sum = 0;
    for (int i = 1; i <= 50; i++)
      sum += invokeMethod(rt, *scc, *mTake, {JVal::ofRef(ctr)}).i();
    jvmThreadJoin(prod, 0);
    if (sum != 1275)
      return fprintf(stderr, "FAIL wait/notify producer-consumer: got %d expected 1275\n", sum), 1;

    gThreadStates.clear();
    gHeap.freeAll();
  }

  // 4. SOTA JIT Optimization Verification: Outer-Loop Lockstep SIMD (early-exit + helper inline),
  //    BCE (offsets -1/+1, two-pointer reverse, OOB slow-loop fallback), inline newarray/ArrayList/Iterator/Random.
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("OptTest");
    uint16_t c2 = cw.addDouble(2.0), c15 = cw.addDouble(1.5), c4 = cw.addDouble(4.0);
    uint16_t c025 = cw.addDouble(0.25);
    uint16_t mEvalA = cw.m("OptTest.evalA:(II)D");
    uint16_t cAl = cw.addClass("java/util/ArrayList");
    uint16_t mAlInit = cw.m("java/util/ArrayList.<init>:(I)V");
    uint16_t mListAdd = cw.im("java/util/List.add:(Ljava/lang/Object;)Z");
    uint16_t mListGet = cw.im("java/util/List.get:(I)Ljava/lang/Object;");
    uint16_t mListSize = cw.im("java/util/List.size:()I");
    uint16_t mListItr = cw.im("java/util/List.iterator:()Ljava/util/Iterator;");
    uint16_t mItrHas = cw.im("java/util/Iterator.hasNext:()Z");
    uint16_t mItrNext = cw.im("java/util/Iterator.next:()Ljava/lang/Object;");
    uint16_t mBoxI = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mUnboxI = cw.m("java/lang/Integer.intValue:()I");
    uint16_t cRng = cw.addClass("java/util/Random");
    uint16_t mRngInit = cw.m("java/util/Random.<init>:(J)V");
    uint16_t mRngNextB = cw.m("java/util/Random.nextInt:(I)I");

    // 4a. Pure static helper evalA(int i, int j) = 1.0 / ((i+j)*(i+j+1)/2 + i + 1)
    {
      ByteBuf c;
      c.put({0x1a, 0x1b, 0x60, 0x3d});  // ij = i + j (loc2)
      c.put({0x0f, 0x1c, 0x1c, 0x04, 0x60, 0x68, 0x05, 0x6c, 0x1a, 0x60, 0x04, 0x60, 0x87, 0x6f, 0xaf});
      cw.addMethod(0x0009, "evalA", "(II)D", 6, 3, c);
    }

    // 4b. Outer-loop SIMD (no early exit + static helper + uniform daload + post-loop BCE store):
    //     static void matvec(int n, double[] v, double[] av)
    {
      ByteBuf c;
      c.put({0x03, 0x3e});  // i = 0 (loc3)
      size_t oHdr = c.b.size();
      c.put({0x1d, 0x1a});
      size_t brOEnd = c.br(0xa2);  // if i >= n goto end
      c.put({0x0e, 0x39, 4});      // sum = 0.0 (loc4,5)
      c.put({0x03, 0x36, 6});      // j = 0 (loc6)
      size_t iHdr = c.b.size();
      c.put({0x15, 6, 0x1a});
      size_t brIEnd = c.br(0xa2);  // if j >= n goto iExit
      c.put({0x18, 4, 0x1d, 0x15, 6});
      c.is(mEvalA);
      c.put({0x2b, 0x15, 6, 0x31, 0x6b, 0x63, 0x39, 4});
      c.put({0x84, 6, 1});
      c.patchBr(c.br(0xa7), iHdr);
      c.patchBrHere(brIEnd);
      c.put({0x2c, 0x1d, 0x18, 4, 0x52});  // av[i] = sum
      c.put({0x84, 3, 1});
      c.patchBr(c.br(0xa7), oHdr);
      c.patchBrHere(brOEnd);
      c.u1(0xb1);
      cw.addMethod(0x0009, "matvec", "(I[D[D)V", 8, 7, c);
    }

    // 4c. Outer-loop lockstep SIMD WITH early exit (Mandelbrot escape-time loop):
    //     static int escapeCount(int n)
    //     loc0=n, loc1..2=inv, loc3=inside, loc4=y, loc5..6=ci, loc7=x, loc8..9=cr,
    //     loc10..11=zr, loc12..13=zi, loc14=escaped, loc15=k, loc16..17=tr, loc18..19=ti
    {
      ByteBuf c;
      c.op2(0x14, c2);
      c.put({0x1a, 0x87, 0x6f, 0x48});  // inv = 2.0 / n (loc1)
      c.put({0x03, 0x3e});              // inside = 0 (loc3)
      c.put({0x03, 0x36, 4});           // y = 0 (loc4)
      size_t yHdr = c.b.size();
      c.put({0x15, 4, 0x1a});
      size_t brYEnd = c.br(0xa2);
      c.put({0x15, 4, 0x87, 0x27, 0x6b, 0x0f, 0x67, 0x39, 5});  // ci = y * inv - 1.0 (loc5)
      c.put({0x03, 0x36, 7});                                   // x = 0 (loc7)
      size_t xHdr = c.b.size();
      c.put({0x15, 7, 0x1a});
      size_t brXEnd = c.br(0xa2);
      c.put({0x15, 7, 0x87, 0x27, 0x6b});
      c.op2(0x14, c15);
      c.put({0x67, 0x39, 8});                   // cr = x * inv - 1.5 (loc8)
      c.put({0x0e, 0x39, 10, 0x0e, 0x39, 12});  // zr=0, zi=0
      c.put({0x03, 0x36, 14, 0x03, 0x36, 15});  // escaped=0, k=0
      size_t kHdr = c.b.size();
      c.put({0x15, 15, 0x10, 50});
      size_t brKEnd = c.br(0xa2);
      c.put({0x18, 10, 0x18, 10, 0x6b, 0x18, 12, 0x18, 12, 0x6b, 0x67, 0x18, 8, 0x63, 0x39, 16});  // tr
      c.op2(0x14, c2);
      c.put({0x18, 10, 0x6b, 0x18, 12, 0x6b, 0x18, 5, 0x63, 0x39, 18});  // ti
      c.put({0x18, 16, 0x39, 10, 0x18, 18, 0x39, 12});                   // zr=tr; zi=ti
      c.put({0x18, 10, 0x18, 10, 0x6b, 0x18, 12, 0x18, 12, 0x6b, 0x63});
      c.op2u1(0x14, c4, 0x97);     // dcmpl
      size_t brCont = c.br(0x9e);  // ifle cont
      c.put({0x04, 0x36, 14});     // escaped = 1
      size_t brEsc = c.br(0xa7);   // goto kExit
      c.patchBrHere(brCont);
      c.put({0x84, 15, 1});
      c.patchBr(c.br(0xa7), kHdr);
      size_t kExit = c.b.size();
      c.patchBr(brKEnd, kExit);
      c.patchBr(brEsc, kExit);
      c.put({0x15, 14});
      size_t brNoInc = c.br(0x9a);  // ifne skip
      c.put({0x84, 3, 1});          // inside++
      c.patchBrHere(brNoInc);
      c.put({0x84, 7, 1});
      c.patchBr(c.br(0xa7), xHdr);
      c.patchBrHere(brXEnd);
      c.put({0x84, 4, 1});
      c.patchBr(c.br(0xa7), yHdr);
      c.patchBrHere(brYEnd);
      c.put({0x1d, 0xac});
      cw.addMethod(0x0009, "escapeCount", "(I)I", 10, 20, c);
    }

    // 4d. BCE with offsets -1/+1 (SOR stencil) + two-pointer reverse + inline newarray + ArrayList/Iterator/Random:
    //     static int bceAndColl(int n)
    {
      ByteBuf c;
      // int[] q = new int[8] (inline constant small newarray!)
      c.put({0x10, 8, 0xbc, 10, 0x4c});  // loc1 = q
      c.put({0x03, 0x3d});               // i = 0 (loc2)
      size_t lp1 = c.b.size();
      c.put({0x1c, 0x10, 8});
      size_t br1 = c.br(0xa2);
      c.put({0x2b, 0x1c, 0x1c, 0x4f, 0x84, 2, 1});
      c.patchBr(c.br(0xa7), lp1);
      c.patchBrHere(br1);
      // Two-pointer reverse: i=1, j=6; do { t=q[i]; q[i]=q[j]; q[j]=t; i++; j--; } while (i < j);
      c.put({0x04, 0x3d, 0x10, 6, 0x3e});  // i=1 (loc2), j=6 (loc3)
      size_t lp2 = c.b.size();
      c.put({0x2b, 0x1c, 0x2e, 0x36, 4});           // t = q[i]
      c.put({0x2b, 0x1c, 0x2b, 0x1d, 0x2e, 0x4f});  // q[i] = q[j]
      c.put({0x2b, 0x1d, 0x15, 4, 0x4f});           // q[j] = t
      c.put({0x84, 2, 1, 0x84, 3, (uint8_t)-1});    // i++, j--
      c.put({0x1c, 0x1d});
      c.patchBr(c.br(0xa1), lp2);  // if_icmplt lp2

      // SOR stencil with offsets -1/+1 on double[n]:
      c.put({0x1a, 0xbc, 7, 0x3a, 5});  // loc5 = double[n]
      c.put({0x03, 0x3d});
      size_t lp3 = c.b.size();
      c.put({0x1c, 0x1a});
      size_t br3 = c.br(0xa2);
      c.put({0x19, 5, 0x1c, 0x1c, 0x87, 0x52, 0x84, 2, 1});
      c.patchBr(c.br(0xa7), lp3);
      c.patchBrHere(br3);
      c.put({0x04, 0x3d});  // j = 1
      size_t lp4 = c.b.size();
      c.put({0x1c, 0x1a, 0x04, 0x64});
      size_t br4 = c.br(0xa2);  // if j >= n - 1
      c.put({0x19, 5, 0x1c});
      c.op2(0x14, c025);
      c.put({0x19, 5, 0x1c, 0x04, 0x64, 0x31, 0x19, 5, 0x1c, 0x04, 0x60, 0x31, 0x63, 0x6b, 0x52});
      c.put({0x84, 2, 1});
      c.patchBr(c.br(0xa7), lp4);
      c.patchBrHere(br4);

      // ArrayList + Iterator + Integer.valueOf/intValue + Random.nextInt(10000):
      c.op2(0xbb, cAl);
      c.put({0x59, 0x1a});
      c.isp(mAlInit);
      c.put({0x3a, 6});  // loc6 = list
      c.op2(0xbb, cRng);
      c.put({0x59, 0x10, 42, 0x85});
      c.isp(mRngInit);
      c.put({0x3a, 7});  // loc7 = rng
      c.put({0x03, 0x3d});
      size_t lp5 = c.b.size();
      c.put({0x1c, 0x1a});
      size_t br5 = c.br(0xa2);
      c.put({0x19, 6, 0x19, 7, 0x11, 0x27, 0x10});
      c.iv(mRngNextB);
      c.is(mBoxI);
      c.op2(0xb9, mListAdd);
      c.put({0x02, 0x00, 0x57, 0x84, 2, 1});
      c.patchBr(c.br(0xa7), lp5);
      c.patchBrHere(br5);

      // Iterate with Iterator + intValue + List.get + List.size
      c.put({0x03, 0x36, 8});  // sum = 0 (loc8)
      c.put({0x19, 6});
      c.op2(0xb9, mListItr);
      c.put({0x01, 0x00, 0x3a, 9});  // loc9 = itr
      size_t lp6 = c.b.size();
      c.put({0x19, 9});
      c.op2(0xb9, mItrHas);
      c.put({0x01, 0x00});
      size_t br6 = c.br(0x99);
      c.put({0x15, 8, 0x19, 9});
      c.op2(0xb9, mItrNext);
      c.put({0x01, 0x00});
      c.iv(mUnboxI);
      c.put({0x60, 0x36, 8});
      c.patchBr(c.br(0xa7), lp6);
      c.patchBrHere(br6);

      // Return sum + q[1]*100 + (int)d[n/2] + list.size() + ((Integer)list.get(0)).intValue()
      c.put({0x15, 8, 0x2b, 0x04, 0x2e, 0x10, 100, 0x68, 0x60});
      c.put({0x19, 5, 0x1a, 0x05, 0x6c, 0x31, 0x8e, 0x60});
      c.put({0x19, 6});
      c.op2(0xb9, mListSize);
      c.put({0x01, 0x00, 0x60});
      c.put({0x19, 6, 0x03});
      c.op2(0xb9, mListGet);
      c.put({0x02, 0x00});
      c.iv(mUnboxI);
      c.put({0x60, 0xac});
      cw.addMethod(0x0009, "bceAndColl", "(I)I", 10, 10, c);
    }

    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL OptTest class load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (jit.simdF64Lanes >= 2 && jit.simdOuterCount < 2)
      return fprintf(stderr, "FAIL OptTest: expected >=2 outer-loop SIMD loops, got %u\n", jit.simdOuterCount), 1;
    if (jit.bceLoopCount < 3)
      return fprintf(stderr, "FAIL OptTest: expected >=3 BCE loops, got %u\n", jit.bceLoopCount), 1;
    JClass* oc = rt.findClass("OptTest");
    JMethod* mMv = rt.findMethod(oc, "matvec", "(I[D[D)V");
    JMethod* mEsc = rt.findMethod(oc, "escapeCount", "(I)I");
    JMethod* mBc = rt.findMethod(oc, "bceAndColl", "(I)I");
    if (!mMv->jitFn || !mEsc->jitFn || !mBc->jitFn)
      return fprintf(stderr, "FAIL OptTest methods not JIT-compiled\n"), 1;

    // Verify Mandelbrot outer-loop SIMD (both n=16 and non-multiple n=19!).
    auto jitEsc = (intptr_t (*)(intptr_t))mEsc->jitFn;
    for (int sz : {5, 16, 19, 37}) {
      int32_t iv = interpret(rt, *oc, *mEsc, {JVal::ofInt(sz)}).i();
      int32_t jv = (int32_t)jitEsc(sz);
      if (iv != jv)
        return fprintf(stderr, "FAIL OptTest.escapeCount(%d): interp=%d jit=%d\n", sz, iv, jv), 1;
    }

    // Verify SpectralNorm outer-loop SIMD (non-aliased AND aliased v==av, non-multiple n=19!).
    auto jitMv = (void (*)(intptr_t, void*, void*))mMv->jitFn;
    for (int sz : {7, 16, 19}) {
      for (int aliased : {0, 1}) {
        JHeader* v1 = (JHeader*)jvmNewArray(7, sz);
        JHeader* av1 = aliased ? v1 : (JHeader*)jvmNewArray(7, sz);
        JHeader* v2 = (JHeader*)jvmNewArray(7, sz);
        JHeader* av2 = aliased ? v2 : (JHeader*)jvmNewArray(7, sz);
        for (int i = 0; i < sz; i++)
          ((double*)(v1 + 1))[i] = ((double*)(v2 + 1))[i] = 1.0 + 0.1 * i;
        interpret(rt, *oc, *mMv, {JVal::ofInt(sz), JVal::ofRef(v1), JVal::ofRef(av1)});
        jitMv(sz, v2, av2);
        for (int i = 0; i < sz; i++) {
          uint64_t b1 = 0, b2 = 0;
          memcpy(&b1, (double*)(av1 + 1) + i, 8);
          memcpy(&b2, (double*)(av2 + 1) + i, 8);
          if (b1 != b2)
            return fprintf(stderr, "FAIL OptTest.matvec(n=%d,alias=%d)[%d]: interp=%.17g jit=%.17g\n",
                           sz, aliased, i, ((double*)(av1 + 1))[i], ((double*)(av2 + 1))[i]),
                   1;
        }
      }
    }

    // Verify BCE + two-pointer + inline newarray + ArrayList + Iterator + Random!
    auto jitBc = (intptr_t (*)(intptr_t))mBc->jitFn;
    for (int sz : {16, 200}) {
      int32_t iv = interpret(rt, *oc, *mBc, {JVal::ofInt(sz)}).i();
      int32_t jv = (int32_t)jitBc(sz);
      if (iv != jv)
        return fprintf(stderr, "FAIL OptTest.bceAndColl(%d): interp=%d jit=%d\n", sz, iv, jv), 1;
    }

    gHeap.freeAll();
  }

  // 8. Regression & optimization checks: 16B boxed layout, HashMap tombstones, cached Pattern RxProg GC,
  //    O(1) largeObjs GC, user equals/hashCode/toString via JIT, downward + field-backed BCE, flat vtable.
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    // 8a. Boxed primitives <= 4B fit in 16-byte slab (value at header gap offset 4).
    for (JClass* bc : {rt.clsInteger, rt.clsFloat, rt.clsBoolean, rt.clsCharacter, rt.clsByte, rt.clsShort})
      if (bc->instSize != 16 || bc->fields.empty() || bc->fields[0].offset != 4)
        return fprintf(stderr, "FAIL boxed layout %s: size=%u off=%u\n", bc->name.c_str(), bc->instSize,
                       bc->fields.empty() ? 0u : bc->fields[0].offset),
               1;
    // Verify addBuiltinField natural alignment matches C++ J*Fields structs.
    rt.resolveClass("java/util/regex/Pattern");
    if (rt.clsItr->fields[2].offset != sizeof(JHeader) + offsetof(JItrFields, len) ||
        rt.clsHashMap->fields[4].offset != sizeof(JHeader) + offsetof(JHashMapFields, used) ||
        rt.clsPattern->fields[2].offset != sizeof(JHeader) + offsetof(JPatternFields, prog) ||
        rt.clsMatcher->fields[5].offset != sizeof(JHeader) + offsetof(JMatcherFields, matched))
      return fprintf(stderr, "FAIL builtin field alignment mismatch\n"), 1;

    // 8b. HashMap tombstone reclamation (put/remove churn must not blindly double table).
    {
      JHeader* hm = jvmNewObjRaw(rt.clsHashMap);
      jvmHmInit(hm, 16);
      for (int i = 0; i < 200; i++) {
        void* k = jvmBoxInt(1000 + i);
        jvmHmPut(hm, k, jvmBoxInt(i));
        jvmHmRemove(hm, k);
      }
      JHashMapFields* hmf = hmBody(hm);
      if (hmf->size != 0 || !hmf->keys || hmf->keys->len > 32)
        return fprintf(stderr, "FAIL HashMap tombstone reclamation: size=%d cap=%d\n", hmf->size,
                       hmf->keys ? hmf->keys->len : 0),
               1;
    }

    // 8c. Cached RxProg on Pattern + GC sweep of unreachable patterns.
    {
      JHeader* livePat = (JHeader*)jvmPatternCompile(jvmNewString("([a-z]+)=([0-9]+)", 17), 0);
      RxProg* p0 = ((JPatternFields*)(livePat + 1))->prog;
      if (!p0)
        return fprintf(stderr, "FAIL Pattern RxProg not cached\n"), 1;
      void* m = jvmPatternMatcher(livePat, jvmNewString("a=1 b=22", 8));
      if (!jvmMatcherFind(m, -1) || !jvmMatcherFind(m, -1) || ((JPatternFields*)(livePat + 1))->prog != p0)
        return fprintf(stderr, "FAIL Pattern cached RxProg reuse\n"), 1;
      for (int i = 0; i < 8; i++)
        jvmPatternCompile(jvmNewString("[0-9]+", 6), 0);
      size_t beforeRx = gHeap.rxProgs.size();
      gHeap.collect();
      if (gHeap.rxProgs.size() >= beforeRx || ((JPatternFields*)(livePat + 1))->prog != p0)
        return fprintf(stderr, "FAIL Pattern RxProg GC sweep: before=%zu after=%zu\n", beforeRx, gHeap.rxProgs.size()), 1;
    }

    // 8d. O(1) largeObjs mark-sweep (nested large arrays).
    {
      JHeader* outer = (JHeader*)jvmNewRefArray(rt.resolveArrayClass("[Ljava/lang/Object;"), 128);
      JHeader* inner = (JHeader*)jvmNewArray(10, 256);
      ((int32_t*)(inner + 1))[42] = 777;
      ((JHeader**)(outer + 1))[0] = inner;
      for (int i = 0; i < 8; i++)
        jvmNewArray(10, 256);  // unreachable large arrays
      size_t beforeLarge = gHeap.largeObjs.size();
      gHeap.collect();
      if (gHeap.largeObjs.size() >= beforeLarge || ((int32_t*)(inner + 1))[42] != 777)
        return fprintf(stderr, "FAIL largeObjs GC: before=%zu after=%zu\n", beforeLarge, gHeap.largeObjs.size()), 1;
    }

    // 8e. User equals/hashCode/toString via JIT + downward/field-backed BCE + megamorphic vtable dispatch.
    {
      // UserKey(int id) overriding equals/hashCode/toString + field-backed array BCE + downward BCE.
      ClassWriter kw("UserKey");
      uint16_t fId = kw.f("UserKey.id:I");
      uint16_t fData = kw.f("UserKey.data:[I");
      uint16_t objInit = kw.m("java/lang/Object.<init>:()V");
      uint16_t cUserKey = kw.addClass("UserKey");
      uint16_t sPrefix = kw.addString("K#");
      uint16_t mStrValI = kw.m("java/lang/String.valueOf:(I)Ljava/lang/String;");
      uint16_t mStrConcat = kw.m("java/lang/String.concat:(Ljava/lang/String;)Ljava/lang/String;");
      kw.addField(0x0001, "id", "I");
      kw.addField(0x0001, "data", "[I");
      {
        ByteBuf c;
        c.u1op(0x2a, 0xb7, objInit);
        c.put({0x2a, 0x1b});
        c.op2u1(0xb5, fId, 0xb1);
        kw.addMethod(0x0001, "<init>", "(I)V", 2, 2, c);
      }
      {
        // hashCode() { return this.id * 31 + 7; }
        ByteBuf c;
        c.u1op(0x2a, 0xb4, fId);
        c.put({0x10, 31, 0x68, 0x10, 7, 0x60, 0xac});
        kw.addMethod(0x0001, "hashCode", "()I", 3, 1, c);
      }
      {
        // equals(Object o) { return (o instanceof UserKey) && ((UserKey)o).id == this.id; }
        ByteBuf c;
        c.u1op(0x2b, 0xc1, cUserKey);
        c.put({0x99, 0x00, 0x14});  // ifeq ret0
        c.u1op(0x2a, 0xb4, fId);
        c.u1op(0x2b, 0xc0, cUserKey);
        c.gf(fId);
        c.put({0xa0, 0x00, 0x05});  // if_icmpne ret0
        c.put({0x04, 0xac});        // iconst_1; ireturn
        c.put({0x03, 0xac});        // iconst_0; ireturn
        kw.addMethod(0x0001, "equals", "(Ljava/lang/Object;)Z", 3, 2, std::move(c.b));
      }
      {
        // toString() { return "K#".concat(String.valueOf(this.id)); }
        ByteBuf c;
        c.ldc(sPrefix);
        c.u1op(0x2a, 0xb4, fId);
        c.is(mStrValI);
        c.op2u1(0xb6, mStrConcat, 0xb0);
        kw.addMethod(0x0001, "toString", "()Ljava/lang/String;", 3, 1, std::move(c.b));
      }
      {
        // sumField() { int s = 0; for (int i = 0; i < this.data.length; i++) s += this.data[i]; return s; }
        ByteBuf c;
        c.put({0x03, 0x3c, 0x03, 0x3d});  // s=0 (loc1), i=0 (loc2)
        size_t hdr = c.b.size();
        c.put({0x1c, 0x2a});
        c.op2u1(0xb4, fData, 0xbe);
        size_t jExit = c.b.size();
        c.put({0xa2, 0x00, 0x00});  // if_icmpge exit
        c.put({0x1b, 0x2a});
        c.gf(fData);
        c.put({0x1c, 0x2e, 0x60, 0x3c});  // s += this.data[i]
        c.put({0x84, 0x02, 0x01});        // i++
        int16_t back = (int16_t)(hdr - c.b.size());
        c.put({0xa7, (uint8_t)(back >> 8), (uint8_t)back});
        int16_t fwd = (int16_t)(c.b.size() - jExit);
        c.b[jExit + 1] = (uint8_t)(fwd >> 8);
        c.b[jExit + 2] = (uint8_t)fwd;
        c.put({0x1b, 0xac});
        kw.addMethod(0x0001, "sumField", "()I", 4, 3, c);
      }
      {
        // static int sumDown(int[] a) { int s = 0; for (int i = a.length - 1; i >= 0; i--) s += a[i]; return s; }
        ByteBuf c;
        c.put({0x03, 0x3c, 0x2a, 0xbe, 0x04, 0x64, 0x3d});  // s=0 (loc1), i=a.length-1 (loc2)
        size_t hdr = c.b.size();
        c.u1(0x1c);
        size_t jExit = c.b.size();
        c.put({0x9b, 0x00, 0x00});  // iflt exit
        c.put({0x1b, 0x2a, 0x1c, 0x2e, 0x60, 0x3c});
        c.put({0x84, 0x02, 0xff});  // i--
        int16_t back = (int16_t)(hdr - c.b.size());
        c.put({0xa7, (uint8_t)(back >> 8), (uint8_t)back});
        int16_t fwd = (int16_t)(c.b.size() - jExit);
        c.b[jExit + 1] = (uint8_t)(fwd >> 8);
        c.b[jExit + 2] = (uint8_t)fwd;
        c.put({0x1b, 0xac});
        kw.addMethod(0x0009, "sumDown", "([I)I", 4, 3, c);
      }
      if (!kw.loadInto(rt))
        return fprintf(stderr, "FAIL UserKey load\n"), 1;

      // Megamorphic virtual dispatch test (5 concrete subclasses of Shape -> exercises vtableIdx O(1) dispatch).
      auto shBaseB = buildShapeBase();
      if (!rt.loadBytes(shBaseB.data(), shBaseB.size()))
        return fprintf(stderr, "FAIL Shape base load\n"), 1;
      for (int si = 0; si < 5; si++) {
        auto sb = buildShapeSub("MegaShape" + std::to_string(si), si + 2, si + 1);
        if (!rt.loadBytes(sb.data(), sb.size()))
          return fprintf(stderr, "FAIL MegaShape%d load\n", si), 1;
      }
      ClassWriter mw("MegaCall");
      uint16_t mEval = mw.m("Shape.eval:(I)I");
      {
        ByteBuf c;
        c.put({0x2a, 0x1b});
        c.op2u1(0xb6, mEval, 0xac);
        mw.addMethod(0x0009, "call", "(LShape;I)I", 3, 2, std::move(c.b));
      }
      if (!mw.loadInto(rt))
        return fprintf(stderr, "FAIL MegaCall load\n"), 1;

      JvmJit jit;
      if (!jit.compile(rt, verifyIr, dumpIr))
        return 1;
      if (jit.bceLoopCount < 2)
        return fprintf(stderr, "FAIL field-backed/downward BCE: expected >=2, got %u\n", jit.bceLoopCount), 1;

      // Test JIT-dispatched equals/hashCode/toString on UserKey inside HashMap.
      JClass* kc = rt.findClass("UserKey");
      JMethod* kInit = rt.findMethod(kc, "<init>", "(I)V");
      JHeader* k1 = jvmNewObjRaw(kc);
      JHeader* k2 = jvmNewObjRaw(kc);
      invokeMethod(rt, *kc, *kInit, {JVal::ofRef(k1), JVal::ofInt(42)});
      invokeMethod(rt, *kc, *kInit, {JVal::ofRef(k2), JVal::ofInt(42)});
      JHeader* hm = jvmNewObjRaw(rt.clsHashMap);
      jvmHmInit(hm, 16);
      jvmHmPut(hm, k1, jvmBoxInt(999));
      void* got = jvmHmGet(hm, k2);
      if (!got || jvmUnboxInt(got) != 999 || objectToStdString(k1) != "K#42")
        return fprintf(stderr, "FAIL UserKey JIT equals/hashCode/toString: got=%p str=%s\n",
                       got, objectToStdString(k1).c_str()),
               1;

      // Test field-backed BCE and downward BCE.
      JHeader* arr = (JHeader*)jvmNewArray(10, 16);
      for (int i = 0; i < 16; i++)
        ((int32_t*)(arr + 1))[i] = i + 1;
      JField* df = rt.findField(kc, "data");
      memcpy((uint8_t*)k1 + df->offset, &arr, sizeof(arr));
      JMethod* mSF = rt.findMethod(kc, "sumField", "()I");
      JMethod* mSD = rt.findMethod(kc, "sumDown", "([I)I");
      int32_t sfJ = (int32_t)((intptr_t (*)(void*))mSF->jitFn)(k1);
      int32_t sdJ = (int32_t)((intptr_t (*)(void*))mSD->jitFn)(arr);
      if (sfJ != 136 || sdJ != 136)
        return fprintf(stderr, "FAIL field/down BCE: sumField=%d sumDown=%d expected=136\n", sfJ, sdJ), 1;

      // Test megamorphic O(1) vtable dispatch across all 5 subclasses.
      JClass* mc = rt.findClass("MegaCall");
      JMethod* mCall = rt.findMethod(mc, "call", "(LShape;I)I");
      auto jitCall = (intptr_t (*)(void*, intptr_t))mCall->jitFn;
      for (int si = 0; si < 5; si++) {
        JClass* sc = rt.findClass("MegaShape" + std::to_string(si));
        JHeader* obj = jvmNewObjRaw(sc);
        JMethod* sInit = rt.findMethod(sc, "<init>", "(I)V");
        invokeMethod(rt, *sc, *sInit, {JVal::ofRef(obj), JVal::ofInt(3)});
        int32_t gotV = (int32_t)jitCall(obj, 10);
        int32_t expV = 3 * (si + 2) + 10 + (si + 1);
        if (gotV != expV)
          return fprintf(stderr, "FAIL megamorphic vtable MegaShape%d: got=%d exp=%d\n", si, gotV, expV), 1;
      }
    }
    gHeap.freeAll();
  }
  return 0;
}

__attribute__((noinline, cold)) static int runModernJavaFeatureTests(bool verifyIr, bool dumpIr) {

  // M1. Streams, Primitive Streams, Collectors & Java 8/9 Collection Ops (interp + JIT)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("StreamTest");
    uint16_t mLmf = cw.mref("java/lang/invoke/LambdaMetafactory", "metafactory",
                            "(Ljava/lang/invoke/MethodHandles$Lookup;Ljava/lang/String;Ljava/lang/invoke/MethodType;"
                            "Ljava/lang/invoke/MethodType;Ljava/lang/invoke/MethodHandle;Ljava/lang/invoke/MethodType;)"
                            "Ljava/lang/invoke/CallSite;");
    uint16_t mhLmf = cw.addMethodHandle(6, mLmf);
    auto mkLam = [&](const char* iface, const char* sam, const char* samD, const char* implNm, const char* implD) {
      uint16_t mhImpl = cw.addMethodHandle(6, cw.mref("StreamTest", implNm, implD));
      uint16_t bsm = cw.addBootstrapMethod(mhLmf, {cw.addMethodType(samD), mhImpl, cw.addMethodType(implD)});
      return cw.addInvokeDynamic(bsm, sam, (std::string("()L") + iface + ";").c_str());
    };
    uint16_t idEven = mkLam("java/util/function/Predicate", "test", "(Ljava/lang/Object;)Z", "isEven", "(Ljava/lang/Integer;)Z");
    uint16_t idMul3 = mkLam("java/util/function/Function", "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", "mul3", "(Ljava/lang/Integer;)Ljava/lang/Integer;");
    uint16_t idMod2 = mkLam("java/util/function/Function", "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", "mod2", "(Ljava/lang/Integer;)Ljava/lang/Integer;");
    uint16_t idInc = mkLam("java/util/function/UnaryOperator", "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", "inc", "(Ljava/lang/Integer;)Ljava/lang/Integer;");
    uint16_t idSum2 = mkLam("java/util/function/BinaryOperator", "apply", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;", "sum2", "(Ljava/lang/Integer;Ljava/lang/Integer;)Ljava/lang/Integer;");
    uint16_t idToI = mkLam("java/util/function/ToIntFunction", "applyAsInt", "(Ljava/lang/Object;)I", "unboxI", "(Ljava/lang/Integer;)I");
    uint16_t idSqI = mkLam("java/util/function/IntUnaryOperator", "applyAsInt", "(I)I", "sqInt", "(I)I");
    uint16_t idGt2 = mkLam("java/util/function/IntPredicate", "test", "(I)Z", "gt2", "(I)Z");
    uint16_t idFlat = mkLam("java/util/function/Function", "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", "dupStream", "(Ljava/lang/Integer;)Ljava/util/stream/Stream;");
    uint16_t idSup7 = mkLam("java/util/function/Supplier", "get", "()Ljava/lang/Object;", "sup7", "()Ljava/lang/Integer;");
    uint16_t idBoxI = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t idUnboxI = cw.m("java/lang/Integer.intValue:()I");
    uint16_t idUnboxL = cw.m("java/lang/Long.longValue:()J");
    uint16_t mListOf4 = cw.im("java/util/List.of:(Ljava/lang/Object;Ljava/lang/Object;Ljava/lang/Object;Ljava/lang/Object;)Ljava/util/List;");
    uint16_t mSetOf3 = cw.im("java/util/Set.of:(Ljava/lang/Object;Ljava/lang/Object;Ljava/lang/Object;)Ljava/util/Set;");
    uint16_t mMapOf2 = cw.im("java/util/Map.of:(Ljava/lang/Object;Ljava/lang/Object;Ljava/lang/Object;Ljava/lang/Object;)Ljava/util/Map;");
    uint16_t mMapEntry = cw.im("java/util/Map.entry:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/util/Map$Entry;");
    uint16_t mMapOfEnt = cw.im("java/util/Map.ofEntries:([Ljava/util/Map$Entry;)Ljava/util/Map;");
    uint16_t mCollStream = cw.im("java/util/List.stream:()Ljava/util/stream/Stream;");
    uint16_t mStFilter = cw.im("java/util/stream/Stream.filter:(Ljava/util/function/Predicate;)Ljava/util/stream/Stream;");
    uint16_t mStMap = cw.im("java/util/stream/Stream.map:(Ljava/util/function/Function;)Ljava/util/stream/Stream;");
    uint16_t mStFlat = cw.im("java/util/stream/Stream.flatMap:(Ljava/util/function/Function;)Ljava/util/stream/Stream;");
    uint16_t mStDist = cw.im("java/util/stream/Stream.distinct:()Ljava/util/stream/Stream;");
    uint16_t mStSort = cw.im("java/util/stream/Stream.sorted:()Ljava/util/stream/Stream;");
    uint16_t mStSkip = cw.im("java/util/stream/Stream.skip:(J)Ljava/util/stream/Stream;");
    uint16_t mStLim = cw.im("java/util/stream/Stream.limit:(J)Ljava/util/stream/Stream;");
    uint16_t mStCollect = cw.im("java/util/stream/Stream.collect:(Ljava/util/stream/Collector;)Ljava/lang/Object;");
    uint16_t mStReduce = cw.im("java/util/stream/Stream.reduce:(Ljava/lang/Object;Ljava/util/function/BinaryOperator;)Ljava/lang/Object;");
    uint16_t mStCount = cw.im("java/util/stream/Stream.count:()J");
    uint16_t mStAny = cw.im("java/util/stream/Stream.anyMatch:(Ljava/util/function/Predicate;)Z");
    uint16_t mStAll = cw.im("java/util/stream/Stream.allMatch:(Ljava/util/function/Predicate;)Z");
    uint16_t mStNone = cw.im("java/util/stream/Stream.noneMatch:(Ljava/util/function/Predicate;)Z");
    uint16_t mStIter = cw.im("java/util/stream/Stream.iterate:(Ljava/lang/Object;Ljava/util/function/UnaryOperator;)Ljava/util/stream/Stream;");
    uint16_t mStGen = cw.im("java/util/stream/Stream.generate:(Ljava/util/function/Supplier;)Ljava/util/stream/Stream;");
    uint16_t mStOf1 = cw.im("java/util/stream/Stream.of:(Ljava/lang/Object;)Ljava/util/stream/Stream;");
    uint16_t mStConcat = cw.im("java/util/stream/Stream.concat:(Ljava/util/stream/Stream;Ljava/util/stream/Stream;)Ljava/util/stream/Stream;");
    uint16_t mStToList = cw.im("java/util/stream/Stream.toList:()Ljava/util/List;");
    uint16_t mColJoin3 = cw.m("java/util/stream/Collectors.joining:(Ljava/lang/CharSequence;Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Ljava/util/stream/Collector;");
    uint16_t mColGroup2 = cw.m("java/util/stream/Collectors.groupingBy:(Ljava/util/function/Function;Ljava/util/stream/Collector;)Ljava/util/stream/Collector;");
    uint16_t mColPart = cw.m("java/util/stream/Collectors.partitioningBy:(Ljava/util/function/Predicate;)Ljava/util/stream/Collector;");
    uint16_t mColCnt = cw.m("java/util/stream/Collectors.counting:()Ljava/util/stream/Collector;");
    uint16_t mColSumI = cw.m("java/util/stream/Collectors.summingInt:(Ljava/util/function/ToIntFunction;)Ljava/util/stream/Collector;");
    uint16_t mIsRangeC = cw.im("java/util/stream/IntStream.rangeClosed:(II)Ljava/util/stream/IntStream;");
    uint16_t mIsFilter = cw.im("java/util/stream/IntStream.filter:(Ljava/util/function/IntPredicate;)Ljava/util/stream/IntStream;");
    uint16_t mIsMap = cw.im("java/util/stream/IntStream.map:(Ljava/util/function/IntUnaryOperator;)Ljava/util/stream/IntStream;");
    uint16_t mIsStats = cw.im("java/util/stream/IntStream.summaryStatistics:()Ljava/util/IntSummaryStatistics;");
    uint16_t mStatsSum = cw.m("java/util/IntSummaryStatistics.getSum:()J");
    uint16_t mStatsMax = cw.m("java/util/IntSummaryStatistics.getMax:()I");
    uint16_t mArrStreamD = cw.m("java/util/Arrays.stream:([D)Ljava/util/stream/DoubleStream;");
    uint16_t mDsAvg = cw.im("java/util/stream/DoubleStream.average:()Ljava/util/OptionalDouble;");
    uint16_t mOdGet = cw.m("java/util/OptionalDouble.getAsDouble:()D");
    uint16_t mHmC = cw.addClass("java/util/HashMap");
    uint16_t mHmInit = cw.m("java/util/HashMap.<init>:()V");
    uint16_t mMapCia = cw.im("java/util/Map.computeIfAbsent:(Ljava/lang/Object;Ljava/util/function/Function;)Ljava/lang/Object;");
    uint16_t mMapMerge = cw.im("java/util/Map.merge:(Ljava/lang/Object;Ljava/lang/Object;Ljava/util/function/BiFunction;)Ljava/lang/Object;");
    uint16_t mMapGet = cw.im("java/util/Map.get:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mMapSize = cw.im("java/util/Map.size:()I");
    uint16_t mListSize = cw.im("java/util/List.size:()I");
    uint16_t mSetSize = cw.im("java/util/Set.size:()I");
    uint16_t mAlC = cw.addClass("java/util/ArrayList");
    uint16_t mAlInit = cw.m("java/util/ArrayList.<init>:()V");
    uint16_t mAlAdd = cw.m("java/util/ArrayList.add:(Ljava/lang/Object;)Z");
    uint16_t mAlRemIf = cw.im("java/util/Collection.removeIf:(Ljava/util/function/Predicate;)Z");
    uint16_t mAlRepAll = cw.im("java/util/List.replaceAll:(Ljava/util/function/UnaryOperator;)V");
    uint16_t mAlGet = cw.m("java/util/ArrayList.get:(I)Ljava/lang/Object;");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t cEntry = cw.addClass("java/util/Map$Entry");
    uint16_t sCom = cw.addString(","), sLb = cw.addString("["), sRb = cw.addString("]");
    uint16_t sExpectJoin = cw.addString("[6,12]");
    uint16_t sK1 = cw.addString("a"), sK2 = cw.addString("b");

    // Static lambda target helpers
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb6, idUnboxI);
      c.put({0x05, 0x70, 0x9a, 0x00, 0x05, 0x04, 0xac, 0x03, 0xac});
      cw.addMethod(0x0009, "isEven", "(Ljava/lang/Integer;)Z", 2, 1, std::move(c.b));
    }
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb6, idUnboxI);
      c.put({0x06, 0x68});
      c.op2u1(0xb8, idBoxI, 0xb0);
      cw.addMethod(0x0009, "mul3", "(Ljava/lang/Integer;)Ljava/lang/Integer;", 2, 1, std::move(c.b));
    }
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb6, idUnboxI);
      c.put({0x05, 0x70});
      c.op2u1(0xb8, idBoxI, 0xb0);
      cw.addMethod(0x0009, "mod2", "(Ljava/lang/Integer;)Ljava/lang/Integer;", 2, 1, std::move(c.b));
    }
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb6, idUnboxI);
      c.put({0x04, 0x60});
      c.op2u1(0xb8, idBoxI, 0xb0);
      cw.addMethod(0x0009, "inc", "(Ljava/lang/Integer;)Ljava/lang/Integer;", 2, 1, std::move(c.b));
    }
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb6, idUnboxI);
      c.u1op(0x2b, 0xb6, idUnboxI);
      c.u1op(0x60, 0xb8, idBoxI);
      c.u1(0xb0);
      cw.addMethod(0x0009, "sum2", "(Ljava/lang/Integer;Ljava/lang/Integer;)Ljava/lang/Integer;", 3, 2, std::move(c.b));
    }
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb6, idUnboxI);
      c.u1(0xac);
      cw.addMethod(0x0009, "unboxI", "(Ljava/lang/Integer;)I", 2, 1, std::move(c.b));
    }
    {
      ByteBuf c;
      c.put({0x1a, 0x1a, 0x68, 0xac});
      cw.addMethod(0x0009, "sqInt", "(I)I", 2, 1, c);
    }
    {
      ByteBuf c;
      c.put({0x1a, 0x05, 0xa4, 0x00, 0x05, 0x04, 0xac, 0x03, 0xac});
      cw.addMethod(0x0009, "gt2", "(I)Z", 2, 1, c);
    }
    {
      // dupStream(x) -> Stream.concat(Stream.of(x), Stream.of(x))
      ByteBuf c;
      c.u1op(0x2a, 0xb8, mStOf1);
      c.u1op(0x2a, 0xb8, mStOf1);
      c.op2u1(0xb8, mStConcat, 0xb0);
      cw.addMethod(0x0009, "dupStream", "(Ljava/lang/Integer;)Ljava/util/stream/Stream;", 3, 1, std::move(c.b));
    }
    {
      ByteBuf c;
      c.put({0x10, 7});
      c.op2u1(0xb8, idBoxI, 0xb0);
      cw.addMethod(0x0009, "sup7", "()Ljava/lang/Integer;", 2, 0, std::move(c.b));
    }
    {
      // static int run(): exercises streams, collectors, primitive streams, List.of/Set.of/Map.of/computeIfAbsent/merge/removeIf/replaceAll
      ByteBuf c;
      c.put({0x03, 0x3b});  // acc = 0 (loc0)
      // 1) List.of(4, 2, 3, 2) -> stream -> filter(even) -> distinct -> sorted -> map(*3) -> joining(",","[","]") == "[6,12]" (+10)
      for (int v : {4, 2, 3, 2}) {
        c.u1((uint8_t)(0x03 + v));
        c.is(idBoxI);
      }
      c.op2u1(0xb8, mListOf4, 0x4c);  // loc1 = list
      c.u1op(0x2b, 0xb9, mCollStream);
      c.put({0x01, 0x00});
      c.op2(0xba, idEven);
      c.put({0x00, 0x00});
      c.op2(0xb9, mStFilter);
      c.put({0x02, 0x00});
      c.op2(0xb9, mStDist);
      c.put({0x01, 0x00});
      c.op2(0xb9, mStSort);
      c.put({0x01, 0x00});
      c.op2(0xba, idMul3);
      c.put({0x00, 0x00});
      c.op2(0xb9, mStMap);
      c.put({0x02, 0x00});
      c.ldc(sCom);
      c.ldc(sLb);
      c.ldc(sRb);
      c.is(mColJoin3);
      c.op2(0xb9, mStCollect);
      c.put({0x02, 0x00});
      c.ldc(sExpectJoin);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});  // acc += 10

      // 2) groupingBy(mod2, counting()): even count = 3 -> acc += 3
      c.u1op(0x2b, 0xb9, mCollStream);
      c.put({0x01, 0x00});
      c.op2(0xba, idMod2);
      c.put({0x00, 0x00});
      c.is(mColCnt);
      c.is(mColGroup2);
      c.op2(0xb9, mStCollect);
      c.put({0x02, 0x00});
      c.u1op(0x03, 0xb8, idBoxI);
      c.op2(0xb9, mMapGet);
      c.put({0x02, 0x00});
      c.iv(idUnboxL);
      c.put({0x88, 0x1a, 0x60, 0x3b});  // acc += 3 (total 13)

      // 3) partitioningBy(even): map size == 2, summingInt on list = 4+2+3+2 = 11 -> acc += 13 (total 26)
      c.u1op(0x2b, 0xb9, mCollStream);
      c.put({0x01, 0x00});
      c.op2(0xba, idEven);
      c.put({0x00, 0x00});
      c.is(mColPart);
      c.op2(0xb9, mStCollect);
      c.put({0x02, 0x00});
      c.op2(0xb9, mMapSize);
      c.put({0x01, 0x00, 0x1a, 0x60, 0x3b});
      c.u1op(0x2b, 0xb9, mCollStream);
      c.put({0x01, 0x00});
      c.op2(0xba, idToI);
      c.put({0x00, 0x00});
      c.is(mColSumI);
      c.op2(0xb9, mStCollect);
      c.put({0x02, 0x00});
      c.iv(idUnboxI);
      c.put({0x1a, 0x60, 0x3b});

      // 4) Infinite Stream.iterate(1, inc).skip(2).limit(4).reduce(0, sum2) = 3+4+5+6 = 18 -> total 44
      c.u1op(0x04, 0xb8, idBoxI);
      c.op2(0xba, idInc);
      c.put({0x00, 0x00});
      c.is(mStIter);
      c.put({0x05, 0x85});
      c.op2(0xb9, mStSkip);
      c.put({0x03, 0x00});
      c.put({0x07, 0x85});
      c.op2(0xb9, mStLim);
      c.put({0x03, 0x00});
      c.u1op(0x03, 0xb8, idBoxI);
      c.op2(0xba, idSum2);
      c.put({0x00, 0x00});
      c.op2(0xb9, mStReduce);
      c.put({0x03, 0x00});
      c.iv(idUnboxI);
      c.put({0x1a, 0x60, 0x3b});

      // 5) Infinite Stream.generate(sup7).limit(3).flatMap(dupStream).count() = 6 -> total 50
      c.op2(0xba, idSup7);
      c.put({0x00, 0x00});
      c.is(mStGen);
      c.put({0x06, 0x85});
      c.op2(0xb9, mStLim);
      c.put({0x03, 0x00});
      c.op2(0xba, idFlat);
      c.put({0x00, 0x00});
      c.op2(0xb9, mStFlat);
      c.put({0x02, 0x00});
      c.op2(0xb9, mStCount);
      c.put({0x01, 0x00, 0x88, 0x1a, 0x60, 0x3b});

      // 6) IntStream.rangeClosed(1, 5).filter(x > 2).map(x*x).summaryStatistics() -> sum=9+16+25=50, max=25 -> acc += 75 (total 125)
      c.put({0x04, 0x08});
      c.is(mIsRangeC);
      c.op2(0xba, idGt2);
      c.put({0x00, 0x00});
      c.op2(0xb9, mIsFilter);
      c.put({0x02, 0x00});
      c.op2(0xba, idSqI);
      c.put({0x00, 0x00});
      c.op2(0xb9, mIsMap);
      c.put({0x02, 0x00});
      c.op2(0xb9, mIsStats);
      c.put({0x01, 0x00, 0x59});
      c.iv(mStatsSum);
      c.put({0x88, 0x1a, 0x60, 0x3b});
      c.iv(mStatsMax);
      c.put({0x1a, 0x60, 0x3b});

      // 7) Arrays.stream(new double[]{2.0, 4.0, 6.0}).average().getAsDouble() == 4.0 -> acc += 4 (total 129)
      c.put({0x06, 0xbc, 7, 0x59, 0x03, 0x05, 0x87, 0x52, 0x59, 0x04, 0x07, 0x87, 0x52, 0x59, 0x05, 0x10, 6, 0x87, 0x52});
      c.is(mArrStreamD);
      c.op2(0xb9, mDsAvg);
      c.put({0x01, 0x00});
      c.iv(mOdGet);
      c.put({0x8e, 0x1a, 0x60, 0x3b});

      // 8) Set.of, Map.of, Map.ofEntries, computeIfAbsent, merge, removeIf, replaceAll, anyMatch/allMatch/noneMatch/toList
      c.u1op(0x04, 0xb8, idBoxI);
      c.u1op(0x05, 0xb8, idBoxI);
      c.u1op(0x06, 0xb8, idBoxI);
      c.is(mSetOf3);
      c.op2(0xb9, mSetSize);
      c.put({0x01, 0x00, 0x1a, 0x60, 0x3b});  // +3 -> 132

      c.ldc(sK1);
      c.u1op(0x04, 0xb8, idBoxI);
      c.ldc(sK2);
      c.u1op(0x05, 0xb8, idBoxI);
      c.is(mMapOf2);
      c.op2(0xb9, mMapSize);
      c.put({0x01, 0x00, 0x1a, 0x60, 0x3b});  // +2 -> 134

      c.u1op(0x04, 0xbd, cEntry);
      c.put({0x59, 0x03});
      c.ldc(sK1);
      c.put({0x10, 9});
      c.is(idBoxI);
      c.is(mMapEntry);
      c.u1op(0x53, 0xb8, mMapOfEnt);
      c.ldc(sK1);
      c.op2(0xb9, mMapGet);
      c.put({0x02, 0x00});
      c.iv(idUnboxI);
      c.put({0x1a, 0x60, 0x3b});  // +9 -> 143

      // HashMap computeIfAbsent + merge
      c.newObj(mHmC, mHmInit);
      c.put({0x59, 0x05});
      c.is(idBoxI);
      c.op2(0xba, idMul3);
      c.put({0x00, 0x00});
      c.op2(0xb9, mMapCia);
      c.put({0x03, 0x00, 0x57});  // hm[2] = 6
      c.u1op(0x05, 0xb8, idBoxI);
      c.u1op(0x07, 0xb8, idBoxI);
      c.op2(0xba, idSum2);
      c.put({0x00, 0x00});
      c.op2(0xb9, mMapMerge);
      c.put({0x04, 0x00});
      c.iv(idUnboxI);
      c.put({0x1a, 0x60, 0x3b});  // 6 + 4 = +10 -> 153

      // ArrayList removeIf(isEven) + replaceAll(inc) on [1, 2, 3, 4] -> [1, 3] -> [2, 4] -> get(1) = 4 (+4 -> 157)
      c.newObj(mAlC, mAlInit);
      c.u1(0x4d);  // loc2 = al
      for (int v : {1, 2, 3, 4}) {
        c.put({0x2c, (uint8_t)(0x03 + v)});
        c.is(idBoxI);
        c.op2u1(0xb6, mAlAdd, 0x57);
      }
      c.u1op(0x2c, 0xba, idEven);
      c.put({0x00, 0x00});
      c.op2(0xb9, mAlRemIf);
      c.put({0x02, 0x00, 0x57});
      c.u1op(0x2c, 0xba, idInc);
      c.put({0x00, 0x00});
      c.op2(0xb9, mAlRepAll);
      c.put({0x02, 0x00});
      c.put({0x2c, 0x04});
      c.iv(mAlGet);
      c.iv(idUnboxI);
      c.put({0x1a, 0x60, 0x3b});  // +4 -> 157

      // anyMatch/allMatch/noneMatch/toList on [2, 4] -> all even (1+1+0+2 = +4 -> 161)
      c.u1op(0x2c, 0xb9, mCollStream);
      c.put({0x01, 0x00});
      c.op2(0xba, idEven);
      c.put({0x00, 0x00});
      c.op2(0xb9, mStAny);
      c.put({0x02, 0x00, 0x1a, 0x60, 0x3b});
      c.u1op(0x2c, 0xb9, mCollStream);
      c.put({0x01, 0x00});
      c.op2(0xba, idEven);
      c.put({0x00, 0x00});
      c.op2(0xb9, mStAll);
      c.put({0x02, 0x00, 0x1a, 0x60, 0x3b});
      c.u1op(0x2c, 0xb9, mCollStream);
      c.put({0x01, 0x00});
      c.op2(0xba, idEven);
      c.put({0x00, 0x00});
      c.op2(0xb9, mStNone);
      c.put({0x02, 0x00, 0x1a, 0x60, 0x3b});
      c.u1op(0x2c, 0xb9, mCollStream);
      c.put({0x01, 0x00});
      c.op2(0xb9, mStToList);
      c.put({0x01, 0x00});
      c.op2(0xb9, mListSize);
      c.put({0x01, 0x00, 0x1a, 0x60, 0x3b});

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 12, 4, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL StreamTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("StreamTest"), "run", "()I", 161))
      return 1;
    gHeap.freeAll();
  }

  // M2. java.util.concurrent: Atomics, ReentrantLock+Condition, CountDownLatch, Semaphore,
  //     ConcurrentHashMap, BlockingQueue, ExecutorService+Future, CompletableFuture (interp + JIT)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("ConcTest");
    uint16_t mLmf = cw.mref("java/lang/invoke/LambdaMetafactory", "metafactory",
                            "(Ljava/lang/invoke/MethodHandles$Lookup;Ljava/lang/String;Ljava/lang/invoke/MethodType;"
                            "Ljava/lang/invoke/MethodType;Ljava/lang/invoke/MethodHandle;Ljava/lang/invoke/MethodType;)"
                            "Ljava/lang/invoke/CallSite;");
    uint16_t mhLmf = cw.addMethodHandle(6, mLmf);
    uint16_t mhWork = cw.addMethodHandle(6, cw.mref("ConcTest", "worker",
                                                    "(Ljava/util/concurrent/atomic/AtomicInteger;Ljava/util/concurrent/locks/ReentrantLock;"
                                                    "Ljava/util/concurrent/CountDownLatch;Ljava/util/concurrent/ConcurrentHashMap;"
                                                    "Ljava/util/concurrent/ArrayBlockingQueue;I)V"));
    uint16_t bsmWork = cw.addBootstrapMethod(mhLmf, {cw.addMethodType("()V"), mhWork, cw.addMethodType("()V")});
    uint16_t idWork = cw.addInvokeDynamic(bsmWork, "run",
                                          "(Ljava/util/concurrent/atomic/AtomicInteger;Ljava/util/concurrent/locks/ReentrantLock;"
                                          "Ljava/util/concurrent/CountDownLatch;Ljava/util/concurrent/ConcurrentHashMap;"
                                          "Ljava/util/concurrent/ArrayBlockingQueue;I)Ljava/lang/Runnable;");
    uint16_t mhCall = cw.addMethodHandle(6, cw.m("ConcTest.callTask:()Ljava/lang/Integer;"));
    uint16_t bsmCall = cw.addBootstrapMethod(mhLmf, {cw.addMethodType("()Ljava/lang/Object;"), mhCall, cw.addMethodType("()Ljava/lang/Integer;")});
    uint16_t idCall = cw.addInvokeDynamic(bsmCall, "call", "()Ljava/util/concurrent/Callable;");
    uint16_t mhSup = cw.addMethodHandle(6, cw.m("ConcTest.callTask:()Ljava/lang/Integer;"));
    uint16_t bsmSup = cw.addBootstrapMethod(mhLmf, {cw.addMethodType("()Ljava/lang/Object;"), mhSup, cw.addMethodType("()Ljava/lang/Integer;")});
    uint16_t idSup = cw.addInvokeDynamic(bsmSup, "get", "()Ljava/util/function/Supplier;");
    uint16_t mhAdd10 = cw.addMethodHandle(6, cw.m("ConcTest.add10:(Ljava/lang/Integer;)Ljava/lang/Integer;"));
    uint16_t bsmAdd10 = cw.addBootstrapMethod(mhLmf, {cw.addMethodType("(Ljava/lang/Object;)Ljava/lang/Object;"), mhAdd10, cw.addMethodType("(Ljava/lang/Integer;)Ljava/lang/Integer;")});
    uint16_t idAdd10 = cw.addInvokeDynamic(bsmAdd10, "apply", "()Ljava/util/function/Function;");
    uint16_t mhComb = cw.addMethodHandle(6, cw.m("ConcTest.addPair:(Ljava/lang/Integer;Ljava/lang/Integer;)Ljava/lang/Integer;"));
    uint16_t bsmComb = cw.addBootstrapMethod(mhLmf, {cw.addMethodType("(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;"), mhComb, cw.addMethodType("(Ljava/lang/Integer;Ljava/lang/Integer;)Ljava/lang/Integer;")});
    uint16_t idComb = cw.addInvokeDynamic(bsmComb, "apply", "()Ljava/util/function/BiFunction;");

    uint16_t cAi = cw.addClass("java/util/concurrent/atomic/AtomicInteger");
    uint16_t mAiInit = cw.m("java/util/concurrent/atomic/AtomicInteger.<init>:(I)V");
    uint16_t mAiInc = cw.m("java/util/concurrent/atomic/AtomicInteger.incrementAndGet:()I");
    uint16_t mAiCas = cw.m("java/util/concurrent/atomic/AtomicInteger.compareAndSet:(II)Z");
    uint16_t mAiGet = cw.m("java/util/concurrent/atomic/AtomicInteger.get:()I");
    uint16_t cRl = cw.addClass("java/util/concurrent/locks/ReentrantLock");
    uint16_t mRlInit = cw.m("java/util/concurrent/locks/ReentrantLock.<init>:()V");
    uint16_t mRlLock = cw.m("java/util/concurrent/locks/ReentrantLock.lock:()V");
    uint16_t mRlUnlock = cw.m("java/util/concurrent/locks/ReentrantLock.unlock:()V");
    uint16_t mRlHeld = cw.m("java/util/concurrent/locks/ReentrantLock.isHeldByCurrentThread:()Z");
    uint16_t cCdl = cw.addClass("java/util/concurrent/CountDownLatch");
    uint16_t mCdlInit = cw.m("java/util/concurrent/CountDownLatch.<init>:(I)V");
    uint16_t mCdlDown = cw.m("java/util/concurrent/CountDownLatch.countDown:()V");
    uint16_t mCdlAwait = cw.m("java/util/concurrent/CountDownLatch.await:()V");
    uint16_t cSem = cw.addClass("java/util/concurrent/Semaphore");
    uint16_t mSemInit = cw.m("java/util/concurrent/Semaphore.<init>:(I)V");
    uint16_t mSemTry = cw.m("java/util/concurrent/Semaphore.tryAcquire:()Z");
    uint16_t mSemRel = cw.m("java/util/concurrent/Semaphore.release:()V");
    uint16_t mSemAvail = cw.m("java/util/concurrent/Semaphore.availablePermits:()I");
    uint16_t cChm = cw.addClass("java/util/concurrent/ConcurrentHashMap");
    uint16_t mChmInit = cw.m("java/util/concurrent/ConcurrentHashMap.<init>:()V");
    uint16_t mChmPut = cw.m("java/util/concurrent/ConcurrentHashMap.put:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mChmSize = cw.m("java/util/concurrent/ConcurrentHashMap.size:()I");
    uint16_t cAbq = cw.addClass("java/util/concurrent/ArrayBlockingQueue");
    uint16_t mAbqInit = cw.m("java/util/concurrent/ArrayBlockingQueue.<init>:(I)V");
    uint16_t mAbqPut = cw.m("java/util/concurrent/ArrayBlockingQueue.put:(Ljava/lang/Object;)V");
    uint16_t mAbqTake = cw.m("java/util/concurrent/ArrayBlockingQueue.take:()Ljava/lang/Object;");
    uint16_t mExPool = cw.m("java/util/concurrent/Executors.newFixedThreadPool:(I)Ljava/util/concurrent/ExecutorService;");
    uint16_t mExExec = cw.im("java/util/concurrent/ExecutorService.execute:(Ljava/lang/Runnable;)V");
    uint16_t mExSub = cw.im("java/util/concurrent/ExecutorService.submit:(Ljava/util/concurrent/Callable;)Ljava/util/concurrent/Future;");
    uint16_t mExShut = cw.im("java/util/concurrent/ExecutorService.shutdown:()V");
    uint16_t mExAwait = cw.im("java/util/concurrent/ExecutorService.awaitTermination:(JLjava/util/concurrent/TimeUnit;)Z");
    uint16_t fTuSec = cw.f("java/util/concurrent/TimeUnit.SECONDS:Ljava/util/concurrent/TimeUnit;");
    uint16_t mFutGet = cw.im("java/util/concurrent/Future.get:()Ljava/lang/Object;");
    uint16_t mCfComp = cw.m("java/util/concurrent/CompletableFuture.completedFuture:(Ljava/lang/Object;)Ljava/util/concurrent/CompletableFuture;");
    uint16_t mCfSup = cw.m("java/util/concurrent/CompletableFuture.supplyAsync:(Ljava/util/function/Supplier;)Ljava/util/concurrent/CompletableFuture;");
    uint16_t mCfApply = cw.m("java/util/concurrent/CompletableFuture.thenApply:(Ljava/util/function/Function;)Ljava/util/concurrent/CompletableFuture;");
    uint16_t mCfComb = cw.m("java/util/concurrent/CompletableFuture.thenCombine:(Ljava/util/concurrent/CompletionStage;Ljava/util/function/BiFunction;)Ljava/util/concurrent/CompletableFuture;");
    uint16_t mCfJoin = cw.m("java/util/concurrent/CompletableFuture.join:()Ljava/lang/Object;");
    uint16_t mBoxI = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mUnboxI = cw.m("java/lang/Integer.intValue:()I");

    {
      // worker(ai, lock, latch, chm, bq, id): lock, ai.inc x 50, unlock, chm.put(id, id), bq.put(id), latch.countDown
      ByteBuf c;
      c.u1op(0x2b, 0xb6, mRlLock);
      c.put({0x03, 0x36, 6});  // i = 0
      size_t lp = c.b.size();
      c.put({0x15, 6, 0x10, 50});
      size_t br = c.br(0xa2);
      c.u1op(0x2a, 0xb6, mAiInc);
      c.put({0x57, 0x84, 6, 1});
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(br);
      c.u1op(0x2b, 0xb6, mRlUnlock);
      c.put({0x19, 3, 0x15, 5});
      c.is(mBoxI);
      c.u1op(0x59, 0xb6, mChmPut);
      c.u1(0x57);
      c.put({0x19, 4, 0x15, 5});
      c.is(mBoxI);
      c.iv(mAbqPut);
      c.u1op(0x2c, 0xb6, mCdlDown);
      c.u1(0xb1);
      cw.addMethod(0x0009, "worker",
                   "(Ljava/util/concurrent/atomic/AtomicInteger;Ljava/util/concurrent/locks/ReentrantLock;"
                   "Ljava/util/concurrent/CountDownLatch;Ljava/util/concurrent/ConcurrentHashMap;"
                   "Ljava/util/concurrent/ArrayBlockingQueue;I)V",
                   6, 7, std::move(c.b));
    }
    {
      ByteBuf c;
      c.put({0x10, 21});
      c.op2u1(0xb8, mBoxI, 0xb0);
      cw.addMethod(0x0009, "callTask", "()Ljava/lang/Integer;", 2, 0, std::move(c.b));
    }
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb6, mUnboxI);
      c.put({0x10, 10, 0x60});
      c.op2u1(0xb8, mBoxI, 0xb0);
      cw.addMethod(0x0009, "add10", "(Ljava/lang/Integer;)Ljava/lang/Integer;", 3, 1, std::move(c.b));
    }
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb6, mUnboxI);
      c.u1op(0x2b, 0xb6, mUnboxI);
      c.u1op(0x60, 0xb8, mBoxI);
      c.u1(0xb0);
      cw.addMethod(0x0009, "addPair", "(Ljava/lang/Integer;Ljava/lang/Integer;)Ljava/lang/Integer;", 3, 2, std::move(c.b));
    }
    {
      ByteBuf c;
      c.op2(0xbb, cAi);
      c.put({0x59, 0x03});
      c.op2u1(0xb7, mAiInit, 0x4b);  // loc0 = ai
      c.newObj(cRl, mRlInit);
      c.u1(0x4c);  // loc1 = lock
      c.op2(0xbb, cCdl);
      c.put({0x59, 0x07});
      c.op2u1(0xb7, mCdlInit, 0x4d);  // loc2 = latch(4)
      c.newObj(cChm, mChmInit);
      c.u1(0x4e);  // loc3 = chm
      c.op2(0xbb, cAbq);
      c.put({0x59, 0x10, 8});
      c.isp(mAbqInit);
      c.put({0x3a, 4});  // loc4 = bq
      c.u1op(0x05, 0xb8, mExPool);
      c.put({0x3a, 5});  // loc5 = pool(2)
      for (int id = 1; id <= 4; id++) {
        c.put({0x19, 5, 0x2a, 0x2b, 0x2c, 0x2d, 0x19, 4, (uint8_t)(0x03 + id)});
        c.op2(0xba, idWork);
        c.put({0x00, 0x00});
        c.op2(0xb9, mExExec);
        c.put({0x02, 0x00});
      }
      c.u1op(0x2c, 0xb6, mCdlAwait);  // wait for all 4 workers: ai=200, chm.size=4, bq has 1+2+3+4=10
      c.put({0x19, 5});
      c.op2(0xba, idCall);
      c.put({0x00, 0x00});
      c.op2(0xb9, mExSub);
      c.put({0x02, 0x00});
      c.op2(0xb9, mFutGet);
      c.put({0x01, 0x00});
      c.iv(mUnboxI);
      c.put({0x36, 6});  // loc6 = 21
      c.put({0x19, 5});
      c.op2(0xb9, mExShut);
      c.put({0x01, 0x00});
      c.put({0x19, 5, 0x10, 5, 0x85});
      c.op2(0xb2, fTuSec);
      c.op2(0xb9, mExAwait);
      c.put({0x04, 0x00, 0x57});
      // Drain bq (4 items summing to 10)
      for (int k = 0; k < 4; k++) {
        c.put({0x15, 6, 0x19, 4});
        c.iv(mAbqTake);
        c.iv(mUnboxI);
        c.put({0x60, 0x36, 6});
      }
      // Semaphore(1): tryAcquire -> 1, tryAcquire -> 0, release, availablePermits -> 1 (+2)
      c.op2(0xbb, cSem);
      c.put({0x59, 0x04});
      c.isp(mSemInit);
      c.u1op(0x59, 0xb6, mSemTry);
      c.put({0x15, 6, 0x60, 0x36, 6, 0x59});
      c.iv(mSemTry);
      c.put({0x15, 6, 0x60, 0x36, 6, 0x59});
      c.iv(mSemRel);
      c.iv(mSemAvail);
      c.put({0x15, 6, 0x60, 0x36, 6});
      // ReentrantLock isHeldByCurrentThread + AtomicInteger.compareAndSet(200, 205)
      c.u1op(0x2b, 0xb6, mRlLock);
      c.u1op(0x2b, 0xb6, mRlHeld);
      c.put({0x15, 6, 0x60, 0x36, 6, 0x2b});
      c.iv(mRlUnlock);
      c.put({0x2a, 0x11, 0x00, 200, 0x11, 0x00, 205});
      c.iv(mAiCas);
      c.put({0x15, 6, 0x60, 0x36, 6});
      // CompletableFuture.supplyAsync(21).thenApply(+10).thenCombine(completedFuture(5), +) = 36
      c.op2(0xba, idSup);
      c.put({0x00, 0x00});
      c.is(mCfSup);
      c.op2(0xba, idAdd10);
      c.put({0x00, 0x00});
      c.iv(mCfApply);
      c.u1op(0x08, 0xb8, mBoxI);
      c.is(mCfComp);
      c.op2(0xba, idComb);
      c.put({0x00, 0x00});
      c.iv(mCfComb);
      c.iv(mCfJoin);
      c.iv(mUnboxI);
      c.put({0x15, 6, 0x60, 0x36, 6});
      // Total: ai.get()(205) + chm.size()(4) + loc6(21+10+2+1+1+36=71) = 280
      c.u1op(0x2a, 0xb6, mAiGet);
      c.u1op(0x2d, 0xb6, mChmSize);
      c.put({0x60, 0x15, 6, 0x60, 0xac});
      cw.addMethod(0x0009, "run", "()I", 12, 8, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL ConcTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("ConcTest"), "run", "()I", 280))
      return 1;
    gHeap.freeAll();
  }

  // M3. java.nio.file, ByteBuffer, StandardCharsets & java.time (interp + JIT)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("NioTimeTest");
    uint16_t sDir = cw.addString("tmp/jvm_nio_test");
    uint16_t sSub = cw.addString("sub/../hello.txt");
    uint16_t sText = cw.addString("line1\nline2");
    uint16_t sDate = cw.addString("2024-01-31");
    uint16_t sPat = cw.addString("yyyy/MM/dd HH:mm");
    uint16_t sExpFmt = cw.addString("2024/02/29 14:30");
    uint16_t mPathOf = cw.im("java/nio/file/Path.of:(Ljava/lang/String;[Ljava/lang/String;)Ljava/nio/file/Path;");
    uint16_t mPathRes = cw.im("java/nio/file/Path.resolve:(Ljava/lang/String;)Ljava/nio/file/Path;");
    uint16_t mPathNorm = cw.im("java/nio/file/Path.normalize:()Ljava/nio/file/Path;");
    uint16_t mPathPar = cw.im("java/nio/file/Path.getParent:()Ljava/nio/file/Path;");
    uint16_t mFilesMk = cw.m("java/nio/file/Files.createDirectories:(Ljava/nio/file/Path;[Ljava/nio/file/attribute/FileAttribute;)Ljava/nio/file/Path;");
    uint16_t mFilesWs = cw.m("java/nio/file/Files.writeString:(Ljava/nio/file/Path;Ljava/lang/CharSequence;[Ljava/nio/file/OpenOption;)Ljava/nio/file/Path;");
    uint16_t mFilesRs = cw.m("java/nio/file/Files.readString:(Ljava/nio/file/Path;)Ljava/lang/String;");
    uint16_t mFilesLines = cw.m("java/nio/file/Files.readAllLines:(Ljava/nio/file/Path;)Ljava/util/List;");
    uint16_t mFilesSize = cw.m("java/nio/file/Files.size:(Ljava/nio/file/Path;)J");
    uint16_t mFilesList = cw.m("java/nio/file/Files.list:(Ljava/nio/file/Path;)Ljava/util/stream/Stream;");
    uint16_t mFilesDel = cw.m("java/nio/file/Files.deleteIfExists:(Ljava/nio/file/Path;)Z");
    uint16_t mStCount = cw.im("java/util/stream/Stream.count:()J");
    uint16_t mListSize = cw.im("java/util/List.size:()I");
    uint16_t mBbAlloc = cw.m("java/nio/ByteBuffer.allocate:(I)Ljava/nio/ByteBuffer;");
    uint16_t mBbOrder = cw.m("java/nio/ByteBuffer.order:(Ljava/nio/ByteOrder;)Ljava/nio/ByteBuffer;");
    uint16_t fLe = cw.f("java/nio/ByteOrder.LITTLE_ENDIAN:Ljava/nio/ByteOrder;");
    uint16_t mBbPutI = cw.m("java/nio/ByteBuffer.putInt:(I)Ljava/nio/ByteBuffer;");
    uint16_t mBbPutD = cw.m("java/nio/ByteBuffer.putDouble:(D)Ljava/nio/ByteBuffer;");
    uint16_t mBbFlip = cw.m("java/nio/ByteBuffer.flip:()Ljava/nio/ByteBuffer;");
    uint16_t mBbGetI = cw.m("java/nio/ByteBuffer.getInt:()I");
    uint16_t mBbGetD = cw.m("java/nio/ByteBuffer.getDouble:()D");
    uint16_t mBbRem = cw.m("java/nio/ByteBuffer.remaining:()I");
    uint16_t fUtf8 = cw.f("java/nio/charset/StandardCharsets.UTF_8:Ljava/nio/charset/Charset;");
    uint16_t cStr = cw.addClass("java/lang/String");
    uint16_t mStrInitBC = cw.m("java/lang/String.<init>:([BLjava/nio/charset/Charset;)V");
    uint16_t mStrBytes = cw.m("java/lang/String.getBytes:(Ljava/nio/charset/Charset;)[B");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mLdParse = cw.m("java/time/LocalDate.parse:(Ljava/lang/CharSequence;)Ljava/time/LocalDate;");
    uint16_t mLdPlusM = cw.m("java/time/LocalDate.plusMonths:(J)Ljava/time/LocalDate;");
    uint16_t mLdLeap = cw.m("java/time/LocalDate.isLeapYear:()Z");
    uint16_t mLdAtT = cw.m("java/time/LocalDate.atTime:(II)Ljava/time/LocalDateTime;");
    uint16_t mDtfPat = cw.m("java/time/format/DateTimeFormatter.ofPattern:(Ljava/lang/String;)Ljava/time/format/DateTimeFormatter;");
    uint16_t mLdtFmt = cw.m("java/time/LocalDateTime.format:(Ljava/time/format/DateTimeFormatter;)Ljava/lang/String;");
    uint16_t mLdtParse2 = cw.m("java/time/LocalDateTime.parse:(Ljava/lang/CharSequence;Ljava/time/format/DateTimeFormatter;)Ljava/time/LocalDateTime;");
    uint16_t mLdtHour = cw.m("java/time/LocalDateTime.getHour:()I");
    uint16_t mInstSec = cw.m("java/time/Instant.ofEpochSecond:(J)Ljava/time/Instant;");
    uint16_t mInstPlus = cw.m("java/time/Instant.plusSeconds:(J)Ljava/time/Instant;");
    uint16_t mDurBet = cw.m("java/time/Duration.between:(Ljava/time/temporal/Temporal;Ljava/time/temporal/Temporal;)Ljava/time/Duration;");
    uint16_t mDurSec = cw.m("java/time/Duration.toSeconds:()J");
    uint16_t mPerBet = cw.m("java/time/Period.between:(Ljava/time/LocalDate;Ljava/time/LocalDate;)Ljava/time/Period;");
    uint16_t mPerDays = cw.m("java/time/Period.getDays:()I");
    uint16_t cStrArr = cw.addClass("java/lang/String");
    uint16_t cFa = cw.addClass("java/nio/file/attribute/FileAttribute");
    uint16_t cOo = cw.addClass("java/nio/file/OpenOption");
    uint16_t dVal = cw.addDouble(12.5);

    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // acc = 0 (loc0)
      // Path.of("tmp/jvm_nio_test").resolve("sub/../hello.txt").normalize()
      c.ldc(sDir);
      c.u1op(0x03, 0xbd, cStrArr);
      c.op2u1(0xb8, mPathOf, 0x4c);  // loc1 = dir
      c.u1op(0x2b, 0x13, sSub);
      c.op2(0xb9, mPathRes);
      c.put({0x02, 0x00});
      c.op2(0xb9, mPathNorm);
      c.put({0x01, 0x00, 0x4d});  // loc2 = file
      c.u1op(0x2c, 0xb9, mPathPar);
      c.put({0x01, 0x00, 0x03});
      c.op2(0xbd, cFa);
      c.op2u1(0xb8, mFilesMk, 0x57);
      c.u1op(0x2c, 0x13, sText);
      c.u1op(0x03, 0xbd, cOo);
      c.op2u1(0xb8, mFilesWs, 0x57);
      // readString == sText (+10), readAllLines.size == 2 (+2), size == 11 (+11), list.count == 1 (+1)
      c.u1op(0x2c, 0xb8, mFilesRs);
      c.ldc(sText);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});
      c.u1op(0x2c, 0xb8, mFilesLines);
      c.op2(0xb9, mListSize);
      c.put({0x01, 0x00, 0x1a, 0x60, 0x3b});
      c.u1op(0x2c, 0xb8, mFilesSize);
      c.put({0x88, 0x1a, 0x60, 0x3b});
      c.u1op(0x2b, 0xb8, mFilesList);
      c.op2(0xb9, mStCount);
      c.put({0x01, 0x00, 0x88, 0x1a, 0x60, 0x3b});
      c.u1op(0x2c, 0xb8, mFilesDel);
      c.put({0x57, 0x2b});
      c.op2u1(0xb8, mFilesDel, 0x57);  // acc = 24

      // ByteBuffer LITTLE_ENDIAN putInt(100) + putDouble(12.5) + flip -> getInt + (int)getDouble + remaining(0) = +112 -> 136
      c.put({0x10, 16});
      c.is(mBbAlloc);
      c.op2(0xb2, fLe);
      c.iv(mBbOrder);
      c.put({0x10, 100});
      c.iv(mBbPutI);
      c.op2(0x14, dVal);
      c.iv(mBbPutD);
      c.iv(mBbFlip);
      c.u1op(0x59, 0xb6, mBbGetI);
      c.put({0x1a, 0x60, 0x3b, 0x59});
      c.iv(mBbGetD);
      c.put({0x8e, 0x1a, 0x60, 0x3b});
      c.iv(mBbRem);
      c.put({0x1a, 0x60, 0x3b});

      // StandardCharsets.UTF_8 round-trip new String(sText.getBytes(UTF_8), UTF_8).equals(sText) (+5 -> 141)
      c.op2(0xbb, cStr);
      c.u1op(0x59, 0x13, sText);
      c.op2(0xb2, fUtf8);
      c.iv(mStrBytes);
      c.op2(0xb2, fUtf8);
      c.isp(mStrInitBC);
      c.ldc(sText);
      c.iv(mStrEq);
      c.put({0x08, 0x68, 0x1a, 0x60, 0x3b});

      // java.time: LocalDate.parse("2024-01-31").plusMonths(1) -> 2024-02-29 (leap=1), atTime(14,30) formatted & parsed back (hour=14)
      c.ldc(sDate);
      c.op2u1(0xb8, mLdParse, 0x4e);  // loc3 = 2024-01-31
      c.put({0x2d, 0x04, 0x85});
      c.iv(mLdPlusM);
      c.put({0x3a, 4});  // loc4 = 2024-02-29
      c.put({0x19, 4});
      c.iv(mLdLeap);
      c.put({0x1a, 0x60, 0x3b});  // +1 -> 142
      c.ldc(sPat);
      c.is(mDtfPat);
      c.put({0x3a, 5});  // loc5 = fmt
      c.put({0x19, 4, 0x10, 14, 0x10, 30});
      c.iv(mLdAtT);
      c.put({0x19, 5});
      c.iv(mLdtFmt);
      c.u1op(0x59, 0x13, sExpFmt);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});  // +10 -> 152
      c.put({0x19, 5});
      c.is(mLdtParse2);
      c.iv(mLdtHour);
      c.put({0x1a, 0x60, 0x3b});  // +14 -> 166
      // Duration.between(Instant(1000), Instant(1000).plusSeconds(45)).toSeconds() == 45 -> 211
      c.put({0x11, 0x03, 0xe8, 0x85});
      c.is(mInstSec);
      c.put({0x59, 0x10, 45, 0x85});
      c.iv(mInstPlus);
      c.is(mDurBet);
      c.iv(mDurSec);
      c.put({0x88, 0x1a, 0x60, 0x3b});
      // Period.between(2024-01-31, 2024-02-29).getDays() == 29 -> 240
      c.put({0x2d, 0x19, 4});
      c.is(mPerBet);
      c.iv(mPerDays);
      c.put({0x1a, 0x60, 0x3b});

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 6, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL NioTimeTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("NioTimeTest"), "run", "()I", 240))
      return 1;
    gHeap.freeAll();
  }

  // M4. BigDecimal, LinkedHashMap, TreeSet, BitSet, Base64, Scanner, CRC32/Adler32/GZIP (interp + JIT)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("StdlibTest");
    uint16_t cBd = cw.addClass("java/math/BigDecimal");
    uint16_t mBdInit = cw.m("java/math/BigDecimal.<init>:(Ljava/lang/String;)V");
    uint16_t mBdDiv = cw.m("java/math/BigDecimal.divide:(Ljava/math/BigDecimal;ILjava/math/RoundingMode;)Ljava/math/BigDecimal;");
    uint16_t mBdStr = cw.m("java/math/BigDecimal.toPlainString:()Ljava/lang/String;");
    uint16_t fRmHu = cw.f("java/math/RoundingMode.HALF_UP:Ljava/math/RoundingMode;");
    uint16_t cLhm = cw.addClass("java/util/LinkedHashMap");
    uint16_t mLhmInit = cw.m("java/util/LinkedHashMap.<init>:()V");
    uint16_t mLhmPut = cw.m("java/util/LinkedHashMap.put:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mLhmKeys = cw.m("java/util/LinkedHashMap.keySet:()Ljava/util/Set;");
    uint16_t mItr = cw.im("java/util/Set.iterator:()Ljava/util/Iterator;");
    uint16_t mItrNext = cw.im("java/util/Iterator.next:()Ljava/lang/Object;");
    uint16_t cTs = cw.addClass("java/util/TreeSet");
    uint16_t mTsInit = cw.m("java/util/TreeSet.<init>:()V");
    uint16_t mTsAdd = cw.m("java/util/TreeSet.add:(Ljava/lang/Object;)Z");
    uint16_t mTsFirst = cw.m("java/util/TreeSet.first:()Ljava/lang/Object;");
    uint16_t cBs = cw.addClass("java/util/BitSet");
    uint16_t mBsInit = cw.m("java/util/BitSet.<init>:()V");
    uint16_t mBsSet = cw.m("java/util/BitSet.set:(I)V");
    uint16_t mBsCard = cw.m("java/util/BitSet.cardinality:()I");
    uint16_t mB64Enc = cw.m("java/util/Base64.getEncoder:()Ljava/util/Base64$Encoder;");
    uint16_t mB64Dec = cw.m("java/util/Base64.getDecoder:()Ljava/util/Base64$Decoder;");
    uint16_t mEncStr = cw.m("java/util/Base64$Encoder.encodeToString:([B)Ljava/lang/String;");
    uint16_t mDecStr = cw.m("java/util/Base64$Decoder.decode:(Ljava/lang/String;)[B");
    uint16_t cSc = cw.addClass("java/util/Scanner");
    uint16_t mScInit = cw.m("java/util/Scanner.<init>:(Ljava/lang/String;)V");
    uint16_t mScDelim = cw.m("java/util/Scanner.useDelimiter:(Ljava/lang/String;)Ljava/util/Scanner;");
    uint16_t mScNextI = cw.m("java/util/Scanner.nextInt:()I");
    uint16_t cCrc = cw.addClass("java/util/zip/CRC32");
    uint16_t mCrcInit = cw.m("java/util/zip/CRC32.<init>:()V");
    uint16_t mCrcUpd = cw.m("java/util/zip/CRC32.update:([B)V");
    uint16_t mCrcVal = cw.m("java/util/zip/CRC32.getValue:()J");
    uint16_t cBaos = cw.addClass("java/io/ByteArrayOutputStream");
    uint16_t mBaosInit = cw.m("java/io/ByteArrayOutputStream.<init>:()V");
    uint16_t mBaosArr = cw.m("java/io/ByteArrayOutputStream.toByteArray:()[B");
    uint16_t cBais = cw.addClass("java/io/ByteArrayInputStream");
    uint16_t mBaisInit = cw.m("java/io/ByteArrayInputStream.<init>:([B)V");
    uint16_t cGzo = cw.addClass("java/util/zip/GZIPOutputStream");
    uint16_t mGzoInit = cw.m("java/util/zip/GZIPOutputStream.<init>:(Ljava/io/OutputStream;)V");
    uint16_t mGzoW = cw.m("java/util/zip/GZIPOutputStream.write:([B)V");
    uint16_t mGzoCl = cw.m("java/util/zip/GZIPOutputStream.close:()V");
    uint16_t cGzi = cw.addClass("java/util/zip/GZIPInputStream");
    uint16_t mGziInit = cw.m("java/util/zip/GZIPInputStream.<init>:(Ljava/io/InputStream;)V");
    uint16_t mGziRead = cw.m("java/util/zip/GZIPInputStream.read:([B)I");
    uint16_t mStrBytes = cw.m("java/lang/String.getBytes:()[B");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mBoxI = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mUnboxI = cw.m("java/lang/Integer.intValue:()I");
    uint16_t sBd1 = cw.addString("10.00"), sBd2 = cw.addString("3"), sBdExp = cw.addString("3.33");
    uint16_t sCsv = cw.addString("10,20,30"), sCom = cw.addString(",");
    uint16_t s123 = cw.addString("123456789");
    uint16_t sGzTxt = cw.addString("hello rivr gzip hello rivr gzip hello rivr gzip!");
    uint16_t sB64Exp = cw.addString("MTIzNDU2Nzg5");

    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // acc = 0
      // 1) BigDecimal("10.00").divide(BigDecimal("3"), 2, HALF_UP).toPlainString() == "3.33" (+20)
      c.op2(0xbb, cBd);
      c.u1op(0x59, 0x13, sBd1);
      c.isp(mBdInit);
      c.op2(0xbb, cBd);
      c.u1op(0x59, 0x13, sBd2);
      c.isp(mBdInit);
      c.u1op(0x05, 0xb2, fRmHu);
      c.iv(mBdDiv);
      c.iv(mBdStr);
      c.ldc(sBdExp);
      c.iv(mStrEq);
      c.put({0x10, 20, 0x68, 0x1a, 0x60, 0x3b});

      // 2) LinkedHashMap preserves insertion order (30, 10, 20) -> first key == 30 (+30 -> 50)
      c.newObj(cLhm, mLhmInit);
      for (int v : {30, 10, 20}) {
        c.put({0x59, 0x10, (uint8_t)v});
        c.is(mBoxI);
        c.u1op(0x59, 0xb6, mLhmPut);
        c.u1(0x57);
      }
      c.iv(mLhmKeys);
      c.op2(0xb9, mItr);
      c.put({0x01, 0x00});
      c.op2(0xb9, mItrNext);
      c.put({0x01, 0x00});
      c.iv(mUnboxI);
      c.put({0x1a, 0x60, 0x3b});

      // 3) TreeSet sorted order (30, 10, 20) -> first == 10 (+10 -> 60)
      c.newObj(cTs, mTsInit);
      for (int v : {30, 10, 20}) {
        c.put({0x59, 0x10, (uint8_t)v});
        c.is(mBoxI);
        c.op2u1(0xb6, mTsAdd, 0x57);
      }
      c.iv(mTsFirst);
      c.iv(mUnboxI);
      c.put({0x1a, 0x60, 0x3b});

      // 4) BitSet set(1), set(65), set(130) -> cardinality == 3 (+3 -> 63)
      c.newObj(cBs, mBsInit);
      for (int bit : {1, 65, 130}) {
        c.put({0x59, 0x11, (uint8_t)(bit >> 8), (uint8_t)bit});
        c.iv(mBsSet);
      }
      c.iv(mBsCard);
      c.put({0x1a, 0x60, 0x3b});

      // 5) Base64 encode("123456789") == "MTIzNDU2Nzg5" (+10) & decode length == 9 (+9 -> 82)
      c.is(mB64Enc);
      c.ldc(s123);
      c.iv(mStrBytes);
      c.iv(mEncStr);
      c.u1op(0x59, 0x13, sB64Exp);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});
      c.is(mB64Dec);
      c.u1op(0x5f, 0xb6, mDecStr);
      c.put({0xbe, 0x1a, 0x60, 0x3b});

      // 6) Scanner("10,20,30").useDelimiter(",") -> 10+20+30 = 60 (+60 -> 142)
      c.op2(0xbb, cSc);
      c.u1op(0x59, 0x13, sCsv);
      c.isp(mScInit);
      c.ldc(sCom);
      c.iv(mScDelim);
      for (int k = 0; k < 3; k++) {
        c.u1op(0x59, 0xb6, mScNextI);
        c.put({0x1a, 0x60, 0x3b});
      }
      c.u1(0x57);

      // 7) CRC32("123456789") == 0xCBF43926L (+15 -> 157)
      c.newObj(cCrc, mCrcInit);
      c.u1op(0x59, 0x13, s123);
      c.iv(mStrBytes);
      c.iv(mCrcUpd);
      c.op2u1(0xb6, mCrcVal, 0x88);  // (int)0xCBF43926
      uint16_t kCrc = cw.addInt((int32_t)0xCBF43926u);
      c.ldc(kCrc);
      c.put({0xa0, 0x00, 0x08, 0x1a, 0x10, 15, 0x60, 0x3b});

      // 8) GZIPOutputStream -> GZIPInputStream round-trip (48 bytes -> compressed < 48 -> decompressed == 48) (+48 -> 205)
      c.newObj(cBaos, mBaosInit);
      c.u1(0x4c);  // loc1 = baos
      c.op2(0xbb, cGzo);
      c.put({0x59, 0x2b});
      c.isp(mGzoInit);
      c.u1op(0x59, 0x13, sGzTxt);
      c.iv(mStrBytes);
      c.iv(mGzoW);
      c.iv(mGzoCl);
      c.op2(0xbb, cGzi);
      c.u1op(0x59, 0xbb, cBais);
      c.put({0x59, 0x2b});
      c.iv(mBaosArr);
      c.isp(mBaisInit);
      c.isp(mGziInit);
      c.put({0x10, 64, 0xbc, 8});
      c.iv(mGziRead);
      c.put({0x1a, 0x60, 0x3b});

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 4, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL StdlibTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("StdlibTest"), "run", "()I", 205))
      return 1;
    gHeap.freeAll();
  }

  // M5. Modern Java 11–21 Language Features:
  //     Record (ObjectMethods.bootstrap), SwitchBootstraps.typeSwitch, Interface default methods
  //     (more-specific sub-interface + Iface.super.m()), String Java 11-15, Throwable suppressed,
  //     RuntimeVisibleAnnotations (interp + JIT)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);

    // Interface hierarchy with default methods: IfaceA.val()=10, IfaceB extends IfaceA overrides val()=25
    {
      ClassWriter ia("IfaceA", "java/lang/Object", 0x0601);
      ByteBuf c;
      c.put({0x10, 10, 0xac});
      ia.addMethod(0x0001, "val", "()I", 2, 1, c);
      if (!ia.loadInto(rt))
        return 1;
    }
    {
      ClassWriter ib("IfaceB", "java/lang/Object", 0x0601);
      ib.addInterface("IfaceA");
      ByteBuf c;
      c.put({0x10, 25, 0xac});
      ib.addMethod(0x0001, "val", "()I", 2, 1, c);
      if (!ib.loadInto(rt))
        return 1;
    }
    {
      // ImplSub implements IfaceA, IfaceB (inherits IfaceB.val()=25, plus superVal() calls IfaceA.super.val()=10 via invokespecial)
      ClassWriter im("ImplSub");
      im.addInterface("IfaceA");
      im.addInterface("IfaceB");
      uint16_t oi = im.m("java/lang/Object.<init>:()V");
      uint16_t mIaVal = im.im("IfaceA.val:()I");
      {
        ByteBuf c;
        c.u1op(0x2a, 0xb7, oi);
        c.u1(0xb1);
        im.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      }
      {
        ByteBuf c;
        c.u1op(0x2a, 0xb7, mIaVal);
        c.u1(0xac);
        im.addMethod(0x0001, "superVal", "()I", 2, 1, c);
      }
      if (!im.loadInto(rt))
        return 1;
    }
    // Java 16 record RecPt(int x, String tag) with ObjectMethods.bootstrap for equals/hashCode/toString
    {
      ClassWriter rw("RecPt", "java/lang/Record", 0x0031);
      rw.addField(0x0012, "x", "I");
      rw.addField(0x0012, "tag", "Ljava/lang/String;");
      uint16_t fX = rw.f("RecPt.x:I");
      uint16_t fTag = rw.f("RecPt.tag:Ljava/lang/String;");
      uint16_t rInit = rw.m("java/lang/Record.<init>:()V");
      uint16_t mBsm = rw.mref("java/lang/runtime/ObjectMethods", "bootstrap",
                              "(Ljava/lang/invoke/MethodHandles$Lookup;Ljava/lang/String;Ljava/lang/invoke/TypeDescriptor;"
                              "Ljava/lang/Class;Ljava/lang/String;[Ljava/lang/invoke/MethodHandle;)Ljava/lang/Object;");
      uint16_t mhBsm = rw.addMethodHandle(6, mBsm);
      uint16_t mhX = rw.addMethodHandle(1, fX);
      uint16_t mhTag = rw.addMethodHandle(1, fTag);
      uint16_t bsmIdx = rw.addBootstrapMethod(mhBsm, {rw.thisCls, rw.addString("x;tag"), mhX, mhTag});
      uint16_t idEq = rw.addInvokeDynamic(bsmIdx, "equals", "(LRecPt;Ljava/lang/Object;)Z");
      uint16_t idHc = rw.addInvokeDynamic(bsmIdx, "hashCode", "(LRecPt;)I");
      uint16_t idTs = rw.addInvokeDynamic(bsmIdx, "toString", "(LRecPt;)Ljava/lang/String;");
      {
        ByteBuf c;
        c.u1op(0x2a, 0xb7, rInit);
        c.put({0x2a, 0x1b});
        c.pf(fX);
        c.put({0x2a, 0x2c});
        c.op2u1(0xb5, fTag, 0xb1);
        rw.addMethod(0x0001, "<init>", "(ILjava/lang/String;)V", 3, 3, std::move(c.b));
      }
      {
        ByteBuf c;
        c.put({0x2a, 0x2b});
        c.op2(0xba, idEq);
        c.put({0x00, 0x00, 0xac});
        rw.addMethod(0x0001, "equals", "(Ljava/lang/Object;)Z", 3, 2, std::move(c.b));
      }
      {
        ByteBuf c;
        c.u1op(0x2a, 0xba, idHc);
        c.put({0x00, 0x00, 0xac});
        rw.addMethod(0x0001, "hashCode", "()I", 2, 1, c);
      }
      {
        ByteBuf c;
        c.u1op(0x2a, 0xba, idTs);
        c.put({0x00, 0x00, 0xb0});
        rw.addMethod(0x0001, "toString", "()Ljava/lang/String;", 2, 1, std::move(c.b));
      }
      if (!rw.loadInto(rt))
        return 1;
    }
    // Annotation interface MyTag { String value(); int rank(); }
    {
      ClassWriter aw("MyTag", "java/lang/Object", 0x2601);
      aw.addInterface("java/lang/annotation/Annotation");
      if (!aw.loadInto(rt))
        return 1;
    }
    // Annotated + SwitchBootstraps + String11 + Suppressed driver class
    {
      ClassWriter cw("ModernTest");
      uint16_t uVal = cw.addUtf8("value"), uRank = cw.addUtf8("rank"), uOk = cw.addUtf8("ok");
      uint16_t iSeven = cw.addInt(7);
      cw.addClassAnno("LMyTag;", {{uVal, 's', uOk}, {uRank, 'I', iSeven}});

      uint16_t mTsBsm = cw.mref("java/lang/runtime/SwitchBootstraps", "typeSwitch",
                                "(Ljava/lang/invoke/MethodHandles$Lookup;Ljava/lang/String;Ljava/lang/invoke/MethodType;[Ljava/lang/Object;)"
                                "Ljava/lang/invoke/CallSite;");
      uint16_t mhTsBsm = cw.addMethodHandle(6, mTsBsm);
      uint16_t bsmSw = cw.addBootstrapMethod(mhTsBsm, {cw.addClass("java/lang/String"), cw.addClass("java/lang/Integer"), cw.addClass("RecPt")});
      uint16_t idSw = cw.addInvokeDynamic(bsmSw, "typeSwitch", "(Ljava/lang/Object;I)I");

      uint16_t cRec = cw.addClass("RecPt");
      uint16_t mRecInit = cw.m("RecPt.<init>:(ILjava/lang/String;)V");
      uint16_t mRecEq = cw.m("RecPt.equals:(Ljava/lang/Object;)Z");
      uint16_t mRecHc = cw.m("RecPt.hashCode:()I");
      uint16_t mRecTs = cw.m("RecPt.toString:()Ljava/lang/String;");
      uint16_t cImpl = cw.addClass("ImplSub");
      uint16_t mImplInit = cw.m("ImplSub.<init>:()V");
      uint16_t mIaVal = cw.im("IfaceA.val:()I");
      uint16_t mSuperVal = cw.m("ImplSub.superVal:()I");
      uint16_t mStrStrip = cw.m("java/lang/String.strip:()Ljava/lang/String;");
      uint16_t mStrBlank = cw.m("java/lang/String.isBlank:()Z");
      uint16_t mStrRep = cw.m("java/lang/String.repeat:(I)Ljava/lang/String;");
      uint16_t mStrLines = cw.m("java/lang/String.lines:()Ljava/util/stream/Stream;");
      uint16_t mStCnt = cw.im("java/util/stream/Stream.count:()J");
      uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
      uint16_t cRe = cw.addClass("java/lang/RuntimeException");
      uint16_t mReInit = cw.m("java/lang/RuntimeException.<init>:(Ljava/lang/String;)V");
      uint16_t mAddSup = cw.m("java/lang/Throwable.addSuppressed:(Ljava/lang/Throwable;)V");
      uint16_t mGetSup = cw.m("java/lang/Throwable.getSuppressed:()[Ljava/lang/Throwable;");
      uint16_t cMyTag = cw.addClass("MyTag");
      uint16_t mClsIsAnno = cw.m("java/lang/Class.isAnnotationPresent:(Ljava/lang/Class;)Z");
      uint16_t mClsGetAnno = cw.m("java/lang/Class.getAnnotation:(Ljava/lang/Class;)Ljava/lang/annotation/Annotation;");
      uint16_t mTagRank = cw.im("MyTag.rank:()I");
      uint16_t mBoxI = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
      uint16_t sHi = cw.addString("hi"), sRecExp = cw.addString("RecPt[x=7, tag=hi]");
      uint16_t sSp = cw.addString("  ab \t"), sAb3 = cw.addString("ababab"), sBlank = cw.addString(" \t\n ");
      uint16_t sMulti = cw.addString("a\nb\r\nc");

      ByteBuf c;
      c.put({0x03, 0x3b});  // acc = 0
      // 1) Record equals, hashCode, toString
      c.op2(0xbb, cRec);
      c.put({0x59, 0x10, 7});
      c.ldc(sHi);
      c.op2u1(0xb7, mRecInit, 0x4c);  // loc1 = p1
      c.op2(0xbb, cRec);
      c.put({0x59, 0x10, 7});
      c.ldc(sHi);
      c.op2u1(0xb7, mRecInit, 0x4d);  // loc2 = p2
      c.put({0x2b, 0x2c});
      c.iv(mRecEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});  // +10
      c.u1op(0x2b, 0xb6, mRecHc);
      c.u1op(0x2c, 0xb6, mRecHc);
      c.put({0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});  // +10 -> 20
      c.u1op(0x2b, 0xb6, mRecTs);
      c.ldc(sRecExp);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});  // +10 -> 30

      // 2) SwitchBootstraps.typeSwitch: String->0, Integer->1, RecPt->2, null->-1 -> (0+1+2-1)=+2 -> 32
      c.ldc(sHi);
      c.u1op(0x03, 0xba, idSw);
      c.put({0x00, 0x00, 0x1a, 0x60, 0x3b});
      c.put({0x10, 9});
      c.is(mBoxI);
      c.u1op(0x03, 0xba, idSw);
      c.put({0x00, 0x00, 0x1a, 0x60, 0x3b});
      c.put({0x2b, 0x03});
      c.op2(0xba, idSw);
      c.put({0x00, 0x00, 0x1a, 0x60, 0x3b});
      c.put({0x01, 0x03});
      c.op2(0xba, idSw);
      c.put({0x00, 0x00, 0x1a, 0x60, 0x3b});

      // 3) Interface default method: ImplSub.val() via IfaceA == 25, superVal() == 10 (+35 -> 67)
      c.newObj(cImpl, mImplInit);
      c.u1op(0x59, 0xb9, mIaVal);
      c.put({0x01, 0x00, 0x1a, 0x60, 0x3b});
      c.iv(mSuperVal);
      c.put({0x1a, 0x60, 0x3b});

      // 4) String Java 11-15: strip().repeat(3) == "ababab" (+10), isBlank (+1), lines().count() == 3 (+3 -> 81)
      c.ldc(sSp);
      c.iv(mStrStrip);
      c.u1op(0x06, 0xb6, mStrRep);
      c.ldc(sAb3);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});
      c.ldc(sBlank);
      c.iv(mStrBlank);
      c.put({0x1a, 0x60, 0x3b});
      c.ldc(sMulti);
      c.iv(mStrLines);
      c.op2(0xb9, mStCnt);
      c.put({0x01, 0x00, 0x88, 0x1a, 0x60, 0x3b});

      // 5) Throwable.addSuppressed / getSuppressed (+1 -> 82)
      c.op2(0xbb, cRe);
      c.u1op(0x59, 0x13, sHi);
      c.isp(mReInit);
      c.u1op(0x59, 0xbb, cRe);
      c.u1op(0x59, 0x13, sHi);
      c.isp(mReInit);
      c.iv(mAddSup);
      c.iv(mGetSup);
      c.put({0xbe, 0x1a, 0x60, 0x3b});

      // 6) RuntimeVisibleAnnotations: ModernTest.class.isAnnotationPresent(MyTag.class) (+1), getAnnotation(MyTag.class).rank() (+7 -> 90)
      c.ldc(cw.thisCls);
      c.u1op(0x59, 0x13, cMyTag);
      c.iv(mClsIsAnno);
      c.put({0x1a, 0x60, 0x3b});
      c.ldc(cMyTag);
      c.iv(mClsGetAnno);
      c.op2(0xb9, mTagRank);
      c.put({0x01, 0x00, 0x1a, 0x60, 0x3b});

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 4, c);
      cw.addMethodAnno(0, "LMyTag;", {{uVal, 's', uOk}, {uRank, 'I', iSeven}});
      if (!cw.loadInto(rt))
        return fprintf(stderr, "FAIL ModernTest load\n"), 1;
    }
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("ModernTest"), "run", "()I", 90))
      return 1;
    // Also verify Method.isAnnotationPresent directly
    JClass* mc = rt.findClass("ModernTest");
    JClass* tc = rt.findClass("MyTag");
    if (mc->methods.empty() || !jvmFindAnnoInVec(mc->methods[0].annotations, tc))
      return fprintf(stderr, "FAIL Method RuntimeVisibleAnnotations\n"), 1;
    gHeap.freeAll();
  }

  // M6. Remaining edge-case coverage: Condition await/signal across threads, AtomicLong/Bool/Ref,
  //     LinkedBlockingQueue, CompletableFuture.thenCompose/allOf, SwitchBootstraps.enumSwitch,
  //     BigDecimal HALF_EVEN/FLOOR/CEILING/compareTo/equals, Adler32, Base64 URL, String.formatted,
  //     Files.copy/move, Collectors.toMap/averagingDouble (interp + JIT)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    auto colB = buildColorEnumClass();
    if (!rt.loadBytes(colB.data(), colB.size()))
      return 1;
    ClassWriter cw("EdgeTest");
    uint16_t mLmf = cw.mref("java/lang/invoke/LambdaMetafactory", "metafactory",
                            "(Ljava/lang/invoke/MethodHandles$Lookup;Ljava/lang/String;Ljava/lang/invoke/MethodType;"
                            "Ljava/lang/invoke/MethodType;Ljava/lang/invoke/MethodHandle;Ljava/lang/invoke/MethodType;)"
                            "Ljava/lang/invoke/CallSite;");
    uint16_t mhLmf = cw.addMethodHandle(6, mLmf);
    uint16_t mhSig = cw.addMethodHandle(6, cw.mref("EdgeTest", "signaler",
                                                   "(Ljava/util/concurrent/locks/ReentrantLock;"
                                                   "Ljava/util/concurrent/locks/Condition;"
                                                   "Ljava/util/concurrent/atomic/AtomicBoolean;)V"));
    uint16_t bsmSig = cw.addBootstrapMethod(mhLmf, {cw.addMethodType("()V"), mhSig, cw.addMethodType("()V")});
    uint16_t idSig = cw.addInvokeDynamic(bsmSig, "run",
                                         "(Ljava/util/concurrent/locks/ReentrantLock;"
                                         "Ljava/util/concurrent/locks/Condition;"
                                         "Ljava/util/concurrent/atomic/AtomicBoolean;)Ljava/lang/Runnable;");
    uint16_t mhComp = cw.addMethodHandle(6, cw.m("EdgeTest.composeNext:(Ljava/lang/Integer;)Ljava/util/concurrent/CompletableFuture;"));
    uint16_t bsmComp = cw.addBootstrapMethod(mhLmf, {cw.addMethodType("(Ljava/lang/Object;)Ljava/lang/Object;"), mhComp, cw.addMethodType("(Ljava/lang/Integer;)Ljava/util/concurrent/CompletableFuture;")});
    uint16_t idComp = cw.addInvokeDynamic(bsmComp, "apply", "()Ljava/util/function/Function;");
    uint16_t mEsBsm = cw.mref("java/lang/runtime/SwitchBootstraps", "enumSwitch",
                              "(Ljava/lang/invoke/MethodHandles$Lookup;Ljava/lang/String;Ljava/lang/invoke/MethodType;[Ljava/lang/Object;)"
                              "Ljava/lang/invoke/CallSite;");
    uint16_t mhEsBsm = cw.addMethodHandle(6, mEsBsm);
    uint16_t bsmEsw = cw.addBootstrapMethod(mhEsBsm, {cw.addString("RED"), cw.addString("GREEN"), cw.addString("BLUE")});
    uint16_t idEsw = cw.addInvokeDynamic(bsmEsw, "enumSwitch", "(LColor;I)I");

    uint16_t cRl = cw.addClass("java/util/concurrent/locks/ReentrantLock");
    uint16_t mRlInit = cw.m("java/util/concurrent/locks/ReentrantLock.<init>:()V");
    uint16_t mRlLock = cw.m("java/util/concurrent/locks/ReentrantLock.lock:()V");
    uint16_t mRlUnlock = cw.m("java/util/concurrent/locks/ReentrantLock.unlock:()V");
    uint16_t mRlNewCond = cw.m("java/util/concurrent/locks/ReentrantLock.newCondition:()Ljava/util/concurrent/locks/Condition;");
    uint16_t mCondAwait = cw.im("java/util/concurrent/locks/Condition.await:()V");
    uint16_t mCondSig = cw.im("java/util/concurrent/locks/Condition.signal:()V");
    uint16_t cAb = cw.addClass("java/util/concurrent/atomic/AtomicBoolean");
    uint16_t mAbInit = cw.m("java/util/concurrent/atomic/AtomicBoolean.<init>:(Z)V");
    uint16_t mAbGet = cw.m("java/util/concurrent/atomic/AtomicBoolean.get:()Z");
    uint16_t mAbSet = cw.m("java/util/concurrent/atomic/AtomicBoolean.set:(Z)V");
    uint16_t cAl = cw.addClass("java/util/concurrent/atomic/AtomicLong");
    uint16_t mAlInit = cw.m("java/util/concurrent/atomic/AtomicLong.<init>:(J)V");
    uint16_t mAlAdd = cw.m("java/util/concurrent/atomic/AtomicLong.addAndGet:(J)J");
    uint16_t cAr = cw.addClass("java/util/concurrent/atomic/AtomicReference");
    uint16_t mArInit = cw.m("java/util/concurrent/atomic/AtomicReference.<init>:(Ljava/lang/Object;)V");
    uint16_t mArCas = cw.m("java/util/concurrent/atomic/AtomicReference.compareAndSet:(Ljava/lang/Object;Ljava/lang/Object;)Z");
    uint16_t cLbq = cw.addClass("java/util/concurrent/LinkedBlockingQueue");
    uint16_t mLbqInit = cw.m("java/util/concurrent/LinkedBlockingQueue.<init>:()V");
    uint16_t mLbqOffer = cw.m("java/util/concurrent/LinkedBlockingQueue.offer:(Ljava/lang/Object;)Z");
    uint16_t mLbqPoll = cw.m("java/util/concurrent/LinkedBlockingQueue.poll:()Ljava/lang/Object;");
    uint16_t cTh = cw.addClass("java/lang/Thread");
    uint16_t mThInit = cw.m("java/lang/Thread.<init>:(Ljava/lang/Runnable;)V");
    uint16_t mThStart = cw.m("java/lang/Thread.start:()V");
    uint16_t mThJoin = cw.m("java/lang/Thread.join:()V");
    uint16_t cCf = cw.addClass("java/util/concurrent/CompletableFuture");
    uint16_t mCfComp = cw.m("java/util/concurrent/CompletableFuture.completedFuture:(Ljava/lang/Object;)Ljava/util/concurrent/CompletableFuture;");
    uint16_t mCfThenComp = cw.m("java/util/concurrent/CompletableFuture.thenCompose:(Ljava/util/function/Function;)Ljava/util/concurrent/CompletableFuture;");
    uint16_t mCfAll = cw.m("java/util/concurrent/CompletableFuture.allOf:([Ljava/util/concurrent/CompletableFuture;)Ljava/util/concurrent/CompletableFuture;");
    uint16_t mCfGet = cw.m("java/util/concurrent/CompletableFuture.get:()Ljava/lang/Object;");
    uint16_t fColGreen = cw.f("Color.GREEN:LColor;");
    uint16_t cBd = cw.addClass("java/math/BigDecimal");
    uint16_t mBdInit = cw.m("java/math/BigDecimal.<init>:(Ljava/lang/String;)V");
    uint16_t mBdScale = cw.m("java/math/BigDecimal.setScale:(ILjava/math/RoundingMode;)Ljava/math/BigDecimal;");
    uint16_t mBdCmp = cw.m("java/math/BigDecimal.compareTo:(Ljava/math/BigDecimal;)I");
    uint16_t mBdEq = cw.m("java/math/BigDecimal.equals:(Ljava/lang/Object;)Z");
    uint16_t mBdStr = cw.m("java/math/BigDecimal.toPlainString:()Ljava/lang/String;");
    uint16_t fRmHe = cw.f("java/math/RoundingMode.HALF_EVEN:Ljava/math/RoundingMode;");
    uint16_t cAdl = cw.addClass("java/util/zip/Adler32");
    uint16_t mAdlInit = cw.m("java/util/zip/Adler32.<init>:()V");
    uint16_t mAdlUpd = cw.m("java/util/zip/Adler32.update:([B)V");
    uint16_t mAdlVal = cw.m("java/util/zip/Adler32.getValue:()J");
    uint16_t mUrlEnc = cw.m("java/util/Base64.getUrlEncoder:()Ljava/util/Base64$Encoder;");
    uint16_t mUrlDec = cw.m("java/util/Base64.getUrlDecoder:()Ljava/util/Base64$Decoder;");
    uint16_t mEncStr = cw.m("java/util/Base64$Encoder.encodeToString:([B)Ljava/lang/String;");
    uint16_t mDecStr = cw.m("java/util/Base64$Decoder.decode:(Ljava/lang/String;)[B");
    uint16_t mStrFmt = cw.m("java/lang/String.formatted:([Ljava/lang/Object;)Ljava/lang/String;");
    uint16_t mStrBytes = cw.m("java/lang/String.getBytes:()[B");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mBoxI = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mUnboxI = cw.m("java/lang/Integer.intValue:()I");
    uint16_t cObj = cw.addClass("java/lang/Object");
    uint16_t sA = cw.addString("a"), sB = cw.addString("b");
    uint16_t sBd25 = cw.addString("2.5"), sBd2 = cw.addString("2"), sBd10 = cw.addString("1.0"), sBd100 = cw.addString("1.00");
    uint16_t sWiki = cw.addString("Wikipedia"), sFmt = cw.addString("n=%d"), sFmtExp = cw.addString("n=42");

    {
      // signaler(lock, cond, flag): lock; flag.set(true); cond.signal(); unlock
      ByteBuf c;
      c.u1op(0x2a, 0xb6, mRlLock);
      c.put({0x2c, 0x04});
      c.iv(mAbSet);
      c.u1op(0x2b, 0xb9, mCondSig);
      c.put({0x01, 0x00, 0x2a});
      c.op2u1(0xb6, mRlUnlock, 0xb1);
      cw.addMethod(0x0009, "signaler",
                   "(Ljava/util/concurrent/locks/ReentrantLock;"
                   "Ljava/util/concurrent/locks/Condition;"
                   "Ljava/util/concurrent/atomic/AtomicBoolean;)V",
                   4, 3, std::move(c.b));
    }
    {
      // composeNext(x) -> CompletableFuture.completedFuture(x + 5)
      ByteBuf c;
      c.u1op(0x2a, 0xb6, mUnboxI);
      c.put({0x08, 0x60});
      c.is(mBoxI);
      c.op2u1(0xb8, mCfComp, 0xb0);
      cw.addMethod(0x0009, "composeNext", "(Ljava/lang/Integer;)Ljava/util/concurrent/CompletableFuture;", 3, 1, std::move(c.b));
    }
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // acc = 0 (loc0)
      // 1) ReentrantLock + Condition await/signal across thread (+10)
      c.newObj(cRl, mRlInit);
      c.u1(0x4c);  // loc1 = lock
      c.u1op(0x2b, 0xb6, mRlNewCond);
      c.u1(0x4d);  // loc2 = cond
      c.op2(0xbb, cAb);
      c.put({0x59, 0x03});
      c.op2u1(0xb7, mAbInit, 0x4e);  // loc3 = ready
      c.u1op(0x2b, 0xb6, mRlLock);
      c.op2(0xbb, cTh);
      c.put({0x59, 0x2b, 0x2c, 0x2d});
      c.op2(0xba, idSig);
      c.put({0x00, 0x00});
      c.isp(mThInit);
      c.put({0x3a, 4, 0x19, 4});
      c.iv(mThStart);
      size_t lpW = c.b.size();
      c.u1op(0x2d, 0xb6, mAbGet);
      size_t brW = c.br(0x9a);
      c.u1op(0x2c, 0xb9, mCondAwait);
      c.put({0x01, 0x00});
      c.patchBr(c.br(0xa7), lpW);
      c.patchBrHere(brW);
      c.u1op(0x2b, 0xb6, mRlUnlock);
      c.put({0x19, 4});
      c.iv(mThJoin);
      c.u1op(0x2d, 0xb6, mAbGet);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});

      // 2) AtomicLong(10).addAndGet(5)=15 + AtomicReference("a").compareAndSet("a","b")=1 + LinkedBlockingQueue offer/poll(7)=7 (+23 -> 33)
      c.op2(0xbb, cAl);
      c.put({0x59, 0x10, 10, 0x85});
      c.isp(mAlInit);
      c.put({0x08, 0x85});
      c.iv(mAlAdd);
      c.put({0x88, 0x1a, 0x60, 0x3b});
      c.op2(0xbb, cAr);
      c.u1op(0x59, 0x13, sA);
      c.isp(mArInit);
      c.ldc(sA);
      c.ldc(sB);
      c.iv(mArCas);
      c.put({0x1a, 0x60, 0x3b});
      c.newObj(cLbq, mLbqInit);
      c.put({0x59, 0x10, 7});
      c.is(mBoxI);
      c.iv(mLbqOffer);
      c.u1op(0x57, 0xb6, mLbqPoll);
      c.iv(mUnboxI);
      c.put({0x1a, 0x60, 0x3b});

      // 3) CompletableFuture.completedFuture(10).thenCompose(+5) + allOf -> 15 (+15 -> 48)
      c.put({0x10, 10});
      c.is(mBoxI);
      c.is(mCfComp);
      c.op2(0xba, idComp);
      c.put({0x00, 0x00});
      c.iv(mCfThenComp);
      c.put({0x3a, 5});  // loc5 = cf
      c.u1op(0x04, 0xbd, cCf);
      c.put({0x59, 0x03, 0x19, 5, 0x53});
      c.is(mCfAll);
      c.iv(mCfGet);
      c.put({0x57, 0x19, 5});
      c.iv(mCfGet);
      c.iv(mUnboxI);
      c.put({0x1a, 0x60, 0x3b});

      // 4) SwitchBootstraps.enumSwitch(Color.GREEN, 0) == 1 (+1 -> 49)
      c.op2(0xb2, fColGreen);
      c.u1op(0x03, 0xba, idEsw);
      c.put({0x00, 0x00, 0x1a, 0x60, 0x3b});

      // 5) BigDecimal HALF_EVEN("2.5" -> "2") (+10), compareTo("1.0","1.00")==0 && !equals (+10 -> 69)
      c.op2(0xbb, cBd);
      c.u1op(0x59, 0x13, sBd25);
      c.isp(mBdInit);
      c.u1op(0x03, 0xb2, fRmHe);
      c.iv(mBdScale);
      c.iv(mBdStr);
      c.ldc(sBd2);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});
      c.op2(0xbb, cBd);
      c.u1op(0x59, 0x13, sBd10);
      c.isp(mBdInit);
      c.put({0x3a, 4});
      c.op2(0xbb, cBd);
      c.u1op(0x59, 0x13, sBd100);
      c.isp(mBdInit);
      c.put({0x3a, 5});
      c.put({0x19, 4, 0x19, 5});
      c.iv(mBdCmp);
      size_t brBd1 = c.br(0x9a);
      c.put({0x19, 4, 0x19, 5});
      c.iv(mBdEq);
      size_t brBd2 = c.br(0x9a);
      c.put({0x1a, 0x10, 10, 0x60, 0x3b});
      c.patchBrHere(brBd1);
      c.patchBrHere(brBd2);

      // 6) Adler32("Wikipedia") == 0x11E60398 (+10 -> 79)
      c.newObj(cAdl, mAdlInit);
      c.u1op(0x59, 0x13, sWiki);
      c.iv(mStrBytes);
      c.iv(mAdlUpd);
      c.op2u1(0xb6, mAdlVal, 0x88);
      uint16_t kAdl = cw.addInt(0x11E60398);
      c.ldc(kAdl);
      c.put({0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});

      // 7) Base64 URL round-trip ("Wikipedia" len=9) (+9) + String.formatted("n=%d", 42) == "n=42" (+10 -> 98)
      c.is(mUrlDec);
      c.is(mUrlEnc);
      c.ldc(sWiki);
      c.iv(mStrBytes);
      c.iv(mEncStr);
      c.iv(mDecStr);
      c.put({0xbe, 0x1a, 0x60, 0x3b});
      c.ldc(sFmt);
      c.u1op(0x04, 0xbd, cObj);
      c.put({0x59, 0x03, 0x10, 42});
      c.is(mBoxI);
      c.u1op(0x53, 0xb6, mStrFmt);
      c.ldc(sFmtExp);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 6, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL EdgeTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("EdgeTest"), "run", "()I", 98))
      return 1;
    gHeap.freeAll();
  }
  return 0;
}

__attribute__((noinline, cold)) static int runRound2StdlibFeatureTests(bool verifyIr, bool dumpIr) {

  // R1. Crypto (SHA-256/512/1, MD5, MessageDigest.isEqual, Mac HMAC, SecureRandom, HexFormat, UUID)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("CryptoTest");
    uint16_t mMdGet = cw.m("java/security/MessageDigest.getInstance:(Ljava/lang/String;)Ljava/security/MessageDigest;");
    uint16_t mMdUpd = cw.m("java/security/MessageDigest.update:([B)V");
    uint16_t mMdDig = cw.m("java/security/MessageDigest.digest:()[B");
    uint16_t mMdDig1 = cw.m("java/security/MessageDigest.digest:([B)[B");
    uint16_t mMdEq = cw.m("java/security/MessageDigest.isEqual:([B[B)Z");
    uint16_t mMdLen = cw.m("java/security/MessageDigest.getDigestLength:()I");
    uint16_t mMacGet = cw.m("javax/crypto/Mac.getInstance:(Ljava/lang/String;)Ljavax/crypto/Mac;");
    uint16_t mMacInit = cw.m("javax/crypto/Mac.init:(Ljava/security/Key;)V");
    uint16_t mMacFin = cw.m("javax/crypto/Mac.doFinal:([B)[B");
    uint16_t cSks = cw.addClass("javax/crypto/spec/SecretKeySpec");
    uint16_t mSksInit = cw.m("javax/crypto/spec/SecretKeySpec.<init>:([BLjava/lang/String;)V");
    uint16_t cSr = cw.addClass("java/security/SecureRandom");
    uint16_t mSrInit = cw.m("java/security/SecureRandom.<init>:()V");
    uint16_t mSrBytes = cw.m("java/security/SecureRandom.nextBytes:([B)V");
    uint16_t mSrInt = cw.m("java/security/SecureRandom.nextInt:(I)I");
    uint16_t mHfOf = cw.m("java/util/HexFormat.of:()Ljava/util/HexFormat;");
    uint16_t mHfDel = cw.m("java/util/HexFormat.ofDelimiter:(Ljava/lang/String;)Ljava/util/HexFormat;");
    uint16_t mHfUp = cw.m("java/util/HexFormat.withUpperCase:()Ljava/util/HexFormat;");
    uint16_t mHfFmt = cw.m("java/util/HexFormat.formatHex:([B)Ljava/lang/String;");
    uint16_t mHfParse = cw.m("java/util/HexFormat.parseHex:(Ljava/lang/CharSequence;)[B");
    uint16_t mHfDigI = cw.m("java/util/HexFormat.toHexDigits:(I)Ljava/lang/String;");
    uint16_t mUuidRnd = cw.m("java/util/UUID.randomUUID:()Ljava/util/UUID;");
    uint16_t mUuidFrom = cw.m("java/util/UUID.fromString:(Ljava/lang/String;)Ljava/util/UUID;");
    uint16_t mUuidName = cw.m("java/util/UUID.nameUUIDFromBytes:([B)Ljava/util/UUID;");
    uint16_t mUuidVer = cw.m("java/util/UUID.version:()I");
    uint16_t mUuidVar = cw.m("java/util/UUID.variant:()I");
    uint16_t mUuidStr = cw.m("java/util/UUID.toString:()Ljava/lang/String;");
    uint16_t mUuidEq = cw.m("java/util/UUID.equals:(Ljava/lang/Object;)Z");
    uint16_t mStrBytes = cw.m("java/lang/String.getBytes:()[B");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mStrSw = cw.m("java/lang/String.startsWith:(Ljava/lang/String;)Z");
    uint16_t sSha256 = cw.addString("SHA-256"), sSha512 = cw.addString("SHA-512"), sSha1 = cw.addString("SHA-1"), sMd5 = cw.addString("MD5");
    uint16_t sAbc = cw.addString("abc");
    uint16_t sSha256Exp = cw.addString("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    uint16_t sSha512Pre = cw.addString("ddaf35a193617abacc417349ae204131");
    uint16_t sSha1Exp = cw.addString("a9993e364706816aba3e25717850c26c9cd0d89d");
    uint16_t sMd5Exp = cw.addString("900150983cd24fb0d6963f7d28e17f72");
    uint16_t sHmac256 = cw.addString("HmacSHA256"), sHmac1 = cw.addString("HmacSHA1"), sHmac512 = cw.addString("HmacSHA512");
    uint16_t sKey = cw.addString("key"), sFox = cw.addString("The quick brown fox jumps over the lazy dog");
    uint16_t sHmac256Exp = cw.addString("f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8");
    uint16_t sHmac1Exp = cw.addString("de7c9b85b8b78aa6bc8a7a36f70a90701c9db4d9");
    uint16_t sColon = cw.addString(":"), sDeadBeef = cw.addString("DE:AD:BE:EF"), sHexIntExp = cw.addString("00001a2b");
    {
      ByteBuf c;
      c.put({0x03, 0x3b});         // acc = 0 (loc 0)
      c.op2u1(0xb8, mHfOf, 0x4c);  // loc 1 = HexFormat.of()

      // SHA-256("abc") -> +10
      c.ldc(sSha256);
      c.is(mMdGet);
      c.put({0x4d, 0x2c});
      c.ldc(sAbc);
      c.iv(mStrBytes);
      c.iv(mMdUpd);
      c.u1op(0x2c, 0xb6, mMdDig);
      c.u1(0x4e);  // loc 3 = sha256 bytes
      c.put({0x2b, 0x2d});
      c.iv(mHfFmt);
      c.ldc(sSha256Exp);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});

      // SHA-512("abc") startsWith & len==64 -> +10
      c.ldc(sSha512);
      c.is(mMdGet);
      c.u1op(0x59, 0xb6, mMdLen);
      c.put({0x10, 64, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5
      c.ldc(sAbc);
      c.iv(mStrBytes);
      c.iv(mMdDig1);
      c.put({0x2b, 0x5f});
      c.iv(mHfFmt);
      c.ldc(sSha512Pre);
      c.iv(mStrSw);
      c.put({0x08, 0x68, 0x1a, 0x60, 0x3b});  // +5

      // SHA-1("abc") -> +10
      c.ldc(sSha1);
      c.is(mMdGet);
      c.ldc(sAbc);
      c.iv(mStrBytes);
      c.iv(mMdDig1);
      c.put({0x2b, 0x5f});
      c.iv(mHfFmt);
      c.ldc(sSha1Exp);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});

      // MD5("abc") + MessageDigest.isEqual -> +15
      c.ldc(sMd5);
      c.is(mMdGet);
      c.ldc(sAbc);
      c.iv(mStrBytes);
      c.iv(mMdDig1);
      c.put({0x3a, 4});
      c.put({0x2b, 0x19, 4});
      c.iv(mHfFmt);
      c.ldc(sMd5Exp);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});
      c.put({0x2d, 0x2d});
      c.is(mMdEq);
      c.put({0x08, 0x68, 0x1a, 0x60, 0x3b});  // +5

      // HMAC-SHA256 + HMAC-SHA1 + HMAC-SHA512 -> +25
      c.ldc(sHmac256);
      c.is(mMacGet);
      c.u1op(0x59, 0xbb, cSks);
      c.u1op(0x59, 0x13, sKey);
      c.iv(mStrBytes);
      c.ldc(sHmac256);
      c.isp(mSksInit);
      c.iv(mMacInit);
      c.ldc(sFox);
      c.iv(mStrBytes);
      c.iv(mMacFin);
      c.put({0x2b, 0x5f});
      c.iv(mHfFmt);
      c.ldc(sHmac256Exp);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});

      c.ldc(sHmac1);
      c.is(mMacGet);
      c.u1op(0x59, 0xbb, cSks);
      c.u1op(0x59, 0x13, sKey);
      c.iv(mStrBytes);
      c.ldc(sHmac1);
      c.isp(mSksInit);
      c.iv(mMacInit);
      c.ldc(sFox);
      c.iv(mStrBytes);
      c.iv(mMacFin);
      c.put({0x2b, 0x5f});
      c.iv(mHfFmt);
      c.ldc(sHmac1Exp);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});

      c.ldc(sHmac512);
      c.is(mMacGet);
      c.u1op(0x59, 0xbb, cSks);
      c.u1op(0x59, 0x13, sKey);
      c.iv(mStrBytes);
      c.ldc(sHmac512);
      c.isp(mSksInit);
      c.iv(mMacInit);
      c.ldc(sFox);
      c.iv(mStrBytes);
      c.iv(mMacFin);
      c.put({0xbe, 0x10, 64, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5

      // HexFormat delimiter + uppercase + parseHex + toHexDigits -> +15
      c.ldc(sColon);
      c.is(mHfDel);
      c.iv(mHfUp);
      c.put({0x3a, 5});
      c.put({0x19, 5});
      c.ldc(sDeadBeef);
      c.iv(mHfParse);
      c.put({0x19, 5, 0x5f});
      c.iv(mHfFmt);
      c.ldc(sDeadBeef);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});
      c.put({0x2b, 0x11, 0x1a, 0x2b});
      c.iv(mHfDigI);
      c.ldc(sHexIntExp);
      c.iv(mStrEq);
      c.put({0x08, 0x68, 0x1a, 0x60, 0x3b});  // +5

      // SecureRandom + UUID (v4 random, fromString round-trip, v3 nameUUIDFromBytes) -> +20
      c.newObj(cSr, mSrInit);
      c.put({0x59, 0x10, 16, 0xbc, 8});
      c.iv(mSrBytes);
      c.put({0x10, 100});
      c.iv(mSrInt);
      c.put({0x9b, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // >= 0 -> +5

      c.is(mUuidRnd);
      c.put({0x3a, 6});
      c.put({0x19, 6});
      c.iv(mUuidVer);  // 4
      c.put({0x19, 6});
      c.iv(mUuidVar);  // 2 -> +6
      c.put({0x60, 0x1a, 0x60, 0x3b});
      c.put({0x19, 6});
      c.iv(mUuidStr);
      c.is(mUuidFrom);
      c.put({0x19, 6});
      c.iv(mUuidEq);
      c.put({0x08, 0x68, 0x1a, 0x60, 0x3b});  // +5

      c.ldc(sAbc);
      c.iv(mStrBytes);
      c.is(mUuidName);
      c.iv(mUuidVer);                         // 3
      c.put({0x04, 0x60, 0x1a, 0x60, 0x3b});  // +4 -> total 105

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 8, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL CryptoTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("CryptoTest"), "run", "()I", 105))
      return 1;
    gHeap.freeAll();
  }

  // R2. java.net (URI, URL, URLEncoder/Decoder, InetAddress, InetSocketAddress, ServerSocket+Socket)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("NetTest");
    uint16_t mUriCreate = cw.m("java/net/URI.create:(Ljava/lang/String;)Ljava/net/URI;");
    uint16_t mUriScheme = cw.m("java/net/URI.getScheme:()Ljava/lang/String;");
    uint16_t mUriUser = cw.m("java/net/URI.getUserInfo:()Ljava/lang/String;");
    uint16_t mUriHost = cw.m("java/net/URI.getHost:()Ljava/lang/String;");
    uint16_t mUriPort = cw.m("java/net/URI.getPort:()I");
    uint16_t mUriQuery = cw.m("java/net/URI.getQuery:()Ljava/lang/String;");
    uint16_t mUriFrag = cw.m("java/net/URI.getFragment:()Ljava/lang/String;");
    uint16_t mUriNorm = cw.m("java/net/URI.normalize:()Ljava/net/URI;");
    uint16_t mUriPath = cw.m("java/net/URI.getPath:()Ljava/lang/String;");
    uint16_t mUriRes = cw.m("java/net/URI.resolve:(Ljava/lang/String;)Ljava/net/URI;");
    uint16_t mUriToUrl = cw.m("java/net/URI.toURL:()Ljava/net/URL;");
    uint16_t mUriStr = cw.m("java/net/URI.toString:()Ljava/lang/String;");
    uint16_t mUrlProto = cw.m("java/net/URL.getProtocol:()Ljava/lang/String;");
    uint16_t mUrlToUri = cw.m("java/net/URL.toURI:()Ljava/net/URI;");
    uint16_t mUriEq = cw.m("java/net/URI.equals:(Ljava/lang/Object;)Z");
    uint16_t mEnc = cw.m("java/net/URLEncoder.encode:(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    uint16_t mDec = cw.m("java/net/URLDecoder.decode:(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    uint16_t mIaGet = cw.m("java/net/InetAddress.getByName:(Ljava/lang/String;)Ljava/net/InetAddress;");
    uint16_t mIaLo = cw.m("java/net/InetAddress.isLoopbackAddress:()Z");
    uint16_t cIsa = cw.addClass("java/net/InetSocketAddress");
    uint16_t mIsaInit = cw.m("java/net/InetSocketAddress.<init>:(Ljava/lang/String;I)V");
    uint16_t mIsaPort = cw.m("java/net/InetSocketAddress.getPort:()I");
    uint16_t cSs = cw.addClass("java/net/ServerSocket");
    uint16_t mSsInit = cw.m("java/net/ServerSocket.<init>:(I)V");
    uint16_t mSsPort = cw.m("java/net/ServerSocket.getLocalPort:()I");
    uint16_t mSsClose = cw.m("java/net/ServerSocket.close:()V");
    uint16_t cIoe = cw.addClass("java/io/IOException");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t sFull = cw.addString("https://user@example.com:8443/a/b/../c?k=1%202#sec");
    uint16_t sHttps = cw.addString("https"), sUser = cw.addString("user"), sHost = cw.addString("example.com");
    uint16_t sQ = cw.addString("k=1 2"), sSec = cw.addString("sec"), sNormP = cw.addString("/a/c");
    uint16_t sBase = cw.addString("https://example.com/a/b/c"), sRel = cw.addString("../d?x=1");
    uint16_t sResExp = cw.addString("https://example.com/a/d?x=1");
    uint16_t sUtf8 = cw.addString("UTF-8"), sRawQ = cw.addString("a b+c/d"), sEncExp = cw.addString("a+b%2Bc%2Fd");
    uint16_t sLoIp = cw.addString("127.0.0.1");
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // acc = 0
      c.ldc(sFull);
      c.op2u1(0xb8, mUriCreate, 0x4c);  // loc 1 = uri
      auto addEq = [&](uint16_t getter, uint16_t expStr, uint8_t pts) {
        c.u1op(0x2b, 0xb6, getter);
        c.ldc(expStr);
        c.iv(mStrEq);
        c.put({0x10, pts, 0x68, 0x1a, 0x60, 0x3b});
      };
      addEq(mUriScheme, sHttps, 5);
      addEq(mUriUser, sUser, 5);
      addEq(mUriHost, sHost, 5);
      addEq(mUriQuery, sQ, 5);
      addEq(mUriFrag, sSec, 5);
      // getPort() == 8443 -> +5 (total 30)
      c.u1op(0x2b, 0xb6, mUriPort);
      c.put({0x11, 0x20, 0xfb, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      // normalize().getPath() == "/a/c" -> +10 (40)
      c.u1op(0x2b, 0xb6, mUriNorm);
      c.iv(mUriPath);
      c.ldc(sNormP);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});
      // resolve -> +10 (50)
      c.ldc(sBase);
      c.is(mUriCreate);
      c.ldc(sRel);
      c.iv(mUriRes);
      c.iv(mUriStr);
      c.ldc(sResExp);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});
      // toURL().getProtocol() + toURI().equals(uri) -> +10 (60)
      c.u1op(0x2b, 0xb6, mUriToUrl);
      c.u1op(0x59, 0xb6, mUrlProto);
      c.ldc(sHttps);
      c.iv(mStrEq);
      c.put({0x08, 0x68, 0x1a, 0x60, 0x3b});
      c.iv(mUrlToUri);
      c.u1op(0x2b, 0xb6, mUriEq);
      c.put({0x08, 0x68, 0x1a, 0x60, 0x3b});
      // URLEncoder & URLDecoder -> +20 (80)
      c.ldc(sRawQ);
      c.ldc(sUtf8);
      c.is(mEnc);
      c.u1op(0x59, 0x13, sEncExp);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});
      c.ldc(sUtf8);
      c.is(mDec);
      c.ldc(sRawQ);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});
      // InetAddress & InetSocketAddress -> +10 (90)
      c.ldc(sLoIp);
      c.is(mIaGet);
      c.iv(mIaLo);
      c.put({0x08, 0x68, 0x1a, 0x60, 0x3b});
      c.op2(0xbb, cIsa);
      c.u1op(0x59, 0x13, sLoIp);
      c.put({0x11, 0x1f, 0x90});
      c.isp(mIsaInit);
      c.iv(mIsaPort);
      c.put({0x11, 0x1f, 0x90, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      // ServerSocket(0) bind/close (gracefully handles sandbox IOException) -> +10 (100)
      uint16_t tryStart = (uint16_t)c.b.size();
      c.op2(0xbb, cSs);
      c.put({0x59, 0x03});
      c.isp(mSsInit);
      c.u1op(0x59, 0xb6, mSsPort);
      c.put({0x9e, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.iv(mSsClose);
      uint16_t tryEnd = (uint16_t)c.b.size();
      size_t brDone = c.br(0xa7);
      uint16_t catchPc = (uint16_t)c.b.size();
      c.put({0x57, 0x1a, 0x10, 10, 0x60, 0x3b});  // caught IOException cleanly in sandbox -> +10
      c.patchBrHere(brDone);
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 4, std::move(c.b), {{tryStart, tryEnd, catchPc, cIoe}});
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL NetTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("NetTest"), "run", "()I", 100))
      return 1;
    gHeap.freeAll();
  }

  // R3. ProcessBuilder, Process & Runtime
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("ProcTest");
    uint16_t cPb = cw.addClass("java/lang/ProcessBuilder");
    uint16_t cStr = cw.addClass("java/lang/String");
    uint16_t mPbInit = cw.m("java/lang/ProcessBuilder.<init>:([Ljava/lang/String;)V");
    uint16_t mPbRedir = cw.m("java/lang/ProcessBuilder.redirectErrorStream:(Z)Ljava/lang/ProcessBuilder;");
    uint16_t mPbStart = cw.m("java/lang/ProcessBuilder.start:()Ljava/lang/Process;");
    uint16_t mPrIn = cw.m("java/lang/Process.getInputStream:()Ljava/io/InputStream;");
    uint16_t mPrWait = cw.m("java/lang/Process.waitFor:()I");
    uint16_t mPrExit = cw.m("java/lang/Process.exitValue:()I");
    uint16_t mPrPid = cw.m("java/lang/Process.pid:()J");
    uint16_t mPrAlive = cw.m("java/lang/Process.isAlive:()Z");
    uint16_t cBr = cw.addClass("java/io/BufferedReader");
    uint16_t mBrInit = cw.m("java/io/BufferedReader.<init>:(Ljava/io/Reader;)V");
    uint16_t mBrLine = cw.m("java/io/BufferedReader.readLine:()Ljava/lang/String;");
    uint16_t mBrClose = cw.m("java/io/BufferedReader.close:()V");
    uint16_t cIsr = cw.addClass("java/io/InputStreamReader");
    uint16_t mIsrInit = cw.m("java/io/InputStreamReader.<init>:(Ljava/io/InputStream;)V");
    uint16_t mRtGet = cw.m("java/lang/Runtime.getRuntime:()Ljava/lang/Runtime;");
    uint16_t mRtCpu = cw.m("java/lang/Runtime.availableProcessors:()I");
    uint16_t mRtTot = cw.m("java/lang/Runtime.totalMemory:()J");
    uint16_t mRtMax = cw.m("java/lang/Runtime.maxMemory:()J");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t sEcho = cw.addString("/bin/echo"), sHi = cw.addString("hello"), sRivr = cw.addString("rivr"), sExp = cw.addString("hello rivr");
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // acc = 0
      c.op2(0xbb, cPb);
      c.put({0x59, 0x06});  // array of 3 strings
      c.op2(0xbd, cStr);
      c.put({0x59, 0x03});
      c.ldc(sEcho);
      c.put({0x53, 0x59, 0x04});
      c.ldc(sHi);
      c.put({0x53, 0x59, 0x05});
      c.ldc(sRivr);
      c.u1op(0x53, 0xb7, mPbInit);
      c.u1op(0x04, 0xb6, mPbRedir);
      c.op2u1(0xb6, mPbStart, 0x4c);  // loc 1 = Process
      // BufferedReader(InputStreamReader(p.getInputStream())).readLine()
      c.op2(0xbb, cBr);
      c.u1op(0x59, 0xbb, cIsr);
      c.put({0x59, 0x2b});
      c.iv(mPrIn);
      c.isp(mIsrInit);
      c.isp(mBrInit);
      c.u1op(0x59, 0xb6, mBrLine);
      c.ldc(sExp);
      c.iv(mStrEq);
      c.put({0x10, 20, 0x68, 0x1a, 0x60, 0x3b});  // +20
      c.iv(mBrClose);
      // waitFor() == 0 && exitValue() == 0 && pid() > 0 && !isAlive() -> +30 (50)
      c.u1op(0x2b, 0xb6, mPrWait);
      c.put({0x9a, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.u1op(0x2b, 0xb6, mPrExit);
      c.put({0x9a, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.u1op(0x2b, 0xb6, mPrPid);
      c.put({0x09, 0x94, 0x9e, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      c.u1op(0x2b, 0xb6, mPrAlive);
      c.put({0x9a, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      // Runtime.getRuntime(): availableProcessors >= 1, maxMemory >= totalMemory > 0 -> +20 (70)
      c.is(mRtGet);
      c.put({0x4d, 0x2c});
      c.iv(mRtCpu);
      c.put({0x9e, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.u1op(0x2c, 0xb6, mRtMax);
      c.u1op(0x2c, 0xb6, mRtTot);
      c.put({0x94, 0x9b, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 4, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL ProcTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("ProcTest"), "run", "()I", 70))
      return 1;
    gHeap.freeAll();
  }

  // R4. DataInput/OutputStream, StringReader/Writer, CharArrayReader/Writer, Pushback, Pipe, RandomAccessFile, File, ZIP, Deflater/Inflater, FileChannel, ByteBuffer views
  {
    std::string workDir = "tmp/jvm_r2_io_test";
    std::string rafPath = workDir + "/raf.bin";
    std::string zipPath = workDir + "/arch.zip";
    std::string fc1Path = workDir + "/fc1.bin";
    std::string fc2Path = workDir + "/fc2.bin";
    mkdir("tmp", 0755);
    mkdir(workDir.c_str(), 0755);
    unlink(rafPath.c_str());
    unlink(zipPath.c_str());
    unlink(fc1Path.c_str());
    unlink(fc2Path.c_str());

    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("IoZipNioTest");
    uint16_t cBaos = cw.addClass("java/io/ByteArrayOutputStream"), cBais = cw.addClass("java/io/ByteArrayInputStream");
    uint16_t cDos = cw.addClass("java/io/DataOutputStream"), cDis = cw.addClass("java/io/DataInputStream");
    uint16_t cSw = cw.addClass("java/io/StringWriter"), cSr = cw.addClass("java/io/StringReader");
    uint16_t cCaw = cw.addClass("java/io/CharArrayWriter"), cCar = cw.addClass("java/io/CharArrayReader");
    uint16_t cPbis = cw.addClass("java/io/PushbackInputStream");
    uint16_t cPis = cw.addClass("java/io/PipedInputStream"), cPos = cw.addClass("java/io/PipedOutputStream");
    uint16_t cRaf = cw.addClass("java/io/RandomAccessFile"), cFile = cw.addClass("java/io/File");
    uint16_t cZos = cw.addClass("java/util/zip/ZipOutputStream"), cZis = cw.addClass("java/util/zip/ZipInputStream");
    uint16_t cZe = cw.addClass("java/util/zip/ZipEntry"), cZf = cw.addClass("java/util/zip/ZipFile");
    uint16_t cDef = cw.addClass("java/util/zip/Deflater"), cInf = cw.addClass("java/util/zip/Inflater");
    uint16_t cFos = cw.addClass("java/io/FileOutputStream"), cFis = cw.addClass("java/io/FileInputStream");
    uint16_t cOo = cw.addClass("java/nio/file/OpenOption");
    uint16_t fOoRd = cw.f("java/nio/file/StandardOpenOption.READ:Ljava/nio/file/StandardOpenOption;");
    uint16_t fOoWr = cw.f("java/nio/file/StandardOpenOption.WRITE:Ljava/nio/file/StandardOpenOption;");
    uint16_t fOoCr = cw.f("java/nio/file/StandardOpenOption.CREATE:Ljava/nio/file/StandardOpenOption;");
    uint16_t fOoTr = cw.f("java/nio/file/StandardOpenOption.TRUNCATE_EXISTING:Ljava/nio/file/StandardOpenOption;");
    uint16_t mBaosInit = cw.m("java/io/ByteArrayOutputStream.<init>:()V");
    uint16_t mBaosArr = cw.m("java/io/ByteArrayOutputStream.toByteArray:()[B");
    uint16_t mBaisInit = cw.m("java/io/ByteArrayInputStream.<init>:([B)V");
    uint16_t mDosInit = cw.m("java/io/DataOutputStream.<init>:(Ljava/io/OutputStream;)V");
    uint16_t mDosBool = cw.m("java/io/DataOutputStream.writeBoolean:(Z)V");
    uint16_t mDosByte = cw.m("java/io/DataOutputStream.writeByte:(I)V");
    uint16_t mDosShort = cw.m("java/io/DataOutputStream.writeShort:(I)V");
    uint16_t mDosInt = cw.m("java/io/DataOutputStream.writeInt:(I)V");
    uint16_t mDosLong = cw.m("java/io/DataOutputStream.writeLong:(J)V");
    uint16_t mDosDbl = cw.m("java/io/DataOutputStream.writeDouble:(D)V");
    uint16_t mDosUtf = cw.m("java/io/DataOutputStream.writeUTF:(Ljava/lang/String;)V");
    uint16_t mDisInit = cw.m("java/io/DataInputStream.<init>:(Ljava/io/InputStream;)V");
    uint16_t mDisBool = cw.m("java/io/DataInputStream.readBoolean:()Z");
    uint16_t mDisByte = cw.m("java/io/DataInputStream.readByte:()B");
    uint16_t mDisShort = cw.m("java/io/DataInputStream.readShort:()S");
    uint16_t mDisInt = cw.m("java/io/DataInputStream.readInt:()I");
    uint16_t mDisLong = cw.m("java/io/DataInputStream.readLong:()J");
    uint16_t mDisDbl = cw.m("java/io/DataInputStream.readDouble:()D");
    uint16_t mDisUtf = cw.m("java/io/DataInputStream.readUTF:()Ljava/lang/String;");
    uint16_t mSwInit = cw.m("java/io/StringWriter.<init>:()V");
    uint16_t mSwWr = cw.m("java/io/StringWriter.write:(Ljava/lang/String;)V");
    uint16_t mSwStr = cw.m("java/io/StringWriter.toString:()Ljava/lang/String;");
    uint16_t mSrInit = cw.m("java/io/StringReader.<init>:(Ljava/lang/String;)V");
    uint16_t mSrRd = cw.m("java/io/StringReader.read:()I");
    uint16_t mCawInit = cw.m("java/io/CharArrayWriter.<init>:()V");
    uint16_t mCawWr = cw.m("java/io/CharArrayWriter.write:(Ljava/lang/String;)V");
    uint16_t mCawArr = cw.m("java/io/CharArrayWriter.toCharArray:()[C");
    uint16_t mCarInit = cw.m("java/io/CharArrayReader.<init>:([C)V");
    uint16_t mCarRd = cw.m("java/io/CharArrayReader.read:()I");
    uint16_t mPbInit = cw.m("java/io/PushbackInputStream.<init>:(Ljava/io/InputStream;)V");
    uint16_t mPbRd = cw.m("java/io/PushbackInputStream.read:()I");
    uint16_t mPbUnr = cw.m("java/io/PushbackInputStream.unread:(I)V");
    uint16_t mPisInit = cw.m("java/io/PipedInputStream.<init>:()V");
    uint16_t mPosInit = cw.m("java/io/PipedOutputStream.<init>:(Ljava/io/PipedInputStream;)V");
    uint16_t mPosWr = cw.m("java/io/PipedOutputStream.write:(I)V");
    uint16_t mPosCl = cw.m("java/io/PipedOutputStream.close:()V");
    uint16_t mPisRd = cw.m("java/io/PipedInputStream.read:()I");
    uint16_t mRafInit = cw.m("java/io/RandomAccessFile.<init>:(Ljava/lang/String;Ljava/lang/String;)V");
    uint16_t mRafWrI = cw.m("java/io/RandomAccessFile.writeInt:(I)V");
    uint16_t mRafSeek = cw.m("java/io/RandomAccessFile.seek:(J)V");
    uint16_t mRafRdI = cw.m("java/io/RandomAccessFile.readInt:()I");
    uint16_t mRafSetL = cw.m("java/io/RandomAccessFile.setLength:(J)V");
    uint16_t mRafLen = cw.m("java/io/RandomAccessFile.length:()J");
    uint16_t mRafCl = cw.m("java/io/RandomAccessFile.close:()V");
    uint16_t mFileInit = cw.m("java/io/File.<init>:(Ljava/lang/String;)V");
    uint16_t mFileMkdirs = cw.m("java/io/File.mkdirs:()Z");
    uint16_t mFileCnf = cw.m("java/io/File.createNewFile:()Z");
    uint16_t mFileDel = cw.m("java/io/File.delete:()Z");
    uint16_t mFosInit = cw.m("java/io/FileOutputStream.<init>:(Ljava/lang/String;)V");
    uint16_t mFisInit = cw.m("java/io/FileInputStream.<init>:(Ljava/lang/String;)V");
    uint16_t mZosInit = cw.m("java/util/zip/ZipOutputStream.<init>:(Ljava/io/OutputStream;)V");
    uint16_t mZosPut = cw.m("java/util/zip/ZipOutputStream.putNextEntry:(Ljava/util/zip/ZipEntry;)V");
    uint16_t mZosWr = cw.m("java/util/zip/ZipOutputStream.write:([B)V");
    uint16_t mZosCe = cw.m("java/util/zip/ZipOutputStream.closeEntry:()V");
    uint16_t mZosCl = cw.m("java/util/zip/ZipOutputStream.close:()V");
    uint16_t mZeInit = cw.m("java/util/zip/ZipEntry.<init>:(Ljava/lang/String;)V");
    uint16_t mZeName = cw.m("java/util/zip/ZipEntry.getName:()Ljava/lang/String;");
    uint16_t mZisInit = cw.m("java/util/zip/ZipInputStream.<init>:(Ljava/io/InputStream;)V");
    uint16_t mZisNext = cw.m("java/util/zip/ZipInputStream.getNextEntry:()Ljava/util/zip/ZipEntry;");
    uint16_t mZisRd = cw.m("java/util/zip/ZipInputStream.read:([B)I");
    uint16_t mZisCl = cw.m("java/util/zip/ZipInputStream.close:()V");
    uint16_t mZfInit = cw.m("java/util/zip/ZipFile.<init>:(Ljava/lang/String;)V");
    uint16_t mZfSize = cw.m("java/util/zip/ZipFile.size:()I");
    uint16_t mZfCl = cw.m("java/util/zip/ZipFile.close:()V");
    uint16_t mDefInit = cw.m("java/util/zip/Deflater.<init>:()V");
    uint16_t mDefSet = cw.m("java/util/zip/Deflater.setInput:([B)V");
    uint16_t mDefFin = cw.m("java/util/zip/Deflater.finish:()V");
    uint16_t mDefDef = cw.m("java/util/zip/Deflater.deflate:([B)I");
    uint16_t mInfInit = cw.m("java/util/zip/Inflater.<init>:()V");
    uint16_t mInfSet = cw.m("java/util/zip/Inflater.setInput:([BII)V");
    uint16_t mInfInf = cw.m("java/util/zip/Inflater.inflate:([B)I");
    uint16_t mPathOf = cw.m("java/nio/file/Path.of:(Ljava/lang/String;[Ljava/lang/String;)Ljava/nio/file/Path;");
    uint16_t mFcOpen = cw.m("java/nio/channels/FileChannel.open:(Ljava/nio/file/Path;[Ljava/nio/file/OpenOption;)Ljava/nio/channels/FileChannel;");
    uint16_t mFcWr = cw.m("java/nio/channels/FileChannel.write:(Ljava/nio/ByteBuffer;)I");
    uint16_t mFcRd = cw.m("java/nio/channels/FileChannel.read:(Ljava/nio/ByteBuffer;)I");
    uint16_t mFcPos = cw.m("java/nio/channels/FileChannel.position:(J)Ljava/nio/channels/FileChannel;");
    uint16_t mFcSize = cw.m("java/nio/channels/FileChannel.size:()J");
    uint16_t mFcXfer = cw.m("java/nio/channels/FileChannel.transferTo:(JJLjava/nio/channels/WritableByteChannel;)J");
    uint16_t mFcCl = cw.m("java/nio/channels/FileChannel.close:()V");
    uint16_t mBbAlloc = cw.m("java/nio/ByteBuffer.allocate:(I)Ljava/nio/ByteBuffer;");
    uint16_t mBbFlip = cw.m("java/nio/ByteBuffer.flip:()Ljava/nio/ByteBuffer;");
    uint16_t mBbPos = cw.m("java/nio/ByteBuffer.position:(I)Ljava/nio/ByteBuffer;");
    uint16_t mBbSlice = cw.m("java/nio/ByteBuffer.slice:()Ljava/nio/ByteBuffer;");
    uint16_t mBbPutI = cw.m("java/nio/ByteBuffer.putInt:(I)Ljava/nio/ByteBuffer;");
    uint16_t mBbGetI = cw.m("java/nio/ByteBuffer.getInt:()I");
    uint16_t mBbAsInt = cw.m("java/nio/ByteBuffer.asIntBuffer:()Ljava/nio/IntBuffer;");
    uint16_t mIbPut = cw.m("java/nio/IntBuffer.put:(II)Ljava/nio/IntBuffer;");
    uint16_t mIbGet = cw.m("java/nio/IntBuffer.get:(I)I");
    uint16_t mStrBytes = cw.m("java/lang/String.getBytes:()[B");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t sUtf = cw.addString("hello-UTF"), sRw = cw.addString("rw"), sRaf = cw.addString(rafPath.c_str());
    uint16_t sSubDir = cw.addString((workDir + "/sub/nest").c_str()), sSubFile = cw.addString((workDir + "/sub/nest/f.txt").c_str());
    uint16_t sZip = cw.addString(zipPath.c_str()), sEn1 = cw.addString("a.txt"), sEn2 = cw.addString("b.txt");
    uint16_t sPayload = cw.addString("rivr zip payload rivr zip payload!");
    uint16_t sFc1 = cw.addString(fc1Path.c_str()), sFc2 = cw.addString(fc2Path.c_str());
    uint16_t kInt = cw.addInt(0x12345678);
    uint16_t kLng = cw.addLong(0x0102030405060708LL);
    uint16_t kDbl = cw.addDouble(3.25);
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // acc = 0

      // 1) DataOutputStream -> DataInputStream round-trip (+30)
      c.newObj(cBaos, mBaosInit);
      c.u1(0x4c);  // loc 1 = baos
      c.op2(0xbb, cDos);
      c.put({0x59, 0x2b});
      c.op2u1(0xb7, mDosInit, 0x4d);  // loc 2 = dos
      c.put({0x2c, 0x04});
      c.iv(mDosBool);
      c.put({0x2c, 0x10, (uint8_t)-42});
      c.iv(mDosByte);
      c.put({0x2c, 0x11, 0xfb, 0x2e});  // -1234
      c.iv(mDosShort);
      c.u1op(0x2c, 0x13, kInt);
      c.iv(mDosInt);
      c.u1op(0x2c, 0x14, kLng);
      c.iv(mDosLong);
      c.u1op(0x2c, 0x14, kDbl);
      c.iv(mDosDbl);
      c.u1op(0x2c, 0x13, sUtf);
      c.iv(mDosUtf);

      c.op2(0xbb, cDis);
      c.u1op(0x59, 0xbb, cBais);
      c.put({0x59, 0x2b});
      c.iv(mBaosArr);
      c.isp(mBaisInit);
      c.op2u1(0xb7, mDisInit, 0x4e);  // loc 3 = dis
      c.u1op(0x2d, 0xb6, mDisBool);
      c.put({0x08, 0x68, 0x1a, 0x60, 0x3b});  // +5
      c.u1op(0x2d, 0xb6, mDisByte);
      c.put({0x10, (uint8_t)-42, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5
      c.u1op(0x2d, 0xb6, mDisShort);
      c.put({0x11, 0xfb, 0x2e, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5
      c.u1op(0x2d, 0xb6, mDisInt);
      c.ldc(kInt);
      c.put({0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5
      c.u1op(0x2d, 0xb6, mDisLong);
      c.op2(0x14, kLng);
      c.put({0x94, 0x9a, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5
      c.u1op(0x2d, 0xb6, mDisDbl);
      c.op2(0x14, kDbl);
      c.put({0x97, 0x9a, 0x00, 0x07, 0x1a, 0x05, 0x60, 0x3b});  // +2
      c.u1op(0x2d, 0xb6, mDisUtf);
      c.ldc(sUtf);
      c.iv(mStrEq);
      c.put({0x06, 0x68, 0x1a, 0x60, 0x3b});  // +3 -> 30

      // 2) StringWriter/Reader, CharArrayWriter/Reader, Pushback, Pipe (+20 -> 50)
      c.newObj(cSw, mSwInit);
      c.u1op(0x59, 0x13, sUtf);
      c.iv(mSwWr);
      c.iv(mSwStr);
      c.put({0x3a, 4});
      c.op2(0xbb, cSr);
      c.put({0x59, 0x19, 4});
      c.isp(mSrInit);
      c.iv(mSrRd);
      c.put({0x10, 'h', 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5

      c.newObj(cCaw, mCawInit);
      c.u1op(0x59, 0x13, sUtf);
      c.iv(mCawWr);
      c.iv(mCawArr);
      c.put({0x3a, 4});
      c.op2(0xbb, cCar);
      c.put({0x59, 0x19, 4});
      c.isp(mCarInit);
      c.iv(mCarRd);
      c.put({0x10, 'h', 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5

      c.op2(0xbb, cPbis);
      c.u1op(0x59, 0xbb, cBais);
      c.u1op(0x59, 0x13, sUtf);
      c.iv(mStrBytes);
      c.isp(mBaisInit);
      c.isp(mPbInit);
      c.put({0x3a, 4, 0x19, 4});
      c.iv(mPbRd);  // 'h'
      c.put({0x36, 7, 0x19, 4, 0x15, 7});
      c.iv(mPbUnr);
      c.put({0x19, 4});
      c.iv(mPbRd);
      c.put({0x10, 'h', 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5

      c.newObj(cPis, mPisInit);
      c.put({0x3a, 4});
      c.op2(0xbb, cPos);
      c.put({0x59, 0x19, 4});
      c.isp(mPosInit);
      c.put({0x59, 0x10, 77});
      c.iv(mPosWr);
      c.iv(mPosCl);
      c.put({0x19, 4});
      c.iv(mPisRd);
      c.put({0x10, 77, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5

      // 3) RandomAccessFile + File mkdirs/createNewFile/delete (+15 -> 65)
      c.op2(0xbb, cRaf);
      c.u1op(0x59, 0x13, sRaf);
      c.ldc(sRw);
      c.isp(mRafInit);
      c.put({0x3a, 4});
      c.put({0x19, 4});
      c.ldc(kInt);
      c.iv(mRafWrI);
      c.put({0x19, 4, 0x09});
      c.iv(mRafSeek);
      c.put({0x19, 4});
      c.iv(mRafRdI);
      c.ldc(kInt);
      c.put({0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5
      c.put({0x19, 4, 0x10, 16, 0x85});
      c.iv(mRafSetL);
      c.put({0x19, 4});
      c.iv(mRafLen);
      c.put({0x88, 0x10, 16, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5
      c.put({0x19, 4});
      c.iv(mRafCl);

      c.op2(0xbb, cFile);
      c.u1op(0x59, 0x13, sSubDir);
      c.isp(mFileInit);
      c.iv(mFileMkdirs);
      c.u1op(0x57, 0xbb, cFile);
      c.u1op(0x59, 0x13, sSubFile);
      c.isp(mFileInit);
      c.u1op(0x59, 0xb6, mFileCnf);
      c.u1op(0x57, 0xb6, mFileDel);
      c.put({0x08, 0x68, 0x1a, 0x60, 0x3b});  // +5

      // 4) ZipOutputStream -> ZipInputStream & ZipFile + Deflater/Inflater (+25 -> 90)
      c.op2(0xbb, cZos);
      c.u1op(0x59, 0xbb, cFos);
      c.u1op(0x59, 0x13, sZip);
      c.isp(mFosInit);
      c.isp(mZosInit);
      c.put({0x3a, 5});
      c.put({0x19, 5});
      c.op2(0xbb, cZe);
      c.u1op(0x59, 0x13, sEn1);
      c.isp(mZeInit);
      c.iv(mZosPut);
      c.put({0x19, 5});
      c.ldc(sPayload);
      c.iv(mStrBytes);
      c.iv(mZosWr);
      c.put({0x19, 5});
      c.iv(mZosCe);
      c.put({0x19, 5});
      c.op2(0xbb, cZe);
      c.u1op(0x59, 0x13, sEn2);
      c.isp(mZeInit);
      c.iv(mZosPut);
      c.put({0x19, 5});
      c.ldc(sUtf);
      c.iv(mStrBytes);
      c.iv(mZosWr);
      c.put({0x19, 5});
      c.iv(mZosCl);

      c.op2(0xbb, cZis);
      c.u1op(0x59, 0xbb, cFis);
      c.u1op(0x59, 0x13, sZip);
      c.isp(mFisInit);
      c.isp(mZisInit);
      c.put({0x3a, 5});
      c.put({0x19, 5});
      c.iv(mZisNext);
      c.iv(mZeName);
      c.ldc(sEn1);
      c.iv(mStrEq);
      c.put({0x08, 0x68, 0x1a, 0x60, 0x3b});  // +5
      c.put({0x19, 5, 0x10, 64, 0xbc, 8});
      c.iv(mZisRd);
      c.put({0x10, 34, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // len("rivr zip payload rivr zip payload!") == 34 -> +5
      c.put({0x19, 5});
      c.iv(mZisCl);

      c.op2(0xbb, cZf);
      c.u1op(0x59, 0x13, sZip);
      c.isp(mZfInit);
      c.u1op(0x59, 0xb6, mZfSize);
      c.put({0x05, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // size == 2 -> +5
      c.iv(mZfCl);

      // Deflater/Inflater zlib round-trip -> +10
      c.newObj(cDef, mDefInit);
      c.put({0x3a, 5, 0x19, 5});
      c.ldc(sPayload);
      c.iv(mStrBytes);
      c.iv(mDefSet);
      c.put({0x19, 5});
      c.iv(mDefFin);
      c.put({0x10, 120, 0xbc, 8, 0x3a, 6, 0x19, 5, 0x19, 6});
      c.iv(mDefDef);
      c.put({0x36, 7});  // loc 7 = compLen
      c.newObj(cInf, mInfInit);
      c.put({0x59, 0x19, 6, 0x03, 0x15, 7});
      c.iv(mInfSet);
      c.put({0x10, 120, 0xbc, 8});
      c.iv(mInfInf);
      c.put({0x10, 34, 0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});

      // 5) ByteBuffer slice/asIntBuffer + FileChannel write/read/transferTo (+20 -> 110)
      c.put({0x10, 16});
      c.is(mBbAlloc);
      c.put({0x3a, 5, 0x19, 5, 0x07});  // position(4)
      c.iv(mBbPos);
      c.iv(mBbSlice);
      c.u1op(0x59, 0xb6, mBbAsInt);
      c.put({0x59, 0x03, 0x10, 99});
      c.iv(mIbPut);
      c.put({0x57, 0x03});
      c.iv(mIbGet);                 // 99
      c.u1op(0x5f, 0xb6, mBbGetI);  // also 99 from shared slice!
      c.put({0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});

      // FileChannel write + transferTo
      c.op2u1(0x13, sFc1, 0x03);
      c.op2(0xbd, cw.addClass("java/lang/String"));
      c.is(mPathOf);
      c.u1op(0x07, 0xbd, cOo);
      c.put({0x59, 0x03});
      c.op2(0xb2, fOoRd);
      c.put({0x53, 0x59, 0x04});
      c.op2(0xb2, fOoWr);
      c.put({0x53, 0x59, 0x05});
      c.op2(0xb2, fOoCr);
      c.put({0x53, 0x59, 0x06});
      c.op2(0xb2, fOoTr);
      c.u1op(0x53, 0xb8, mFcOpen);
      c.put({0x3a, 5});
      c.put({0x10, 8});
      c.is(mBbAlloc);
      c.put({0x59, 0x10, 42});
      c.iv(mBbPutI);
      c.put({0x57, 0x59, 0x10, 84});
      c.iv(mBbPutI);
      c.put({0x57, 0x59});
      c.iv(mBbFlip);
      c.put({0x57, 0x19, 5, 0x5f});
      c.iv(mFcWr);
      c.put({0x57, 0x19, 5, 0x09});
      c.op2u1(0xb6, mFcPos, 0x57);
      // Open fc2 and transferTo
      c.op2u1(0x13, sFc2, 0x03);
      c.op2(0xbd, cw.addClass("java/lang/String"));
      c.is(mPathOf);
      c.u1op(0x07, 0xbd, cOo);
      c.put({0x59, 0x03});
      c.op2(0xb2, fOoRd);
      c.put({0x53, 0x59, 0x04});
      c.op2(0xb2, fOoWr);
      c.put({0x53, 0x59, 0x05});
      c.op2(0xb2, fOoCr);
      c.put({0x53, 0x59, 0x06});
      c.op2(0xb2, fOoTr);
      c.u1op(0x53, 0xb8, mFcOpen);
      c.put({0x3a, 6, 0x19, 5, 0x09, 0x19, 5});
      c.iv(mFcSize);
      c.put({0x19, 6});
      c.iv(mFcXfer);
      c.put({0x88, 0x10, 8, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5
      c.put({0x19, 6, 0x09});
      c.iv(mFcPos);
      c.put({0x57, 0x10, 8});
      c.is(mBbAlloc);
      c.put({0x59, 0x19, 6, 0x5f});
      c.iv(mFcRd);
      c.put({0x57, 0x59});
      c.iv(mBbFlip);
      c.u1op(0x57, 0xb6, mBbGetI);
      c.put({0x10, 42, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5 -> 110
      c.put({0x19, 5});
      c.iv(mFcCl);
      c.put({0x19, 6});
      c.iv(mFcCl);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 12, 9, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL IoZipNioTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("IoZipNioTest"), "run", "()I", 110))
      return 1;
    unlink(rafPath.c_str());
    unlink(zipPath.c_str());
    unlink(fc1Path.c_str());
    unlink(fc2Path.c_str());
    rmdir((workDir + "/sub/nest").c_str());
    rmdir((workDir + "/sub").c_str());
    rmdir(workDir.c_str());
    gHeap.freeAll();
  }

  // R5. Dynamic Proxy.newProxyInstance (BOTH interp & JIT, with concrete sibling class testing CHA guard!)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    // Interface Calc { int add(int a, int b); String tag(String s); }
    ClassWriter cwIf("Calc", "java/lang/Object", 0x0601);
    cwIf.addMethod(0x0401, "add", "(II)I", 0, 0, {});
    cwIf.addMethod(0x0401, "tag", "(Ljava/lang/String;)Ljava/lang/String;", 0, 0, {});
    auto ifB = cwIf.finish();

    // Concrete RealCalc implements Calc { add(a,b)=a+b; tag(s)=s; }
    ClassWriter cwReal("RealCalc");
    cwReal.addInterface("Calc");
    uint16_t mObjInitR = cwReal.m("java/lang/Object.<init>:()V");
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb7, mObjInitR);
      c.u1(0xb1);
      cwReal.addMethod(0x0001, "<init>", "()V", 2, 1, c);
    }
    {
      ByteBuf c;
      c.put({0x1b, 0x1c, 0x60, 0xac});
      cwReal.addMethod(0x0001, "add", "(II)I", 2, 3, c);
    }
    {
      ByteBuf c;
      c.put({0x2b, 0xb0});
      cwReal.addMethod(0x0001, "tag", "(Ljava/lang/String;)Ljava/lang/String;", 2, 2, std::move(c.b));
    }
    auto realB = cwReal.finish();

    // MyHandler implements InvocationHandler:
    //   if method.getName().equals("add") -> Integer.valueOf(((Integer)args[0])*10 + ((Integer)args[1]))
    //   else -> "proxy:".concat((String)args[0])
    ClassWriter cwH("MyHandler");
    cwH.addInterface("java/lang/reflect/InvocationHandler");
    uint16_t mObjInitH = cwH.m("java/lang/Object.<init>:()V");
    uint16_t mMName = cwH.m("java/lang/reflect/Method.getName:()Ljava/lang/String;");
    uint16_t mStrEqH = cwH.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mStrCat = cwH.m("java/lang/String.concat:(Ljava/lang/String;)Ljava/lang/String;");
    uint16_t mBoxI = cwH.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mUnboxI = cwH.m("java/lang/Integer.intValue:()I");
    uint16_t cInt = cwH.addClass("java/lang/Integer"), cStrH = cwH.addClass("java/lang/String");
    uint16_t sAdd = cwH.addString("add"), sPre = cwH.addString("proxy:");
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb7, mObjInitH);
      c.u1(0xb1);
      cwH.addMethod(0x0001, "<init>", "()V", 2, 1, c);
    }
    {
      ByteBuf c;
      c.u1op(0x2c, 0xb6, mMName);
      c.ldc(sAdd);
      c.iv(mStrEqH);
      size_t brNotAdd = c.br(0x99);
      c.put({0x2d, 0x03, 0x32});
      c.op2(0xc0, cInt);
      c.iv(mUnboxI);
      c.put({0x10, 10, 0x68, 0x2d, 0x04, 0x32});
      c.op2(0xc0, cInt);
      c.iv(mUnboxI);
      c.u1op(0x60, 0xb8, mBoxI);
      c.u1(0xb0);
      c.patchBrHere(brNotAdd);
      c.ldc(sPre);
      c.put({0x2d, 0x03, 0x32});
      c.op2(0xc0, cStrH);
      c.op2u1(0xb6, mStrCat, 0xb0);
      cwH.addMethod(0x0001, "invoke", "(Ljava/lang/Object;Ljava/lang/reflect/Method;[Ljava/lang/Object;)Ljava/lang/Object;", 6, 4, std::move(c.b));
    }
    auto hB = cwH.finish();

    // ProxyTest: callCalc(RealCalc) == 7, callCalc(proxy) == 34, proxy.tag("ok").equals("proxy:ok") (+10), isProxyClass (+10), getInvocationHandler == h (+10) -> 71
    ClassWriter cw("ProxyTest");
    uint16_t cCalc = cw.addClass("Calc"), cReal = cw.addClass("RealCalc"), cH = cw.addClass("MyHandler"), cCls = cw.addClass("java/lang/Class");
    uint16_t mRealInit = cw.m("RealCalc.<init>:()V");
    uint16_t mHInit = cw.m("MyHandler.<init>:()V");
    uint16_t mCallCalc = cw.m("ProxyTest.callCalc:(LCalc;)I");
    uint16_t mAdd = cw.im("Calc.add:(II)I");
    uint16_t mTag = cw.im("Calc.tag:(Ljava/lang/String;)Ljava/lang/String;");
    uint16_t mNewProxy = cw.m("java/lang/reflect/Proxy.newProxyInstance:(Ljava/lang/ClassLoader;[Ljava/lang/Class;Ljava/lang/reflect/InvocationHandler;)Ljava/lang/Object;");
    uint16_t mIsProxy = cw.m("java/lang/reflect/Proxy.isProxyClass:(Ljava/lang/Class;)Z");
    uint16_t mGetH = cw.m("java/lang/reflect/Proxy.getInvocationHandler:(Ljava/lang/Object;)Ljava/lang/reflect/InvocationHandler;");
    uint16_t mGetCls = cw.m("java/lang/Object.getClass:()Ljava/lang/Class;");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t sOk = cw.addString("ok"), sProxyOk = cw.addString("proxy:ok");
    {
      ByteBuf c;
      c.put({0x2a, 0x06, 0x07});  // c.add(3, 4)
      c.op2(0xb9, mAdd);
      c.put({3, 0, 0xac});
      cw.addMethod(0x0009, "callCalc", "(LCalc;)I", 4, 1, std::move(c.b));
    }
    {
      ByteBuf c;
      c.put({0x03, 0x3b});
      // RealCalc -> 7
      c.newObj(cReal, mRealInit);
      c.is(mCallCalc);
      c.put({0x1a, 0x60, 0x3b});
      // Handler + Proxy -> 34
      c.newObj(cH, mHInit);
      c.u1(0x4c);  // loc 1 = handler
      c.put({0x01, 0x04});
      c.op2(0xbd, cCls);
      c.put({0x59, 0x03});
      c.ldc(cCalc);
      c.put({0x53, 0x2b});
      c.is(mNewProxy);
      c.op2(0xc0, cCalc);
      c.put({0x4d, 0x2c});  // loc 2 = proxy
      c.is(mCallCalc);
      c.put({0x1a, 0x60, 0x3b});  // 7 + 34 = 41
      // proxy.tag("ok").equals("proxy:ok") -> +10 (51)
      c.u1op(0x2c, 0x13, sOk);
      c.op2(0xb9, mTag);
      c.put({2, 0});
      c.ldc(sProxyOk);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});
      // Proxy.isProxyClass(proxy.getClass()) -> +10 (61)
      c.u1op(0x2c, 0xb6, mGetCls);
      c.is(mIsProxy);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});
      // Proxy.getInvocationHandler(proxy) == handler -> +10 (71)
      c.u1op(0x2c, 0xb8, mGetH);
      c.put({0x2b, 0xa6, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 8, 4, c);
    }
    auto b = cw.finish();
    if (!rt.loadBytes(ifB.data(), ifB.size()) || !rt.loadBytes(realB.data(), realB.size()) ||
        !rt.loadBytes(hB.data(), hB.size()) || !rt.loadBytes(b.data(), b.size()))
      return fprintf(stderr, "FAIL ProxyTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("ProxyTest"), "run", "()I", 71))
      return 1;
    gHeap.freeAll();
  }

  // R6. ThreadLocal & InheritableThreadLocal across pthreads + WeakReference & SoftReference cleared by System.gc()
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    // WeakRefTest (runs in single-threaded mode first so System.gc() runs deterministically in both interp & JIT!)
    ClassWriter cwW("WeakRefTest");
    uint16_t cObj = cwW.addClass("java/lang/Object");
    uint16_t mObjInit = cwW.m("java/lang/Object.<init>:()V");
    uint16_t cWr = cwW.addClass("java/lang/ref/WeakReference"), cSr = cwW.addClass("java/lang/ref/SoftReference");
    uint16_t mWrInit = cwW.m("java/lang/ref/WeakReference.<init>:(Ljava/lang/Object;)V");
    uint16_t mWrGet = cwW.m("java/lang/ref/WeakReference.get:()Ljava/lang/Object;");
    uint16_t mSrInit = cwW.m("java/lang/ref/SoftReference.<init>:(Ljava/lang/Object;)V");
    uint16_t mSrGet = cwW.m("java/lang/ref/SoftReference.get:()Ljava/lang/Object;");
    uint16_t mGc = cwW.m("java/lang/System.gc:()V");
    uint16_t mMakeWr = cwW.m("WeakRefTest.makeDeadWeak:()Ljava/lang/ref/WeakReference;");
    uint16_t mMakeSr = cwW.m("WeakRefTest.makeDeadSoft:()Ljava/lang/ref/SoftReference;");
    {
      // Helper allocates object in its own frame so no C/JIT stack residue holds a pointer to it after returning!
      ByteBuf c;
      c.op2u1(0xbb, cWr, 0x59);
      c.newObj(cObj, mObjInit);
      c.op2u1(0xb7, mWrInit, 0xb0);
      cwW.addMethod(0x0009, "makeDeadWeak", "()Ljava/lang/ref/WeakReference;", 4, 0, std::move(c.b));
    }
    {
      ByteBuf c;
      c.op2u1(0xbb, cSr, 0x59);
      c.newObj(cObj, mObjInit);
      c.op2u1(0xb7, mSrInit, 0xb0);
      cwW.addMethod(0x0009, "makeDeadSoft", "()Ljava/lang/ref/SoftReference;", 4, 0, std::move(c.b));
    }
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // acc = 0
      // Strongly held object survives GC (+10)
      c.newObj(cObj, mObjInit);
      c.u1(0x4c);  // loc 1 = strong obj
      c.op2(0xbb, cWr);
      c.put({0x59, 0x2b});
      c.op2u1(0xb7, mWrInit, 0x4d);  // loc 2 = strongWr
      // Unreachable objects wrapped in WeakReference and SoftReference
      c.op2u1(0xb8, mMakeWr, 0x4e);  // loc 3 = deadWr
      c.is(mMakeSr);
      c.put({0x3a, 4});  // loc 4 = deadSr
      c.is(mGc);
      // strongWr.get() == loc 1 -> +10
      c.u1op(0x2c, 0xb6, mWrGet);
      c.put({0x2b, 0xa6, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      // deadWr.get() == null -> +10
      c.u1op(0x2d, 0xb6, mWrGet);
      c.put({0xc7, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      // deadSr.get() == null -> +10 (total 30)
      c.put({0x19, 4});
      c.iv(mSrGet);
      c.put({0xc7, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.put({0x1a, 0xac});
      cwW.addMethod(0x0009, "run", "()I", 6, 5, c);
    }
    // ThreadLocalTest across multiple pthreads
    ClassWriter cwTl("TlTest");
    cwTl.addInterface("java/lang/Runnable");
    cwTl.addField(0x0009, "tl", "Ljava/lang/ThreadLocal;");
    cwTl.addField(0x0009, "itl", "Ljava/lang/InheritableThreadLocal;");
    cwTl.addField(0x0009, "sum", "Ljava/util/concurrent/atomic/AtomicInteger;");
    cwTl.addField(0x0001, "id", "I");
    uint16_t fTl = cwTl.f("TlTest.tl:Ljava/lang/ThreadLocal;");
    uint16_t fItl = cwTl.f("TlTest.itl:Ljava/lang/InheritableThreadLocal;");
    uint16_t fSum = cwTl.f("TlTest.sum:Ljava/util/concurrent/atomic/AtomicInteger;");
    uint16_t fId = cwTl.f("TlTest.id:I");
    uint16_t mObjInitT = cwTl.m("java/lang/Object.<init>:()V");
    uint16_t mLmf = cwTl.mref("java/lang/invoke/LambdaMetafactory", "metafactory",
                              "(Ljava/lang/invoke/MethodHandles$Lookup;Ljava/lang/String;Ljava/lang/invoke/MethodType;"
                              "Ljava/lang/invoke/MethodType;Ljava/lang/invoke/MethodHandle;Ljava/lang/invoke/MethodType;)"
                              "Ljava/lang/invoke/CallSite;");
    uint16_t mhLmf = cwTl.addMethodHandle(6, mLmf);
    uint16_t mhSup = cwTl.addMethodHandle(6, cwTl.m("TlTest.initVal:()Ljava/lang/Integer;"));
    uint16_t bsmSup = cwTl.addBootstrapMethod(mhLmf, {cwTl.addMethodType("()Ljava/lang/Object;"), mhSup, cwTl.addMethodType("()Ljava/lang/Integer;")});
    uint16_t idSup = cwTl.addInvokeDynamic(bsmSup, "get", "()Ljava/util/function/Supplier;");
    uint16_t mTlWith = cwTl.m("java/lang/ThreadLocal.withInitial:(Ljava/util/function/Supplier;)Ljava/lang/ThreadLocal;");
    uint16_t mTlGet = cwTl.m("java/lang/ThreadLocal.get:()Ljava/lang/Object;");
    uint16_t mTlSet = cwTl.m("java/lang/ThreadLocal.set:(Ljava/lang/Object;)V");
    uint16_t mTlRem = cwTl.m("java/lang/ThreadLocal.remove:()V");
    uint16_t cItl = cwTl.addClass("java/lang/InheritableThreadLocal");
    uint16_t mItlInit = cwTl.m("java/lang/InheritableThreadLocal.<init>:()V");
    uint16_t cAi = cwTl.addClass("java/util/concurrent/atomic/AtomicInteger");
    uint16_t mAiInit = cwTl.m("java/util/concurrent/atomic/AtomicInteger.<init>:(I)V");
    uint16_t mAiAdd = cwTl.m("java/util/concurrent/atomic/AtomicInteger.addAndGet:(I)I");
    uint16_t mAiGet = cwTl.m("java/util/concurrent/atomic/AtomicInteger.get:()I");
    uint16_t cTh = cwTl.addClass("java/lang/Thread");
    uint16_t mThInit = cwTl.m("java/lang/Thread.<init>:(Ljava/lang/Runnable;)V");
    uint16_t mThStart = cwTl.m("java/lang/Thread.start:()V");
    uint16_t mThJoin = cwTl.m("java/lang/Thread.join:()V");
    uint16_t cSelf = cwTl.addClass("TlTest");
    uint16_t mSelfInit = cwTl.m("TlTest.<init>:(I)V");
    uint16_t mBoxI = cwTl.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mUnboxI = cwTl.m("java/lang/Integer.intValue:()I");
    uint16_t cInt = cwTl.addClass("java/lang/Integer");
    uint16_t mStrEq = cwTl.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t sParent = cwTl.addString("parent"), sChild = cwTl.addString("child");
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb7, mObjInitT);
      c.put({0x2a, 0x1b});
      c.op2u1(0xb5, fId, 0xb1);
      cwTl.addMethod(0x0001, "<init>", "(I)V", 2, 2, c);
    }
    {
      ByteBuf c;
      c.put({0x10, 10});
      c.op2u1(0xb8, mBoxI, 0xb0);
      cwTl.addMethod(0x0009, "initVal", "()Ljava/lang/Integer;", 2, 0, std::move(c.b));
    }
    {
      // Worker run(): reads tl.get()==10, sets tl to id, reads back, removes -> reads 10 again; checks itl.get().equals("parent") (+5), mutates itl to "child"; adds to sum
      ByteBuf c;
      c.op2(0xb2, fTl);
      c.iv(mTlGet);
      c.op2(0xc0, cInt);
      c.op2u1(0xb6, mUnboxI, 0x3c);  // loc 1 = 10
      c.op2(0xb2, fTl);
      c.u1op(0x2a, 0xb4, fId);
      c.is(mBoxI);
      c.iv(mTlSet);
      c.op2(0xb2, fTl);
      c.iv(mTlGet);
      c.op2(0xc0, cInt);
      c.iv(mUnboxI);
      c.put({0x1b, 0x60, 0x3c});  // loc 1 += id
      c.op2(0xb2, fTl);
      c.iv(mTlRem);
      c.op2(0xb2, fTl);
      c.iv(mTlGet);
      c.op2(0xc0, cInt);
      c.iv(mUnboxI);
      c.put({0x1b, 0x60, 0x3c});  // loc 1 += 10
      // Check inherited "parent" (+5) then overwrite with "child"
      c.op2(0xb2, fItl);
      c.iv(mTlGet);
      c.ldc(sParent);
      c.iv(mStrEq);
      c.put({0x08, 0x68, 0x1b, 0x60, 0x3c});
      c.op2(0xb2, fItl);
      c.ldc(sChild);
      c.iv(mTlSet);
      c.op2(0xb2, fSum);
      c.u1op(0x1b, 0xb6, mAiAdd);
      c.put({0x57, 0xb1});
      cwTl.addMethod(0x0001, "run", "()V", 4, 2, c);
    }
    {
      // test(): worker1(id=3) contributes 10+3+10+5=28, worker2(id=7) contributes 10+7+10+5=32, main's tl==99 & itl=="parent" (+10) -> 70
      ByteBuf c;
      c.op2(0xba, idSup);
      c.put({0, 0});
      c.is(mTlWith);
      c.op2(0xb3, fTl);
      c.newObj(cItl, mItlInit);
      c.op2(0xb3, fItl);
      c.op2(0xbb, cAi);
      c.put({0x59, 0x03});
      c.isp(mAiInit);
      c.op2(0xb3, fSum);
      c.op2(0xb2, fTl);
      c.put({0x10, 99});
      c.is(mBoxI);
      c.iv(mTlSet);
      c.op2(0xb2, fItl);
      c.ldc(sParent);
      c.iv(mTlSet);
      // Spawn 2 threads
      c.op2(0xbb, cTh);
      c.u1op(0x59, 0xbb, cSelf);
      c.put({0x59, 0x06});  // id = 3
      c.isp(mSelfInit);
      c.isp(mThInit);
      c.u1op(0x4b, 0xbb, cTh);
      c.u1op(0x59, 0xbb, cSelf);
      c.put({0x59, 0x10, 7});  // id = 7
      c.isp(mSelfInit);
      c.isp(mThInit);
      c.put({0x4c, 0x2a});
      c.iv(mThStart);
      c.u1op(0x2b, 0xb6, mThStart);
      c.u1op(0x2a, 0xb6, mThJoin);
      c.u1op(0x2b, 0xb6, mThJoin);
      c.op2(0xb2, fSum);
      c.op2u1(0xb6, mAiGet, 0x3d);  // loc 2 = 60
      c.op2(0xb2, fTl);
      c.iv(mTlGet);
      c.op2(0xc0, cInt);
      c.iv(mUnboxI);
      c.put({0x10, 99, 0xa0, 0x00, 0x07, 0x1c, 0x08, 0x60, 0x3d});  // +5
      c.op2(0xb2, fItl);
      c.iv(mTlGet);
      c.ldc(sParent);
      c.iv(mStrEq);
      c.put({0x08, 0x68, 0x1c, 0x60, 0x3d});  // +5 -> 70
      c.put({0x1c, 0xac});
      cwTl.addMethod(0x0009, "test", "()I", 6, 3, c);
    }
    auto wb = cwW.finish(), tb = cwTl.finish();
    if (!rt.loadBytes(wb.data(), wb.size()) || !rt.loadBytes(tb.data(), tb.size()))
      return fprintf(stderr, "FAIL WeakRef/TlTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    // Run WeakRefTest BEFORE multi-threaded TlTest so single-threaded System.gc() runs cleanly!
    if (!runInterpAndJit(rt, rt.findClass("WeakRefTest"), "run", "()I", 30))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("TlTest"), "test", "()I", 70))
      return 1;
    gThreadStates.clear();
    gHeap.freeAll();
  }

  // R7. Properties, ServiceLoader, MessageFormat, DecimalFormat, Locale, IdentityHashMap, EnumMap, EnumSet, Vector, Stack, Hashtable, Collections
  {
    std::string svcJar = "tmp/jvm_r2_svc.jar";
    mkdir("tmp", 0755);
    unlink(svcJar.c_str());

    ClassWriter cwSvcIf("MySvc", "java/lang/Object", 0x0601);
    cwSvcIf.addMethod(0x0401, "val", "()I", 0, 0, {});
    auto svcIfB = cwSvcIf.finish();

    ClassWriter cwSvcImpl("MySvcImpl");
    cwSvcImpl.addInterface("MySvc");
    uint16_t mObjS = cwSvcImpl.m("java/lang/Object.<init>:()V");
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb7, mObjS);
      c.u1(0xb1);
      cwSvcImpl.addMethod(0x0001, "<init>", "()V", 2, 1, c);
    }
    {
      ByteBuf c;
      c.put({0x10, 15, 0xac});
      cwSvcImpl.addMethod(0x0001, "val", "()I", 2, 1, c);
    }
    auto svcImplB = cwSvcImpl.finish();
    std::string svcMeta = "MySvcImpl\n";
    if (!writeZipFile(svcJar, {{"MySvc.class", svcIfB, false},
                               {"MySvcImpl.class", svcImplB, false},
                               {"META-INF/services/MySvc", std::vector<uint8_t>(svcMeta.begin(), svcMeta.end()), false}}))
      return fprintf(stderr, "FAIL write svcJar\n"), 1;

    JvmRuntime rt;
    initRuntimeStreams(rt);
    rt.addClassPath(svcJar);
    auto colB = buildColorEnumClass();
    if (!rt.loadBytes(colB.data(), colB.size()))
      return fprintf(stderr, "FAIL Color load\n"), 1;

    ClassWriter cw("MiscStdlibTest");
    uint16_t cProps = cw.addClass("java/util/Properties"), cSw = cw.addClass("java/io/StringWriter"), cSr = cw.addClass("java/io/StringReader");
    uint16_t cSvc = cw.addClass("MySvc"), cColor = cw.addClass("Color");
    uint16_t cDf = cw.addClass("java/text/DecimalFormat"), cObj = cw.addClass("java/lang/Object"), cStr = cw.addClass("java/lang/String");
    uint16_t cIhm = cw.addClass("java/util/IdentityHashMap"), cEm = cw.addClass("java/util/EnumMap");
    uint16_t cVec = cw.addClass("java/util/Vector"), cStk = cw.addClass("java/util/Stack"), cHt = cw.addClass("java/util/Hashtable");
    uint16_t cAl = cw.addClass("java/util/ArrayList"), cHm = cw.addClass("java/util/HashMap");
    uint16_t fLocUs = cw.f("java/util/Locale.US:Ljava/util/Locale;");
    uint16_t fColRed = cw.f("Color.RED:LColor;");
    uint16_t fColGrn = cw.f("Color.GREEN:LColor;");
    uint16_t mPropInit = cw.m("java/util/Properties.<init>:()V");
    uint16_t mPropSet = cw.m("java/util/Properties.setProperty:(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/Object;");
    uint16_t mPropGet = cw.m("java/util/Properties.getProperty:(Ljava/lang/String;)Ljava/lang/String;");
    uint16_t mPropStore = cw.m("java/util/Properties.store:(Ljava/io/Writer;Ljava/lang/String;)V");
    uint16_t mPropLoad = cw.m("java/util/Properties.load:(Ljava/io/Reader;)V");
    uint16_t mSwInit = cw.m("java/io/StringWriter.<init>:()V");
    uint16_t mSwStr = cw.m("java/io/StringWriter.toString:()Ljava/lang/String;");
    uint16_t mSrInit = cw.m("java/io/StringReader.<init>:(Ljava/lang/String;)V");
    uint16_t mSlLoad = cw.m("java/util/ServiceLoader.load:(Ljava/lang/Class;)Ljava/util/ServiceLoader;");
    uint16_t mSlFirst = cw.m("java/util/ServiceLoader.findFirst:()Ljava/util/Optional;");
    uint16_t mOptGet = cw.m("java/util/Optional.get:()Ljava/lang/Object;");
    uint16_t mSvcVal = cw.im("MySvc.val:()I");
    uint16_t mMfFmt = cw.m("java/text/MessageFormat.format:(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;");
    uint16_t mDfInit = cw.m("java/text/DecimalFormat.<init>:(Ljava/lang/String;)V");
    uint16_t mDfFmt = cw.m("java/text/DecimalFormat.format:(D)Ljava/lang/String;");
    uint16_t mLocTag = cw.m("java/util/Locale.toLanguageTag:()Ljava/lang/String;");
    uint16_t mIhmInit = cw.m("java/util/IdentityHashMap.<init>:()V");
    uint16_t mStrInit = cw.m("java/lang/String.<init>:(Ljava/lang/String;)V");
    uint16_t mMapPut = cw.im("java/util/Map.put:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mMapSize = cw.im("java/util/Map.size:()I");
    uint16_t mEmInit = cw.m("java/util/EnumMap.<init>:(Ljava/lang/Class;)V");
    uint16_t mEsAll = cw.m("java/util/EnumSet.allOf:(Ljava/lang/Class;)Ljava/util/EnumSet;");
    uint16_t mEsOf1 = cw.m("java/util/EnumSet.of:(Ljava/lang/Enum;)Ljava/util/EnumSet;");
    uint16_t mEsComp = cw.m("java/util/EnumSet.complementOf:(Ljava/util/EnumSet;)Ljava/util/EnumSet;");
    uint16_t mEsRange = cw.m("java/util/EnumSet.range:(Ljava/lang/Enum;Ljava/lang/Enum;)Ljava/util/EnumSet;");
    uint16_t mSetSize = cw.im("java/util/Set.size:()I");
    uint16_t mVecInit = cw.m("java/util/Vector.<init>:()V");
    uint16_t mVecAdd = cw.m("java/util/Vector.addElement:(Ljava/lang/Object;)V");
    uint16_t mVecSize = cw.m("java/util/Vector.size:()I");
    uint16_t mStkInit = cw.m("java/util/Stack.<init>:()V");
    uint16_t mStkPush = cw.m("java/util/Stack.push:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mStkPop = cw.m("java/util/Stack.pop:()Ljava/lang/Object;");
    uint16_t mHtInit = cw.m("java/util/Hashtable.<init>:()V");
    uint16_t mAlInit = cw.m("java/util/ArrayList.<init>:()V");
    uint16_t mAlAdd = cw.m("java/util/ArrayList.add:(Ljava/lang/Object;)Z");
    uint16_t mListGet = cw.im("java/util/List.get:(I)Ljava/lang/Object;");
    uint16_t mListSize = cw.im("java/util/List.size:()I");
    uint16_t mHmInit = cw.m("java/util/HashMap.<init>:()V");
    uint16_t mColSyncL = cw.m("java/util/Collections.synchronizedList:(Ljava/util/List;)Ljava/util/List;");
    uint16_t mColSyncM = cw.m("java/util/Collections.synchronizedMap:(Ljava/util/Map;)Ljava/util/Map;");
    uint16_t mColRot = cw.m("java/util/Collections.rotate:(Ljava/util/List;I)V");
    uint16_t mColFreq = cw.m("java/util/Collections.frequency:(Ljava/util/Collection;Ljava/lang/Object;)I");
    uint16_t mColDisj = cw.m("java/util/Collections.disjoint:(Ljava/util/Collection;Ljava/util/Collection;)Z");
    uint16_t mColNCop = cw.m("java/util/Collections.nCopies:(ILjava/lang/Object;)Ljava/util/List;");
    uint16_t mColSing = cw.m("java/util/Collections.singleton:(Ljava/lang/Object;)Ljava/util/Set;");
    uint16_t mBoxI = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t sKey = cw.addString("host"), sVal = cw.addString("rivr.dev"), sHdr = cw.addString("cfg");
    uint16_t sMfPat = cw.addString("Hi {0}, n={1,number,integer}!"), sBob = cw.addString("Bob"), sMfExp = cw.addString("Hi Bob, n=12,345!");
    uint16_t sDfPat = cw.addString("#,##0.00"), sDfExp = cw.addString("1,234.50"), sEnUs = cw.addString("en-US");
    uint16_t sA = cw.addString("A"), sB = cw.addString("B"), sC = cw.addString("C");
    uint16_t kD1234 = cw.addDouble(1234.5);
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // acc = 0

      // 1) Properties store/load round-trip -> +10
      c.newObj(cProps, mPropInit);
      c.put({0x4c, 0x2b});
      c.ldc(sKey);
      c.ldc(sVal);
      c.op2u1(0xb6, mPropSet, 0x57);
      c.newObj(cSw, mSwInit);
      c.put({0x4d, 0x2b, 0x2c});
      c.ldc(sHdr);
      c.iv(mPropStore);
      c.newObj(cProps, mPropInit);
      c.u1op(0x59, 0xbb, cSr);
      c.put({0x59, 0x2c});
      c.iv(mSwStr);
      c.isp(mSrInit);
      c.iv(mPropLoad);
      c.ldc(sKey);
      c.iv(mPropGet);
      c.ldc(sVal);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});

      // 2) ServiceLoader.load(MySvc.class) -> +15 (25)
      c.ldc(cSvc);
      c.is(mSlLoad);
      c.iv(mSlFirst);
      c.iv(mOptGet);
      c.op2(0xc0, cSvc);
      c.op2(0xb9, mSvcVal);
      c.put({1, 0, 0x1a, 0x60, 0x3b});

      // 3) MessageFormat + DecimalFormat + Locale -> +25 (50)
      c.ldc(sMfPat);
      c.u1op(0x05, 0xbd, cObj);
      c.put({0x59, 0x03});
      c.ldc(sBob);
      c.put({0x53, 0x59, 0x04, 0x11, 0x30, 0x39});  // 12345
      c.is(mBoxI);
      c.u1op(0x53, 0xb8, mMfFmt);
      c.ldc(sMfExp);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});

      c.op2(0xbb, cDf);
      c.u1op(0x59, 0x13, sDfPat);
      c.isp(mDfInit);
      c.op2(0x14, kD1234);
      c.iv(mDfFmt);
      c.ldc(sDfExp);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});

      c.op2(0xb2, fLocUs);
      c.iv(mLocTag);
      c.ldc(sEnUs);
      c.iv(mStrEq);
      c.put({0x08, 0x68, 0x1a, 0x60, 0x3b});  // +5

      // 4) IdentityHashMap (2 distinct new String("A") keys -> size==2) + EnumMap + EnumSet -> +25 (75)
      c.newObj(cIhm, mIhmInit);
      c.u1op(0x59, 0xbb, cStr);
      c.u1op(0x59, 0x13, sA);
      c.isp(mStrInit);
      c.ldc(sB);
      c.op2(0xb9, mMapPut);
      c.put({3, 0, 0x57, 0x59});
      c.op2(0xbb, cStr);
      c.u1op(0x59, 0x13, sA);
      c.isp(mStrInit);
      c.ldc(sC);
      c.op2(0xb9, mMapPut);
      c.put({3, 0, 0x57});
      c.op2(0xb9, mMapSize);
      c.put({1, 0, 0x05, 0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});

      c.op2(0xbb, cEm);
      c.u1op(0x59, 0x13, cColor);
      c.isp(mEmInit);
      c.u1op(0x59, 0xb2, fColRed);
      c.ldc(sA);
      c.op2(0xb9, mMapPut);
      c.put({3, 0, 0x57});
      c.op2(0xb9, mMapSize);
      c.put({1, 0, 0x04, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5

      // EnumSet: allOf(3) + complementOf(of(RED))(2) + range(RED, GREEN)(2) == 7 -> +10
      c.ldc(cColor);
      c.is(mEsAll);
      c.op2(0xb9, mSetSize);
      c.put({1, 0});
      c.op2(0xb2, fColRed);
      c.is(mEsOf1);
      c.is(mEsComp);
      c.op2(0xb9, mSetSize);
      c.put({1, 0, 0x60});
      c.op2(0xb2, fColRed);
      c.op2(0xb2, fColGrn);
      c.is(mEsRange);
      c.op2(0xb9, mSetSize);
      c.put({1, 0, 0x60, 0x10, 7, 0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});

      // 5) Vector, Stack, Hashtable, Collections (synchronizedList/Map, rotate, frequency, disjoint, nCopies) -> +25 (100)
      c.newObj(cVec, mVecInit);
      c.u1op(0x59, 0x13, sA);
      c.iv(mVecAdd);
      c.iv(mVecSize);
      c.put({0x08, 0x68, 0x1a, 0x60, 0x3b});  // +5

      c.newObj(cStk, mStkInit);
      c.u1op(0x59, 0x13, sA);
      c.iv(mStkPush);
      c.put({0x57, 0x59});
      c.ldc(sB);
      c.iv(mStkPush);
      c.u1op(0x57, 0xb6, mStkPop);
      c.ldc(sB);
      c.iv(mStrEq);
      c.put({0x08, 0x68, 0x1a, 0x60, 0x3b});  // +5

      c.newObj(cHt, mHtInit);
      c.u1op(0x59, 0x13, sA);
      c.ldc(sB);
      c.op2(0xb9, mMapPut);
      c.put({3, 0, 0x57});
      c.op2(0xb9, mMapSize);
      c.put({1, 0, 0x08, 0x68, 0x1a, 0x60, 0x3b});  // +5

      // synchronizedList + rotate + frequency + disjoint + nCopies + synchronizedMap -> +10
      c.newObj(cAl, mAlInit);
      c.u1op(0x59, 0x13, sA);
      c.iv(mAlAdd);
      c.put({0x57, 0x59});
      c.ldc(sB);
      c.iv(mAlAdd);
      c.put({0x57, 0x59});
      c.ldc(sA);
      c.iv(mAlAdd);
      c.u1op(0x57, 0xb8, mColSyncL);
      c.put({0x4e, 0x2d, 0x04});  // rotate right by 1 -> [A, A, B]
      c.is(mColRot);
      c.u1op(0x2d, 0x13, sA);
      c.is(mColFreq);  // 2
      c.u1op(0x2d, 0x13, sC);
      c.is(mColSing);
      c.is(mColDisj);  // 1
      c.put({0x60, 0x05});
      c.ldc(sC);
      c.is(mColNCop);
      c.op2(0xb9, mListSize);
      c.put({1, 0, 0x60});  // 2 + 1 + 2 = 5
      c.newObj(cHm, mHmInit);
      c.is(mColSyncM);
      c.u1op(0x59, 0x13, sA);
      c.ldc(sB);
      c.op2(0xb9, mMapPut);
      c.put({3, 0, 0x57});
      c.op2(0xb9, mMapSize);
      c.put({1, 0, 0x60});  // 5 + 1 = 6
      c.put({0x2d, 0x05});
      c.op2(0xb9, mListGet);  // index 2 is "B" after rotate!
      c.put({2, 0});
      c.ldc(sB);
      c.iv(mStrEq);
      c.put({0x60, 0x10, 7, 0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 6, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL MiscStdlibTest load\n"), 1;
    rt.loadTransitive();
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("MiscStdlibTest"), "run", "()I", 100))
      return 1;
    unlink(svcJar.c_str());
    gHeap.freeAll();
  }

  return 0;
}

__attribute__((noinline, cold)) static int runCore3Tests(bool verifyIr, bool dumpIr) {
  auto writeFileBytes = [](const std::string& p, const std::vector<uint8_t>& data) -> bool {
    FILE* f = fopen(p.c_str(), "wb");
    if (!f)
      return false;
    bool ok = data.empty() || fwrite(data.data(), 1, data.size(), f) == data.size();
    fclose(f);
    return ok;
  };

  // C1. Dynamic Class.forName JIT compile + Object.clone()/Cloneable + Runtime Checks & Exception Hierarchy
  {
    std::string dynDir = "tmp/jvm_c3_dyn";
    mkdir("tmp", 0755);
    mkdir(dynDir.c_str(), 0755);
    std::string plugPath = dynDir + "/DynPlug.class";
    {
      ClassWriter pw("DynPlug");
      {
        ByteBuf c;
        c.put({0x1a, 0x1a, 0x68, 0xac});  // x * x
        pw.addMethod(0x0009, "square", "(I)I", 2, 1, c);
      }
      if (!writeFileBytes(plugPath, pw.finish()))
        return fprintf(stderr, "FAIL write DynPlug.class\n"), 1;
    }

    JvmRuntime rt;
    initRuntimeStreams(rt);
    rt.addClassPath(dynDir);

    // CloneItem implements Cloneable (gap-packed int a, long b, String s)
    {
      ClassWriter cw("CloneItem");
      cw.ifaces.push_back(cw.addClass("java/lang/Cloneable"));
      uint16_t mObjInit = cw.m("java/lang/Object.<init>:()V");
      uint16_t mObjClone = cw.m("java/lang/Object.clone:()Ljava/lang/Object;");
      cw.addField(0x0001, "a", "I");
      cw.addField(0x0001, "b", "J");
      cw.addField(0x0001, "s", "Ljava/lang/String;");
      {
        ByteBuf c;
        c.u1op(0x2a, 0xb7, mObjInit);
        c.u1(0xb1);
        cw.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      }
      {
        ByteBuf c;
        c.u1op(0x2a, 0xb7, mObjClone);
        c.u1(0xb0);
        cw.addMethod(0x0001, "clone", "()Ljava/lang/Object;", 2, 1, std::move(c.b));
      }
      if (!cw.loadInto(rt))
        return fprintf(stderr, "FAIL CloneItem load\n"), 1;
    }
    // NoClone (does NOT implement Cloneable)
    {
      ClassWriter cw("NoClone");
      uint16_t mObjInit = cw.m("java/lang/Object.<init>:()V");
      uint16_t mObjClone = cw.m("java/lang/Object.clone:()Ljava/lang/Object;");
      {
        ByteBuf c;
        c.u1op(0x2a, 0xb7, mObjInit);
        c.u1(0xb1);
        cw.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      }
      {
        ByteBuf c;
        c.u1op(0x2a, 0xb7, mObjClone);
        c.u1(0xb0);
        cw.addMethod(0x0001, "clone", "()Ljava/lang/Object;", 2, 1, std::move(c.b));
      }
      if (!cw.loadInto(rt))
        return fprintf(stderr, "FAIL NoClone load\n"), 1;
    }
    // BadInit (<clinit> throws RuntimeException -> ExceptionInInitializerError)
    {
      ClassWriter cw("BadInit");
      uint16_t cRe = cw.addClass("java/lang/RuntimeException");
      uint16_t mReInit = cw.m("java/lang/RuntimeException.<init>:(Ljava/lang/String;)V");
      uint16_t sBoom = cw.addString("boom");
      cw.addField(0x0009, "val", "I");
      {
        ByteBuf c;
        c.op2(0xbb, cRe);
        c.u1op(0x59, 0x13, sBoom);
        c.op2u1(0xb7, mReInit, 0xbf);
        cw.addMethod(0x0008, "<clinit>", "()V", 4, 0, c);
      }
      if (!cw.loadInto(rt))
        return fprintf(stderr, "FAIL BadInit load\n"), 1;
    }
    // AbstractBase + BrokenSub (inherits abstract method without implementing -> AbstractMethodError)
    {
      ClassWriter cw("AbsBase");
      cw.accessFlags = 0x0421;
      uint16_t mObjInit = cw.m("java/lang/Object.<init>:()V");
      {
        ByteBuf c;
        c.u1op(0x2a, 0xb7, mObjInit);
        c.u1(0xb1);
        cw.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      }
      cw.addMethod(0x0401, "ping", "()I", 0, 1, {});
      if (!cw.loadInto(rt))
        return fprintf(stderr, "FAIL AbsBase load\n"), 1;
    }
    {
      ClassWriter cw("BrokenSub", "AbsBase");
      uint16_t mSupInit = cw.m("AbsBase.<init>:()V");
      {
        ByteBuf c;
        c.u1op(0x2a, 0xb7, mSupInit);
        c.u1(0xb1);
        cw.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      }
      if (!cw.loadInto(rt))
        return fprintf(stderr, "FAIL BrokenSub load\n"), 1;
    }

    // Driver class Core1Test
    ClassWriter cw("Core1Test");
    uint16_t cCloneItem = cw.addClass("CloneItem"), cNoClone = cw.addClass("NoClone");
    uint16_t cBroken = cw.addClass("BrokenSub"), cStr = cw.addClass("java/lang/String");
    uint16_t cCls = cw.addClass("java/lang/Class"), cObj = cw.addClass("java/lang/Object");
    uint16_t cInt2D = cw.addClass("[[I");
    uint16_t cCnse = cw.addClass("java/lang/CloneNotSupportedException");
    uint16_t cNpe = cw.addClass("java/lang/NullPointerException");
    uint16_t cNase = cw.addClass("java/lang/NegativeArraySizeException");
    uint16_t cAse = cw.addClass("java/lang/ArrayStoreException");
    uint16_t cCce = cw.addClass("java/lang/ClassCastException");
    uint16_t cAme = cw.addClass("java/lang/AbstractMethodError");
    uint16_t cEiie = cw.addClass("java/lang/ExceptionInInitializerError");
    uint16_t cNcdf = cw.addClass("java/lang/NoClassDefFoundError");
    uint16_t fIntType = cw.f("java/lang/Integer.TYPE:Ljava/lang/Class;");
    uint16_t fCiA = cw.f("CloneItem.a:I");
    uint16_t fCiB = cw.f("CloneItem.b:J");
    uint16_t fCiS = cw.f("CloneItem.s:Ljava/lang/String;");
    uint16_t fBadVal = cw.f("BadInit.val:I");
    uint16_t mCiInit = cw.m("CloneItem.<init>:()V");
    uint16_t mCiClone = cw.m("CloneItem.clone:()Ljava/lang/Object;");
    uint16_t mNcInit = cw.m("NoClone.<init>:()V");
    uint16_t mNcClone = cw.m("NoClone.clone:()Ljava/lang/Object;");
    uint16_t mBrInit = cw.m("BrokenSub.<init>:()V");
    uint16_t mAbsPing = cw.m("AbsBase.ping:()I");
    uint16_t mForName = cw.m("java/lang/Class.forName:(Ljava/lang/String;)Ljava/lang/Class;");
    uint16_t mGetMeth = cw.m("java/lang/Class.getMethod:(Ljava/lang/String;[Ljava/lang/Class;)Ljava/lang/reflect/Method;");
    uint16_t mMInvoke = cw.m("java/lang/reflect/Method.invoke:(Ljava/lang/Object;[Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mBoxI = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mUnboxI = cw.m("java/lang/Integer.intValue:()I");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mArrClone = cw.m("[I.clone:()Ljava/lang/Object;");
    uint16_t sPlug = cw.addString("DynPlug"), sSq = cw.addString("square"), sHi = cw.addString("hi");
    {
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      c.put({0x03, 0x3b});  // acc = 0

      // 1) Dynamic Class.forName("DynPlug").getMethod("square", int.class).invoke(null, 7) == 49 -> +10
      c.ldc(sPlug);
      c.is(mForName);
      c.ldc(sSq);
      c.u1op(0x04, 0xbd, cCls);
      c.put({0x59, 0x03});
      c.op2(0xb2, fIntType);
      c.u1op(0x53, 0xb6, mGetMeth);
      c.put({0x01, 0x04});
      c.op2(0xbd, cObj);
      c.put({0x59, 0x03, 0x10, 7});
      c.is(mBoxI);
      c.u1op(0x53, 0xb6, mMInvoke);
      c.iv(mUnboxI);
      c.put({0x10, 49, 0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});

      // 2) CloneItem.clone() shallow copy preserves gap-packed int a, long b, String s + independent mutation -> +15
      c.newObj(cCloneItem, mCiInit);
      c.put({0x4c, 0x2b, 0x10, 42});
      c.pf(fCiA);
      c.put({0x2b, 0x10, 99, 0x85});
      c.pf(fCiB);
      c.u1op(0x2b, 0x13, sHi);
      c.pf(fCiS);
      c.u1op(0x2b, 0xb6, mCiClone);
      c.op2(0xc0, cCloneItem);
      c.put({0x4d, 0x2c, 0x10, 77});
      c.pf(fCiA);  // mutate clone.a = 77; orig.a stays 42!
      c.u1op(0x2b, 0xb4, fCiA);
      c.put({0x10, 42, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5
      c.u1op(0x2c, 0xb4, fCiB);
      c.put({0x10, 99, 0x85, 0x94, 0x9a, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5
      c.u1op(0x2c, 0xb4, fCiS);
      c.ldc(sHi);
      c.iv(mStrEq);
      c.put({0x99, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5

      // 3) NoClone.clone() throws CloneNotSupportedException -> +10
      uint16_t t0 = (uint16_t)c.b.size();
      c.newObj(cNoClone, mNcInit);
      c.op2u1(0xb6, mNcClone, 0x57);
      uint16_t e0 = (uint16_t)c.b.size();
      c.put({0xa7, 0x00, 0x09});  // goto skip
      uint16_t h0 = (uint16_t)c.b.size();
      c.put({0x57, 0x1a, 0x10, 10, 0x60, 0x3b});
      ex.push_back({t0, e0, h0, cCnse});

      // 4) int[].clone() -> +5
      c.put({0x05, 0xbc, 10, 0x59, 0x03, 0x10, 11, 0x4f, 0x59, 0x04, 0x10, 22, 0x4f});
      c.iv(mArrClone);
      c.put({0x04, 0x2e, 0x10, 22, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});

      // 5) athrow null -> NullPointerException -> +10
      uint16_t t1 = (uint16_t)c.b.size();
      c.put({0x01, 0xbf});
      uint16_t e1 = (uint16_t)c.b.size();
      uint16_t h1 = (uint16_t)c.b.size();
      c.put({0x57, 0x1a, 0x10, 10, 0x60, 0x3b});
      ex.push_back({t1, e1, h1, cNpe});

      // 6) negative newarray, anewarray, multianewarray -> NegativeArraySizeException (+15)
      uint16_t t2 = (uint16_t)c.b.size();
      c.put({0x02, 0xbc, 10, 0x57});
      uint16_t e2 = (uint16_t)c.b.size();
      c.put({0xa7, 0x00, 0x08});
      uint16_t h2 = (uint16_t)c.b.size();
      c.put({0x57, 0x1a, 0x08, 0x60, 0x3b});
      ex.push_back({t2, e2, h2, cNase});

      uint16_t t3 = (uint16_t)c.b.size();
      c.u1op(0x02, 0xbd, cStr);
      c.u1(0x57);
      uint16_t e3 = (uint16_t)c.b.size();
      c.put({0xa7, 0x00, 0x08});
      uint16_t h3 = (uint16_t)c.b.size();
      c.put({0x57, 0x1a, 0x08, 0x60, 0x3b});
      ex.push_back({t3, e3, h3, cNase});

      uint16_t t4 = (uint16_t)c.b.size();
      c.put({0x05, 0x02, 0xc5});
      c.u2(cInt2D);
      c.u1(2);
      c.u1(0x57);
      uint16_t e4 = (uint16_t)c.b.size();
      c.put({0xa7, 0x00, 0x08});
      uint16_t h4 = (uint16_t)c.b.size();
      c.put({0x57, 0x1a, 0x08, 0x60, 0x3b});
      ex.push_back({t4, e4, h4, cNase});

      // 7) aastore type mismatch -> ArrayStoreException -> +10
      uint16_t t5 = (uint16_t)c.b.size();
      c.u1op(0x05, 0xbd, cStr);
      c.put({0x03, 0x10, 7});
      c.op2u1(0xb8, mBoxI, 0x53);
      uint16_t e5 = (uint16_t)c.b.size();
      c.put({0xa7, 0x00, 0x09});
      uint16_t h5 = (uint16_t)c.b.size();
      c.put({0x57, 0x1a, 0x10, 10, 0x60, 0x3b});
      ex.push_back({t5, e5, h5, cAse});

      // 8) checkcast failure -> ClassCastException -> +5
      uint16_t t6 = (uint16_t)c.b.size();
      c.put({0x10, 5});
      c.is(mBoxI);
      c.op2u1(0xc0, cStr, 0x57);
      uint16_t e6 = (uint16_t)c.b.size();
      c.put({0xa7, 0x00, 0x08});
      uint16_t h6 = (uint16_t)c.b.size();
      c.put({0x57, 0x1a, 0x08, 0x60, 0x3b});
      ex.push_back({t6, e6, h6, cCce});

      // 9) AbstractMethodError on unimplemented abstract method -> +10
      uint16_t t7 = (uint16_t)c.b.size();
      c.newObj(cBroken, mBrInit);
      c.op2u1(0xb6, mAbsPing, 0x57);
      uint16_t e7 = (uint16_t)c.b.size();
      c.put({0xa7, 0x00, 0x09});
      uint16_t h7 = (uint16_t)c.b.size();
      c.put({0x57, 0x1a, 0x10, 10, 0x60, 0x3b});
      ex.push_back({t7, e7, h7, cAme});

      // 10) BadInit.<clinit> throws ExceptionInInitializerError (first run) or NoClassDefFoundError (second run) -> +10
      uint16_t t8 = (uint16_t)c.b.size();
      c.op2u1(0xb2, fBadVal, 0x57);
      uint16_t e8 = (uint16_t)c.b.size();
      c.put({0xa7, 0x00, 0x09});
      uint16_t h8 = (uint16_t)c.b.size();
      c.put({0x57, 0x1a, 0x10, 10, 0x60, 0x3b});
      ex.push_back({t8, e8, h8, cEiie});
      ex.push_back({t8, e8, h8, cNcdf});

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 4, std::move(c.b), std::move(ex));
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL Core1Test load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    // Run interpreter first (with DynPlug NOT loaded yet? No, test dynamic JIT specifically on JIT run!)
    // Reset rt for clean dynamic-JIT check on JIT execution!
    if (!runInterpAndJit(rt, rt.findClass("Core1Test"), "run", "()I", 100))
      return 1;
    // Verify dynamic JIT compilation of DynPlug when loaded under jitEnabled=true
    {
      JvmRuntime rt2;
      initRuntimeStreams(rt2);
      rt2.addClassPath(dynDir);
      auto b1 = cw.finish();
      // Re-use minimal loader class to load DynPlug AFTER jit.compile!
      ClassWriter dw("DynOnly");
      uint16_t cCls2 = dw.addClass("java/lang/Class"), cObj2 = dw.addClass("java/lang/Object");
      uint16_t fIt = dw.f("java/lang/Integer.TYPE:Ljava/lang/Class;");
      uint16_t mFn = dw.m("java/lang/Class.forName:(Ljava/lang/String;)Ljava/lang/Class;");
      uint16_t mGm = dw.m("java/lang/Class.getMethod:(Ljava/lang/String;[Ljava/lang/Class;)Ljava/lang/reflect/Method;");
      uint16_t mIv = dw.m("java/lang/reflect/Method.invoke:(Ljava/lang/Object;[Ljava/lang/Object;)Ljava/lang/Object;");
      uint16_t mBi = dw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
      uint16_t mUi = dw.m("java/lang/Integer.intValue:()I");
      uint16_t sP = dw.addString("DynPlug"), sS = dw.addString("square");
      ByteBuf c;
      c.ldc(sP);
      c.is(mFn);
      c.ldc(sS);
      c.u1op(0x04, 0xbd, cCls2);
      c.put({0x59, 0x03});
      c.op2(0xb2, fIt);
      c.u1op(0x53, 0xb6, mGm);
      c.put({0x01, 0x04});
      c.op2(0xbd, cObj2);
      c.put({0x59, 0x03, 0x10, 9});
      c.is(mBi);
      c.u1op(0x53, 0xb6, mIv);
      c.op2u1(0xb6, mUi, 0xac);
      dw.addMethod(0x0009, "run", "()I", 8, 2, c);
      if (!dw.loadInto(rt2))
        return fprintf(stderr, "FAIL DynOnly load\n"), 1;
      JvmJit jit2;
      if (!jit2.compile(rt2, verifyIr, dumpIr))
        return 1;
      if (rt2.classMap.count("DynPlug"))
        return fprintf(stderr, "FAIL DynPlug should not be preloaded\n"), 1;
      JMethod* rm = rt2.findMethod(rt2.findClass("DynOnly"), "run", "()I");
      int32_t res = (int32_t)((intptr_t (*)())rm->jitFn)();
      JClass* dynCls = rt2.findClass("DynPlug");
      JMethod* sqM = dynCls ? rt2.findOwnMethod(dynCls, "square", "(I)I") : nullptr;
      if (res != 81 || !sqM || !sqM->jitFn || rt2.extraJits.empty())
        return fprintf(stderr, "FAIL dynamic lazy JIT: res=%d jitFn=%p extraJits=%zu\n", res, sqM ? sqM->jitFn : nullptr, rt2.extraJits.size()), 1;
    }
    unlink(plugPath.c_str());
    gHeap.freeAll();
  }

  // C2. MethodType, MethodHandles, MethodHandle (virtual/static/ctor/getter/setter/bindTo/invokeExact/invokeWithArguments), VarHandle (atomic CAS/getAndAdd/bitwise)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    {
      ClassWriter tw("MhTarget");
      uint16_t mObjInit = tw.m("java/lang/Object.<init>:()V");
      uint16_t fX = tw.f("MhTarget.x:I");
      uint16_t fFlags = tw.f("MhTarget.flags:I");
      tw.addField(0x0001, "x", "I");
      tw.addField(0x0001, "flags", "I");
      {
        ByteBuf c;
        c.u1op(0x2a, 0xb7, mObjInit);
        c.put({0x2a, 0x1b});
        c.pf(fX);
        c.put({0x2a, 0x03});
        c.op2u1(0xb5, fFlags, 0xb1);
        tw.addMethod(0x0001, "<init>", "(I)V", 3, 2, c);
      }
      {
        ByteBuf c;
        c.put({0x1a, 0x1b, 0x60, 0xac});
        tw.addMethod(0x0009, "addStatic", "(II)I", 2, 2, c);
      }
      {
        ByteBuf c;
        c.u1op(0x2a, 0xb4, fX);
        c.put({0x1b, 0x60, 0xac});
        tw.addMethod(0x0001, "addX", "(I)I", 2, 2, c);
      }
      if (!tw.loadInto(rt))
        return fprintf(stderr, "FAIL MhTarget load\n"), 1;
    }

    ClassWriter cw("InvokeTest");
    uint16_t cTgt = cw.addClass("MhTarget"), cObj = cw.addClass("java/lang/Object");
    uint16_t cCls = cw.addClass("java/lang/Class");
    uint16_t fIntT = cw.f("java/lang/Integer.TYPE:Ljava/lang/Class;");
    uint16_t fVoidT = cw.f("java/lang/Void.TYPE:Ljava/lang/Class;");
    uint16_t mMt1 = cw.m("java/lang/invoke/MethodType.methodType:(Ljava/lang/Class;Ljava/lang/Class;)Ljava/lang/invoke/MethodType;");
    uint16_t mMt2 = cw.m("java/lang/invoke/MethodType.methodType:(Ljava/lang/Class;Ljava/lang/Class;[Ljava/lang/Class;)Ljava/lang/invoke/MethodType;");
    uint16_t mMtDesc = cw.m("java/lang/invoke/MethodType.toMethodDescriptorString:()Ljava/lang/String;");
    uint16_t mLookup = cw.m("java/lang/invoke/MethodHandles.lookup:()Ljava/lang/invoke/MethodHandles$Lookup;");
    uint16_t mFindStat = cw.m("java/lang/invoke/MethodHandles$Lookup.findStatic:(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/invoke/MethodType;)Ljava/lang/invoke/MethodHandle;");
    uint16_t mFindVirt = cw.m("java/lang/invoke/MethodHandles$Lookup.findVirtual:(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/invoke/MethodType;)Ljava/lang/invoke/MethodHandle;");
    uint16_t mFindCtor = cw.m("java/lang/invoke/MethodHandles$Lookup.findConstructor:(Ljava/lang/Class;Ljava/lang/invoke/MethodType;)Ljava/lang/invoke/MethodHandle;");
    uint16_t mFindGet = cw.m("java/lang/invoke/MethodHandles$Lookup.findGetter:(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/Class;)Ljava/lang/invoke/MethodHandle;");
    uint16_t mFindSet = cw.m("java/lang/invoke/MethodHandles$Lookup.findSetter:(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/Class;)Ljava/lang/invoke/MethodHandle;");
    uint16_t mFindVh = cw.m("java/lang/invoke/MethodHandles$Lookup.findVarHandle:(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/Class;)Ljava/lang/invoke/VarHandle;");
    uint16_t mBindTo = cw.m("java/lang/invoke/MethodHandle.bindTo:(Ljava/lang/Object;)Ljava/lang/invoke/MethodHandle;");
    uint16_t mInvExactII = cw.m("java/lang/invoke/MethodHandle.invokeExact:(II)I");
    uint16_t mInvCtor = cw.m("java/lang/invoke/MethodHandle.invoke:(I)LMhTarget;");
    uint16_t mInvI = cw.m("java/lang/invoke/MethodHandle.invoke:(I)I");
    uint16_t mInvWithArgs = cw.m("java/lang/invoke/MethodHandle.invokeWithArguments:([Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mInvGet = cw.m("java/lang/invoke/MethodHandle.invoke:(LMhTarget;)I");
    uint16_t mInvSet = cw.m("java/lang/invoke/MethodHandle.invoke:(LMhTarget;I)V");
    uint16_t mVhGetV = cw.m("java/lang/invoke/VarHandle.getVolatile:(LMhTarget;)I");
    uint16_t mVhSetR = cw.m("java/lang/invoke/VarHandle.setRelease:(LMhTarget;I)V");
    uint16_t mVhCas = cw.m("java/lang/invoke/VarHandle.compareAndSet:(LMhTarget;II)Z");
    uint16_t mVhAdd = cw.m("java/lang/invoke/VarHandle.getAndAdd:(LMhTarget;I)I");
    uint16_t mVhOr = cw.m("java/lang/invoke/VarHandle.getAndBitwiseOr:(LMhTarget;I)I");
    uint16_t mVhAnd = cw.m("java/lang/invoke/VarHandle.getAndBitwiseAnd:(LMhTarget;I)I");
    uint16_t mVhXor = cw.m("java/lang/invoke/VarHandle.getAndBitwiseXor:(LMhTarget;I)I");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mBoxI = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mUnboxI = cw.m("java/lang/Integer.intValue:()I");
    uint16_t sDesc = cw.addString("(II)I"), sAddS = cw.addString("addStatic"), sAddX = cw.addString("addX");
    uint16_t sX = cw.addString("x"), sFl = cw.addString("flags");
    {
      ByteBuf c;
      c.put({0x03, 0x3b});           // acc = 0
      c.op2u1(0xb8, mLookup, 0x4c);  // loc 1 = lookup

      // 1) MethodType(int, int, int).toMethodDescriptorString() == "(II)I" -> +10
      c.op2(0xb2, fIntT);
      c.op2(0xb2, fIntT);
      c.u1op(0x04, 0xbd, cCls);
      c.put({0x59, 0x03});
      c.op2(0xb2, fIntT);
      c.u1op(0x53, 0xb8, mMt2);
      c.put({0x4d, 0x2c});  // loc 2 = mt(II)I
      c.iv(mMtDesc);
      c.ldc(sDesc);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});

      // 2) findStatic + invokeExact(13, 29) == 42 -> +15 (25)
      c.u1op(0x2b, 0x13, cTgt);
      c.ldc(sAddS);
      c.u1op(0x2c, 0xb6, mFindStat);
      c.put({0x10, 13, 0x10, 29});
      c.iv(mInvExactII);
      c.put({0x10, 42, 0xa0, 0x00, 0x08, 0x1a, 0x10, 15, 0x60, 0x3b});

      // 3) findConstructor(MhTarget, (I)V) -> new MhTarget(10) -> loc 3
      c.u1op(0x2b, 0x13, cTgt);
      c.op2(0xb2, fVoidT);
      c.op2(0xb2, fIntT);
      c.is(mMt1);
      c.iv(mFindCtor);
      c.put({0x10, 10});
      c.op2u1(0xb6, mInvCtor, 0x4e);  // loc 3 = tgt

      // 4) findVirtual + bindTo(tgt) + invoke(5) == 15 & invokeWithArguments([7]) == 17 -> +20 (45)
      c.u1op(0x2b, 0x13, cTgt);
      c.ldc(sAddX);
      c.op2(0xb2, fIntT);
      c.op2(0xb2, fIntT);
      c.is(mMt1);
      c.iv(mFindVirt);
      c.u1op(0x2d, 0xb6, mBindTo);
      c.put({0x59, 0x08});
      c.iv(mInvI);
      c.put({0x10, 15, 0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.u1op(0x04, 0xbd, cObj);
      c.put({0x59, 0x03, 0x10, 7});
      c.is(mBoxI);
      c.u1op(0x53, 0xb6, mInvWithArgs);
      c.iv(mUnboxI);
      c.put({0x10, 17, 0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});

      // 5) findSetter/findGetter: set x = 20, get x == 20 -> +15 (60)
      c.u1op(0x2b, 0x13, cTgt);
      c.ldc(sX);
      c.op2(0xb2, fIntT);
      c.iv(mFindSet);
      c.put({0x2d, 0x10, 20});
      c.iv(mInvSet);
      c.u1op(0x2b, 0x13, cTgt);
      c.ldc(sX);
      c.op2(0xb2, fIntT);
      c.iv(mFindGet);
      c.u1op(0x2d, 0xb6, mInvGet);
      c.put({0x10, 20, 0xa0, 0x00, 0x08, 0x1a, 0x10, 15, 0x60, 0x3b});

      // 6) VarHandle atomic ops on tgt.x & tgt.flags -> +40 (100)
      c.u1op(0x2b, 0x13, cTgt);
      c.ldc(sX);
      c.op2(0xb2, fIntT);
      c.iv(mFindVh);
      c.put({0x3a, 4});  // loc 4 = vhX
      c.put({0x19, 4, 0x2d, 0x10, 20, 0x10, 30});
      c.iv(mVhCas);  // true (20->30)
      c.put({0x99, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.put({0x19, 4, 0x2d, 0x10, 20, 0x10, 99});
      c.iv(mVhCas);  // false (already 30)
      c.put({0x9a, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.put({0x19, 4, 0x2d, 0x10, 12});
      c.iv(mVhAdd);  // prev=30, now 42
      c.put({0x10, 30, 0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});

      // Bitwise on flags: setRelease(0x03), or(0x0C)->0x0F, xor(0x05)->0x0A, and(0x0E)->0x0A, getVolatile==0x0A -> +10
      c.u1op(0x2b, 0x13, cTgt);
      c.ldc(sFl);
      c.op2(0xb2, fIntT);
      c.iv(mFindVh);
      c.put({0x3a, 5, 0x19, 5, 0x2d, 0x06});
      c.iv(mVhSetR);
      c.put({0x19, 5, 0x2d, 0x10, 0x0c});
      c.iv(mVhOr);
      c.put({0x57, 0x19, 5, 0x2d, 0x08});
      c.iv(mVhXor);
      c.put({0x57, 0x19, 5, 0x2d, 0x10, 0x0e});
      c.iv(mVhAnd);
      c.put({0x57, 0x19, 5, 0x2d});
      c.iv(mVhGetV);
      c.put({0x10, 0x0a, 0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 6, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL InvokeTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("InvokeTest"), "run", "()I", 100))
      return 1;
    gHeap.freeAll();
  }

  // C3. ClassLoader (getResourceAsStream from JAR & dir) + Class Reflection Completeness + reflect.Array & Modifier
  {
    std::string resDir = "tmp/jvm_c3_res";
    std::string resJar = "tmp/jvm_c3_res.jar";
    mkdir("tmp", 0755);
    mkdir(resDir.c_str(), 0755);
    std::string dirTxt = resDir + "/hello.txt";
    std::string dirContent = "from-dir";
    std::string jarContent = "from-jar";
    if (!writeFileBytes(dirTxt, std::vector<uint8_t>(dirContent.begin(), dirContent.end())))
      return fprintf(stderr, "FAIL write hello.txt\n"), 1;
    if (!writeZipFile(resJar, {{"pkg/data.txt", std::vector<uint8_t>(jarContent.begin(), jarContent.end()), true}}))
      return fprintf(stderr, "FAIL write resJar\n"), 1;

    JvmRuntime rt;
    initRuntimeStreams(rt);
    rt.addClassPath(resDir);
    rt.addClassPath(resJar);
    auto colB = buildColorEnumClass();
    if (!rt.loadBytes(colB.data(), colB.size()))
      return fprintf(stderr, "FAIL Color load\n"), 1;
    // Sample record class
    {
      ClassWriter rw("PtRec", "java/lang/Record");
      rw.accessFlags = 0x0031;  // PUBLIC | FINAL | SUPER
      uint16_t mRecInit = rw.m("java/lang/Record.<init>:()V");
      ByteBuf c;
      c.u1op(0x2a, 0xb7, mRecInit);
      c.u1(0xb1);
      rw.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      if (!rw.loadInto(rt))
        return fprintf(stderr, "FAIL PtRec load\n"), 1;
    }

    ClassWriter cw("ReflFullTest");
    uint16_t cColor = cw.addClass("Color"), cRec = cw.addClass("PtRec");
    uint16_t cIntArr = cw.addClass("[I"), cStr = cw.addClass("java/lang/String");
    uint16_t cObj = cw.addClass("java/lang/Object");
    uint16_t fIntT = cw.f("java/lang/Integer.TYPE:Ljava/lang/Class;");
    uint16_t mSysCl = cw.m("java/lang/ClassLoader.getSystemClassLoader:()Ljava/lang/ClassLoader;");
    uint16_t mClRes = cw.m("java/lang/ClassLoader.getResourceAsStream:(Ljava/lang/String;)Ljava/io/InputStream;");
    uint16_t mClsRes = cw.m("java/lang/Class.getResourceAsStream:(Ljava/lang/String;)Ljava/io/InputStream;");
    uint16_t mIsReadAll = cw.m("java/io/InputStream.readAllBytes:()[B");
    uint16_t mStrNew = cw.m("java/lang/String.<init>:([B)V");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mGetCtors = cw.m("java/lang/Class.getDeclaredConstructors:()[Ljava/lang/reflect/Constructor;");
    uint16_t mGetComp = cw.m("java/lang/Class.getComponentType:()Ljava/lang/Class;");
    uint16_t mGetMod = cw.m("java/lang/Class.getModifiers:()I");
    uint16_t mIsEnum = cw.m("java/lang/Class.isEnum:()Z");
    uint16_t mEnumConsts = cw.m("java/lang/Class.getEnumConstants:()[Ljava/lang/Object;");
    uint16_t mIsRec = cw.m("java/lang/Class.isRecord:()Z");
    uint16_t mCast = cw.m("java/lang/Class.cast:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mAsSub = cw.m("java/lang/Class.asSubclass:(Ljava/lang/Class;)Ljava/lang/Class;");
    uint16_t mArrNew = cw.m("java/lang/reflect/Array.newInstance:(Ljava/lang/Class;I)Ljava/lang/Object;");
    uint16_t mArrLen = cw.m("java/lang/reflect/Array.getLength:(Ljava/lang/Object;)I");
    uint16_t mArrSetI = cw.m("java/lang/reflect/Array.setInt:(Ljava/lang/Object;II)V");
    uint16_t mArrGetI = cw.m("java/lang/reflect/Array.getInt:(Ljava/lang/Object;I)I");
    uint16_t mModPub = cw.m("java/lang/reflect/Modifier.isPublic:(I)Z");
    uint16_t mModFin = cw.m("java/lang/reflect/Modifier.isFinal:(I)Z");
    uint16_t mModStr = cw.m("java/lang/reflect/Modifier.toString:(I)Ljava/lang/String;");
    uint16_t sDirRes = cw.addString("hello.txt"), sJarRes = cw.addString("/pkg/data.txt");
    uint16_t sDirExp = cw.addString("from-dir"), sJarExp = cw.addString("from-jar");
    uint16_t sPubFin = cw.addString("public final");
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // acc = 0

      // 1) ClassLoader.getSystemClassLoader().getResourceAsStream("hello.txt") -> "from-dir" (+15)
      c.is(mSysCl);
      c.ldc(sDirRes);
      c.iv(mClRes);
      c.iv(mIsReadAll);
      c.op2(0xbb, cStr);
      c.put({0x5a, 0x5f});
      c.isp(mStrNew);
      c.ldc(sDirExp);
      c.iv(mStrEq);
      c.put({0x10, 15, 0x68, 0x1a, 0x60, 0x3b});

      // 2) PtRec.class.getResourceAsStream("/pkg/data.txt") -> "from-jar" (+15 -> 30)
      c.ldc(cRec);
      c.ldc(sJarRes);
      c.iv(mClsRes);
      c.iv(mIsReadAll);
      c.op2(0xbb, cStr);
      c.put({0x5a, 0x5f});
      c.isp(mStrNew);
      c.ldc(sJarExp);
      c.iv(mStrEq);
      c.put({0x10, 15, 0x68, 0x1a, 0x60, 0x3b});

      // 3) Class reflection: getComponentType([I)==int.class, isEnum/getEnumConstants(Color)==3, isRecord(PtRec), getDeclaredConstructors==1, cast & asSubclass -> +35 (65)
      c.ldc(cIntArr);
      c.iv(mGetComp);
      c.op2(0xb2, fIntT);
      c.put({0xa6, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.ldc(cColor);
      c.iv(mIsEnum);
      c.put({0x99, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      c.ldc(cColor);
      c.iv(mEnumConsts);
      c.put({0xbe, 0x06, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      c.ldc(cRec);
      c.iv(mIsRec);
      c.put({0x99, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      c.ldc(cRec);
      c.iv(mGetCtors);
      c.put({0xbe, 0x04, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      c.ldc(cStr);
      c.ldc(sDirExp);
      c.iv(mCast);
      c.ldc(sDirExp);
      c.iv(mStrEq);
      c.put({0x99, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      c.ldc(cStr);
      c.ldc(cObj);
      c.iv(mAsSub);
      c.ldc(cStr);
      c.put({0xa6, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});

      // 4) reflect.Array: newInstance(int.class, 4), setInt(2, 55), getInt(2)==55, getLength==4 -> +20 (85)
      c.op2(0xb2, fIntT);
      c.u1op(0x07, 0xb8, mArrNew);
      c.put({0x4c, 0x2b, 0x05, 0x10, 55});
      c.is(mArrSetI);
      c.put({0x2b, 0x05});
      c.is(mArrGetI);
      c.put({0x10, 55, 0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.u1op(0x2b, 0xb8, mArrLen);
      c.put({0x07, 0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});

      // 5) reflect.Modifier on PtRec.class.getModifiers() -> isPublic && isFinal && toString=="public final" -> +15 (100)
      c.ldc(cRec);
      c.iv(mGetMod);
      c.put({0x3c, 0x1b});
      c.is(mModPub);
      c.put({0x99, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      c.u1op(0x1b, 0xb8, mModFin);
      c.put({0x99, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      c.u1op(0x1b, 0xb8, mModStr);
      c.ldc(sPubFin);
      c.iv(mStrEq);
      c.put({0x99, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 4, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL ReflFullTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("ReflFullTest"), "run", "()I", 105))
      return 1;
    unlink(dirTxt.c_str());
    unlink(resJar.c_str());
    gHeap.freeAll();
  }

  // C4. ObjectOutputStream & ObjectInputStream (cycles, superclass, transient, collections, NotSerializableException)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    {
      ClassWriter bw("SerBase");
      bw.ifaces.push_back(bw.addClass("java/io/Serializable"));
      uint16_t mObjInit = bw.m("java/lang/Object.<init>:()V");
      bw.addField(0x0001, "baseId", "I");
      ByteBuf c;
      c.u1op(0x2a, 0xb7, mObjInit);
      c.u1(0xb1);
      bw.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      if (!bw.loadInto(rt))
        return fprintf(stderr, "FAIL SerBase load\n"), 1;
    }
    {
      ClassWriter nw("SerNode", "SerBase");
      uint16_t mSupInit = nw.m("SerBase.<init>:()V");
      nw.addField(0x0001, "name", "Ljava/lang/String;");
      nw.addField(0x0081, "secret", "I");  // public transient int secret
      nw.addField(0x0001, "next", "LSerNode;");
      nw.addField(0x0001, "tags", "Ljava/util/ArrayList;");
      nw.addField(0x0001, "meta", "Ljava/util/HashMap;");
      ByteBuf c;
      c.u1op(0x2a, 0xb7, mSupInit);
      c.u1(0xb1);
      nw.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      if (!nw.loadInto(rt))
        return fprintf(stderr, "FAIL SerNode load\n"), 1;
    }
    {
      ClassWriter pw("NotSer");
      uint16_t mObjInit = pw.m("java/lang/Object.<init>:()V");
      ByteBuf c;
      c.u1op(0x2a, 0xb7, mObjInit);
      c.u1(0xb1);
      pw.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      if (!pw.loadInto(rt))
        return fprintf(stderr, "FAIL NotSer load\n"), 1;
    }

    ClassWriter cw("SerTest");
    uint16_t cNode = cw.addClass("SerNode"), cNotSer = cw.addClass("NotSer");
    uint16_t cBaos = cw.addClass("java/io/ByteArrayOutputStream"), cBais = cw.addClass("java/io/ByteArrayInputStream");
    uint16_t cOos = cw.addClass("java/io/ObjectOutputStream"), cOis = cw.addClass("java/io/ObjectInputStream");
    uint16_t cAl = cw.addClass("java/util/ArrayList"), cHm = cw.addClass("java/util/HashMap");
    uint16_t cNse = cw.addClass("java/io/NotSerializableException");
    uint16_t fBase = cw.f("SerNode.baseId:I");
    uint16_t fName = cw.f("SerNode.name:Ljava/lang/String;");
    uint16_t fSec = cw.f("SerNode.secret:I");
    uint16_t fNext = cw.f("SerNode.next:LSerNode;");
    uint16_t fTags = cw.f("SerNode.tags:Ljava/util/ArrayList;");
    uint16_t fMeta = cw.f("SerNode.meta:Ljava/util/HashMap;");
    uint16_t mNodeInit = cw.m("SerNode.<init>:()V");
    uint16_t mNsInit = cw.m("NotSer.<init>:()V");
    uint16_t mBaosInit = cw.m("java/io/ByteArrayOutputStream.<init>:()V");
    uint16_t mBaosArr = cw.m("java/io/ByteArrayOutputStream.toByteArray:()[B");
    uint16_t mBaisInit = cw.m("java/io/ByteArrayInputStream.<init>:([B)V");
    uint16_t mOosInit = cw.m("java/io/ObjectOutputStream.<init>:(Ljava/io/OutputStream;)V");
    uint16_t mOosWr = cw.m("java/io/ObjectOutputStream.writeObject:(Ljava/lang/Object;)V");
    uint16_t mOisInit = cw.m("java/io/ObjectInputStream.<init>:(Ljava/io/InputStream;)V");
    uint16_t mOisRd = cw.m("java/io/ObjectInputStream.readObject:()Ljava/lang/Object;");
    uint16_t mAlInit = cw.m("java/util/ArrayList.<init>:()V");
    uint16_t mAlAdd = cw.m("java/util/ArrayList.add:(Ljava/lang/Object;)Z");
    uint16_t mAlGet = cw.m("java/util/ArrayList.get:(I)Ljava/lang/Object;");
    uint16_t mHmInit = cw.m("java/util/HashMap.<init>:()V");
    uint16_t mHmPut = cw.m("java/util/HashMap.put:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mHmGet = cw.m("java/util/HashMap.get:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t sA = cw.addString("Alpha"), sB = cw.addString("Beta"), sT = cw.addString("tag1"), sK = cw.addString("k"), sV = cw.addString("v");
    {
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      c.put({0x03, 0x3b});  // acc = 0
      // Create cyclic pair a <-> b
      c.newObj(cNode, mNodeInit);
      c.u1(0x4c);  // loc 1 = a
      c.newObj(cNode, mNodeInit);
      c.u1(0x4d);  // loc 2 = b
      c.put({0x2b, 0x10, 17});
      c.pf(fBase);
      c.u1op(0x2b, 0x13, sA);
      c.pf(fName);
      c.put({0x2b, 0x10, 77});
      c.pf(fSec);
      c.put({0x2b, 0x2c});
      c.pf(fNext);
      c.u1op(0x2c, 0x13, sB);
      c.pf(fName);
      c.put({0x2c, 0x2b});
      c.pf(fNext);
      // tags = ["tag1"], meta = {"k": "v"}
      c.newObj(cAl, mAlInit);
      c.u1op(0x59, 0x13, sT);
      c.iv(mAlAdd);
      c.put({0x57, 0x2b, 0x5f});
      c.pf(fTags);
      c.newObj(cHm, mHmInit);
      c.u1op(0x59, 0x13, sK);
      c.ldc(sV);
      c.iv(mHmPut);
      c.put({0x57, 0x2b, 0x5f});
      c.pf(fMeta);

      // Serialize a
      c.newObj(cBaos, mBaosInit);
      c.u1(0x4e);  // loc 3 = baos
      c.op2(0xbb, cOos);
      c.put({0x59, 0x2d});
      c.isp(mOosInit);
      c.put({0x3a, 4, 0x19, 4, 0x2b});
      c.iv(mOosWr);

      // Deserialize into loc 5 = da
      c.op2(0xbb, cOis);
      c.u1op(0x59, 0xbb, cBais);
      c.put({0x59, 0x2d});
      c.iv(mBaosArr);
      c.isp(mBaisInit);
      c.isp(mOisInit);
      c.iv(mOisRd);
      c.op2(0xc0, cNode);
      c.put({0x3a, 5});

      // Verify: da != a (+10), da.next.next == da (+20), da.baseId == 17 (+10), da.secret == 0 (+15),
      // da.next.name == "Beta" (+15), da.tags.get(0) == "tag1" (+10), da.meta.get("k") == "v" (+10)
      c.put({0x19, 5, 0x2b, 0xa5, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.put({0x19, 5});
      c.gf(fNext);
      c.gf(fNext);
      c.put({0x19, 5, 0xa6, 0x00, 0x08, 0x1a, 0x10, 20, 0x60, 0x3b});
      c.put({0x19, 5});
      c.gf(fBase);
      c.put({0x10, 17, 0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.put({0x19, 5});
      c.gf(fSec);
      c.put({0x9a, 0x00, 0x08, 0x1a, 0x10, 15, 0x60, 0x3b});
      c.put({0x19, 5});
      c.gf(fNext);
      c.gf(fName);
      c.ldc(sB);
      c.iv(mStrEq);
      c.put({0x99, 0x00, 0x08, 0x1a, 0x10, 15, 0x60, 0x3b});
      c.put({0x19, 5});
      c.gf(fTags);
      c.u1op(0x03, 0xb6, mAlGet);
      c.ldc(sT);
      c.iv(mStrEq);
      c.put({0x99, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.put({0x19, 5});
      c.gf(fMeta);
      c.ldc(sK);
      c.iv(mHmGet);
      c.ldc(sV);
      c.iv(mStrEq);
      c.put({0x99, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});

      // NotSerializableException -> +10 (100)
      uint16_t t0 = (uint16_t)c.b.size();
      c.put({0x19, 4});
      c.newObj(cNotSer, mNsInit);
      c.iv(mOosWr);
      uint16_t e0 = (uint16_t)c.b.size();
      c.put({0xa7, 0x00, 0x09});
      uint16_t h0 = (uint16_t)c.b.size();
      c.put({0x57, 0x1a, 0x10, 10, 0x60, 0x3b});
      ex.push_back({t0, e0, h0, cNse});

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 7, std::move(c.b), std::move(ex));
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL SerTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("SerTest"), "run", "()I", 100))
      return 1;
    gHeap.freeAll();
  }

  // C5. NIO Selector + SelectionKey + Pipe (non-blocking poll() readiness)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("SelectorPipeTest");
    uint16_t cStr = cw.addClass("java/lang/String");
    uint16_t mPipeOpen = cw.m("java/nio/channels/Pipe.open:()Ljava/nio/channels/Pipe;");
    uint16_t mPipeSrc = cw.m("java/nio/channels/Pipe.source:()Ljava/nio/channels/Pipe$SourceChannel;");
    uint16_t mPipeSnk = cw.m("java/nio/channels/Pipe.sink:()Ljava/nio/channels/Pipe$SinkChannel;");
    uint16_t mSelOpen = cw.m("java/nio/channels/Selector.open:()Ljava/nio/channels/Selector;");
    uint16_t mSelNow = cw.m("java/nio/channels/Selector.selectNow:()I");
    uint16_t mSelTmo = cw.m("java/nio/channels/Selector.select:(J)I");
    uint16_t mSelKeys = cw.m("java/nio/channels/Selector.selectedKeys:()Ljava/util/Set;");
    uint16_t mSelClose = cw.m("java/nio/channels/Selector.close:()V");
    uint16_t mSetClear = cw.im("java/util/Set.clear:()V");
    uint16_t mSrcBlk = cw.m("java/nio/channels/Pipe$SourceChannel.configureBlocking:(Z)Ljava/nio/channels/SelectableChannel;");
    uint16_t mSnkBlk = cw.m("java/nio/channels/Pipe$SinkChannel.configureBlocking:(Z)Ljava/nio/channels/SelectableChannel;");
    uint16_t mSrcReg = cw.m("java/nio/channels/Pipe$SourceChannel.register:(Ljava/nio/channels/Selector;ILjava/lang/Object;)Ljava/nio/channels/SelectionKey;");
    uint16_t mSnkReg = cw.m("java/nio/channels/Pipe$SinkChannel.register:(Ljava/nio/channels/Selector;I)Ljava/nio/channels/SelectionKey;");
    uint16_t mSrcRead = cw.m("java/nio/channels/Pipe$SourceChannel.read:(Ljava/nio/ByteBuffer;)I");
    uint16_t mSnkWrite = cw.m("java/nio/channels/Pipe$SinkChannel.write:(Ljava/nio/ByteBuffer;)I");
    uint16_t mSrcClose = cw.m("java/nio/channels/Pipe$SourceChannel.close:()V");
    uint16_t mSnkClose = cw.m("java/nio/channels/Pipe$SinkChannel.close:()V");
    uint16_t mKeyWr = cw.m("java/nio/channels/SelectionKey.isWritable:()Z");
    uint16_t mKeyRd = cw.m("java/nio/channels/SelectionKey.isReadable:()Z");
    uint16_t mKeyAtt = cw.m("java/nio/channels/SelectionKey.attachment:()Ljava/lang/Object;");
    uint16_t fOpRd = cw.f("java/nio/channels/SelectionKey.OP_READ:I");
    uint16_t fOpWr = cw.f("java/nio/channels/SelectionKey.OP_WRITE:I");
    uint16_t mBbWrap = cw.m("java/nio/ByteBuffer.wrap:([B)Ljava/nio/ByteBuffer;");
    uint16_t mBbAlloc = cw.m("java/nio/ByteBuffer.allocate:(I)Ljava/nio/ByteBuffer;");
    uint16_t mBbArr = cw.m("java/nio/ByteBuffer.array:()[B");
    uint16_t mStrBytes = cw.m("java/lang/String.getBytes:()[B");
    uint16_t mStrNew = cw.m("java/lang/String.<init>:([BII)V");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t sMsg = cw.addString("hello-pipe"), sAtt = cw.addString("att1");
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // acc = 0
      c.is(mPipeOpen);
      c.u1op(0x59, 0xb6, mPipeSrc);
      c.u1(0x4c);                     // loc 1 = src
      c.op2u1(0xb6, mPipeSnk, 0x4d);  // loc 2 = snk
      c.put({0x2b, 0x03});
      c.iv(mSrcBlk);
      c.put({0x57, 0x2c, 0x03});
      c.iv(mSnkBlk);
      c.u1op(0x57, 0xb8, mSelOpen);
      c.u1(0x4e);  // loc 3 = sel
      c.put({0x2b, 0x2d});
      c.op2(0xb2, fOpRd);
      c.ldc(sAtt);
      c.iv(mSrcReg);
      c.put({0x3a, 4});  // loc 4 = rdKey
      c.put({0x2c, 0x2d});
      c.op2(0xb2, fOpWr);
      c.iv(mSnkReg);
      c.put({0x3a, 5});  // loc 5 = wrKey

      // selectNow() >= 1, wrKey.isWritable() == true, rdKey.isReadable() == false -> +30
      c.u1op(0x2d, 0xb6, mSelNow);
      c.put({0x9e, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.put({0x19, 5});
      c.iv(mKeyWr);
      c.put({0x99, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.put({0x19, 4});
      c.iv(mKeyRd);
      c.put({0x9a, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});

      // Write "hello-pipe" to sink
      c.u1op(0x2c, 0x13, sMsg);
      c.iv(mStrBytes);
      c.is(mBbWrap);
      c.iv(mSnkWrite);
      c.put({0x10, 10, 0xa0, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});  // +10 (40)

      // Clear selectedKeys, select(1000) -> rdKey.isReadable() && attachment=="att1" -> +30 (70)
      c.u1op(0x2d, 0xb6, mSelKeys);
      c.op2(0xb9, mSetClear);
      c.put({1, 0, 0x2d, 0x11, 0x03, 0xe8, 0x85});  // 1000L
      c.iv(mSelTmo);
      c.put({0x9e, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.put({0x19, 4});
      c.iv(mKeyRd);
      c.put({0x99, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.put({0x19, 4});
      c.iv(mKeyAtt);
      c.ldc(sAtt);
      c.iv(mStrEq);
      c.put({0x99, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});

      // Read back from source into ByteBuffer -> "hello-pipe" -> +30 (100)
      c.put({0x10, 32});
      c.is(mBbAlloc);
      c.put({0x3a, 6, 0x2b, 0x19, 6});
      c.iv(mSrcRead);
      c.put({0x36, 7});  // loc 7 = nread
      c.op2(0xbb, cStr);
      c.put({0x59, 0x19, 6});
      c.iv(mBbArr);
      c.put({0x03, 0x15, 7});
      c.isp(mStrNew);
      c.ldc(sMsg);
      c.iv(mStrEq);
      c.put({0x10, 30, 0x68, 0x1a, 0x60, 0x3b});

      c.u1op(0x2b, 0xb6, mSrcClose);
      c.u1op(0x2c, 0xb6, mSnkClose);
      c.u1op(0x2d, 0xb6, mSelClose);
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 8, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL SelectorPipeTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("SelectorPipeTest"), "run", "()I", 100))
      return 1;
    gHeap.freeAll();
  }

  // C6. HttpClient / HttpRequest / HttpResponse / HttpURLConnection + HTTP/1.1 wire builder & chunked parser
  {
    // Verify HTTP/1.1 wire serializer & chunked response parser directly
    ParsedUri pu;
    if (!parseRfc3986("http://example.com:8080/v1/items?a=1", pu))
      return fprintf(stderr, "FAIL HTTP URI parse\n"), 1;
    std::string reqWire = httpBuildWireRequest("POST", pu, {{"Content-Type", "text/plain"}}, (const uint8_t*)"abc", 3);
    if (reqWire.find("POST /v1/items?a=1 HTTP/1.1\r\n") != 0 || reqWire.find("Host: example.com:8080\r\n") == std::string::npos ||
        reqWire.find("Content-Length: 3\r\n") == std::string::npos || reqWire.rfind("\r\n\r\nabc") == std::string::npos)
      return fprintf(stderr, "FAIL httpBuildWireRequest\n"), 1;
    std::string chunkedResp = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nX-Custom: ok\r\n\r\n5\r\nHello\r\n7\r\n, Rivr!\r\n0\r\n\r\n";
    int32_t stCode = 0;
    std::string stMsg;
    std::vector<std::pair<std::string, std::string>> rh;
    std::vector<uint8_t> rb;
    if (!httpParseWireResponse((const uint8_t*)chunkedResp.data(), chunkedResp.size(), stCode, stMsg, rh, rb) ||
        stCode != 200 || stMsg != "OK" || std::string(rb.begin(), rb.end()) != "Hello, Rivr!" || rh.size() != 2)
      return fprintf(stderr, "FAIL httpParseWireResponse chunked\n"), 1;

    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("HttpTest");
    uint16_t cUrl = cw.addClass("java/net/URL"), cIoe = cw.addClass("java/io/IOException");
    uint16_t mUriCreate = cw.m("java/net/URI.create:(Ljava/lang/String;)Ljava/net/URI;");
    uint16_t mReqNewB = cw.m("java/net/http/HttpRequest.newBuilder:(Ljava/net/URI;)Ljava/net/http/HttpRequest$Builder;");
    uint16_t mReqHdr = cw.m("java/net/http/HttpRequest$Builder.header:(Ljava/lang/String;Ljava/lang/String;)Ljava/net/http/HttpRequest$Builder;");
    uint16_t mReqPost = cw.m("java/net/http/HttpRequest$Builder.POST:(Ljava/net/http/HttpRequest$BodyPublisher;)Ljava/net/http/HttpRequest$Builder;");
    uint16_t mReqBuild = cw.m("java/net/http/HttpRequest$Builder.build:()Ljava/net/http/HttpRequest;");
    uint16_t mBpStr = cw.m("java/net/http/HttpRequest$BodyPublishers.ofString:(Ljava/lang/String;)Ljava/net/http/HttpRequest$BodyPublisher;");
    uint16_t mReqMeth = cw.m("java/net/http/HttpRequest.method:()Ljava/lang/String;");
    uint16_t mReqHdrs = cw.m("java/net/http/HttpRequest.headers:()Ljava/net/http/HttpHeaders;");
    uint16_t mHdrFirst = cw.m("java/net/http/HttpHeaders.firstValue:(Ljava/lang/String;)Ljava/util/Optional;");
    uint16_t mOptGet = cw.m("java/util/Optional.get:()Ljava/lang/Object;");
    uint16_t mHcNew = cw.m("java/net/http/HttpClient.newHttpClient:()Ljava/net/http/HttpClient;");
    uint16_t mHcSend = cw.m("java/net/http/HttpClient.send:(Ljava/net/http/HttpRequest;Ljava/net/http/HttpResponse$BodyHandler;)Ljava/net/http/HttpResponse;");
    uint16_t mBhStr = cw.m("java/net/http/HttpResponse$BodyHandlers.ofString:()Ljava/net/http/HttpResponse$BodyHandler;");
    uint16_t mUrlInit = cw.m("java/net/URL.<init>:(Ljava/lang/String;)V");
    uint16_t mUrlOpen = cw.m("java/net/URL.openConnection:()Ljava/net/URLConnection;");
    uint16_t mUcSetM = cw.m("java/net/HttpURLConnection.setRequestMethod:(Ljava/lang/String;)V");
    uint16_t mUcGetM = cw.m("java/net/HttpURLConnection.getRequestMethod:()Ljava/lang/String;");
    uint16_t mUcSetP = cw.m("java/net/HttpURLConnection.setRequestProperty:(Ljava/lang/String;Ljava/lang/String;)V");
    uint16_t mUcGetP = cw.m("java/net/HttpURLConnection.getRequestProperty:(Ljava/lang/String;)Ljava/lang/String;");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t sUri = cw.addString("http://127.0.0.1:1/test"), sHk = cw.addString("X-Token"), sHv = cw.addString("abc123");
    uint16_t sBody = cw.addString("hello"), sPost = cw.addString("POST"), sPut = cw.addString("PUT");
    {
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      c.put({0x03, 0x3b});
      // Build HttpRequest -> verify method=="POST" (+20) and header X-Token=="abc123" (+20)
      c.ldc(sUri);
      c.is(mUriCreate);
      c.is(mReqNewB);
      c.ldc(sHk);
      c.ldc(sHv);
      c.iv(mReqHdr);
      c.ldc(sBody);
      c.is(mBpStr);
      c.iv(mReqPost);
      c.iv(mReqBuild);
      c.put({0x4c, 0x2b});
      c.iv(mReqMeth);
      c.ldc(sPost);
      c.iv(mStrEq);
      c.put({0x10, 20, 0x68, 0x1a, 0x60, 0x3b});
      c.u1op(0x2b, 0xb6, mReqHdrs);
      c.ldc(sHk);
      c.iv(mHdrFirst);
      c.iv(mOptGet);
      c.ldc(sHv);
      c.iv(mStrEq);
      c.put({0x10, 20, 0x68, 0x1a, 0x60, 0x3b});

      // HttpClient.send to unreachable 127.0.0.1:1 cleanly throws IOException -> +30 (70)
      uint16_t t0 = (uint16_t)c.b.size();
      c.is(mHcNew);
      c.u1op(0x2b, 0xb8, mBhStr);
      c.op2u1(0xb6, mHcSend, 0x57);
      uint16_t e0 = (uint16_t)c.b.size();
      c.put({0xa7, 0x00, 0x09});
      uint16_t h0 = (uint16_t)c.b.size();
      c.put({0x57, 0x1a, 0x10, 30, 0x60, 0x3b});
      ex.push_back({t0, e0, h0, cIoe});

      // URL.openConnection() -> HttpURLConnection method & request property -> +30 (100)
      c.op2(0xbb, cUrl);
      c.u1op(0x59, 0x13, sUri);
      c.isp(mUrlInit);
      c.iv(mUrlOpen);
      c.put({0x4d, 0x2c});
      c.ldc(sPut);
      c.iv(mUcSetM);
      c.u1op(0x2c, 0x13, sHk);
      c.ldc(sHv);
      c.iv(mUcSetP);
      c.u1op(0x2c, 0xb6, mUcGetM);
      c.ldc(sPut);
      c.iv(mStrEq);
      c.put({0x10, 15, 0x68, 0x1a, 0x60, 0x3b});
      c.u1op(0x2c, 0x13, sHk);
      c.iv(mUcGetP);
      c.ldc(sHv);
      c.iv(mStrEq);
      c.put({0x10, 15, 0x68, 0x1a, 0x60, 0x3b});

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 4, std::move(c.b), std::move(ex));
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL HttpTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("HttpTest"), "run", "()I", 100))
      return 1;
    gHeap.freeAll();
  }

  // C7. Comparator Combinators + Regex Completeness (flags, quote, named groups, appendReplacement/appendTail)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("CmpRegexTest");
    uint16_t cAl = cw.addClass("java/util/ArrayList"), cSb = cw.addClass("java/lang/StringBuilder");
    uint16_t mAlInit = cw.m("java/util/ArrayList.<init>:()V");
    uint16_t mAlAdd = cw.m("java/util/ArrayList.add:(Ljava/lang/Object;)Z");
    uint16_t mAlGet = cw.m("java/util/ArrayList.get:(I)Ljava/lang/Object;");
    uint16_t mAlSort = cw.m("java/util/ArrayList.sort:(Ljava/util/Comparator;)V");
    uint16_t mCmpNat = cw.im("java/util/Comparator.naturalOrder:()Ljava/util/Comparator;");
    uint16_t mCmpRev = cw.im("java/util/Comparator.reversed:()Ljava/util/Comparator;");
    uint16_t mCmpNullF = cw.im("java/util/Comparator.nullsFirst:(Ljava/util/Comparator;)Ljava/util/Comparator;");
    uint16_t mCmpInt = cw.im("java/util/Comparator.comparingInt:(Ljava/util/function/ToIntFunction;)Ljava/util/Comparator;");
    uint16_t mCmpThen = cw.im("java/util/Comparator.thenComparing:(Ljava/util/Comparator;)Ljava/util/Comparator;");
    uint16_t mStrLen = cw.m("java/lang/String.length:()I");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mPatComp = cw.m("java/util/regex/Pattern.compile:(Ljava/lang/String;I)Ljava/util/regex/Pattern;");
    uint16_t mPatQuote = cw.m("java/util/regex/Pattern.quote:(Ljava/lang/String;)Ljava/lang/String;");
    uint16_t mPatMatch = cw.m("java/util/regex/Pattern.matcher:(Ljava/lang/CharSequence;)Ljava/util/regex/Matcher;");
    uint16_t mMFind = cw.m("java/util/regex/Matcher.find:()Z");
    uint16_t mMMatches = cw.m("java/util/regex/Matcher.matches:()Z");
    uint16_t mMGrpS = cw.m("java/util/regex/Matcher.group:(Ljava/lang/String;)Ljava/lang/String;");
    uint16_t mMAppR = cw.m("java/util/regex/Matcher.appendReplacement:(Ljava/lang/StringBuilder;Ljava/lang/String;)Ljava/util/regex/Matcher;");
    uint16_t mMAppT = cw.m("java/util/regex/Matcher.appendTail:(Ljava/lang/StringBuilder;)Ljava/lang/StringBuilder;");
    uint16_t mMQuoteR = cw.m("java/util/regex/Matcher.quoteReplacement:(Ljava/lang/String;)Ljava/lang/String;");
    uint16_t mSbInit = cw.m("java/lang/StringBuilder.<init>:()V");
    uint16_t mSbStr = cw.m("java/lang/StringBuilder.toString:()Ljava/lang/String;");
    uint16_t fPatCi = cw.f("java/util/regex/Pattern.CASE_INSENSITIVE:I");
    uint16_t fPatDot = cw.f("java/util/regex/Pattern.DOTALL:I");
    uint16_t mhLmf = cw.addMethodHandle(6, cw.m("java/lang/invoke/LambdaMetafactory.metafactory:(Ljava/lang/invoke/MethodHandles$Lookup;Ljava/lang/String;Ljava/lang/invoke/MethodType;Ljava/lang/invoke/MethodType;Ljava/lang/invoke/MethodHandle;Ljava/lang/invoke/MethodType;)Ljava/lang/invoke/CallSite;"));
    uint16_t mtToIntSam = cw.addMethodType("(Ljava/lang/Object;)I");
    uint16_t mtToIntInst = cw.addMethodType("(Ljava/lang/String;)I");
    uint16_t mhStrLen = cw.addMethodHandle(5, mStrLen);
    uint16_t bsmLen = cw.addBootstrapMethod(mhLmf, {mtToIntSam, mhStrLen, mtToIntInst});
    uint16_t indyLen = cw.addInvokeDynamic(bsmLen, "applyAsInt", "()Ljava/util/function/ToIntFunction;");
    uint16_t sPear = cw.addString("pear"), sFig = cw.addString("fig"), sAnt = cw.addString("ant"), sKiwi = cw.addString("kiwi");
    uint16_t sRxFlags = cw.addString("foo.bar"), sInFlags = cw.addString("FOO\nBAR");
    uint16_t sLit = cw.addString("a.b[c]+(d)"), sNonLit = cw.addString("axbc");
    uint16_t sNamedRx = cw.addString("(?<k>[a-z]+)=(?<v>[0-9]+)"), sNamedIn = cw.addString("x=10, y=20");
    uint16_t sK = cw.addString("k"), sV = cw.addString("v"), sX = cw.addString("x"), s10 = cw.addString("10");
    uint16_t sRepl = cw.addString("[${k}:${v}]"), sAppExp = cw.addString("[x:10], [y:20]");
    uint16_t sQrIn = cw.addString("$1\\a"), sQrExp = cw.addString("\\$1\\\\a");
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // acc = 0

      // 1) Comparator: nullsFirst(comparingInt(String::length).thenComparing(naturalOrder().reversed()))
      // Input: ["pear", null, "fig", "ant", "kiwi"] -> Expected: [null, "fig", "ant", "pear", "kiwi"]
      // ("fig" & "ant" len 3, reversed alpha -> "fig" before "ant"; "pear" & "kiwi" len 4 -> "pear" before "kiwi"!)
      c.newObj(cAl, mAlInit);
      c.u1(0x4c);  // loc 1 = list
      for (uint16_t si : {sPear, (uint16_t)0, sFig, sAnt, sKiwi}) {
        c.u1(0x2b);
        if (si)
          c.ldc(si);
        else
          c.u1(0x01);
        c.iv(mAlAdd);
        c.u1(0x57);
      }
      c.u1op(0x2b, 0xba, indyLen);
      c.put({0, 0});
      c.is(mCmpInt);
      c.is(mCmpNat);
      c.op2(0xb9, mCmpRev);
      c.put({1, 0});
      c.op2(0xb9, mCmpThen);
      c.put({2, 0});
      c.is(mCmpNullF);
      c.iv(mAlSort);
      // Verify list[0]==null, list[1]=="fig", list[2]=="ant", list[3]=="pear" -> +30
      c.put({0x2b, 0x03});
      c.iv(mAlGet);
      c.put({0xc7, 0x00, 0x08, 0x1a, 0x10, 10, 0x60, 0x3b});
      c.put({0x2b, 0x04});
      c.iv(mAlGet);
      c.ldc(sFig);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});
      c.put({0x2b, 0x06});
      c.iv(mAlGet);
      c.ldc(sPear);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});

      // 2) Pattern.compile("foo.bar", CASE_INSENSITIVE | DOTALL) matches "FOO\nBAR" -> +15 (45)
      c.ldc(sRxFlags);
      c.op2(0xb2, fPatCi);
      c.op2(0xb2, fPatDot);
      c.u1op(0x80, 0xb8, mPatComp);
      c.ldc(sInFlags);
      c.iv(mPatMatch);
      c.iv(mMMatches);
      c.put({0x10, 15, 0x68, 0x1a, 0x60, 0x3b});

      // 3) Pattern.quote("a.b[c]+(d)") matches literal, NOT "axbc" -> +15 (60)
      c.ldc(sLit);
      c.is(mPatQuote);
      c.u1op(0x03, 0xb8, mPatComp);
      c.put({0x4d, 0x2c});
      c.ldc(sLit);
      c.iv(mPatMatch);
      c.iv(mMMatches);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});
      c.u1op(0x2c, 0x13, sNonLit);
      c.iv(mPatMatch);
      c.iv(mMMatches);
      c.put({0x9a, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});

      // 4) Named groups (?<k>[a-z]+)=(?<v>[0-9]+) + appendReplacement/appendTail + quoteReplacement -> +40 (100)
      c.ldc(sNamedRx);
      c.u1op(0x03, 0xb8, mPatComp);
      c.ldc(sNamedIn);
      c.op2u1(0xb6, mPatMatch, 0x4e);  // loc 3 = matcher
      c.newObj(cSb, mSbInit);
      c.put({0x3a, 4});  // loc 4 = sb
      // First match: group("k")=="x", group("v")=="10" -> +15
      c.u1op(0x2d, 0xb6, mMFind);
      c.put({0x57, 0x2d});
      c.ldc(sK);
      c.iv(mMGrpS);
      c.ldc(sX);
      c.iv(mStrEq);
      c.put({0x10, 8, 0x68, 0x1a, 0x60, 0x3b});
      c.u1op(0x2d, 0x13, sV);
      c.iv(mMGrpS);
      c.ldc(s10);
      c.iv(mStrEq);
      c.put({0x10, 7, 0x68, 0x1a, 0x60, 0x3b});
      // appendReplacement for match 1, find match 2 + appendReplacement, appendTail -> "[x:10], [y:20]" -> +15
      c.put({0x2d, 0x19, 4});
      c.ldc(sRepl);
      c.iv(mMAppR);
      c.put({0x57, 0x2d});
      c.iv(mMFind);
      c.put({0x57, 0x2d, 0x19, 4});
      c.ldc(sRepl);
      c.iv(mMAppR);
      c.put({0x57, 0x2d, 0x19, 4});
      c.iv(mMAppT);
      c.iv(mSbStr);
      c.ldc(sAppExp);
      c.iv(mStrEq);
      c.put({0x10, 15, 0x68, 0x1a, 0x60, 0x3b});
      // Matcher.quoteReplacement("$1\\a") == "\\$1\\\\a" -> +10
      c.ldc(sQrIn);
      c.is(mMQuoteR);
      c.ldc(sQrExp);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 6, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL CmpRegexTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("CmpRegexTest"), "run", "()I", 100))
      return 1;
    gHeap.freeAll();
  }

  // C8. Logger/Level/Handler, StringBuffer, StrictMath, Date/Calendar/SimpleDateFormat, Charset
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    // Custom Handler subclass counting published records
    {
      ClassWriter hw("CountHandler", "java/util/logging/Handler");
      uint16_t mSupInit = hw.m("java/util/logging/Handler.<init>:()V");
      uint16_t fCnt = hw.f("CountHandler.count:I");
      hw.addField(0x0001, "count", "I");
      {
        ByteBuf c;
        c.u1op(0x2a, 0xb7, mSupInit);
        c.u1(0xb1);
        hw.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      }
      {
        ByteBuf c;
        c.put({0x2a, 0x59});
        c.gf(fCnt);
        c.put({0x04, 0x60});
        c.op2u1(0xb5, fCnt, 0xb1);
        hw.addMethod(0x0001, "publish", "(Ljava/util/logging/LogRecord;)V", 3, 2, std::move(c.b));
      }
      if (!hw.loadInto(rt))
        return fprintf(stderr, "FAIL CountHandler load\n"), 1;
    }

    ClassWriter cw("StdlibMisc3Test");
    uint16_t cH = cw.addClass("CountHandler"), cSbuf = cw.addClass("java/lang/StringBuffer");
    uint16_t cCal = cw.addClass("java/util/GregorianCalendar"), cSdf = cw.addClass("java/text/SimpleDateFormat");
    uint16_t cPe = cw.addClass("java/text/ParseException"), cUce = cw.addClass("java/nio/charset/UnsupportedCharsetException");
    uint16_t fHCnt = cw.f("CountHandler.count:I");
    uint16_t fLvlFine = cw.f("java/util/logging/Level.FINE:Ljava/util/logging/Level;");
    uint16_t fSmPi = cw.f("java/lang/StrictMath.PI:D");
    uint16_t fCalFeb = cw.f("java/util/Calendar.FEBRUARY:I");
    uint16_t fCalDom = cw.f("java/util/Calendar.DAY_OF_MONTH:I");
    uint16_t mHInit = cw.m("CountHandler.<init>:()V");
    uint16_t mLogGet = cw.m("java/util/logging/Logger.getLogger:(Ljava/lang/String;)Ljava/util/logging/Logger;");
    uint16_t mLogSetL = cw.m("java/util/logging/Logger.setLevel:(Ljava/util/logging/Level;)V");
    uint16_t mLogUseP = cw.m("java/util/logging/Logger.setUseParentHandlers:(Z)V");
    uint16_t mLogAddH = cw.m("java/util/logging/Logger.addHandler:(Ljava/util/logging/Handler;)V");
    uint16_t mLogRemH = cw.m("java/util/logging/Logger.removeHandler:(Ljava/util/logging/Handler;)V");
    uint16_t mLogInfo = cw.m("java/util/logging/Logger.info:(Ljava/lang/String;)V");
    uint16_t mLogFine = cw.m("java/util/logging/Logger.fine:(Ljava/lang/String;)V");
    uint16_t mLogFiner = cw.m("java/util/logging/Logger.finer:(Ljava/lang/String;)V");
    uint16_t mSbufInit = cw.m("java/lang/StringBuffer.<init>:()V");
    uint16_t mSbufApp = cw.m("java/lang/StringBuffer.append:(Ljava/lang/String;)Ljava/lang/StringBuffer;");
    uint16_t mSbufRev = cw.m("java/lang/StringBuffer.reverse:()Ljava/lang/StringBuffer;");
    uint16_t mSbufStr = cw.m("java/lang/StringBuffer.toString:()Ljava/lang/String;");
    uint16_t mGetCls = cw.m("java/lang/Object.getClass:()Ljava/lang/Class;");
    uint16_t mSmHyp = cw.m("java/lang/StrictMath.hypot:(DD)D");
    uint16_t mSmCbrt = cw.m("java/lang/StrictMath.cbrt:(D)D");
    uint16_t mSmFdiv = cw.m("java/lang/StrictMath.floorDiv:(II)I");
    uint16_t mCalInit = cw.m("java/util/GregorianCalendar.<init>:(III)V");
    uint16_t mCalLeap = cw.m("java/util/GregorianCalendar.isLeapYear:(I)Z");
    uint16_t mCalAdd = cw.m("java/util/GregorianCalendar.add:(II)V");
    uint16_t mCalTime = cw.m("java/util/GregorianCalendar.getTime:()Ljava/util/Date;");
    uint16_t mSdfInit = cw.m("java/text/SimpleDateFormat.<init>:(Ljava/lang/String;)V");
    uint16_t mSdfFmt = cw.m("java/text/SimpleDateFormat.format:(Ljava/util/Date;)Ljava/lang/String;");
    uint16_t mSdfParse = cw.m("java/text/SimpleDateFormat.parse:(Ljava/lang/String;)Ljava/util/Date;");
    uint16_t mDateEq = cw.m("java/util/Date.equals:(Ljava/lang/Object;)Z");
    uint16_t mCsForName = cw.m("java/nio/charset/Charset.forName:(Ljava/lang/String;)Ljava/nio/charset/Charset;");
    uint16_t mCsName = cw.m("java/nio/charset/Charset.name:()Ljava/lang/String;");
    uint16_t mCsEnc = cw.m("java/nio/charset/Charset.encode:(Ljava/lang/String;)Ljava/nio/ByteBuffer;");
    uint16_t mCsDec = cw.m("java/nio/charset/Charset.decode:(Ljava/nio/ByteBuffer;)Ljava/nio/CharBuffer;");
    uint16_t mCbStr = cw.m("java/nio/CharBuffer.toString:()Ljava/lang/String;");
    uint16_t mBbRem = cw.m("java/nio/ByteBuffer.remaining:()I");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t sLogN = cw.addString("app.c3"), sM1 = cw.addString("m1");
    uint16_t sAbc = cw.addString("abc"), sCba = cw.addString("cba");
    uint16_t sPat = cw.addString("yyyy-MM-dd"), sLeap = cw.addString("2024-02-29"), sBadD = cw.addString("nope");
    uint16_t sUtf16 = cw.addString("UTF-16BE"), sUtf16Up = cw.addString("UTF-16BE"), sAb = cw.addString("AB"), sBadCs = cw.addString("NO-SUCH-CS");
    uint16_t kD2 = cw.addDouble(2.0), kD3 = cw.addDouble(3.0), kD4 = cw.addDouble(4.0), kD5 = cw.addDouble(5.0), kD8 = cw.addDouble(8.0);
    {
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      c.put({0x03, 0x3b});

      // 1) Logger + CountHandler + Level.FINE -> info & fine delivered (2), finer skipped -> +20
      c.ldc(sLogN);
      c.op2u1(0xb8, mLogGet, 0x4c);  // loc 1 = logger
      c.newObj(cH, mHInit);
      c.u1(0x4d);  // loc 2 = handler
      c.put({0x2b, 0x03});
      c.iv(mLogUseP);
      c.u1op(0x2b, 0xb2, fLvlFine);
      c.iv(mLogSetL);
      c.put({0x2b, 0x2c});
      c.iv(mLogAddH);
      c.u1op(0x2b, 0x13, sM1);
      c.iv(mLogInfo);
      c.u1op(0x2b, 0x13, sM1);
      c.iv(mLogFine);
      c.u1op(0x2b, 0x13, sM1);
      c.iv(mLogFiner);
      c.put({0x2b, 0x2c});
      c.iv(mLogRemH);
      c.u1op(0x2c, 0xb4, fHCnt);
      c.put({0x05, 0xa0, 0x00, 0x08, 0x1a, 0x10, 20, 0x60, 0x3b});

      // 2) StringBuffer: getClass()==StringBuffer.class & append/reverse=="cba" -> +15 (35)
      c.newObj(cSbuf, mSbufInit);
      c.put({0x4e, 0x2d});
      c.iv(mGetCls);
      c.ldc(cSbuf);
      c.put({0xa6, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      c.u1op(0x2d, 0x13, sAbc);
      c.iv(mSbufApp);
      c.iv(mSbufRev);
      c.iv(mSbufStr);
      c.ldc(sCba);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});

      // 3) StrictMath: PI > 3.0, hypot(3,4)==5.0, cbrt(27)==3.0, floorDiv(-7,2)==-4 -> +20 (55)
      c.op2(0xb2, fSmPi);
      c.op2(0x14, kD3);
      c.put({0x97, 0x9e, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      c.op2(0x14, kD3);
      c.op2(0x14, kD4);
      c.is(mSmHyp);
      c.op2(0x14, kD5);
      c.put({0x97, 0x9a, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      c.op2(0x14, kD8);
      c.is(mSmCbrt);
      c.op2(0x14, kD2);
      c.put({0x97, 0x9a, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});
      c.put({0x10, (uint8_t)(int8_t)-7, 0x05});
      c.is(mSmFdiv);
      c.put({0x10, (uint8_t)(int8_t)-4, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});

      // 4) GregorianCalendar(2024, FEB, 28) + isLeapYear(2024) + add(DOM, 1) -> SimpleDateFormat "2024-02-29" round-trip + ParseException -> +25 (80)
      c.op2(0xbb, cCal);
      c.put({0x59, 0x11, 0x07, 0xe8});  // 2024
      c.op2(0xb2, fCalFeb);
      c.put({0x10, 28});
      c.isp(mCalInit);
      c.put({0x3a, 4, 0x19, 4, 0x11, 0x07, 0xe8});
      c.iv(mCalLeap);
      c.put({0x99, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5
      c.put({0x19, 4});
      c.op2(0xb2, fCalDom);
      c.u1op(0x04, 0xb6, mCalAdd);
      c.put({0x19, 4});
      c.iv(mCalTime);
      c.put({0x3a, 5});  // loc 5 = Date
      c.op2(0xbb, cSdf);
      c.u1op(0x59, 0x13, sPat);
      c.isp(mSdfInit);
      c.put({0x3a, 6, 0x19, 6, 0x19, 5});
      c.iv(mSdfFmt);
      c.ldc(sLeap);
      c.iv(mStrEq);
      c.put({0x10, 10, 0x68, 0x1a, 0x60, 0x3b});  // +10
      c.put({0x19, 6});
      c.ldc(sLeap);
      c.iv(mSdfParse);
      c.put({0x19, 5});
      c.iv(mDateEq);
      c.put({0x99, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5
      uint16_t t0 = (uint16_t)c.b.size();
      c.put({0x19, 6});
      c.ldc(sBadD);
      c.op2u1(0xb6, mSdfParse, 0x57);
      uint16_t e0 = (uint16_t)c.b.size();
      c.put({0xa7, 0x00, 0x08});
      uint16_t h0 = (uint16_t)c.b.size();
      c.put({0x57, 0x1a, 0x08, 0x60, 0x3b});  // +5
      ex.push_back({t0, e0, h0, cPe});

      // 5) Charset.forName("UTF-16BE") encode("AB") -> 4 bytes -> decode -> "AB" + UnsupportedCharsetException -> +20 (100)
      c.ldc(sUtf16);
      c.is(mCsForName);
      c.put({0x3a, 7, 0x19, 7});
      c.iv(mCsName);
      c.ldc(sUtf16Up);
      c.iv(mStrEq);
      c.put({0x99, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5
      c.put({0x19, 7});
      c.ldc(sAb);
      c.iv(mCsEnc);
      c.u1op(0x59, 0xb6, mBbRem);
      c.put({0x07, 0xa0, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5 (4 bytes)
      c.put({0x19, 7, 0x5f});
      c.iv(mCsDec);
      c.iv(mCbStr);
      c.ldc(sAb);
      c.iv(mStrEq);
      c.put({0x99, 0x00, 0x07, 0x1a, 0x08, 0x60, 0x3b});  // +5
      uint16_t t1 = (uint16_t)c.b.size();
      c.ldc(sBadCs);
      c.op2u1(0xb8, mCsForName, 0x57);
      uint16_t e1 = (uint16_t)c.b.size();
      c.put({0xa7, 0x00, 0x08});
      uint16_t h1 = (uint16_t)c.b.size();
      c.put({0x57, 0x1a, 0x08, 0x60, 0x3b});  // +5
      ex.push_back({t1, e1, h1, cUce});

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 9, std::move(c.b), std::move(ex));
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL StdlibMisc3Test load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("StdlibMisc3Test"), "run", "()I", 100))
      return 1;
    gHeap.freeAll();
  }

  return 0;
}

// Regression & verification tests for String/StringBuilder/HashMap fast paths, strided & bit-shift BCE,
// dominator-tree non-null propagation, dynamic-length small array bump-alloc, FP/>6-arg callJitFn,
// and direct/CHA/inline fast paths inside try blocks.
__attribute__((noinline, cold)) static int runJvmGapOptTests(bool verifyIr, bool dumpIr) {
  // 1. Cached String.hashCode + inline String.charAt/equals + StringBuilder.append(char)/setLength + Compact HashMap
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("GapStrHmTest", "java/lang/Object");
    uint16_t sHello = cw.addString("hello"), sWorld = cw.addString("world"), sHell = cw.addString("hell"), sEmpty = cw.addString("");
    uint16_t sKey1 = cw.addString("alpha"), sKey2 = cw.addString("beta"), sMiss = cw.addString("gamma"), sSub = cw.addString("xxalphayy");
    uint16_t cStr = cw.addClass("java/lang/String"), cSb = cw.addClass("java/lang/StringBuilder"), cHm = cw.addClass("java/util/HashMap");
    uint16_t cSioobe = cw.addClass("java/lang/StringIndexOutOfBoundsException");
    uint16_t mStrInit = cw.m("java/lang/String.<init>:(Ljava/lang/String;)V");
    uint16_t mStrHash = cw.m("java/lang/String.hashCode:()I");
    uint16_t mStrCharAt = cw.m("java/lang/String.charAt:(I)C");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mStrSub = cw.m("java/lang/String.substring:(II)Ljava/lang/String;");
    uint16_t mIntVal = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mIntUnbox = cw.m("java/lang/Integer.intValue:()I");
    uint16_t mSbInit = cw.m("java/lang/StringBuilder.<init>:()V");
    uint16_t mSbAppC = cw.m("java/lang/StringBuilder.append:(C)Ljava/lang/StringBuilder;");
    uint16_t mSbLen = cw.m("java/lang/StringBuilder.length:()I");
    uint16_t mSbSetLen = cw.m("java/lang/StringBuilder.setLength:(I)V");
    uint16_t mSbCharAt = cw.m("java/lang/StringBuilder.charAt:(I)C");
    uint16_t mSbToStr = cw.m("java/lang/StringBuilder.toString:()Ljava/lang/String;");
    uint16_t mHmInit = cw.m("java/util/HashMap.<init>:()V");
    uint16_t mHmPut = cw.m("java/util/HashMap.put:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mHmGet = cw.m("java/util/HashMap.get:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mHmRem = cw.m("java/util/HashMap.remove:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mHmSize = cw.m("java/util/HashMap.size:()I");
    uint16_t mHmEmpty = cw.m("java/util/HashMap.isEmpty:()Z");
    uint16_t mMapGet = cw.im("java/util/Map.get:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mMapSize = cw.im("java/util/Map.size:()I");
    {
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      // loc0=score, loc1=s1("hello"), loc2=sBox(new String("hello")), loc3=sb, loc4=hm, loc5=i
      c.put({0x03, 0x3b});          // score = 0
      c.op2u1(0x13, sHello, 0x4c);  // loc1 = "hello"
      c.op2(0xbb, cStr);
      c.put({0x59, 0x2b});
      c.op2u1(0xb7, mStrInit, 0x4d);  // loc2 = new String("hello") (HK_STRING_BOX)

      // 1a. Cached hashCode: first call computes, second call hits cache; boxed matches flat; empty == 0 -> +10
      c.u1op(0x2b, 0xb6, mStrHash);
      c.u1op(0x2b, 0xb6, mStrHash);
      size_t brH1 = c.br(0xa0);
      c.u1op(0x2b, 0xb6, mStrHash);
      c.u1op(0x2c, 0xb6, mStrHash);
      size_t brH2 = c.br(0xa0);
      c.ldc(sEmpty);
      c.iv(mStrHash);
      size_t brH3 = c.br(0x9a);
      c.put({0x84, 0, 10});
      c.patchBrHere(brH1);
      c.patchBrHere(brH2);
      c.patchBrHere(brH3);

      // 1b. Inline charAt: sum("hello") == 532, sBox.charAt(1) == 'e' (101), OOB throws SIOOBE -> +15
      c.put({0x03, 0x36, 6, 0x03, 0x36, 5});  // loc6=sum=0, loc5=i=0
      size_t lpC = c.b.size();
      c.put({0x15, 5, 0x08});  // i < 5
      size_t brCE = c.br(0xa2);
      c.put({0x15, 6, 0x2b, 0x15, 5});
      c.iv(mStrCharAt);
      c.put({0x60, 0x36, 6, 0x84, 5, 1});
      c.patchBr(c.br(0xa7), lpC);
      c.patchBrHere(brCE);
      c.put({0x15, 6, 0x11, 0x02, 0x14});  // 532
      size_t brC1 = c.br(0xa0);
      c.put({0x2c, 0x04});
      c.iv(mStrCharAt);
      c.put({0x10, 'e'});
      size_t brC2 = c.br(0xa0);
      c.put({0x84, 0, 10});
      c.patchBrHere(brC1);
      c.patchBrHere(brC2);
      uint16_t t0 = (uint16_t)c.b.size();
      c.put({0x2b, 0x10, 99});
      c.op2u1(0xb6, mStrCharAt, 0x57);
      uint16_t e0 = (uint16_t)c.b.size();
      size_t brC3 = c.br(0xa7);
      uint16_t h0 = (uint16_t)c.b.size();
      c.put({0x57, 0x84, 0, 5});
      c.patchBrHere(brC3);
      ex.push_back({t0, e0, h0, cSioobe});

      // 1c. Inline String.equals: ptr-eq, null, non-String, diff-len, cached-hash-mismatch, equal-boxed -> +20
      c.put({0x2b, 0x2b});
      c.iv(mStrEq);  // 1
      c.put({0x2b, 0x01});
      c.iv(mStrEq);  // 0
      c.u1(0x64);    // 1 - 0 = 1
      c.put({0x2b, 0x04});
      c.is(mIntVal);
      c.iv(mStrEq);  // 0
      c.u1(0x64);    // 1
      c.u1op(0x2b, 0x13, sHell);
      c.iv(mStrEq);  // 0
      c.u1(0x64);    // 1
      // Pre-hash "world" so both "hello" and "world" have non-zero cached hashes -> fast hash-mismatch reject!
      c.ldc(sWorld);
      c.iv(mStrHash);
      c.put({0x57, 0x2b});
      c.ldc(sWorld);
      c.iv(mStrEq);  // 0
      c.u1(0x64);    // 1
      c.put({0x2b, 0x2c});
      c.iv(mStrEq);  // 1 (boxed equals flat)
      c.u1(0x60);    // 2
      c.u1(0x05);
      size_t brEq = c.br(0xa0);
      c.put({0x84, 0, 20});
      c.patchBrHere(brEq);

      // 1d. Inline StringBuilder.append(char) across growth (>32), length, charAt, setLength(0), toString -> +20
      c.newObj(cSb, mSbInit);
      c.u1(0x4e);  // loc3 = sb
      c.put({0x03, 0x36, 5});
      size_t lpSb = c.b.size();
      c.put({0x15, 5, 0x10, 40});
      size_t brSbE = c.br(0xa2);
      c.put({0x2d, 0x10, 'a', 0x15, 5, 0x10, 26, 0x70, 0x60, 0x92});
      c.iv(mSbAppC);
      c.put({0x57, 0x84, 5, 1});
      c.patchBr(c.br(0xa7), lpSb);
      c.patchBrHere(brSbE);
      c.u1op(0x2d, 0xb6, mSbLen);
      c.put({0x10, 40});
      size_t brSb1 = c.br(0xa0);
      c.put({0x2d, 0x10, 26});
      c.iv(mSbCharAt);
      c.put({0x10, 'a'});
      size_t brSb2 = c.br(0xa0);
      c.put({0x2d, 0x03});
      c.iv(mSbSetLen);  // setLength(0) fast path
      c.put({0x2d, 0x10, 'Z'});
      c.iv(mSbAppC);
      c.iv(mSbToStr);
      c.u1op(0x03, 0xb6, mStrCharAt);
      c.put({0x10, 'Z'});
      size_t brSb3 = c.br(0xa0);
      c.put({0x84, 0, 20});
      c.patchBrHere(brSb1);
      c.patchBrHere(brSb2);
      c.patchBrHere(brSb3);

      // 1e. Compact HashMap + inline HashMap.get / Map.get / size / isEmpty / tombstone / Integer keys -> +35 (total 100)
      c.newObj(cHm, mHmInit);
      c.put({0x3a, 4});  // loc4 = hm
      c.put({0x19, 4});
      c.iv(mHmEmpty);  // 1
      size_t brHm0 = c.br(0x99);
      c.put({0x19, 4});
      c.ldc(sKey1);
      c.put({0x10, 11});
      c.is(mIntVal);
      c.op2u1(0xb6, mHmPut, 0x57);
      c.put({0x19, 4});
      c.ldc(sKey2);
      c.put({0x10, 22});
      c.is(mIntVal);
      c.op2u1(0xb6, mHmPut, 0x57);
      c.put({0x19, 4, 0x11, 0x01, 0xf4});  // key = Integer.valueOf(500) (uncached)
      c.is(mIntVal);
      c.put({0x10, 33});
      c.is(mIntVal);
      c.op2u1(0xb6, mHmPut, 0x57);
      c.put({0x19, 4, 0x01, 0x10, 44});  // null key -> 44
      c.is(mIntVal);
      c.op2u1(0xb6, mHmPut, 0x57);
      // Get via pointer-equal cached-hash String key (11)
      c.put({0x19, 4});
      c.ldc(sKey1);
      c.iv(mHmGet);
      c.iv(mIntUnbox);
      // Get via fresh substring("xxalphayy", 2, 7) == "alpha" (11)
      c.put({0x19, 4});
      c.ldc(sSub);
      c.put({0x05, 0x10, 7});
      c.iv(mStrSub);
      c.op2(0xb9, mMapGet);
      c.put({0x02, 0x00});
      c.op2u1(0xb6, mIntUnbox, 0x60);  // 22
      // Get via fresh Integer.valueOf(500) (33)
      c.put({0x19, 4, 0x11, 0x01, 0xf4});
      c.is(mIntVal);
      c.iv(mHmGet);
      c.op2u1(0xb6, mIntUnbox, 0x60);  // 55
      // Get via null key (44)
      c.put({0x19, 4, 0x01});
      c.iv(mHmGet);
      c.iv(mIntUnbox);
      c.put({0x60, 0x36, 6});  // loc6 = 99
      // Miss returns null
      c.put({0x19, 4});
      c.ldc(sMiss);
      c.iv(mHmGet);
      size_t brHmMiss = c.br(0xc7);
      // Remove "beta" (tombstone), verify size() == 3 via HashMap.size and Map.size
      c.put({0x19, 4});
      c.ldc(sKey2);
      c.iv(mHmRem);
      c.put({0x57, 0x15, 6, 0x19, 4});
      c.iv(mHmSize);
      c.put({0x19, 4});
      c.op2(0xb9, mMapSize);
      c.put({0x01, 0x00, 0x60});  // 6
      c.u1(0x60);                 // 99 + 6 = 105
      c.put({0x10, 105});
      size_t brHmVal = c.br(0xa0);
      c.put({0x84, 0, 35});
      c.patchBrHere(brHm0);
      c.patchBrHere(brHmMiss);
      c.patchBrHere(brHmVal);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 10, 8, std::move(c.b), std::move(ex));
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL GapStrHmTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (!runInterpAndJit(rt, rt.findClass("GapStrHmTest"), "run", "()I", 100))
      return 1;
    // Also verify cached hash was actually stored on interned "hello"
    JHeader* hStr = jvmInternString("hello");
    if (*(const int32_t*)(hStr + 1) != 99162322)
      return fprintf(stderr, "FAIL cached String hash: got=%d expected=99162322\n", *(const int32_t*)(hStr + 1)), 1;
    gHeap.freeAll();
  }

  // 2. Broadened BCE: bit-sieve (flags[j >>> 5] |= 1 << (j & 31) with dup2 & j += i),
  //    strided upward/downward (i += step, i -= step), and left-shifted (a[i << 1], a[(i << 1) + 1]).
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("GapBceTest", "java/lang/Object");
    uint16_t cAioobe = cw.addClass("java/lang/ArrayIndexOutOfBoundsException");
    uint16_t mScaled = cw.m("GapBceTest.scaledSum:([DI)D");
    {  // bitSieve(int n) -> count primes < n using int[] bitset & strided inner loop
      ByteBuf c;
      // loc0=n, loc1=flags(int[]), loc2=i, loc3=j, loc4=cnt
      c.put({0x1a, 0x08, 0x7c, 0x04, 0x60, 0xbc, 10, 0x4c});  // flags = new int[(n >>> 5) + 1]
      c.put({0x03, 0x36, 4, 0x05, 0x3d});                     // cnt = 0; i = 2
      size_t lpOut = c.b.size();
      c.put({0x1c, 0x1a});
      size_t brOut = c.br(0xa2);  // if i >= n exit
      // if ((flags[i >>> 5] & (1 << (i & 31))) == 0)
      c.put({0x2b, 0x1c, 0x08, 0x7c, 0x2e, 0x04, 0x1c, 0x10, 31, 0x7e, 0x78, 0x7e});
      size_t brComp = c.br(0x9a);
      c.put({0x84, 4, 1});              // cnt++
      c.put({0x1c, 0x1c, 0x60, 0x3e});  // j = i + i
      size_t lpIn = c.b.size();
      c.put({0x1d, 0x1a});
      size_t brIn = c.br(0xa2);  // if j >= n break
      // flags[j >>> 5] |= 1 << (j & 31)  (uses dup2!)
      c.put({0x2b, 0x1d, 0x08, 0x7c, 0x5c, 0x2e, 0x04, 0x1d, 0x10, 31, 0x7e, 0x78, 0x80, 0x4f});
      c.put({0x1d, 0x1c, 0x60, 0x3e});  // j += i
      c.patchBr(c.br(0xa7), lpIn);
      c.patchBrHere(brIn);
      c.patchBrHere(brComp);
      c.put({0x84, 2, 1});  // i++
      c.patchBr(c.br(0xa7), lpOut);
      c.patchBrHere(brOut);
      c.put({0x15, 4, 0xac});
      cw.addMethod(0x0009, "bitSieve", "(I)I", 6, 5, c);
    }
    {  // stridedSum(int[] a, int step) -> upward (i += step) + downward (i -= step)
      ByteBuf c;
      // loc0=a, loc1=step, loc2=sum, loc3=i
      c.put({0x03, 0x3d, 0x03, 0x3e});
      size_t lp1 = c.b.size();
      c.put({0x1d, 0x2a, 0xbe});
      size_t br1 = c.br(0xa2);
      c.put({0x1c, 0x2a, 0x1d, 0x2e, 0x60, 0x3d});
      c.put({0x1d, 0x1b, 0x60, 0x3e});  // i += step
      c.patchBr(c.br(0xa7), lp1);
      c.patchBrHere(br1);
      c.put({0x2a, 0xbe, 0x04, 0x64, 0x3e});  // i = a.length - 1
      size_t lp2 = c.b.size();
      c.u1(0x1d);
      size_t br2 = c.br(0x9b);  // if i < 0 break
      c.put({0x1c, 0x2a, 0x1d, 0x2e, 0x60, 0x3d});
      c.put({0x1d, 0x1b, 0x64, 0x3e});  // i -= step
      c.patchBr(c.br(0xa7), lp2);
      c.patchBrHere(br2);
      c.put({0x1c, 0xac});
      cw.addMethod(0x0009, "stridedSum", "([II)I", 5, 4, c);
    }
    {  // scaledSum(double[] a, int n) -> sum_{i=0..n-1} (a[i << 1] + a[(i << 1) + 1])
      ByteBuf c;
      // loc0=a, loc1=n, loc2..3=sum(double), loc4=i
      c.put({0x0e, 0x49, 0x03, 0x36, 4});
      size_t lp = c.b.size();
      c.put({0x15, 4, 0x1b});
      size_t br = c.br(0xa2);
      c.put({0x28, 0x2a, 0x15, 4, 0x04, 0x78, 0x31, 0x63});        // sum += a[i << 1]
      c.put({0x2a, 0x15, 4, 0x04, 0x78, 0x04, 0x60, 0x31, 0x63});  // sum += a[(i << 1) + 1]
      c.put({0x49, 0x84, 4, 1});
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(br);
      c.put({0x28, 0xaf});
      cw.addMethod(0x0009, "scaledSum", "([DI)D", 6, 5, c);
    }
    {  // oobGuardTest(): verify scaledSum on too-short array still throws AIOOBE!
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      c.put({0x07, 0xbc, 7, 0x4b});  // double[4]
      uint16_t t0 = (uint16_t)c.b.size();
      c.put({0x2a, 0x06});  // n = 3 -> accesses index 5 >= 4!
      c.is(mScaled);
      c.put({0x58, 0x03, 0xac});
      uint16_t e0 = (uint16_t)c.b.size();
      uint16_t h0 = (uint16_t)c.b.size();
      c.put({0x57, 0x10, 77, 0xac});
      ex.push_back({t0, e0, h0, cAioobe});
      cw.addMethod(0x0009, "oobGuardTest", "()I", 4, 2, std::move(c.b), std::move(ex));
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL GapBceTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (jit.bceLoopCount < 4)
      return fprintf(stderr, "FAIL GapBceTest: expected bceLoopCount >= 4, got %u\n", jit.bceLoopCount), 1;
    JClass* gc = rt.findClass("GapBceTest");
    // bitSieve(1000) == 168 primes
    {
      JMethod* m = rt.findMethod(gc, "bitSieve", "(I)I");
      bool sv = rt.jitEnabled;
      rt.jitEnabled = false;
      int32_t iv = interpret(rt, *gc, *m, {JVal::ofInt(1000)}).i();
      rt.jitEnabled = sv;
      int32_t jv = (int32_t)((intptr_t (*)(intptr_t))m->jitFn)(1000);
      if (iv != 168 || jv != 168)
        return fprintf(stderr, "FAIL bitSieve(1000): interp=%d jit=%d expected=168\n", iv, jv), 1;
    }
    // stridedSum
    {
      void* arr = jvmNewArray(10, 30);
      int32_t* p = (int32_t*)((JHeader*)arr + 1);
      for (int i = 0; i < 30; i++)
        p[i] = i + 1;
      JMethod* m = rt.findMethod(gc, "stridedSum", "([II)I");
      for (int step : {1, 2, 3, 7}) {
        bool sv = rt.jitEnabled;
        rt.jitEnabled = false;
        int32_t iv = interpret(rt, *gc, *m, {JVal::ofRef(arr), JVal::ofInt(step)}).i();
        rt.jitEnabled = sv;
        int32_t jv = (int32_t)((intptr_t (*)(void*, intptr_t))m->jitFn)(arr, step);
        if (iv != jv)
          return fprintf(stderr, "FAIL stridedSum(step=%d): interp=%d jit=%d\n", step, iv, jv), 1;
      }
    }
    // scaledSum
    {
      void* arr = jvmNewArray(7, 20);
      double* p = (double*)((JHeader*)arr + 1);
      for (int i = 0; i < 20; i++)
        p[i] = (double)(i + 1) * 0.5;
      JMethod* m = rt.findMethod(gc, "scaledSum", "([DI)D");
      bool sv = rt.jitEnabled;
      rt.jitEnabled = false;
      double iv = interpret(rt, *gc, *m, {JVal::ofRef(arr), JVal::ofInt(10)}).d();
      rt.jitEnabled = sv;
      double jv = ((double (*)(void*, intptr_t))m->jitFn)(arr, 10);
      if (iv != jv || iv != 105.0)
        return fprintf(stderr, "FAIL scaledSum: interp=%g jit=%g expected=105\n", iv, jv), 1;
    }
    if (!runInterpAndJit(rt, gc, "oobGuardTest", "()I", 77))
      return 1;
    gHeap.freeAll();
  }

  // 3. Dominator/branch-sensitive non-null propagation + dynamic-length small newarray/anewarray
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter nw("GapLLNode", "java/lang/Object");
    nw.addField(0x0001, "val", "I");
    nw.addField(0x0001, "next", "LGapLLNode;");
    uint16_t nfVal = nw.f("GapLLNode.val:I");
    uint16_t nfNext = nw.f("GapLLNode.next:LGapLLNode;");
    uint16_t objInit = nw.m("java/lang/Object.<init>:()V");
    {
      ByteBuf c;
      c.u1op(0x2a, 0xb7, objInit);
      c.put({0x2a, 0x1b});
      c.pf(nfVal);
      c.put({0x2a, 0x2c});
      c.op2u1(0xb5, nfNext, 0xb1);
      nw.addMethod(0x0001, "<init>", "(ILGapLLNode;)V", 3, 3, std::move(c.b));
    }
    if (!nw.loadInto(rt))
      return fprintf(stderr, "FAIL GapLLNode load\n"), 1;

    ClassWriter cw("GapDomAllocTest", "java/lang/Object");
    uint16_t cNode = cw.addClass("GapLLNode"), cObj = cw.addClass("java/lang/Object");
    uint16_t cNase = cw.addClass("java/lang/NegativeArraySizeException");
    uint16_t mNodeInit = cw.m("GapLLNode.<init>:(ILGapLLNode;)V");
    uint16_t fVal = cw.f("GapLLNode.val:I");
    uint16_t fNext = cw.f("GapLLNode.next:LGapLLNode;");
    uint16_t mWalk = cw.m("GapDomAllocTest.walkAndDom:(LGapLLNode;[I)I");
    uint16_t mDyn = cw.m("GapDomAllocTest.dynAlloc:(I)I");
    {  // walkAndDom(GapLLNode head, int[] arr)
      ByteBuf c;
      // Dominator dereference: int sum = arr.length; (proves arr non-null for dominated blocks!)
      c.put({0x2b, 0xbe, 0x3d});  // loc2 = sum = arr.length
      c.u1(0x1c);
      size_t brEmpty = c.br(0x9e);            // if sum <= 0 skip
      c.put({0x1c, 0x2b, 0x03, 0x2e, 0x60});  // sum += arr[0] (arr proven non-null by dom!)
      c.put({0x2b, 0x2b, 0xbe, 0x04, 0x64, 0x2e, 0x60, 0x3d});
      c.patchBrHere(brEmpty);
      // while (head != null) { sum += head.val; head = head.next; }
      size_t lp = c.b.size();
      c.u1(0x2a);
      size_t brNull = c.br(0xc6);  // ifnull exit (fallthrough proves head non-null!)
      c.put({0x1c, 0x2a});
      c.gf(fVal);
      c.put({0x60, 0x3d, 0x2a});
      c.op2u1(0xb4, fNext, 0x4b);
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(brNull);
      c.put({0x1c, 0xac});
      cw.addMethod(0x0009, "walkAndDom", "(LGapLLNode;[I)I", 5, 3, std::move(c.b));
    }
    {  // dynAlloc(int n): dynamic-length double[] + Object[] + verify zero-init!
      ByteBuf c;
      // loc0=n, loc1=double[], loc2=Object[], loc3=i, loc4=acc
      c.put({0x1a, 0xbc, 7, 0x4c});  // new double[n]
      c.u1op(0x1a, 0xbd, cObj);
      c.u1(0x4d);  // new Object[n]
      c.put({0x03, 0x36, 4, 0x03, 0x3e});
      size_t lp = c.b.size();
      c.put({0x1d, 0x1a});
      size_t br = c.br(0xa2);
      // Verify a[i] == 0.0 and o[i] == null, then write a[i] = i + 1
      c.put({0x2b, 0x1d, 0x31, 0x0e, 0x97});
      size_t brBadD = c.br(0x9a);
      c.put({0x2c, 0x1d, 0x32});
      size_t brBadO = c.br(0xc7);
      c.put({0x2b, 0x1d, 0x1d, 0x04, 0x60, 0x87, 0x52});
      c.put({0x15, 4, 0x2b, 0x1d, 0x31, 0x8e, 0x60, 0x36, 4});
      c.put({0x84, 3, 1});
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(brBadD);
      c.patchBrHere(brBadO);
      c.patchBrHere(br);
      c.put({0x15, 4, 0x2b, 0xbe, 0x60, 0x2c, 0xbe, 0x60, 0xac});
      cw.addMethod(0x0009, "dynAlloc", "(I)I", 6, 5, c);
    }
    {  // run(): build 5-node list (1..5), test walkAndDom + dynAlloc(0, 1, 3, 16, 62, 128, -1)
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      c.put({0x01, 0x4b, 0x04, 0x3c});  // loc0=head=null, loc1=i=1
      size_t lpN = c.b.size();
      c.put({0x1b, 0x08});
      size_t brN = c.br(0xa3);  // i <= 5
      c.op2(0xbb, cNode);
      c.put({0x59, 0x1b, 0x2a});
      c.isp(mNodeInit);
      c.put({0x4b, 0x84, 1, 1});
      c.patchBr(c.br(0xa7), lpN);
      c.patchBrHere(brN);
      c.put({0x06, 0xbc, 10, 0x4d, 0x2c, 0x03, 0x10, 10, 0x4f, 0x2c, 0x05, 0x10, 20, 0x4f});
      c.put({0x2a, 0x2c});
      c.is(mWalk);  // 3 + 10 + 20 + 15 = 48
      // dynAlloc(0)=0, dynAlloc(1)=3, dynAlloc(3)=12, dynAlloc(16)=168, dynAlloc(62)=2077, dynAlloc(128)=8512
      for (int sz : {0, 1, 3, 16, 62, 128}) {
        c.put({0x11, (uint8_t)(sz >> 8), (uint8_t)(sz & 0xff)});
        c.op2u1(0xb8, mDyn, 0x60);
      }
      c.u1(0x3e);  // loc3 = running sum
      uint16_t t0 = (uint16_t)c.b.size();
      c.u1op(0x02, 0xb8, mDyn);
      c.put({0x1d, 0x60, 0x3e});
      uint16_t e0 = (uint16_t)c.b.size();
      size_t brOk = c.br(0xa7);
      uint16_t h0 = (uint16_t)c.b.size();
      c.put({0x57, 0x1d, 0x10, 50, 0x60, 0x3e});  // caught NASE -> loc3 += 50
      c.patchBrHere(brOk);
      ex.push_back({t0, e0, h0, cNase});
      c.put({0x1d, 0xac});
      cw.addMethod(0x0009, "run", "()I", 8, 4, std::move(c.b), std::move(ex));
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL GapDomAllocTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    // 48 + 0 + 3 + 12 + 168 + 2077 + 8512 + 50 = 10870
    if (!runInterpAndJit(rt, rt.findClass("GapDomAllocTest"), "run", "()I", 10870))
      return 1;
    gHeap.freeAll();
  }

  // 4. callJitFn with double/float parameters & 8 arguments (verifying jitTramp runs JIT, not interpreter!)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("GapTrampTest", "java/lang/Object");
    {  // mixFp(double a, float b, double c, int d) -> a * b + c + d
      ByteBuf c;
      // loc0..1=a(D), loc2=b(F), loc3..4=c(D), loc5=d(I)
      c.put({0x26, 0x24, 0x8d, 0x6b, 0x18, 3, 0x63, 0x15, 5, 0x87, 0x63, 0xaf});
      cw.addMethod(0x0009, "mixFp", "(DFDI)D", 6, 6, c);
    }
    {  // fPair(float x, double y) -> (float)(x + y)
      ByteBuf c;
      c.put({0x22, 0x8d, 0x27, 0x63, 0x90, 0xae});
      cw.addMethod(0x0009, "fPair", "(FD)F", 4, 3, c);
    }
    {  // sum8(int a0..a7) -> a0 + 2*a1 + ... + 8*a7
      ByteBuf c;
      c.u1(0x1a);
      for (int i = 1; i < 8; i++)
        c.put({0x15, (uint8_t)i, 0x10, (uint8_t)(i + 1), 0x68, 0x60});
      c.u1(0xac);
      cw.addMethod(0x0009, "sum8", "(IIIIIIII)I", 4, 8, c);
    }
    {  // mix8(int a0, double d1, float f2, long l3, int a4, double d5, float f6, int a7) -> double
      ByteBuf c;
      // slots: a0=0, d1=1..2, f2=3, l3=4..5, a4=6, d5=7..8, f6=9, a7=10
      c.put({0x1a, 0x87, 0x27, 0x63, 0x25, 0x8d, 0x63, 0x16, 4, 0x8a, 0x63,
             0x15, 6, 0x87, 0x63, 0x18, 7, 0x63, 0x17, 9, 0x8d, 0x63, 0x15, 10, 0x87, 0x63, 0xaf});
      cw.addMethod(0x0009, "mix8", "(IDFJIDFI)D", 6, 11, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL GapTrampTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    JClass* tc = rt.findClass("GapTrampTest");
    JMethod* mMixFp = rt.findMethod(tc, "mixFp", "(DFDI)D");
    JMethod* mFPair = rt.findMethod(tc, "fPair", "(FD)F");
    JMethod* mSum8 = rt.findMethod(tc, "sum8", "(IIIIIIII)I");
    JMethod* mMix8 = rt.findMethod(tc, "mix8", "(IDFJIDFI)D");
    for (JMethod* m : {mMixFp, mFPair, mSum8, mMix8})
      if (!m || !m->jitFn)
        return fprintf(stderr, "FAIL GapTrampTest: %s missing jitFn\n", m ? m->name.c_str() : "?"), 1;
    {
      std::vector<JVal> a = {JVal::ofDouble(2.5), JVal::ofFloat(4.0f), JVal::ofDouble(1.25), JVal::ofInt(7)};
      JVal jr;
      if (!callJitFn(mMixFp, a, jr) || !mMixFp->jitTramp)
        return fprintf(stderr, "FAIL callJitFn(mixFp) returned false\n"), 1;
      double iv = interpret(rt, *tc, *mMixFp, a).d();
      if (iv != jr.d() || iv != 18.25)
        return fprintf(stderr, "FAIL mixFp: interp=%g jit=%g\n", iv, jr.d()), 1;
    }
    {
      std::vector<JVal> a = {JVal::ofFloat(1.5f), JVal::ofDouble(2.25)};
      JVal jr;
      if (!callJitFn(mFPair, a, jr))
        return fprintf(stderr, "FAIL callJitFn(fPair) returned false\n"), 1;
      float iv = interpret(rt, *tc, *mFPair, a).f();
      if (iv != jr.f() || iv != 3.75f)
        return fprintf(stderr, "FAIL fPair: interp=%g jit=%g\n", iv, jr.f()), 1;
    }
    {
      std::vector<JVal> a = {JVal::ofInt(1), JVal::ofInt(2), JVal::ofInt(3), JVal::ofInt(4),
                             JVal::ofInt(5), JVal::ofInt(6), JVal::ofInt(7), JVal::ofInt(8)};
      JVal jr;
      if (!callJitFn(mSum8, a, jr))
        return fprintf(stderr, "FAIL callJitFn(sum8) returned false\n"), 1;
      int32_t iv = interpret(rt, *tc, *mSum8, a).i();
      if (iv != jr.i() || iv != 204)
        return fprintf(stderr, "FAIL sum8: interp=%d jit=%d\n", iv, jr.i()), 1;
    }
    {
      std::vector<JVal> a = {JVal::ofInt(1), JVal::ofDouble(2.5), JVal::ofFloat(3.5f), JVal::ofLong(4),
                             JVal::ofInt(5), JVal::ofDouble(6.25), JVal::ofFloat(7.75f), JVal::ofInt(8)};
      JVal jr;
      if (!callJitFn(mMix8, a, jr))
        return fprintf(stderr, "FAIL callJitFn(mix8) returned false\n"), 1;
      double iv = interpret(rt, *tc, *mMix8, a).d();
      if (iv != jr.d() || iv != 38.0)
        return fprintf(stderr, "FAIL mix8: interp=%g jit=%g\n", iv, jr.d()), 1;
    }
    gHeap.freeAll();
  }

  // 5. Direct calls, CHA, & inline builtins inside try blocks + accurate exception catching
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("GapTryOptTest", "java/lang/Object");
    uint16_t cIoEx = cw.addClass("java/io/IOException"), cExc = cw.addClass("java/lang/Exception");
    uint16_t cAl = cw.addClass("java/util/ArrayList"), cHm = cw.addClass("java/util/HashMap");
    uint16_t sAbc = cw.addString("abc");
    uint16_t mSq = cw.m("GapTryOptTest.sq:(I)I");
    uint16_t mSumArr = cw.m("GapTryOptTest.sumArr:([I)I");
    uint16_t mDiv = cw.m("GapTryOptTest.divUnsafe:(II)I");
    uint16_t mAlInit = cw.m("java/util/ArrayList.<init>:()V");
    uint16_t mAlAdd = cw.m("java/util/ArrayList.add:(Ljava/lang/Object;)Z");
    uint16_t mAlGet = cw.m("java/util/ArrayList.get:(I)Ljava/lang/Object;");
    uint16_t mAlItr = cw.m("java/util/ArrayList.iterator:()Ljava/util/Iterator;");
    uint16_t mItrHas = cw.im("java/util/Iterator.hasNext:()Z");
    uint16_t mItrNext = cw.im("java/util/Iterator.next:()Ljava/lang/Object;");
    uint16_t mHmInit = cw.m("java/util/HashMap.<init>:()V");
    uint16_t mHmPut = cw.m("java/util/HashMap.put:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mHmGet = cw.m("java/util/HashMap.get:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mIntVal = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mIntUnbox = cw.m("java/lang/Integer.intValue:()I");
    uint16_t mStrCharAt = cw.m("java/lang/String.charAt:(I)C");
    {
      ByteBuf c;
      c.put({0x1a, 0x1a, 0x68, 0xac});
      cw.addMethod(0x0009, "sq", "(I)I", 2, 1, c);
    }
    {
      ByteBuf c;
      c.put({0x03, 0x3c, 0x03, 0x3d});
      size_t lp = c.b.size();
      c.put({0x1c, 0x2a, 0xbe});
      size_t br = c.br(0xa2);
      c.put({0x1b, 0x2a, 0x1c, 0x2e, 0x60, 0x3c, 0x84, 2, 1});
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(br);
      c.put({0x1b, 0xac});
      cw.addMethod(0x0009, "sumArr", "([I)I", 4, 3, c);
    }
    {
      ByteBuf c;
      c.put({0x1a, 0x1b, 0x6c, 0xac});
      cw.addMethod(0x0009, "divUnsafe", "(II)I", 2, 2, c);
    }
    {  // runTryIo(): try { sq + sumArr + ArrayList/Iterator + HashMap.get } catch (IOException)
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      uint16_t t0 = (uint16_t)c.b.size();
      c.put({0x10, 7});
      c.is(mSq);   // 49
      c.u1(0x3b);  // loc0 = 49
      c.put({0x06, 0xbc, 10, 0x4c, 0x2b, 0x03, 0x04, 0x4f, 0x2b, 0x04, 0x05, 0x4f, 0x2b, 0x05, 0x06, 0x4f});
      c.put({0x1a, 0x2b});
      c.is(mSumArr);  // +6 = 55
      c.put({0x60, 0x3b});
      // ArrayList add + iterator loop inside try
      c.newObj(cAl, mAlInit);
      c.u1(0x4d);  // loc2 = al
      for (int v : {10, 20}) {
        c.put({0x2c, 0x10, (uint8_t)v});
        c.is(mIntVal);
        c.op2u1(0xb6, mAlAdd, 0x57);
      }
      c.u1op(0x2c, 0xb6, mAlItr);
      c.u1(0x4e);  // loc3 = it
      size_t lp = c.b.size();
      c.u1op(0x2d, 0xb9, mItrHas);
      c.put({0x01, 0x00});
      size_t brI = c.br(0x99);
      c.put({0x1a, 0x2d});
      c.op2(0xb9, mItrNext);
      c.put({0x01, 0x00});
      c.iv(mIntUnbox);
      c.put({0x60, 0x3b});  // +30 = 85
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(brI);
      // HashMap put + get inside try
      c.newObj(cHm, mHmInit);
      c.put({0x3a, 4, 0x19, 4});
      c.ldc(sAbc);
      c.put({0x10, 15});
      c.is(mIntVal);
      c.iv(mHmPut);
      c.put({0x57, 0x1a, 0x19, 4});
      c.ldc(sAbc);
      c.iv(mHmGet);
      c.iv(mIntUnbox);
      c.put({0x60, 0xac});  // 85 + 15 = 100
      uint16_t e0 = (uint16_t)c.b.size();
      uint16_t h0 = (uint16_t)c.b.size();
      c.put({0x57, 0x02, 0xac});
      ex.push_back({t0, e0, h0, cIoEx});
      cw.addMethod(0x0009, "runTryIo", "()I", 6, 5, std::move(c.b), std::move(ex));
    }
    {  // runTryCatchAll(): verify inline ArrayList.get(-1), new int[neg], charAt(5), div(10,0) all catch!
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      c.put({0x03, 0x3b});  // score = 0
      c.newObj(cAl, mAlInit);
      c.u1(0x4c);           // loc1 = al
      c.put({0x02, 0x3d});  // loc2 = -1 (dynamic!)
      auto addCatch = [&](auto&& emitTryBody) {
        uint16_t ts = (uint16_t)c.b.size();
        emitTryBody();
        uint16_t te = (uint16_t)c.b.size();
        size_t brSk = c.br(0xa7);
        uint16_t th = (uint16_t)c.b.size();
        c.put({0x57, 0x84, 0, 25});
        c.patchBrHere(brSk);
        ex.push_back({ts, te, th, cExc});
      };
      addCatch([&] {
        c.put({0x2b, 0x1c});
        c.op2u1(0xb6, mAlGet, 0x57);
      });
      addCatch([&] {
        c.put({0x1c, 0xbc, 10, 0x57});
      });
      addCatch([&] {
        c.ldc(sAbc);
        c.u1op(0x08, 0xb6, mStrCharAt);
        c.u1(0x57);
      });
      addCatch([&] {
        c.put({0x10, 10, 0x03});
        c.op2u1(0xb8, mDiv, 0x57);
      });
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "runTryCatchAll", "()I", 6, 4, std::move(c.b), std::move(ex));
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL GapTryOptTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    JClass* tc = rt.findClass("GapTryOptTest");
    JMethod* mSqPtr = rt.findMethod(tc, "sq", "(I)I");
    JMethod* mSumPtr = rt.findMethod(tc, "sumArr", "([I)I");
    JMethod* mDivPtr = rt.findMethod(tc, "divUnsafe", "(II)I");
    if (!mSqPtr->jitNoThrow || mSumPtr->jitNoThrow || !mSumPtr->jitOnlyRtThrow || mDivPtr->jitNoThrow || !mDivPtr->jitOnlyRtThrow)
      return fprintf(stderr, "FAIL GapTryOptTest: unexpected noThrow/onlyRtThrow flags\n"), 1;
    if (!runInterpAndJit(rt, tc, "runTryIo", "()I", 100))
      return 1;
    if (!runInterpAndJit(rt, tc, "runTryCatchAll", "()I", 100))
      return 1;
    gHeap.freeAll();
  }

  // 6. Lazy builtin loading + inline SB.append(String/int)/toString, String.indexOf/substring,
  //    HashMap.getOrDefault/probe-0 put, HashSet.add/contains/size/isEmpty, coalesced const-idx BCE,
  //    and direct Math/StrictMath (sin/cos/pow/rint/fma) inside try.
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    // 6a. Verify lazy builtin classes are NOT loaded eagerly at startup, then load transparently on demand.
    if (rt.loadedGroups != 0 || rt.clsInstant != nullptr || rt.clsBigDecimal != nullptr ||
        rt.clsMessageDigest != nullptr || rt.clsHttpClient != nullptr || rt.clsLogger != nullptr ||
        rt.classes.size() >= 90)
      return fprintf(stderr, "FAIL LazyBuiltinTest: eager load count=%zu groups=0x%x\n", rt.classes.size(), rt.loadedGroups), 1;
    JClass* cInst = rt.resolveClass("java/time/Instant");
    JClass* cBd = rt.resolveClass("java/math/BigDecimal");
    JClass* cMd = rt.resolveClass("java/security/MessageDigest");
    JClass* cHttp = rt.resolveClass("java/net/http/HttpClient");
    JClass* cLog = rt.resolveClass("java/util/logging/Logger");
    if (!cInst || !cBd || !cMd || !cHttp || !cLog ||
        !rt.clsDayOfWeek || !rt.clsRoundingMode || !rt.clsLevel)
      return fprintf(stderr, "FAIL LazyBuiltinTest: on-demand class resolve failed\n"), 1;
    auto hasStatObj = [&](JClass* c, const char* nm) {
      JField* f = rt.findField(c, nm);
      return f && c->statics[f->offset] != 0;
    };
    if (!hasStatObj(cInst, "EPOCH") || !hasStatObj(rt.clsDayOfWeek, "MONDAY") ||
        !hasStatObj(cBd, "ZERO") || !hasStatObj(rt.clsRoundingMode, "HALF_UP") ||
        !hasStatObj(rt.clsLevel, "INFO"))
      return fprintf(stderr, "FAIL LazyBuiltinTest: lazy static field init failed\n"), 1;

    // 6b. Bytecode test for inline SB/String/HashMap/HashSet, coalesced const-idx BCE, and Math/StrictMath.
    ClassWriter cw("GapRound2Test", "java/lang/Object");
    uint16_t cSb = cw.addClass("java/lang/StringBuilder"), cHm = cw.addClass("java/util/HashMap");
    uint16_t cHs = cw.addClass("java/util/HashSet"), cExc = cw.addClass("java/lang/Exception");
    uint16_t mSbInit = cw.m("java/lang/StringBuilder.<init>:()V");
    uint16_t mSbSetLen = cw.m("java/lang/StringBuilder.setLength:(I)V");
    uint16_t mSbAppS = cw.m("java/lang/StringBuilder.append:(Ljava/lang/String;)Ljava/lang/StringBuilder;");
    uint16_t mSbAppI = cw.m("java/lang/StringBuilder.append:(I)Ljava/lang/StringBuilder;");
    uint16_t mSbToStr = cw.m("java/lang/StringBuilder.toString:()Ljava/lang/String;");
    uint16_t mStrIdx = cw.m("java/lang/String.indexOf:(I)I");
    uint16_t mStrSub = cw.m("java/lang/String.substring:(II)Ljava/lang/String;");
    uint16_t mStrLen = cw.m("java/lang/String.length:()I");
    uint16_t mHmInit = cw.m("java/util/HashMap.<init>:()V");
    uint16_t mHmGetDef = cw.m("java/util/HashMap.getOrDefault:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mHmPut = cw.m("java/util/HashMap.put:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mHmSize = cw.m("java/util/HashMap.size:()I");
    uint16_t mHsInit = cw.m("java/util/HashSet.<init>:()V");
    uint16_t mHsAdd = cw.m("java/util/HashSet.add:(Ljava/lang/Object;)Z");
    uint16_t mHsCont = cw.m("java/util/HashSet.contains:(Ljava/lang/Object;)Z");
    uint16_t mHsSize = cw.m("java/util/HashSet.size:()I");
    uint16_t mHsEmp = cw.m("java/util/HashSet.isEmpty:()Z");
    uint16_t mIntVal = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mIntUnbox = cw.m("java/lang/Integer.intValue:()I");
    uint16_t mSin = cw.m("java/lang/Math.sin:(D)D");
    uint16_t mCos = cw.m("java/lang/Math.cos:(D)D");
    uint16_t mPow = cw.m("java/lang/Math.pow:(DD)D");
    uint16_t mRint = cw.m("java/lang/StrictMath.rint:(D)D");
    uint16_t mFma = cw.m("java/lang/Math.fma:(DDD)D");
    uint16_t sPrefix = cw.addString("k_");
    uint16_t dTwo = cw.addDouble(2.0), dHalf = cw.addDouble(2.5), dThree = cw.addDouble(3.0), dFour = cw.addDouble(4.0);

    {  // testCollInline(): loop 40 times over 8 fresh keys ("k_0".."k_7") -> SB, indexOf, substring, Map, Set.
      // loc0=sb, loc1=map, loc2=set, loc3=sum, loc4=i, loc5=key
      ByteBuf c;
      c.newObj(cSb, mSbInit);
      c.u1(0x4b);
      c.newObj(cHm, mHmInit);
      c.u1(0x4c);
      c.newObj(cHs, mHsInit);
      c.u1(0x4d);
      c.u1op(0x2c, 0xb6, mHsEmp);
      c.u1(0x3e);              // loc3 = set.isEmpty() ? 1 : 0 (= 1)
      c.put({0x03, 0x36, 4});  // i = 0
      size_t lp = c.b.size();
      c.put({0x15, 4, 0x10, 40});
      size_t brEnd = c.br(0xa2);
      // sb.setLength(0); sb.append("k_").append(i & 7); key = sb.toString();
      c.put({0x2a, 0x03});
      c.iv(mSbSetLen);
      c.u1op(0x2a, 0x13, sPrefix);
      c.iv(mSbAppS);
      c.put({0x15, 4, 0x10, 7, 0x7e});
      c.iv(mSbAppI);
      c.iv(mSbToStr);
      c.put({0x3a, 5});
      // sum += key.indexOf('_') (=1) + key.substring(0, 2).length() (=2)
      c.put({0x1d, 0x19, 5, 0x10, '_'});
      c.iv(mStrIdx);
      c.put({0x60, 0x19, 5, 0x03, 0x05});
      c.iv(mStrSub);
      c.iv(mStrLen);
      c.put({0x60, 0x3e});
      // prev = map.getOrDefault(key, 0); map.put(key, prev + 1); sum += prev
      c.put({0x2b, 0x19, 5, 0x03});
      c.is(mIntVal);
      c.iv(mHmGetDef);
      c.iv(mIntUnbox);
      c.put({0x59, 0x1d, 0x60, 0x3e});  // sum += prev
      c.put({0x04, 0x60});              // prev + 1
      c.is(mIntVal);
      c.put({0x3a, 6, 0x2b, 0x19, 5, 0x19, 6});
      c.op2u1(0xb6, mHmPut, 0x57);
      // set.add(i & 7) + set.contains(i & 7)
      c.put({0x1d, 0x2c, 0x15, 4, 0x10, 7, 0x7e});
      c.is(mIntVal);
      c.iv(mHsAdd);
      c.put({0x60, 0x2c, 0x15, 4, 0x10, 7, 0x7e});
      c.is(mIntVal);
      c.iv(mHsCont);
      c.put({0x60, 0x3e});
      c.put({0x84, 4, 1});
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(brEnd);
      // return sum + map.size() + set.size() + set.isEmpty()
      // Expected: 1 + 40*(1+2) + 8*(0+1+2+3+4) + (8 + 40) + 8 + 8 + 0 = 1 + 120 + 80 + 48 + 16 = 265
      c.put({0x1d, 0x2b});
      c.iv(mHmSize);
      c.put({0x60, 0x2c});
      c.iv(mHsSize);
      c.put({0x60, 0x2c});
      c.iv(mHsEmp);
      c.put({0x60, 0xac});
      cw.addMethod(0x0009, "testCollInline", "()I", 8, 7, c);
    }
    {  // testVecMath([D)I: coalesced const-idx v[0], v[1], v[2] + const-len new int[3] + Math/StrictMath in try.
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      uint16_t t0 = (uint16_t)c.b.size();
      // double s = Math.sin(v[0]) + Math.cos(v[1]) + Math.pow(v[2], 2.0) + StrictMath.rint(2.5) + Math.fma(2.0, 3.0, 4.0)
      c.put({0x2a, 0x03, 0x31});
      c.is(mSin);
      c.put({0x2a, 0x04, 0x31});
      c.is(mCos);
      c.put({0x63, 0x2a, 0x05, 0x31});
      c.op2(0x14, dTwo);
      c.is(mPow);
      c.u1op(0x63, 0x14, dHalf);
      c.is(mRint);
      c.u1op(0x63, 0x14, dTwo);
      c.op2(0x14, dThree);
      c.op2(0x14, dFour);
      c.is(mFma);
      c.put({0x63, 0x8e});  // d2i
      // int[] a = new int[3]; a[0]=10; a[1]=20; a[2]=30; return (int)s + a[0] + a[1] + a[2]
      c.put({0x06, 0xbc, 10, 0x4c, 0x2b, 0x03, 0x10, 10, 0x4f, 0x2b, 0x04, 0x10, 20, 0x4f, 0x2b, 0x05, 0x10, 30, 0x4f});
      c.put({0x2b, 0x03, 0x2e, 0x60, 0x2b, 0x04, 0x2e, 0x60, 0x2b, 0x05, 0x2e, 0x60, 0xac});
      uint16_t e0 = (uint16_t)c.b.size();
      uint16_t h0 = (uint16_t)c.b.size();
      c.put({0x57, 0x02, 0xac});
      ex.push_back({t0, e0, h0, cExc});
      cw.addMethod(0x0009, "testVecMath", "([D)I", 8, 2, std::move(c.b), std::move(ex));
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL GapRound2Test load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    JClass* tc = rt.findClass("GapRound2Test");
    if (!runInterpAndJit(rt, tc, "testCollInline", "()I", 265))
      return 1;
    void* vecArr = jvmNewArray(7, 3);
    double* vp = (double*)((JHeader*)vecArr + 1);
    vp[0] = 0.0;
    vp[1] = 0.0;
    vp[2] = 3.0;
    // sin(0)=0 + cos(0)=1 + pow(3,2)=9 + rint(2.5)=2 + fma(2,3,4)=10 = 22; + 60 = 82
    JMethod* mVm = rt.findMethod(tc, "testVecMath", "([D)I");
    if (!mVm || !mVm->jitFn)
      return fprintf(stderr, "FAIL GapRound2Test.testVecMath not JITted\n"), 1;
    bool sv = rt.jitEnabled;
    rt.jitEnabled = false;
    int32_t iv = interpret(rt, *tc, *mVm, {JVal::ofRef(vecArr)}).i();
    rt.jitEnabled = sv;
    int32_t jv = (int32_t)((intptr_t (*)(void*))mVm->jitFn)(vecArr);
    if (iv != 82 || jv != 82)
      return fprintf(stderr, "FAIL GapRound2Test.testVecMath: interp=%d jit=%d expected=82\n", iv, jv), 1;
    gHeap.freeAll();
  }

  // 7. Round 3 optimizations: capturing lambda devirt/inlining, HashMap get->put reuse + probe-0 insert +
  //    inline Integer key-eq + radix Arrays.sort(int[]), and ByteBuffer unaligned 32/64-bit BE/LE fast paths.
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("GapRound3Test", "java/lang/Object");
    uint16_t mLmf = cw.mref("java/lang/invoke/LambdaMetafactory", "metafactory",
                            "(Ljava/lang/invoke/MethodHandles$Lookup;Ljava/lang/String;Ljava/lang/invoke/MethodType;"
                            "Ljava/lang/invoke/MethodType;Ljava/lang/invoke/MethodHandle;Ljava/lang/invoke/MethodType;)"
                            "Ljava/lang/invoke/CallSite;");
    uint16_t mhLmf = cw.addMethodHandle(6, mLmf);
    uint16_t mhLamA = cw.addMethodHandle(6, cw.m("GapRound3Test.lamScaleAdd:(III)I"));
    uint16_t mhLamB = cw.addMethodHandle(6, cw.m("GapRound3Test.lamArrAccum:([II)I"));
    uint16_t mtSam = cw.addMethodType("(I)I");
    uint16_t bsmA = cw.addBootstrapMethod(mhLmf, {mtSam, mhLamA, mtSam});
    uint16_t bsmB = cw.addBootstrapMethod(mhLmf, {mtSam, mhLamB, mtSam});
    uint16_t idLamA = cw.addInvokeDynamic(bsmA, "applyAsInt", "(II)Ljava/util/function/IntUnaryOperator;");
    uint16_t idLamB = cw.addInvokeDynamic(bsmB, "applyAsInt", "([I)Ljava/util/function/IntUnaryOperator;");
    uint16_t mApply = cw.im("java/util/function/IntUnaryOperator.applyAsInt:(I)I");

    uint16_t cHm = cw.addClass("java/util/HashMap"), cHs = cw.addClass("java/util/HashSet");
    uint16_t mHmInit = cw.m("java/util/HashMap.<init>:(I)V");
    uint16_t mHmGetDef = cw.m("java/util/HashMap.getOrDefault:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mHmPut = cw.m("java/util/HashMap.put:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mHmSize = cw.m("java/util/HashMap.size:()I");
    uint16_t mHsInit = cw.m("java/util/HashSet.<init>:()V");
    uint16_t mHsAdd = cw.m("java/util/HashSet.add:(Ljava/lang/Object;)Z");
    uint16_t mHsSize = cw.m("java/util/HashSet.size:()I");
    uint16_t mIntVal = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mIntUnbox = cw.m("java/lang/Integer.intValue:()I");
    uint16_t mSortI = cw.m("java/util/Arrays.sort:([I)V");

    uint16_t mBbAlloc = cw.m("java/nio/ByteBuffer.allocate:(I)Ljava/nio/ByteBuffer;");
    uint16_t mBbOrder = cw.m("java/nio/ByteBuffer.order:(Ljava/nio/ByteOrder;)Ljava/nio/ByteBuffer;");
    uint16_t fBoLe = cw.f("java/nio/ByteOrder.LITTLE_ENDIAN:Ljava/nio/ByteOrder;");
    uint16_t fBoBe = cw.f("java/nio/ByteOrder.BIG_ENDIAN:Ljava/nio/ByteOrder;");
    uint16_t mBbPutI = cw.m("java/nio/ByteBuffer.putInt:(I)Ljava/nio/ByteBuffer;");
    uint16_t mBbPutIAt = cw.m("java/nio/ByteBuffer.putInt:(II)Ljava/nio/ByteBuffer;");
    uint16_t mBbGetI = cw.m("java/nio/ByteBuffer.getInt:()I");
    uint16_t mBbGetIAt = cw.m("java/nio/ByteBuffer.getInt:(I)I");
    uint16_t mBbPutL = cw.m("java/nio/ByteBuffer.putLong:(J)Ljava/nio/ByteBuffer;");
    uint16_t mBbGetL = cw.m("java/nio/ByteBuffer.getLong:()J");
    uint16_t mBbPutD = cw.m("java/nio/ByteBuffer.putDouble:(ID)Ljava/nio/ByteBuffer;");
    uint16_t mBbGetD = cw.m("java/nio/ByteBuffer.getDouble:(I)D");
    uint16_t mBbFlip = cw.m("java/nio/ByteBuffer.flip:()Ljava/nio/ByteBuffer;");
    uint16_t mBbPos = cw.m("java/nio/ByteBuffer.position:(I)Ljava/nio/ByteBuffer;");
    uint16_t cUflow = cw.addClass("java/nio/BufferUnderflowException");
    uint16_t cHexInt = cw.addInt(0x12345678);
    uint16_t cBigLong = cw.addLong(0x0102030405060708LL);
    uint16_t cDblVal = cw.addDouble(42.25);

    {  // static int lamScaleAdd(int scale, int bias, int x) { return x * scale + bias; }
      ByteBuf c;
      c.put({0x1c, 0x1a, 0x68, 0x1b, 0x60, 0xac});
      cw.addMethod(0x0009, "lamScaleAdd", "(III)I", 4, 3, c);
    }
    {  // static int lamArrAccum(int[] st, int x) { st[0] += x; return st[0]; }
      ByteBuf c;
      c.put({0x2a, 0x03, 0x2a, 0x03, 0x2e, 0x1b, 0x60, 0x4f, 0x2a, 0x03, 0x2e, 0xac});
      cw.addMethod(0x0009, "lamArrAccum", "([II)I", 5, 2, c);
    }
    {  // testLambdaAndMap(): exercises two distinct capturing lambdas on IntUnaryOperator,
       // HashMap getOrDefault->put reuse + probe-0 empty insert, HashSet.add with boxed Integer > 127, and radix sort (n=300).
      // loc0=fA, loc1=fB, loc2=map, loc3=set, loc4=i, loc5=sum, loc6=key
      ByteBuf c;
      c.put({0x06, 0x08});  // scale=3, bias=5
      c.op2(0xba, idLamA);
      c.put({0x00, 0x00, 0x4b});
      c.put({0x04, 0xbc, 10});  // new int[1]
      c.op2(0xba, idLamB);
      c.put({0x00, 0x00, 0x4c});
      c.op2(0xbb, cHm);
      c.put({0x59, 0x10, 64});
      c.op2u1(0xb7, mHmInit, 0x4d);
      c.newObj(cHs, mHsInit);
      c.u1(0x4e);
      c.put({0x03, 0x36, 4, 0x03, 0x36, 5});  // i=0, sum=0
      size_t lp = c.b.size();
      c.put({0x15, 4, 0x10, 40});
      size_t brEnd = c.br(0xa2);
      // key = Integer.valueOf(200 + (i & 15)) (outside -128..127 cache!)
      c.put({0x11, 0, 200, 0x15, 4, 0x10, 15, 0x7e, 0x60});
      c.is(mIntVal);
      c.put({0x3a, 6});
      // int prev = map.getOrDefault(key, 0); map.put(key, fA.applyAsInt(prev) + 1);
      c.put({0x2c, 0x19, 6, 0x03});
      c.is(mIntVal);
      c.iv(mHmGetDef);
      c.iv(mIntUnbox);
      c.put({0x2a, 0x5f});  // fA, prev
      c.op2(0xb9, mApply);
      c.put({0x02, 0x00, 0x04, 0x60});
      c.is(mIntVal);
      c.put({0x2c, 0x5f, 0x19, 6, 0x5f});
      c.op2u1(0xb6, mHmPut, 0x57);
      // sum += fB.applyAsInt(set.add(key) ? 10 : 1);
      c.put({0x2d, 0x19, 6});
      c.iv(mHsAdd);
      size_t brDup = c.br(0x99);
      c.put({0x10, 10});
      size_t brJ = c.br(0xa7);
      c.patchBrHere(brDup);
      c.u1(0x04);
      c.patchBrHere(brJ);
      c.put({0x2b, 0x5f});
      c.op2(0xb9, mApply);
      c.put({0x02, 0x00, 0x15, 5, 0x60, 0x36, 5});
      c.put({0x84, 4, 1});
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(brEnd);
      // Radix sort check on 300 ints including negatives, INT_MIN, INT_MAX:
      // arr[k] = (k == 0) ? INT_MIN : (k == 1) ? INT_MAX : ((k * 37) % 500) - 250
      c.put({0x11, 1, 44, 0xbc, 10, 0x3a, 6});  // int[300] in loc6
      c.put({0x03, 0x36, 4});
      size_t lp2 = c.b.size();
      c.put({0x15, 4, 0x11, 1, 44});
      size_t brEnd2 = c.br(0xa2);
      c.put({0x19, 6, 0x15, 4, 0x15, 4, 0x10, 37, 0x68, 0x11, 1, 244, 0x70, 0x11, 0, 250, 0x64, 0x4f});
      c.put({0x84, 4, 1});
      c.patchBr(c.br(0xa7), lp2);
      c.patchBrHere(brEnd2);
      c.put({0x19, 6, 0x03});
      c.ldc(cw.addInt(INT32_MIN));
      c.put({0x4f, 0x19, 6, 0x04});
      c.ldc(cw.addInt(INT32_MAX));
      c.put({0x4f, 0x19, 6});
      c.is(mSortI);
      // Verify arr[0]==INT_MIN, arr[299]==INT_MAX, and arr[1] <= arr[150] <= arr[298] -> add 1000
      c.put({0x19, 6, 0x03, 0x2e});
      c.ldc(cw.addInt(INT32_MIN));
      size_t brBad1 = c.br(0xa0);
      c.put({0x19, 6, 0x11, 1, 43, 0x2e});
      c.ldc(cw.addInt(INT32_MAX));
      size_t brBad2 = c.br(0xa0);
      c.put({0x19, 6, 0x04, 0x2e, 0x19, 6, 0x11, 0, 150, 0x2e});
      size_t brBad3 = c.br(0xa3);
      c.put({0x19, 6, 0x11, 0, 150, 0x2e, 0x19, 6, 0x11, 1, 42, 0x2e});
      size_t brBad4 = c.br(0xa3);
      c.put({0x15, 5, 0x11, 3, 232, 0x60, 0x36, 5});  // sum += 1000
      c.patchBrHere(brBad1);
      c.patchBrHere(brBad2);
      c.patchBrHere(brBad3);
      c.patchBrHere(brBad4);
      // Return sum + map.size() + set.size() + map.getOrDefault(200, 0).intValue()
      c.put({0x15, 5, 0x2c});
      c.iv(mHmSize);
      c.put({0x60, 0x2d});
      c.iv(mHsSize);
      c.put({0x60, 0x2c, 0x11, 0, 200});
      c.is(mIntVal);
      c.u1op(0x03, 0xb8, mIntVal);
      c.iv(mHmGetDef);
      c.iv(mIntUnbox);
      c.put({0x60, 0xac});
      cw.addMethod(0x0009, "testLambdaAndMap", "()I", 8, 7, c);
    }
    {  // testByteBufferFast(): BE & LE relative + unaligned indexed getInt/putInt/getLong/putLong/getDouble/putDouble + underflow check.
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      // ByteBuffer bb = ByteBuffer.allocate(32); (default BIG_ENDIAN)
      c.put({0x10, 32});
      c.op2u1(0xb8, mBbAlloc, 0x4b);
      // bb.putInt(0x12345678).putLong(0x0102030405060708L); bb.putDouble(13, 42.25); bb.flip();
      c.u1op(0x2a, 0x13, cHexInt);
      c.iv(mBbPutI);
      c.op2(0x14, cBigLong);
      c.iv(mBbPutL);
      c.put({0x57, 0x2a, 0x10, 13});
      c.op2(0x14, cDblVal);
      c.iv(mBbPutD);
      c.put({0x57, 0x2a, 0x10, 21});
      c.iv(mBbPos);
      c.op2u1(0xb6, mBbFlip, 0x57);
      // int a = bb.getInt(); long b = bb.getLong(); int d = (int)bb.getDouble(13);
      c.u1op(0x2a, 0xb6, mBbGetI);
      c.put({0x3c, 0x2a});
      c.iv(mBbGetL);
      c.put({0x41, 0x2a, 0x10, 13});
      c.iv(mBbGetD);
      c.put({0x8e, 0x36, 4});
      // Switch to LITTLE_ENDIAN, write unaligned at index 1, read back via getInt(1) and BE getInt(1) byte-swap!
      c.u1op(0x2a, 0xb2, fBoLe);
      c.iv(mBbOrder);
      c.u1op(0x04, 0x13, cHexInt);
      c.iv(mBbPutIAt);
      c.put({0x57, 0x2a, 0x04});
      c.iv(mBbGetIAt);
      c.put({0x36, 5});  // loc5 = 0x12345678
      c.u1op(0x2a, 0xb2, fBoBe);
      c.iv(mBbOrder);
      c.u1op(0x04, 0xb6, mBbGetIAt);
      c.put({0x36, 6});  // loc6 = 0x78563412 (bswapped!)
      // Trigger BufferUnderflowException on bb.position(20).getInt() inside try/catch -> +7
      c.put({0x03, 0x36, 7});
      uint16_t t0 = (uint16_t)c.b.size();
      c.put({0x2a, 0x10, 20});
      c.iv(mBbPos);
      c.op2u1(0xb6, mBbGetI, 0x57);
      uint16_t e0 = (uint16_t)c.b.size();
      size_t brOk = c.br(0xa7);
      uint16_t h0 = (uint16_t)c.b.size();
      c.put({0x57, 0x10, 7, 0x36, 7});
      c.patchBrHere(brOk);
      ex.push_back({t0, e0, h0, cUflow});
      // Combine: (a == 0x12345678 ? 100 : 0) + (b == 0x0102030405060708L ? 200 : 0) + d(=42)
      //        + (loc5 == 0x12345678 ? 300 : 0) + (loc6 == 0x78563412 ? 400 : 0) + loc7(=7) = 1049
      c.put({0x15, 4, 0x15, 7, 0x60});
      c.u1op(0x1b, 0x13, cHexInt);
      size_t b1 = c.br(0xa0);
      c.put({0x10, 100, 0x60});
      c.patchBrHere(b1);
      c.u1op(0x20, 0x14, cBigLong);
      c.u1(0x94);
      size_t b2 = c.br(0x9a);
      c.put({0x11, 0, 200, 0x60});
      c.patchBrHere(b2);
      c.put({0x15, 5});
      c.ldc(cHexInt);
      size_t b3 = c.br(0xa0);
      c.put({0x11, 1, 44, 0x60});
      c.patchBrHere(b3);
      c.put({0x15, 6});
      c.ldc(cw.addInt(0x78563412));
      size_t b4 = c.br(0xa0);
      c.put({0x11, 1, 144, 0x60});
      c.patchBrHere(b4);
      c.u1(0xac);
      cw.addMethod(0x0009, "testByteBufferFast", "()I", 8, 8, std::move(c.b), std::move(ex));
    }

    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL GapRound3Test load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    JClass* tc = rt.findClass("GapRound3Test");
    // Expected for testLambdaAndMap:
    // fB accumulates +10 for i=0..15 (16 new keys -> 10,20,...,160; sum=1360) and +1 for i=16..39 (24 dups -> 161..184; sum=4140) => 5500
    // + 1000 (radix sort) + 16 (map.size) + 16 (set.size) + key 200 value (3 hits: 0->6->24->78) = 6610
    if (!runInterpAndJit(rt, tc, "testLambdaAndMap", "()I", 6610))
      return 1;
    if (!runInterpAndJit(rt, tc, "testByteBufferFast", "()I", 1049))
      return 1;
    gHeap.freeAll();
  }

  // Test 7: Lua Round 3 JIT ports (shortSubstrCache + GC invalidation, inline String.equals / HashMap<String,V> probe-0 + collisions,
  //         2-way counted-loop unswitching, 4-byte LE/BE byte[] fusion + OOB, non-escaping small-object scalarization, ref-free GC mark skip).
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);

    // 7a. Interface OpIface + 2 concrete implementations (OpAdd3, OpMul2) for counted-loop unswitching.
    {
      ClassWriter cw("OpIface", "java/lang/Object", 0x0601);
      cw.addMethod(0x0401, "apply", "(I)I", 0, 0, {});
      if (!cw.loadInto(rt))
        return fprintf(stderr, "FAIL OpIface load\n"), 1;
    }
    auto makeOpImpl = [&](const char* name, uint8_t arithOp, uint8_t kOp) {
      ClassWriter cw(name, "java/lang/Object", 0x0021);
      cw.ifaces.push_back(cw.addClass("OpIface"));
      uint16_t mObjInit = cw.m("java/lang/Object.<init>:()V");
      ByteBuf ci;
      ci.u1op(0x2a, 0xb7, mObjInit);
      ci.u1(0xb1);
      cw.addMethod(0x0001, "<init>", "()V", 2, 1, ci);
      ByteBuf ca;
      ca.put({0x1b, kOp, arithOp, 0xac});  // return x <op> k;
      cw.addMethod(0x0001, "apply", "(I)I", 2, 2, ca);
      return cw.finish();
    };
    auto bOp1 = makeOpImpl("OpAdd3", 0x60, 0x06);  // x + 3
    auto bOp2 = makeOpImpl("OpMul2", 0x68, 0x05);  // x * 2
    if (!rt.loadBytes(bOp1.data(), bOp1.size()) || !rt.loadBytes(bOp2.data(), bOp2.size()))
      return fprintf(stderr, "FAIL OpImpl load\n"), 1;

    // 7b. Ref-free small value class Val2(int x, int y) for scalarization & ref-free GC mark skip.
    {
      ClassWriter cw("Val2", "java/lang/Object", 0x0021);
      cw.addField(0x0001, "x", "I");
      cw.addField(0x0001, "y", "I");
      uint16_t mObjInit = cw.m("java/lang/Object.<init>:()V");
      uint16_t fX = cw.f("Val2.x:I");
      uint16_t fY = cw.f("Val2.y:I");
      ByteBuf ci;
      ci.u1op(0x2a, 0xb7, mObjInit);
      ci.put({0x2a, 0x1b});
      ci.pf(fX);
      ci.put({0x2a, 0x1c});
      ci.op2u1(0xb5, fY, 0xb1);
      cw.addMethod(0x0001, "<init>", "(II)V", 3, 3, ci);
      if (!cw.loadInto(rt))
        return fprintf(stderr, "FAIL Val2 load\n"), 1;
    }

    // 7c. Ref-bearing binary tree node Node2(Node2 a, Node2 b, int v) for GC tail-chaining.
    {
      ClassWriter cw("Node2", "java/lang/Object", 0x0021);
      cw.addField(0x0001, "a", "LNode2;");
      cw.addField(0x0001, "b", "LNode2;");
      cw.addField(0x0001, "v", "I");
      uint16_t mObjInit = cw.m("java/lang/Object.<init>:()V");
      uint16_t fA = cw.f("Node2.a:LNode2;");
      uint16_t fB = cw.f("Node2.b:LNode2;");
      uint16_t fV = cw.f("Node2.v:I");
      ByteBuf ci;
      ci.u1op(0x2a, 0xb7, mObjInit);
      ci.put({0x2a, 0x2b});
      ci.pf(fA);
      ci.put({0x2a, 0x2c});
      ci.pf(fB);
      ci.put({0x2a, 0x1d});
      ci.op2u1(0xb5, fV, 0xb1);
      cw.addMethod(0x0001, "<init>", "(LNode2;LNode2;I)V", 3, 4, std::move(ci.b));
      if (!cw.loadInto(rt))
        return fprintf(stderr, "FAIL Node2 load\n"), 1;
    }

    // 7c2. PromoBody (double x, vx) for inner-loop invariant-object field promotion soundness test.
    {
      ClassWriter cw("PromoBody");
      cw.addField(0x0001, "x", "D");
      cw.addField(0x0001, "vx", "D");
      uint16_t mObj = cw.m("java/lang/Object.<init>:()V");
      uint16_t fX = cw.f("PromoBody.x:D"), fVx = cw.f("PromoBody.vx:D");
      ByteBuf ci;
      ci.u1op(0x2a, 0xb7, mObj);
      ci.put({0x2a, 0x27});
      ci.pf(fX);
      ci.put({0x2a, 0x29});
      ci.op2u1(0xb5, fVx, 0xb1);
      cw.addMethod(0x0001, "<init>", "(DD)V", 3, 5, ci);
      if (!cw.loadInto(rt))
        return fprintf(stderr, "FAIL PromoBody load\n"), 1;
    }

    // 7d. Driver class LuaR3PortTest exercising all 5 ported optimizations.
    ClassWriter cw("LuaR3PortTest");
    uint16_t cHm = cw.addClass("java/util/HashMap");
    uint16_t cHs = cw.addClass("java/util/HashSet");
    uint16_t cStr = cw.addClass("java/lang/String");
    uint16_t cVal2 = cw.addClass("Val2");
    uint16_t cNode2 = cw.addClass("Node2");
    uint16_t cPromo = cw.addClass("PromoBody");
    uint16_t mPromoInit = cw.m("PromoBody.<init>:(DD)V");
    uint16_t fPromoX = cw.f("PromoBody.x:D"), fPromoVx = cw.f("PromoBody.vx:D");
    uint16_t mRunPromo = cw.m("LuaR3PortTest.runPromoLoop:([LPromoBody;LPromoBody;I)D");
    uint16_t dTwo = cw.addDouble(2.0);
    uint16_t cOp1 = cw.addClass("OpAdd3");
    uint16_t cOp2 = cw.addClass("OpMul2");
    uint16_t cOob = cw.addClass("java/lang/ArrayIndexOutOfBoundsException");
    uint16_t mHmInit = cw.m("java/util/HashMap.<init>:(I)V");
    uint16_t mHmPut = cw.m("java/util/HashMap.put:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mHmGet = cw.m("java/util/HashMap.get:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mHmGetDef = cw.m("java/util/HashMap.getOrDefault:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mHsInit = cw.m("java/util/HashSet.<init>:()V");
    uint16_t mHsAdd = cw.m("java/util/HashSet.add:(Ljava/lang/Object;)Z");
    uint16_t mHsCont = cw.m("java/util/HashSet.contains:(Ljava/lang/Object;)Z");
    uint16_t mStrSub2 = cw.m("java/lang/String.substring:(II)Ljava/lang/String;");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mStrHash = cw.m("java/lang/String.hashCode:()I");
    uint16_t mStrInitS = cw.m("java/lang/String.<init>:(Ljava/lang/String;)V");
    uint16_t mIntVal = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mIntUnbox = cw.m("java/lang/Integer.intValue:()I");
    uint16_t mSysGc = cw.m("java/lang/System.gc:()V");
    uint16_t mOpApply = cw.im("OpIface.apply:(I)I");
    uint16_t mOp1Init = cw.m("OpAdd3.<init>:()V");
    uint16_t mOp2Init = cw.m("OpMul2.<init>:()V");
    uint16_t mVal2Init = cw.m("Val2.<init>:(II)V");
    uint16_t fVal2X = cw.f("Val2.x:I");
    uint16_t fVal2Y = cw.f("Val2.y:I");
    uint16_t mNode2Init = cw.m("Node2.<init>:(LNode2;LNode2;I)V");
    uint16_t fNode2A = cw.f("Node2.a:LNode2;");
    uint16_t fNode2B = cw.f("Node2.b:LNode2;");
    uint16_t fNode2V = cw.f("Node2.v:I");
    uint16_t mRunLoop = cw.m("LuaR3PortTest.runOpLoop:(LOpIface;I)I");

    uint16_t sDna = cw.addString("ACGTACGTACGTACGTGGTATTTTAATTTATAGTACGTAC");
    uint16_t sAcg = cw.addString("ACG");
    uint16_t sCol1 = cw.addString("Aa");
    uint16_t sCol2 = cw.addString("BB");
    uint16_t sMed = cw.addString("ACGTACGTACGT");         // 12 bytes
    uint16_t sLong = cw.addString("GGTATTTTAATTTATAGT");  // 18 bytes

    {  // static int runOpLoop(OpIface op, int n): counted loop with invariant polymorphic interface receiver!
      ByteBuf c;
      // loc0=op, loc1=n, loc2=sum, loc3=i
      c.put({0x03, 0x3d, 0x03, 0x3e});
      size_t lp = c.b.size();
      c.put({0x1d, 0x1b});
      size_t brEnd = c.br(0xa2);
      c.put({0x1c, 0x2a, 0x1d});
      c.op2(0xb9, mOpApply);
      c.put({0x02, 0x00, 0x60, 0x3d, 0x84, 3, 1});
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(brEnd);
      c.put({0x1c, 0xac});
      cw.addMethod(0x0009, "runOpLoop", "(LOpIface;I)I", 4, 4, std::move(c.b));
    }
    {  // static int testUnswitch(): runOpLoop(new OpAdd3(), 50) + runOpLoop(new OpMul2(), 50)
      // OpAdd3: sum_{0..49}(i+3) = 1225 + 150 = 1375; OpMul2: sum_{0..49}(2i) = 2450; total = 3825
      ByteBuf c;
      c.newObj(cOp1, mOp1Init);
      c.put({0x10, 50});
      c.is(mRunLoop);
      c.newObj(cOp2, mOp2Init);
      c.put({0x10, 50});
      c.is(mRunLoop);
      c.put({0x60, 0xac});
      cw.addMethod(0x0009, "testUnswitch", "()I", 4, 2, c);
    }
    {  // static int testSubstrAndMap(): shortSubstrCache (1..7, 8..16, 17..23, >23) across GC + new String != + HashMap<String,Int> probe-0 + Aa/BB hash collision!
      // loc0=dna, loc1=map, loc2=set, loc3=i, loc4=acc, loc5=sub
      ByteBuf c;
      c.ldc(sDna);
      c.u1op(0x4b, 0xbb, cHm);
      c.put({0x59, 0x10, 32});
      c.op2u1(0xb7, mHmInit, 0x4c);
      c.newObj(cHs, mHsInit);
      c.u1(0x4d);
      c.put({0x03, 0x36, 4});  // acc = 0
      // Loop 2 rounds (round 0 before GC, round 1 after System.gc())!
      c.put({0x03, 0x36, 3});
      size_t lp = c.b.size();
      c.put({0x15, 3, 0x05});
      size_t brEnd = c.br(0xa2);
      // sub = dna.substring(0, 3) ("ACG"); if (sub.equals("ACG")) acc += 10;
      c.put({0x2a, 0x03, 0x06});
      c.iv(mStrSub2);
      c.put({0x3a, 5, 0x19, 5});
      c.ldc(sAcg);
      c.iv(mStrEq);
      size_t b1 = c.br(0x99);
      c.put({0x84, 4, 10});
      c.patchBrHere(b1);
      // sub2 = dna.substring(4, 7) ("ACG"): cached identical & equal, put/get in map + set
      c.put({0x2a, 0x07, 0x10, 7});
      c.iv(mStrSub2);
      c.put({0x3a, 5});
      // int prev = map.getOrDefault(sub, 0); map.put(sub, prev + 1);
      c.put({0x2b, 0x19, 5, 0x03});
      c.is(mIntVal);
      c.iv(mHmGetDef);
      c.iv(mIntUnbox);
      c.put({0x04, 0x60});
      c.is(mIntVal);
      c.put({0x2b, 0x5f, 0x19, 5, 0x5f});
      c.op2u1(0xb6, mHmPut, 0x57);
      // Medium 12-byte substring dna.substring(0, 12) + 18-byte dna.substring(16, 34) in map & equals!
      c.put({0x2a, 0x03, 0x10, 12});
      c.iv(mStrSub2);
      c.put({0x3a, 5, 0x19, 5});
      c.ldc(sMed);
      c.iv(mStrEq);
      size_t b2 = c.br(0x99);
      c.put({0x84, 4, 20});
      c.patchBrHere(b2);
      c.put({0x2c, 0x19, 5});
      c.op2u1(0xb6, mHsAdd, 0x57);
      c.put({0x2a, 0x10, 16, 0x10, 34});
      c.iv(mStrSub2);
      c.put({0x3a, 5, 0x19, 5});
      c.ldc(sLong);
      c.iv(mStrEq);
      size_t b3 = c.br(0x99);
      c.put({0x84, 4, 30});
      c.patchBrHere(b3);
      c.put({0x2b, 0x19, 5, 0x10, 7});
      c.is(mIntVal);
      c.op2u1(0xb6, mHmPut, 0x57);
      // Force GC between rounds to verify shortSubCache sweep invalidation!
      c.is(mSysGc);
      c.put({0x84, 3, 1});
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(brEnd);
      // HashMap String hash collision test: "Aa" and "BB" both have hashCode() == 2112!
      c.u1op(0x2b, 0x13, sCol1);
      c.put({0x10, 11});
      c.is(mIntVal);
      c.iv(mHmPut);
      c.put({0x57, 0x2b});
      c.ldc(sCol2);
      c.put({0x10, 22});
      c.is(mIntVal);
      c.op2u1(0xb6, mHmPut, 0x57);
      // Verify map.get("Aa") == 11, map.get("BB") == 22, map.get("ACG") == 2, set.contains(sMed) == true, new String("ACG") != "ACG"
      c.put({0x15, 4, 0x2b});
      c.ldc(sCol1);
      c.iv(mHmGet);
      c.iv(mIntUnbox);
      c.put({0x60, 0x2b});
      c.ldc(sCol2);
      c.iv(mHmGet);
      c.iv(mIntUnbox);
      c.put({0x60, 0x2b});
      c.ldc(sAcg);
      c.iv(mHmGet);
      c.iv(mIntUnbox);
      c.put({0x60, 0x2b});
      c.ldc(sLong);
      c.iv(mHmGet);
      c.iv(mIntUnbox);
      c.put({0x60, 0x2c});
      c.ldc(sMed);
      c.op2u1(0xb6, mHsCont, 0x60);
      // new String("ACG") != "ACG" && new String("ACG").equals("ACG") -> +100
      c.op2(0xbb, cStr);
      c.u1op(0x59, 0x13, sAcg);
      c.isp(mStrInitS);
      c.put({0x3a, 5, 0x19, 5});
      c.ldc(sAcg);
      size_t bSame = c.br(0xa5);  // if_acmpeq -> skip +100
      c.put({0x19, 5});
      c.ldc(sAcg);
      c.iv(mStrEq);
      size_t bNeq = c.br(0x99);
      c.put({0x10, 100, 0x60});
      c.patchBrHere(bSame);
      c.patchBrHere(bNeq);
      // Verify hashCode of cached short substring matches sAcg.hashCode() -> +50
      c.put({0x2a, 0x03, 0x06});
      c.iv(mStrSub2);
      c.iv(mStrHash);
      c.ldc(sAcg);
      c.iv(mStrHash);
      size_t bHne = c.br(0xa0);
      c.put({0x10, 50, 0x60});
      c.patchBrHere(bHne);
      c.u1(0xac);
      // Expected: acc = 2*(10+20+30)=120 + 11 + 22 + 2 + 7 + 1 + 100 + 50 = 313
      cw.addMethod(0x0009, "testSubstrAndMap", "()I", 6, 6, c);
    }
    {  // static int testByte4Fusion(): tests 4-byte LE, 4-byte BE, omitted-mask MSB, and coalesced OOB throw!
      // loc0=byte[] b, loc1=i, loc2=acc, loc3=oobHit
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      // byte[] b = { 0x01, (byte)0x80, (byte)0xfe, (byte)0x7f, (byte)0xaa, 0x55, 0x00, (byte)0xff }
      c.put({0x10, 8, 0xbc, 8, 0x4b});
      static constexpr int8_t kInitB[8] = {0x01, (int8_t)0x80, (int8_t)0xfe, 0x7f, (int8_t)0xaa, 0x55, 0x00, (int8_t)0xff};
      for (int k = 0; k < 8; k++)
        c.put({0x2a, (uint8_t)(0x10), (uint8_t)k, 0x10, (uint8_t)kInitB[k], 0x54});
      // Loop i = 0, 4: accumulate LE + BE + no-mask-MSB LE
      c.put({0x03, 0x3d, 0x03, 0x3c});  // acc=0, i=0
      size_t lp = c.b.size();
      c.put({0x1b, 0x10, 8});
      size_t brEnd = c.br(0xa2);
      // 1) LE: (b[i] & 0xff) | ((b[i+1] & 0xff) << 8) | ((b[i+2] & 0xff) << 16) | ((b[i+3] & 0xff) << 24)
      c.put({0x2a, 0x1b, 0x33, 0x11, 0, 255, 0x7e});
      c.put({0x2a, 0x1b, 0x04, 0x60, 0x33, 0x11, 0, 255, 0x7e, 0x10, 8, 0x78, 0x80});
      c.put({0x2a, 0x1b, 0x05, 0x60, 0x33, 0x11, 0, 255, 0x7e, 0x10, 16, 0x78, 0x80});
      c.put({0x2a, 0x1b, 0x06, 0x60, 0x33, 0x11, 0, 255, 0x7e, 0x10, 24, 0x78, 0x80});
      // 2) BE: ((b[i] & 0xff) << 24) | ((b[i+1] & 0xff) << 16) | ((b[i+2] & 0xff) << 8) | (b[i+3] & 0xff)
      c.put({0x2a, 0x1b, 0x33, 0x11, 0, 255, 0x7e, 0x10, 24, 0x78});
      c.put({0x2a, 0x1b, 0x04, 0x60, 0x33, 0x11, 0, 255, 0x7e, 0x10, 16, 0x78, 0x80});
      c.put({0x2a, 0x1b, 0x05, 0x60, 0x33, 0x11, 0, 255, 0x7e, 0x10, 8, 0x78, 0x80});
      c.put({0x2a, 0x1b, 0x06, 0x60, 0x33, 0x11, 0, 255, 0x7e, 0x80});
      c.u1(0x82);  // xor LE ^ BE
      // 3) Unmasked MSB LE: (b[i+3] << 24) | ((b[i+2] & 0xff) << 16) | ((b[i+1] & 0xff) << 8) | (b[i] & 0xff)
      c.put({0x2a, 0x1b, 0x06, 0x60, 0x33, 0x10, 24, 0x78});
      c.put({0x2a, 0x1b, 0x05, 0x60, 0x33, 0x11, 0, 255, 0x7e, 0x10, 16, 0x78, 0x80});
      c.put({0x2a, 0x1b, 0x04, 0x60, 0x33, 0x11, 0, 255, 0x7e, 0x10, 8, 0x78, 0x80});
      c.put({0x2a, 0x1b, 0x33, 0x11, 0, 255, 0x7e, 0x80});
      c.put({0x60, 0x1c, 0x60, 0x3d});  // acc += (LE ^ BE) + LE2
      c.put({0x84, 1, 4});
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(brEnd);
      // Coalesced OOB check at i = 6 (b.length == 8, i+3 == 9 >= 8 -> must throw ArrayIndexOutOfBoundsException!)
      c.put({0x03, 0x3e, 0x10, 6, 0x3c});
      uint16_t t0 = (uint16_t)c.b.size();
      c.put({0x2a, 0x1b, 0x33, 0x11, 0, 255, 0x7e});
      c.put({0x2a, 0x1b, 0x04, 0x60, 0x33, 0x11, 0, 255, 0x7e, 0x10, 8, 0x78, 0x80});
      c.put({0x2a, 0x1b, 0x05, 0x60, 0x33, 0x11, 0, 255, 0x7e, 0x10, 16, 0x78, 0x80});
      c.put({0x2a, 0x1b, 0x06, 0x60, 0x33, 0x11, 0, 255, 0x7e, 0x10, 24, 0x78, 0x80});
      c.u1(0x57);
      uint16_t e0 = (uint16_t)c.b.size();
      size_t brOk = c.br(0xa7);
      uint16_t h0 = (uint16_t)c.b.size();
      c.put({0x57, 0x10, 77, 0x3e});
      c.patchBrHere(brOk);
      ex.push_back({t0, e0, h0, cOob});
      c.put({0x1c, 0x1d, 0x60, 0xac});
      cw.addMethod(0x0009, "testByte4Fusion", "()I", 6, 4, std::move(c.b), std::move(ex));
    }
    {  // static int testScalarAndRefFreeGc(): non-escaping Val2 scalarization loop + Node2/Val2/int[] GC stress!
      // loc0=sum, loc1=i, loc2=v (scalarized!), loc3=root, loc4=arr
      ByteBuf c;
      c.put({0x03, 0x3b, 0x03, 0x3c});
      size_t lp = c.b.size();
      c.put({0x1b, 0x10, 100});
      size_t brEnd = c.br(0xa2);
      c.op2(0xbb, cVal2);
      c.put({0x59, 0x1b, 0x1b, 0x06, 0x68});
      c.isp(mVal2Init);
      c.put({0x4d, 0x1a, 0x2c});
      c.gf(fVal2X);
      c.u1op(0x2c, 0xb4, fVal2Y);
      c.put({0x60, 0x60, 0x3b, 0x84, 1, 1});
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(brEnd);
      // Build a small Node2 tree + int[16] + live Val2, run System.gc(), read fields back!
      c.put({0x10, 16, 0xbc, 10, 0x3a, 4, 0x19, 4, 0x05, 0x10, 42, 0x4f});  // arr[2] = 42
      c.op2(0xbb, cNode2);
      c.u1op(0x59, 0xbb, cNode2);
      c.put({0x59, 0x01, 0x01, 0x10, 7});
      c.isp(mNode2Init);
      c.op2(0xbb, cNode2);
      c.put({0x59, 0x01, 0x01, 0x10, 9});
      c.isp(mNode2Init);
      c.put({0x10, 11});
      c.isp(mNode2Init);
      c.u1op(0x4e, 0xb8, mSysGc);
      // sum = sum_{0..99}(4*i) = 19800 + root.v(11) + root.a.v(7) + root.b.v(9) + arr[2](42) = 19869
      c.put({0x1a, 0x2d});
      c.gf(fNode2V);
      c.put({0x60, 0x2d});
      c.gf(fNode2A);
      c.gf(fNode2V);
      c.put({0x60, 0x2d});
      c.gf(fNode2B);
      c.gf(fNode2V);
      c.put({0x60, 0x19, 4, 0x05, 0x2e, 0x60, 0xac});
      cw.addMethod(0x0009, "testScalarAndRefFreeGc", "()I", 8, 5, c);
    }

    {  // static double runPromoLoop(PromoBody[] arr, PromoBody bi, int n):
       // double bx = bi.x; for (int j = 0; j < n; j++) { PromoBody bj = arr[j]; double d = bx + bj.x;
       //   bi.vx = bi.vx + d; bj.vx = bj.vx * 2.0 + 1.0; } return bi.vx;
      // loc0=arr, loc1=bi, loc2=n, loc3-4=bx, loc5=j, loc6=bj, loc7-8=d
      ByteBuf c;
      c.u1op(0x2b, 0xb4, fPromoX);
      c.put({0x4a, 0x03, 0x36, 5});  // dstore_3 (bx); j = 0
      size_t lp = c.b.size();
      c.put({0x15, 5, 0x1c});
      size_t brEnd = c.br(0xa2);              // if_icmpge end
      c.put({0x2a, 0x15, 5, 0x32, 0x3a, 6});  // bj = arr[j]
      c.put({0x29, 0x19, 6});
      c.gf(fPromoX);
      c.put({0x63, 0x39, 7});  // d = bx + bj.x
      c.put({0x2b, 0x59});
      c.gf(fPromoVx);
      c.put({0x18, 7, 0x63});
      c.pf(fPromoVx);  // bi.vx = bi.vx + d
      c.put({0x19, 6, 0x59});
      c.gf(fPromoVx);
      c.op2(0x14, dTwo);
      c.put({0x6b, 0x0f, 0x63});
      c.pf(fPromoVx);  // bj.vx = bj.vx * 2.0 + 1.0
      c.put({0x84, 5, 1});
      c.patchBr(c.br(0xa7), lp);
      c.patchBrHere(brEnd);
      c.u1op(0x2b, 0xb4, fPromoVx);
      c.u1(0xaf);
      cw.addMethod(0x0009, "runPromoLoop", "([LPromoBody;LPromoBody;I)D", 8, 9, c);
    }
    {  // static int testFieldPromo(): verifies (1) distinct bi != bj (2-lane vec2 + scalar tail),
      // (2) mid-loop aliasing bi == bj at j=1, AND (3) pair self-aliasing bj0 == bj1 at j=0,1!
      uint16_t d3 = cw.addDouble(3.0), d4 = cw.addDouble(4.0), d5 = cw.addDouble(5.0);
      uint16_t d10 = cw.addDouble(10.0), d20 = cw.addDouble(20.0), d30 = cw.addDouble(30.0);
      ByteBuf c;
      auto mkBody = [&](uint16_t dx, uint16_t dvx) {
        c.op2u1(0xbb, cPromo, 0x59);
        if (dx == 0)
          c.u1(0x0f);  // 1.0
        else
          c.op2(0x14, dx);
        c.op2(0x14, dvx);
        c.isp(mPromoInit);
      };
      // Case 1: distinct arr = { (1,10), (2,20), (3,30) }, bi = (4,5) -> bi.vx=23, sum=21+41+61=123 -> 146
      c.u1op(0x06, 0xbd, cPromo);
      c.put({0x4b, 0x2a, 0x03});  // loc0=arr; arr[0]=...
      mkBody(0, d10);
      c.put({0x53, 0x2a, 0x04});
      mkBody(dTwo, d20);
      c.put({0x53, 0x2a, 0x05});
      mkBody(d3, d30);
      c.u1(0x53);
      mkBody(d4, d5);
      c.put({0x4c, 0x2a, 0x2b, 0x06});  // loc1=bi; call runPromoLoop(arr, bi, 3)
      c.is(mRunPromo);
      c.put({0x2a, 0x03, 0x32});
      c.gf(fPromoVx);
      c.put({0x63, 0x2a, 0x04, 0x32});
      c.gf(fPromoVx);
      c.put({0x63, 0x2a, 0x05, 0x32});
      c.gf(fPromoVx);
      c.put({0x63, 0x8e, 0x11, 0x03, 0xe8, 0x68, 0x3d});  // loc2 = 146 * 1000
      // Case 2: aliasing arr = { (1,10), (2,20), (3,30) }, bi = arr[1] -> 202
      c.u1op(0x06, 0xbd, cPromo);
      c.put({0x4b, 0x2a, 0x03});
      mkBody(0, d10);
      c.put({0x53, 0x2a, 0x04});
      mkBody(dTwo, d20);
      c.put({0x53, 0x2a, 0x05});
      mkBody(d3, d30);
      c.put({0x53, 0x2a, 0x04, 0x32, 0x4c, 0x2a, 0x2b, 0x06});  // bi = arr[1]; call runPromoLoop(arr, bi, 3)
      c.is(mRunPromo);
      c.put({0x2a, 0x03, 0x32});
      c.gf(fPromoVx);
      c.put({0x63, 0x2a, 0x04, 0x32});
      c.gf(fPromoVx);
      c.put({0x63, 0x2a, 0x05, 0x32});
      c.gf(fPromoVx);
      c.put({0x63, 0x8e, 0x1c, 0x60, 0x11, 0x03, 0xe8, 0x68, 0x3d});  // loc2 = 146202 * 1000
      // Case 3: pair self-aliasing arr = { b0, b0, b1 } where b0=(1,10), b1=(3,30), bi=(4,5):
      // j=0: bi.vx=5+1+4=10, b0.vx=10*2+1=21; j=1: bi.vx=10+1+4=15, b0.vx=21*2+1=43; j=2: bi.vx=15+3+4=22, b1.vx=30*2+1=61;
      // bi.vx + b0.vx + b1.vx = 22 + 43 + 61 = 126 -> total = 146202126.
      c.u1op(0x06, 0xbd, cPromo);
      c.put({0x4b, 0x2a, 0x03});
      mkBody(0, d10);
      c.put({0x59, 0x4e, 0x53, 0x2a, 0x04, 0x2d, 0x53, 0x2a, 0x05});  // loc3=b0; arr[0]=b0; arr[1]=b0
      mkBody(d3, d30);
      c.u1(0x53);
      mkBody(d4, d5);
      c.put({0x4c, 0x2a, 0x2b, 0x06});
      c.is(mRunPromo);
      c.put({0x2d});
      c.gf(fPromoVx);
      c.put({0x63, 0x2a, 0x05, 0x32});
      c.gf(fPromoVx);
      c.put({0x63, 0x8e, 0x1c, 0x60, 0xac});
      cw.addMethod(0x0009, "testFieldPromo", "()I", 10, 5, c);
    }

    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL LuaR3PortTest load\n"), 1;
    JClass* cV2 = rt.findClass("Val2");
    JClass* cN2 = rt.findClass("Node2");
    if (!cV2 || !cN2 || cV2->hasRefFields || !cN2->hasRefFields)
      return fprintf(stderr, "FAIL hasRefFields check: Val2=%d Node2=%d\n", cV2 ? cV2->hasRefFields : -1, cN2 ? cN2->hasRefFields : -1), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    if (jit.unswitchLoopCount < 1 || jit.byte4FuseCount < 3 || jit.scalarObjCount < 1 || jit.fieldPromoCount < 1)
      return fprintf(stderr, "FAIL LuaR3PortTest opt counts: unswitch=%u byte4=%u scalar=%u promo=%u\n",
                     jit.unswitchLoopCount, jit.byte4FuseCount, jit.scalarObjCount, jit.fieldPromoCount),
             1;
    JClass* tc = rt.findClass("LuaR3PortTest");
    if (!runInterpAndJit(rt, tc, "testUnswitch", "()I", 3825))
      return 1;
    if (!runInterpAndJit(rt, tc, "testSubstrAndMap", "()I", 313))
      return 1;
    {
      // Verify Byte4Fusion exact match between interpreter and JIT!
      JMethod* m = rt.findMethod(tc, "testByte4Fusion", "()I");
      if (!m || !m->jitFn)
        return fprintf(stderr, "FAIL testByte4Fusion not JITted\n"), 1;
      bool savedJit = rt.jitEnabled;
      rt.jitEnabled = false;
      int32_t iv = interpret(rt, *tc, *m, {}).i();
      rt.jitEnabled = savedJit;
      int32_t jv = (int32_t)((intptr_t (*)())m->jitFn)();
      if (iv != jv)
        return fprintf(stderr, "FAIL testByte4Fusion: interp=%d jit=%d\n", iv, jv), 1;
    }
    if (!runInterpAndJit(rt, tc, "testScalarAndRefFreeGc", "()I", 19869))
      return 1;
    if (!runInterpAndJit(rt, tc, "testFieldPromo", "()I", 146202126))
      return 1;
    gHeap.freeAll();
  }

  return 0;
}

__attribute__((noinline, cold)) static int runJvmCore4Tests(bool verifyIr, bool dumpIr) {

  // C4-1: TreeMap (navigable + custom Comparator), PriorityQueue (heap + remove), ArrayDeque/LinkedList/Stack/Vector/Hashtable,
  //       GC-integrated WeakHashMap, List/Set/Map.of & copyOf + Java 21 Sequenced*, Optional*, StringJoiner, Objects.
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("Core4CollTest", "java/lang/Object");
    uint16_t cTm = cw.addClass("java/util/TreeMap"), cPq = cw.addClass("java/util/PriorityQueue");
    uint16_t cDq = cw.addClass("java/util/ArrayDeque"), cLl = cw.addClass("java/util/LinkedList");
    uint16_t cStk = cw.addClass("java/util/Stack"), cVec = cw.addClass("java/util/Vector");
    uint16_t cHt = cw.addClass("java/util/Hashtable"), cWhm = cw.addClass("java/util/WeakHashMap");
    uint16_t cAl = cw.addClass("java/util/ArrayList"), cLhm = cw.addClass("java/util/LinkedHashMap");
    uint16_t cSj = cw.addClass("java/util/StringJoiner"), cObj = cw.addClass("java/lang/Object");
    uint16_t cUoe = cw.addClass("java/lang/UnsupportedOperationException");
    uint16_t cNsee = cw.addClass("java/util/NoSuchElementException");
    uint16_t cIoobe = cw.addClass("java/lang/IndexOutOfBoundsException");

    uint16_t mObjInit = cw.m("java/lang/Object.<init>:()V");
    uint16_t mIntVal = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mIntUnbox = cw.m("java/lang/Integer.intValue:()I");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mSysGc = cw.m("java/lang/System.gc:()V");
    uint16_t mCmpRev = cw.im("java/util/Comparator.reverseOrder:()Ljava/util/Comparator;");

    // TreeMap
    uint16_t mTmInit = cw.m("java/util/TreeMap.<init>:()V");
    uint16_t mTmInitCmp = cw.m("java/util/TreeMap.<init>:(Ljava/util/Comparator;)V");
    uint16_t mTmPut = cw.m("java/util/TreeMap.put:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mTmFirstK = cw.m("java/util/TreeMap.firstKey:()Ljava/lang/Object;");
    uint16_t mTmLastK = cw.m("java/util/TreeMap.lastKey:()Ljava/lang/Object;");
    uint16_t mTmFloorK = cw.m("java/util/TreeMap.floorKey:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mTmCeilK = cw.m("java/util/TreeMap.ceilingKey:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mTmLowK = cw.m("java/util/TreeMap.lowerKey:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mTmHighK = cw.m("java/util/TreeMap.higherKey:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mTmPollFirst = cw.m("java/util/TreeMap.pollFirstEntry:()Ljava/util/Map$Entry;");
    uint16_t mTmPollLast = cw.m("java/util/TreeMap.pollLastEntry:()Ljava/util/Map$Entry;");
    uint16_t mTmSub = cw.m("java/util/TreeMap.subMap:(Ljava/lang/Object;ZLjava/lang/Object;Z)Ljava/util/NavigableMap;");
    uint16_t mTmHead = cw.m("java/util/TreeMap.headMap:(Ljava/lang/Object;)Ljava/util/SortedMap;");
    uint16_t mTmTail = cw.m("java/util/TreeMap.tailMap:(Ljava/lang/Object;)Ljava/util/SortedMap;");
    uint16_t mTmDesc = cw.m("java/util/TreeMap.descendingMap:()Ljava/util/NavigableMap;");
    uint16_t mTmSize = cw.m("java/util/TreeMap.size:()I");
    uint16_t mMapSize = cw.im("java/util/Map.size:()I");
    uint16_t mNavFirstK = cw.im("java/util/NavigableMap.firstKey:()Ljava/lang/Object;");
    uint16_t mEntKey = cw.im("java/util/Map$Entry.getKey:()Ljava/lang/Object;");
    uint16_t mEntVal = cw.im("java/util/Map$Entry.getValue:()Ljava/lang/Object;");

    // PriorityQueue
    uint16_t mPqInit = cw.m("java/util/PriorityQueue.<init>:()V");
    uint16_t mPqInitCmp = cw.m("java/util/PriorityQueue.<init>:(Ljava/util/Comparator;)V");
    uint16_t mPqOffer = cw.m("java/util/PriorityQueue.offer:(Ljava/lang/Object;)Z");
    uint16_t mPqPoll = cw.m("java/util/PriorityQueue.poll:()Ljava/lang/Object;");
    uint16_t mPqRemObj = cw.m("java/util/PriorityQueue.remove:(Ljava/lang/Object;)Z");
    uint16_t mPqToArr = cw.m("java/util/PriorityQueue.toArray:()[Ljava/lang/Object;");

    // Deque / LinkedList / Stack / Vector / Hashtable / WeakHashMap
    uint16_t mDqInit = cw.m("java/util/ArrayDeque.<init>:()V");
    uint16_t mDqAddF = cw.m("java/util/ArrayDeque.addFirst:(Ljava/lang/Object;)V");
    uint16_t mDqAddL = cw.m("java/util/ArrayDeque.addLast:(Ljava/lang/Object;)V");
    uint16_t mDqDescItr = cw.m("java/util/ArrayDeque.descendingIterator:()Ljava/util/Iterator;");
    uint16_t mItrNext = cw.im("java/util/Iterator.next:()Ljava/lang/Object;");
    uint16_t mLlInit = cw.m("java/util/LinkedList.<init>:()V");
    uint16_t mLlAdd = cw.m("java/util/LinkedList.add:(Ljava/lang/Object;)Z");
    uint16_t mLlIdx = cw.m("java/util/LinkedList.indexOf:(Ljava/lang/Object;)I");
    uint16_t mLlLidx = cw.m("java/util/LinkedList.lastIndexOf:(Ljava/lang/Object;)I");
    uint16_t mStkInit = cw.m("java/util/Stack.<init>:()V");
    uint16_t mStkPush = cw.m("java/util/Stack.push:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mStkPop = cw.m("java/util/Stack.pop:()Ljava/lang/Object;");
    uint16_t mVecInit = cw.m("java/util/Vector.<init>:()V");
    uint16_t mVecAdd = cw.m("java/util/Vector.add:(Ljava/lang/Object;)Z");
    uint16_t mVecFirst = cw.m("java/util/Vector.firstElement:()Ljava/lang/Object;");
    uint16_t mHtInit = cw.m("java/util/Hashtable.<init>:()V");
    uint16_t mHtPut = cw.m("java/util/Hashtable.put:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mHtGet = cw.m("java/util/Hashtable.get:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mWhmInit = cw.m("java/util/WeakHashMap.<init>:()V");
    uint16_t mWhmPut = cw.m("java/util/WeakHashMap.put:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mWhmGet = cw.m("java/util/WeakHashMap.get:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mWhmSize = cw.m("java/util/WeakHashMap.size:()I");
    uint16_t mPutTemp = cw.m("Core4CollTest.putTemp:(Ljava/util/WeakHashMap;)V");

    // Immutable factories & Sequenced*
    uint16_t mAlInit = cw.m("java/util/ArrayList.<init>:()V");
    uint16_t mAlAdd = cw.m("java/util/ArrayList.add:(Ljava/lang/Object;)Z");
    uint16_t mAlAddF = cw.m("java/util/ArrayList.addFirst:(Ljava/lang/Object;)V");
    uint16_t mAlGetF = cw.m("java/util/ArrayList.getFirst:()Ljava/lang/Object;");
    uint16_t mAlGetL = cw.m("java/util/ArrayList.getLast:()Ljava/lang/Object;");
    uint16_t mAlRev = cw.m("java/util/ArrayList.reversed:()Ljava/util/List;");
    uint16_t mListCopyOf = cw.im("java/util/List.copyOf:(Ljava/util/Collection;)Ljava/util/List;");
    uint16_t mListAdd = cw.im("java/util/List.add:(Ljava/lang/Object;)Z");
    uint16_t mListGet = cw.im("java/util/List.get:(I)Ljava/lang/Object;");
    uint16_t mSetCopyOf = cw.im("java/util/Set.copyOf:(Ljava/util/Collection;)Ljava/util/Set;");
    uint16_t mSetSize = cw.im("java/util/Set.size:()I");
    uint16_t mMapCopyOf = cw.im("java/util/Map.copyOf:(Ljava/util/Map;)Ljava/util/Map;");
    uint16_t mLhmInit = cw.m("java/util/LinkedHashMap.<init>:()V");
    uint16_t mLhmPutF = cw.m("java/util/LinkedHashMap.putFirst:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mLhmPutL = cw.m("java/util/LinkedHashMap.putLast:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mLhmFirstE = cw.m("java/util/LinkedHashMap.firstEntry:()Ljava/util/Map$Entry;");
    uint16_t mLhmRev = cw.m("java/util/LinkedHashMap.reversed:()Ljava/util/SequencedMap;");
    uint16_t mSeqFirstE = cw.im("java/util/SequencedMap.firstEntry:()Ljava/util/Map$Entry;");

    // Optional*, StringJoiner, Objects
    uint16_t mOptOf = cw.m("java/util/Optional.of:(Ljava/lang/Object;)Ljava/util/Optional;");
    uint16_t mOptEmp = cw.m("java/util/Optional.empty:()Ljava/util/Optional;");
    uint16_t mOptThrow = cw.m("java/util/Optional.orElseThrow:()Ljava/lang/Object;");
    uint16_t mOptStream = cw.m("java/util/Optional.stream:()Ljava/util/stream/Stream;");
    uint16_t mStreamCnt = cw.im("java/util/stream/Stream.count:()J");
    uint16_t mOptIOf = cw.m("java/util/OptionalInt.of:(I)Ljava/util/OptionalInt;");
    uint16_t mOptIStream = cw.m("java/util/OptionalInt.stream:()Ljava/util/stream/IntStream;");
    uint16_t mIntStrSum = cw.im("java/util/stream/IntStream.sum:()I");
    uint16_t mSjInit3 = cw.m("java/util/StringJoiner.<init>:(Ljava/lang/CharSequence;Ljava/lang/CharSequence;Ljava/lang/CharSequence;)V");
    uint16_t mSjAdd = cw.m("java/util/StringJoiner.add:(Ljava/lang/CharSequence;)Ljava/util/StringJoiner;");
    uint16_t mSjMerge = cw.m("java/util/StringJoiner.merge:(Ljava/util/StringJoiner;)Ljava/util/StringJoiner;");
    uint16_t mSjToStr = cw.m("java/util/StringJoiner.toString:()Ljava/lang/String;");
    uint16_t mObjElse = cw.m("java/util/Objects.requireNonNullElse:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mObjChkIdx = cw.m("java/util/Objects.checkIndex:(II)I");
    uint16_t mObjChkRange = cw.m("java/util/Objects.checkFromToIndex:(III)I");
    uint16_t mObjChkSz = cw.m("java/util/Objects.checkFromIndexSize:(III)I");
    uint16_t mObjDeepEq = cw.m("java/util/Objects.deepEquals:(Ljava/lang/Object;Ljava/lang/Object;)Z");
    uint16_t mObjCmp = cw.m("java/util/Objects.compare:(Ljava/lang/Object;Ljava/lang/Object;Ljava/util/Comparator;)I");

    uint16_t sComma = cw.addString(","), sLb = cw.addString("["), sRb = cw.addString("]");
    uint16_t sA = cw.addString("a"), sB = cw.addString("b"), sC = cw.addString("c"), sExpSj = cw.addString("[a,b,c]");

    {  // putTemp(WeakHashMap): puts a fresh Object() key in its own frame so no C-stack ref survives after return
      ByteBuf c;
      c.u1(0x2a);
      c.newObj(cObj, mObjInit);
      c.put({0x10, 88});
      c.is(mIntVal);
      c.iv(mWhmPut);
      c.put({0x57, 0xb1});
      cw.addMethod(0x0009, "putTemp", "(Ljava/util/WeakHashMap;)V", 6, 1, std::move(c.b));
    }
    {  // testTreeAndPq(): returns bitmask 0x3F (63)
      ByteBuf c;
      // loc0=score, loc1=tm, loc2=tmRev, loc3=pq
      c.put({0x03, 0x3b});
      // tm = {10:100, 20:200, 30:300, 40:400, 50:500}
      c.newObj(cTm, mTmInit);
      c.u1(0x4c);
      for (int k : {30, 10, 50, 20, 40}) {
        c.put({0x2b, 0x10, (uint8_t)k});
        c.is(mIntVal);
        c.put({0x11, (uint8_t)((k * 10) >> 8), (uint8_t)(k * 10)});
        c.is(mIntVal);
        c.op2u1(0xb6, mTmPut, 0x57);
      }
      // bit 1: floorKey(25)==20 && ceilingKey(25)==30 && lowerKey(30)==20 && higherKey(30)==40
      c.put({0x2b, 0x10, 25});
      c.is(mIntVal);
      c.iv(mTmFloorK);
      c.iv(mIntUnbox);
      c.put({0x2b, 0x10, 25});
      c.is(mIntVal);
      c.iv(mTmCeilK);
      c.iv(mIntUnbox);
      c.put({0x60, 0x2b, 0x10, 30});
      c.is(mIntVal);
      c.iv(mTmLowK);
      c.iv(mIntUnbox);
      c.put({0x60, 0x2b, 0x10, 30});
      c.is(mIntVal);
      c.iv(mTmHighK);
      c.iv(mIntUnbox);
      c.put({0x60, 0x10, 110});  // 20+30+20+40 = 110
      c.condBit(0, 0xa0, 1);

      // bit 2: subMap(20,true,40,false).size()==2, headMap(30).size()==2, tailMap(30).size()==3, descendingMap().firstKey()==50
      c.put({0x2b, 0x10, 20});
      c.is(mIntVal);
      c.put({0x04, 0x10, 40});
      c.is(mIntVal);
      c.u1op(0x03, 0xb6, mTmSub);
      c.op2(0xb9, mMapSize);
      c.put({0x01, 0x00});
      c.put({0x2b, 0x10, 30});
      c.is(mIntVal);
      c.iv(mTmHead);
      c.op2(0xb9, mMapSize);
      c.put({0x01, 0x00, 0x60});
      c.put({0x2b, 0x10, 30});
      c.is(mIntVal);
      c.iv(mTmTail);
      c.op2(0xb9, mMapSize);
      c.put({0x01, 0x00, 0x60});
      c.u1op(0x2b, 0xb6, mTmDesc);
      c.op2(0xb9, mNavFirstK);
      c.put({0x01, 0x00});
      c.iv(mIntUnbox);
      c.put({0x60, 0x10, 57});  // 2+2+3+50 = 57
      c.condBit(0, 0xa0, 2);

      // bit 4: pollFirstEntry().getValue()==100 && pollLastEntry().getKey()==50 && size()==3
      c.u1op(0x2b, 0xb6, mTmPollFirst);
      c.op2(0xb9, mEntVal);
      c.put({0x01, 0x00});
      c.iv(mIntUnbox);
      c.u1op(0x2b, 0xb6, mTmPollLast);
      c.op2(0xb9, mEntKey);
      c.put({0x01, 0x00});
      c.iv(mIntUnbox);
      c.put({0x60, 0x2b});
      c.iv(mTmSize);
      c.put({0x60, 0x11, 0, 153});  // 100+50+3 = 153
      c.condBit(0, 0xa0, 4);

      // bit 8: TreeMap with Comparator.reverseOrder(): firstKey()==30, lastKey()==10
      c.op2(0xbb, cTm);
      c.u1op(0x59, 0xb8, mCmpRev);
      c.op2u1(0xb7, mTmInitCmp, 0x4d);
      for (int k : {10, 30, 20}) {
        c.put({0x2c, 0x10, (uint8_t)k});
        c.is(mIntVal);
        c.u1op(0x59, 0xb6, mTmPut);
        c.u1(0x57);
      }
      c.u1op(0x2c, 0xb6, mTmFirstK);
      c.iv(mIntUnbox);
      c.u1op(0x2c, 0xb6, mTmLastK);
      c.iv(mIntUnbox);
      c.put({0x64, 0x10, 20});  // 30 - 10 = 20
      c.condBit(0, 0xa0, 8);

      // bit 16: PriorityQueue min-heap + remove(Object) mid-heap + toArray()
      c.newObj(cPq, mPqInit);
      c.u1(0x4e);
      for (int v : {40, 10, 30, 20, 50}) {
        c.put({0x2d, 0x10, (uint8_t)v});
        c.is(mIntVal);
        c.op2u1(0xb6, mPqOffer, 0x57);
      }
      c.put({0x2d, 0x10, 20});
      c.is(mIntVal);
      c.iv(mPqRemObj);  // removes 20 (true=1)
      c.u1op(0x2d, 0xb6, mPqToArr);
      c.put({0xbe, 0x60});  // + 4
      c.u1op(0x2d, 0xb6, mPqPoll);
      c.iv(mIntUnbox);
      c.put({0x60, 0x2d});
      c.iv(mPqPoll);
      c.iv(mIntUnbox);
      c.put({0x60, 0x10, 45});  // 1 + 4 + 10 + 30 = 45
      c.condBit(0, 0xa0, 16);

      // bit 32: PriorityQueue with Comparator.reverseOrder() -> max-heap
      c.op2(0xbb, cPq);
      c.u1op(0x59, 0xb8, mCmpRev);
      c.op2u1(0xb7, mPqInitCmp, 0x4e);
      for (int v : {5, 99, 42}) {
        c.put({0x2d, 0x10, (uint8_t)v});
        c.is(mIntVal);
        c.op2u1(0xb6, mPqOffer, 0x57);
      }
      c.u1op(0x2d, 0xb6, mPqPoll);
      c.iv(mIntUnbox);
      c.put({0x10, 99});
      c.condBit(0, 0xa0, 32);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testTreeAndPq", "()I", 10, 5, c);
    }
    {  // testDequesWeakSeqOptObj(): returns bitmask 0x7F (127)
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      // loc0=score, loc1=dq/ll/stk, loc2=whm/al/lhm, loc3=keepKey/sj1, loc4=sj2
      c.put({0x03, 0x3b});

      // bit 1: ArrayDeque descendingIterator + LinkedList indexOf/lastIndexOf + Stack/Vector/Hashtable
      c.newObj(cDq, mDqInit);
      c.put({0x4c, 0x2b, 0x10, 20});
      c.is(mIntVal);
      c.iv(mDqAddL);
      c.put({0x2b, 0x10, 10});
      c.is(mIntVal);
      c.iv(mDqAddF);
      c.put({0x2b, 0x10, 30});
      c.is(mIntVal);
      c.iv(mDqAddL);
      c.u1op(0x2b, 0xb6, mDqDescItr);
      c.op2(0xb9, mItrNext);
      c.put({0x01, 0x00});
      c.iv(mIntUnbox);  // 30
      c.newObj(cLl, mLlInit);
      c.u1(0x4c);
      for (int v : {7, 8, 7}) {
        c.put({0x2b, 0x10, (uint8_t)v});
        c.is(mIntVal);
        c.op2u1(0xb6, mLlAdd, 0x57);
      }
      c.put({0x2b, 0x10, 7});
      c.is(mIntVal);
      c.iv(mLlIdx);  // 0
      c.put({0x60, 0x2b, 0x10, 7});
      c.is(mIntVal);
      c.iv(mLlLidx);  // 2
      c.u1(0x60);
      c.newObj(cStk, mStkInit);
      c.put({0x4c, 0x2b, 0x10, 11});
      c.is(mIntVal);
      c.iv(mStkPush);
      c.put({0x57, 0x2b});
      c.iv(mStkPop);
      c.iv(mIntUnbox);  // 11
      c.u1(0x60);
      c.newObj(cVec, mVecInit);
      c.put({0x4c, 0x2b, 0x10, 5});
      c.is(mIntVal);
      c.iv(mVecAdd);
      c.put({0x57, 0x2b});
      c.iv(mVecFirst);
      c.iv(mIntUnbox);  // 5
      c.u1(0x60);
      c.newObj(cHt, mHtInit);
      c.put({0x4c, 0x2b});
      c.ldc(sA);
      c.put({0x10, 4});
      c.is(mIntVal);
      c.iv(mHtPut);
      c.put({0x57, 0x2b});
      c.ldc(sA);
      c.iv(mHtGet);
      c.iv(mIntUnbox);          // 4
      c.put({0x60, 0x10, 52});  // 30 + 0 + 2 + 11 + 5 + 4 = 52
      c.condBit(0, 0xa0, 1);

      // bit 2: WeakHashMap GC sweep! keepKey survives, fresh new Object() key is collected on System.gc()!
      c.newObj(cWhm, mWhmInit);
      c.u1(0x4d);
      c.newObj(cObj, mObjInit);
      c.u1(0x4e);
      // whm.put(keepKey, 77); whm.put(new Object(), 88);
      c.put({0x2c, 0x2d, 0x10, 77});
      c.is(mIntVal);
      c.op2u1(0xb6, mWhmPut, 0x57);
      c.u1op(0x2c, 0xb8, mPutTemp);
      c.is(mSysGc);
      // Verify whm.size() == 1 && whm.get(keepKey) == 77
      c.u1op(0x2c, 0xb6, mWhmSize);
      c.put({0x2c, 0x2d});
      c.iv(mWhmGet);
      c.iv(mIntUnbox);
      c.put({0x60, 0x10, 78});  // 1 + 77 = 78
      c.condBit(0, 0xa0, 2);

      // bit 4: List.copyOf (unmodifiable UOE) + Set.copyOf + Map.copyOf
      c.newObj(cAl, mAlInit);
      c.u1(0x4d);
      for (int v : {10, 20, 10}) {
        c.put({0x2c, 0x10, (uint8_t)v});
        c.is(mIntVal);
        c.op2u1(0xb6, mAlAdd, 0x57);
      }
      c.u1op(0x2c, 0xb8, mListCopyOf);
      c.u1(0x4c);  // loc1 = immutable copy
      uint16_t t0 = (uint16_t)c.b.size();
      c.put({0x2b, 0x10, 30});
      c.is(mIntVal);
      c.op2(0xb9, mListAdd);
      c.put({0x02, 0x00, 0x57, 0x03});
      size_t j0 = c.br(0xa7);
      uint16_t e0 = (uint16_t)c.b.size();
      uint16_t h0 = (uint16_t)c.b.size();
      c.put({0x57, 0x04});  // caught UOE -> 1
      c.patchBrHere(j0);
      ex.push_back({t0, e0, h0, cUoe});
      // + Set.copyOf(al).size() (2) + Map.copyOf(ht).size() (1)
      c.u1op(0x2c, 0xb8, mSetCopyOf);
      c.op2(0xb9, mSetSize);
      c.put({0x01, 0x00, 0x60});
      c.newObj(cHt, mHtInit);
      c.u1op(0x59, 0x13, sA);
      c.ldc(sB);
      c.iv(mHtPut);
      c.u1op(0x57, 0xb8, mMapCopyOf);
      c.op2(0xb9, mMapSize);
      c.put({0x01, 0x00, 0x60, 0x07});  // 1 + 2 + 1 = 4
      c.condBit(0, 0xa0, 4);

      // bit 8: Java 21 SequencedCollection (addFirst/getFirst/getLast/reversed) + SequencedMap (putFirst/putLast/firstEntry/reversed)
      c.put({0x2c, 0x10, 99});
      c.is(mIntVal);
      c.iv(mAlAddF);
      c.u1op(0x2c, 0xb6, mAlGetF);
      c.iv(mIntUnbox);  // 99
      c.u1op(0x2c, 0xb6, mAlGetL);
      c.iv(mIntUnbox);  // 10
      c.put({0x60, 0x2c});
      c.iv(mAlRev);
      c.u1op(0x03, 0xb9, mListGet);
      c.put({0x02, 0x00});
      c.iv(mIntUnbox);  // 10
      c.u1(0x60);
      c.newObj(cLhm, mLhmInit);
      c.put({0x4d, 0x2c, 0x10, 1});
      c.is(mIntVal);
      c.put({0x10, 10});
      c.is(mIntVal);
      c.iv(mLhmPutL);
      c.put({0x57, 0x2c, 0x10, 2});
      c.is(mIntVal);
      c.put({0x10, 20});
      c.is(mIntVal);
      c.iv(mLhmPutF);
      c.put({0x57, 0x2c});
      c.iv(mLhmFirstE);
      c.op2(0xb9, mEntVal);
      c.put({0x01, 0x00});
      c.iv(mIntUnbox);  // 20
      c.put({0x60, 0x2c});
      c.iv(mLhmRev);
      c.op2(0xb9, mSeqFirstE);
      c.put({0x01, 0x00});
      c.op2(0xb9, mEntVal);
      c.put({0x01, 0x00});
      c.iv(mIntUnbox);              // 10
      c.put({0x60, 0x11, 0, 149});  // 99 + 10 + 10 + 20 + 10 = 149
      c.condBit(0, 0xa0, 8);

      // bit 16: Optional.stream + Optional.orElseThrow(NSEE) + OptionalInt.stream().sum()
      c.ldc(sA);
      c.is(mOptOf);
      c.iv(mOptStream);
      c.op2(0xb9, mStreamCnt);
      c.put({0x01, 0x00, 0x88});  // 1
      c.put({0x10, 41});
      c.is(mOptIOf);
      c.iv(mOptIStream);
      c.op2(0xb9, mIntStrSum);
      c.put({0x01, 0x00, 0x60, 0x36, 5});  // loc5 = 42
      uint16_t t1 = (uint16_t)c.b.size();
      c.is(mOptEmp);
      c.iv(mOptThrow);
      c.put({0x57, 0x03});
      size_t j1 = c.br(0xa7);
      uint16_t e1 = (uint16_t)c.b.size();
      uint16_t h1 = (uint16_t)c.b.size();
      c.put({0x57, 0x04});  // caught NSEE -> 1
      c.patchBrHere(j1);
      ex.push_back({t1, e1, h1, cNsee});
      c.put({0x15, 5, 0x60, 0x10, 43});
      c.condBit(0, 0xa0, 16);

      // bit 32: StringJoiner add + merge + toString == "[a,b,c]"
      c.op2(0xbb, cSj);
      c.u1op(0x59, 0x13, sComma);
      c.ldc(sLb);
      c.ldc(sRb);
      c.isp(mSjInit3);
      c.ldc(sA);
      c.iv(mSjAdd);
      c.ldc(sB);
      c.iv(mSjAdd);
      c.u1op(0x4e, 0xbb, cSj);
      c.u1op(0x59, 0x13, sComma);
      c.ldc(sLb);
      c.ldc(sRb);
      c.isp(mSjInit3);
      c.ldc(sC);
      c.iv(mSjAdd);
      c.put({0x3a, 4, 0x2d, 0x19, 4});
      c.iv(mSjMerge);
      c.iv(mSjToStr);
      c.ldc(sExpSj);
      c.iv(mStrEq);
      c.condBit(0, 0x99, 32);

      // bit 64: Objects.requireNonNullElse + checkIndex + checkFromToIndex + checkFromIndexSize + deepEquals + compare
      c.u1op(0x01, 0x13, sA);
      c.is(mObjElse);
      c.ldc(sA);
      c.iv(mStrEq);  // 1
      c.put({0x05, 0x08});
      c.is(mObjChkIdx);  // 2
      c.put({0x60, 0x04, 0x06, 0x08});
      c.is(mObjChkRange);  // 1
      c.put({0x60, 0x05, 0x05, 0x08});
      c.is(mObjChkSz);  // 2
      c.u1(0x60);
      // deepEquals(new int[]{1,2}, new int[]{1,2}) -> 1
      c.put({0x05, 0xbc, 10, 0x59, 0x03, 0x04, 0x4f, 0x59, 0x04, 0x05, 0x4f});
      c.put({0x05, 0xbc, 10, 0x59, 0x03, 0x04, 0x4f, 0x59, 0x04, 0x05, 0x4f});
      c.op2u1(0xb8, mObjDeepEq, 0x60);
      // Objects.compare(10, 20, reverseOrder()) -> +1
      c.put({0x10, 10});
      c.is(mIntVal);
      c.put({0x10, 20});
      c.is(mIntVal);
      c.is(mCmpRev);
      c.is(mObjCmp);
      c.put({0x60, 0x36, 5});  // loc5 = 8
      // Objects.checkIndex(5, 5) throws IOOBE -> +1
      uint16_t t2 = (uint16_t)c.b.size();
      c.put({0x08, 0x08});
      c.is(mObjChkIdx);
      c.put({0x57, 0x03});
      size_t j2 = c.br(0xa7);
      uint16_t e2 = (uint16_t)c.b.size();
      uint16_t h2 = (uint16_t)c.b.size();
      c.put({0x57, 0x04});
      c.patchBrHere(j2);
      ex.push_back({t2, e2, h2, cIoobe});
      c.put({0x15, 5, 0x60, 0x10, 9});  // 1+2+1+2+1+1+1 = 9
      c.condBit(0, 0xa0, 64);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testDequesWeakSeqOptObj", "()I", 10, 6, std::move(c.b), std::move(ex));
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL Core4CollTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    JClass* tc = rt.findClass("Core4CollTest");
    if (!runInterpAndJit(rt, tc, "testTreeAndPq", "()I", 63))
      return 1;
    if (!runInterpAndJit(rt, tc, "testDequesWeakSeqOptObj", "()I", 127))
      return 1;
    gHeap.freeAll();
  }

  // C4-2: Math/StrictMath exact/clamp/ulp/nextUp/scalb/getExponent, Integer/Long/Short/Byte unsigned & bit ops,
  //       Character Unicode & surrogates, java.time (ZoneId/ZoneOffset/OffsetDateTime/ZonedDateTime/Month/Year/YearMonth/MonthDay/Clock/ChronoUnit).
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("Core4LangTimeTest", "java/lang/Object");
    uint16_t cArith = cw.addClass("java/lang/ArithmeticException");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    // Math
    uint16_t mAddEx = cw.m("java/lang/Math.addExact:(II)I");
    uint16_t mSubEx = cw.m("java/lang/Math.subtractExact:(II)I");
    uint16_t mMulEx = cw.m("java/lang/Math.multiplyExact:(II)I");
    uint16_t mNegEx = cw.m("java/lang/Math.negateExact:(I)I");
    uint16_t mToIntEx = cw.m("java/lang/Math.toIntExact:(J)I");
    uint16_t mCeilDiv = cw.m("java/lang/Math.ceilDiv:(II)I");
    uint16_t mCeilMod = cw.m("java/lang/Math.ceilMod:(II)I");
    uint16_t mClampI = cw.m("java/lang/Math.clamp:(JII)I");
    uint16_t mScalb = cw.m("java/lang/Math.scalb:(DI)D");
    uint16_t mGetExp = cw.m("java/lang/Math.getExponent:(D)I");
    uint16_t mNextUp = cw.m("java/lang/Math.nextUp:(D)D");
    uint16_t mNextDn = cw.m("java/lang/Math.nextDown:(D)D");
    uint16_t mUlp = cw.m("java/lang/Math.ulp:(D)D");
    // Integer / Long / Short / Byte
    uint16_t mICmpU = cw.m("java/lang/Integer.compareUnsigned:(II)I");
    uint16_t mIDivU = cw.m("java/lang/Integer.divideUnsigned:(II)I");
    uint16_t mIRemU = cw.m("java/lang/Integer.remainderUnsigned:(II)I");
    uint16_t mIParseU = cw.m("java/lang/Integer.parseUnsignedInt:(Ljava/lang/String;)I");
    uint16_t mIToHex = cw.m("java/lang/Integer.toHexString:(I)Ljava/lang/String;");
    uint16_t mIToBin = cw.m("java/lang/Integer.toBinaryString:(I)Ljava/lang/String;");
    uint16_t mIBitCnt = cw.m("java/lang/Integer.bitCount:(I)I");
    uint16_t mINlz = cw.m("java/lang/Integer.numberOfLeadingZeros:(I)I");
    uint16_t mINtz = cw.m("java/lang/Integer.numberOfTrailingZeros:(I)I");
    uint16_t mIHob = cw.m("java/lang/Integer.highestOneBit:(I)I");
    uint16_t mILob = cw.m("java/lang/Integer.lowestOneBit:(I)I");
    uint16_t mIRotL = cw.m("java/lang/Integer.rotateLeft:(II)I");
    uint16_t mIRevB = cw.m("java/lang/Integer.reverseBytes:(I)I");
    uint16_t mIParseRad = cw.m("java/lang/Integer.parseInt:(Ljava/lang/String;I)I");
    uint16_t mLBitCnt = cw.m("java/lang/Long.bitCount:(J)I");
    uint16_t mLRevB = cw.m("java/lang/Long.reverseBytes:(J)J");
    uint16_t mBToUI = cw.m("java/lang/Byte.toUnsignedInt:(B)I");
    uint16_t mSRevB = cw.m("java/lang/Short.reverseBytes:(S)S");
    // Character
    uint16_t mChToChars = cw.m("java/lang/Character.toChars:(I)[C");
    uint16_t mChIsPair = cw.m("java/lang/Character.isSurrogatePair:(CC)Z");
    uint16_t mChToCp = cw.m("java/lang/Character.toCodePoint:(CC)I");
    uint16_t mChCpAt = cw.m("java/lang/Character.codePointAt:([CI)I");
    uint16_t mChDig = cw.m("java/lang/Character.digit:(CI)I");
    uint16_t mChForDig = cw.m("java/lang/Character.forDigit:(II)C");
    uint16_t mChUpper = cw.m("java/lang/Character.toUpperCase:(C)C");
    // java.time
    uint16_t mZidOf = cw.m("java/time/ZoneId.of:(Ljava/lang/String;)Ljava/time/ZoneId;");
    uint16_t mZoffOfH = cw.m("java/time/ZoneOffset.ofHours:(I)Ljava/time/ZoneOffset;");
    uint16_t mZoffSec = cw.m("java/time/ZoneOffset.getTotalSeconds:()I");
    uint16_t fZoffUtc = cw.f("java/time/ZoneOffset.UTC:Ljava/time/ZoneOffset;");
    uint16_t mOdtParse = cw.m("java/time/OffsetDateTime.parse:(Ljava/lang/CharSequence;)Ljava/time/OffsetDateTime;");
    uint16_t mOdtWith = cw.m("java/time/OffsetDateTime.withOffsetSameInstant:(Ljava/time/ZoneOffset;)Ljava/time/OffsetDateTime;");
    uint16_t mOdtHour = cw.m("java/time/OffsetDateTime.getHour:()I");
    uint16_t mOdtToInst = cw.m("java/time/OffsetDateTime.toInstant:()Ljava/time/Instant;");
    uint16_t mInstAtZ = cw.m("java/time/Instant.atZone:(Ljava/time/ZoneId;)Ljava/time/ZonedDateTime;");
    uint16_t mZdtHour = cw.m("java/time/ZonedDateTime.getHour:()I");
    uint16_t mMonthOf = cw.m("java/time/Month.of:(I)Ljava/time/Month;");
    uint16_t mMonthLen = cw.m("java/time/Month.length:(Z)I");
    uint16_t mYearOf = cw.m("java/time/Year.of:(I)Ljava/time/Year;");
    uint16_t mYearLeap = cw.m("java/time/Year.isLeap:()Z");
    uint16_t mYmOf = cw.m("java/time/YearMonth.of:(II)Ljava/time/YearMonth;");
    uint16_t mYmLen = cw.m("java/time/YearMonth.lengthOfMonth:()I");
    uint16_t mMdOf = cw.m("java/time/MonthDay.of:(II)Ljava/time/MonthDay;");
    uint16_t mMdValid = cw.m("java/time/MonthDay.isValidYear:(I)Z");
    uint16_t mClkFix = cw.m("java/time/Clock.fixed:(Ljava/time/Instant;Ljava/time/ZoneId;)Ljava/time/Clock;");
    uint16_t mClkMs = cw.m("java/time/Clock.millis:()J");
    uint16_t mInstEpS = cw.m("java/time/Instant.ofEpochSecond:(J)Ljava/time/Instant;");
    uint16_t mLdOf = cw.m("java/time/LocalDate.of:(III)Ljava/time/LocalDate;");
    uint16_t fCuDays = cw.f("java/time/temporal/ChronoUnit.DAYS:Ljava/time/temporal/ChronoUnit;");
    uint16_t fCuMonths = cw.f("java/time/temporal/ChronoUnit.MONTHS:Ljava/time/temporal/ChronoUnit;");
    uint16_t mCuBetw = cw.m("java/time/temporal/ChronoUnit.between:(Ljava/time/temporal/Temporal;Ljava/time/temporal/Temporal;)J");

    uint16_t iMax = cw.addInt(INT32_MAX), iMin = cw.addInt(INT32_MIN), iBigHex = cw.addInt(0x12345678), iSwapped = cw.addInt(0x78563412);
    uint16_t iEmoji = cw.addInt(0x1F600);
    uint16_t lOver = cw.addLong((int64_t)INT32_MAX + 1LL), lPat = cw.addLong(0x0102030405060708LL), lRev = cw.addLong(0x0807060504030201LL);
    uint16_t lEpoch = cw.addLong(1700000000LL);
    uint16_t dThree = cw.addDouble(3.0), dTwelve = cw.addDouble(12.0), dEight = cw.addDouble(8.0);
    uint16_t sU32 = cw.addString("3000000000"), sFf = cw.addString("ff"), sBin10 = cw.addString("1010");
    uint16_t sOdt = cw.addString("2024-06-15T10:30:00+02:00"), sTokyo = cw.addString("Asia/Tokyo");

    {  // testAll(): returns bitmask 0x3F (63)
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      c.put({0x03, 0x3b});

      // bit 1: Math exact overflow catches (addExact, subtractExact, multiplyExact, negateExact, toIntExact)
      c.put({0x03, 0x3c});  // loc1 = 0
      auto addOvCatch = [&](auto emitBody) {
        uint16_t ts = (uint16_t)c.b.size();
        emitBody();
        c.put({0x57, 0x03});
        size_t jmp = c.br(0xa7);
        uint16_t te = (uint16_t)c.b.size();
        uint16_t th = (uint16_t)c.b.size();
        c.put({0x57, 0x04});
        c.patchBrHere(jmp);
        ex.push_back({ts, te, th, cArith});
        c.put({0x1b, 0x60, 0x3c});  // loc1 += caught
      };
      addOvCatch([&] { c.ldc(iMax); c.u1(0x04); c.is(mAddEx); });
      addOvCatch([&] { c.ldc(iMin); c.u1(0x04); c.is(mSubEx); });
      addOvCatch([&] { c.ldc(iMax); c.u1(0x05); c.is(mMulEx); });
      addOvCatch([&] { c.ldc(iMin); c.is(mNegEx); });
      addOvCatch([&] { c.op2(0x14, lOver); c.is(mToIntEx); });
      c.put({0x1b, 0x08});  // 5 caught
      c.condBit(0, 0xa0, 1);

      // bit 2: Math ceilDiv/ceilMod/clamp/scalb/getExponent/nextUp/nextDown/ulp
      c.put({0x10, 7, 0x06});
      c.is(mCeilDiv);  // 3
      c.put({0x10, 7, 0x06});
      c.is(mCeilMod);  // -2
      c.put({0x60, 0x10, 50, 0x85, 0x03, 0x10, 10});
      c.is(mClampI);  // 10
      c.u1op(0x60, 0x14, dThree);
      c.u1op(0x05, 0xb8, mScalb);    // 12.0
      c.op2u1(0x14, dTwelve, 0x97);  // dcmpl == 0
      size_t okScalb = c.br(0x9a);
      c.put({0x04, 0x60});
      c.patchBrHere(okScalb);
      c.op2(0x14, dEight);
      c.is(mGetExp);  // 3
      c.u1(0x60);
      // nextDown(nextUp(3.0)) == 3.0 && ulp(3.0) > 0.0
      c.op2(0x14, dThree);
      c.is(mNextUp);
      c.is(mNextDn);
      c.op2u1(0x14, dThree, 0x97);
      size_t okNext = c.br(0x9a);
      c.put({0x04, 0x60});
      c.patchBrHere(okNext);
      c.op2(0x14, dThree);
      c.is(mUlp);
      c.put({0x0e, 0x98});  // dcmpg 0.0 > 0
      size_t okUlp = c.br(0x9e);
      c.put({0x04, 0x60});
      c.patchBrHere(okUlp);
      c.put({0x10, 17});  // 3 + (-2) + 10 + 1 + 3 + 1 + 1 = 17
      c.condBit(0, 0xa0, 2);

      // bit 4: Integer / Long / Short / Byte unsigned & bit ops
      c.put({0x02, 0x04});  // compareUnsigned(-1, 1) == 1
      c.is(mICmpU);
      c.ldc(sU32);
      c.is(mIParseU);
      c.put({0x10, 10});
      c.is(mIDivU);
      c.put({0x11, 0x03, 0xe8});    // / 1000 -> 300000000 -> rem 1000 == 0
      c.op2u1(0xb8, mIRemU, 0x60);  // +0
      c.put({0x10, 0x2a});
      c.is(mIBitCnt);  // 3
      c.put({0x60, 0x10, 0x10});
      c.is(mINlz);  // 27
      c.put({0x60, 0x10, 0x18});
      c.is(mINtz);  // 3
      c.put({0x60, 0x10, 0x2a});
      c.is(mIHob);  // 32
      c.put({0x60, 0x10, 0x2a});
      c.is(mILob);  // 2
      c.put({0x60, 0x04, 0x06});
      c.is(mIRotL);  // 8
      c.u1op(0x60, 0x13, iBigHex);
      c.is(mIRevB);
      c.ldc(iSwapped);
      size_t okRevI = c.br(0xa0);
      c.put({0x04, 0x60});
      c.patchBrHere(okRevI);
      c.ldc(sFf);
      c.put({0x10, 16});
      c.is(mIParseRad);  // 255
      c.put({0x11, 0, 255});
      size_t okPr = c.br(0xa0);
      c.put({0x04, 0x60});
      c.patchBrHere(okPr);
      c.put({0x11, 0, 255});
      c.is(mIToHex);
      c.ldc(sFf);
      c.iv(mStrEq);
      c.put({0x60, 0x10, 10});
      c.is(mIToBin);
      c.ldc(sBin10);
      c.iv(mStrEq);
      c.u1op(0x60, 0x14, lPat);
      c.is(mLRevB);
      c.op2u1(0x14, lRev, 0x94);  // lcmp == 0
      size_t okRevL = c.br(0x9a);
      c.put({0x04, 0x60});
      c.patchBrHere(okRevL);
      c.op2(0x14, lPat);
      c.is(mLBitCnt);  // popcount(0x0102030405060708) = 1+1+2+1+2+2+3+1 = 13
      c.put({0x60, 0x02});
      c.is(mBToUI);  // 255
      c.put({0x60, 0x11, 0x01, 0x02});
      c.is(mSRevB);                     // 0x0201 = 513
      c.put({0x60, 0x11, 0x03, 0x5c});  // 1+3+27+3+32+2+8+1+1+1+1+1+13+255+513 = 862 (0x35e)
      // Wait: double-check sum: 1+3=4, +27=31, +3=34, +32=66, +2=68, +8=76, +1+1+1+1+1=81, +13=94, +255=349, +513=862!
      c.b[c.b.size() - 1] = (uint8_t)(862 & 0xff);
      c.b[c.b.size() - 2] = (uint8_t)(862 >> 8);
      c.condBit(0, 0xa0, 4);

      // bit 8: Character surrogates & digit/case
      c.ldc(iEmoji);
      c.op2u1(0xb8, mChToChars, 0x4c);  // loc1 = char[2]
      c.put({0x2b, 0xbe, 0x2b, 0x03, 0x34, 0x2b, 0x04, 0x34});
      c.is(mChIsPair);  // 1
      c.put({0x60, 0x2b, 0x03, 0x34, 0x2b, 0x04, 0x34});
      c.is(mChToCp);
      c.ldc(iEmoji);
      size_t okCp1 = c.br(0xa0);
      c.put({0x04, 0x60});
      c.patchBrHere(okCp1);
      c.put({0x2b, 0x03});
      c.is(mChCpAt);
      c.ldc(iEmoji);
      size_t okCp2 = c.br(0xa0);
      c.put({0x04, 0x60});
      c.patchBrHere(okCp2);
      c.put({0x10, 'f', 0x10, 16});
      c.is(mChDig);  // 15
      c.put({0x60, 0x10, 15, 0x10, 16});
      c.is(mChForDig);  // 'f' (102)
      c.put({0x60, 0x10, 'a'});
      c.is(mChUpper);               // 'A' (65)
      c.put({0x60, 0x11, 0, 187});  // 2 + 1 + 1 + 1 + 15 + 102 + 65 = 187
      c.condBit(0, 0xa0, 8);

      // bit 16: ZoneId, ZoneOffset, OffsetDateTime, ZonedDateTime
      c.u1op(0x05, 0xb8, mZoffOfH);
      c.iv(mZoffSec);  // 7200
      c.ldc(sOdt);
      c.is(mOdtParse);  // 10:30+02:00 (= 08:30Z)
      c.u1op(0x59, 0xb2, fZoffUtc);
      c.iv(mOdtWith);
      c.iv(mOdtHour);  // 8
      c.u1(0x5f);      // swap odt, 8
      c.iv(mOdtToInst);
      c.ldc(sTokyo);
      c.is(mZidOf);  // Asia/Tokyo (+09:00) -> 08:30Z + 9h = 17:30
      c.iv(mInstAtZ);
      c.iv(mZdtHour);  // 17
      c.put({0x60, 0x60});
      c.put({0x11, (uint8_t)(7225 >> 8), (uint8_t)(7225 & 0xff)});  // 7200 + 8 + 17 = 7225
      c.condBit(0, 0xa0, 16);

      // bit 32: Month, Year, YearMonth, MonthDay, Clock.fixed, ChronoUnit.DAYS/MONTHS.between
      c.u1op(0x05, 0xb8, mMonthOf);
      c.u1op(0x04, 0xb6, mMonthLen);  // Feb leap = 29
      c.put({0x11, (uint8_t)(2024 >> 8), (uint8_t)(2024 & 0xff)});
      c.is(mYearOf);
      c.iv(mYearLeap);  // 1
      c.put({0x60, 0x11, (uint8_t)(2023 >> 8), (uint8_t)(2023 & 0xff), 0x05});
      c.is(mYmOf);
      c.iv(mYmLen);  // Feb 2023 = 28
      c.put({0x60, 0x05, 0x10, 29});
      c.is(mMdOf);
      c.put({0x11, (uint8_t)(2024 >> 8), (uint8_t)(2024 & 0xff)});
      c.iv(mMdValid);  // 1
      c.u1op(0x60, 0x14, lEpoch);
      c.is(mInstEpS);
      c.op2(0xb2, fZoffUtc);
      c.is(mClkFix);
      c.iv(mClkMs);
      c.op2(0x14, lEpoch);
      c.put({0x11, 0x03, 0xe8, 0x85, 0x69, 0x94});  // millis == epoch * 1000
      size_t okClk = c.br(0x9a);
      c.put({0x04, 0x60});
      c.patchBrHere(okClk);
      // ChronoUnit.DAYS.between(2024-01-01, 2024-03-01) == 60 (leap year!) + MONTHS.between == 2
      c.op2(0xb2, fCuDays);
      c.put({0x11, (uint8_t)(2024 >> 8), (uint8_t)(2024 & 0xff), 0x04, 0x04});
      c.is(mLdOf);
      c.put({0x11, (uint8_t)(2024 >> 8), (uint8_t)(2024 & 0xff), 0x06, 0x04});
      c.is(mLdOf);
      c.iv(mCuBetw);
      c.put({0x88, 0x60});  // + 60
      c.op2(0xb2, fCuMonths);
      c.put({0x11, (uint8_t)(2024 >> 8), (uint8_t)(2024 & 0xff), 0x04, 0x04});
      c.is(mLdOf);
      c.put({0x11, (uint8_t)(2024 >> 8), (uint8_t)(2024 & 0xff), 0x06, 0x04});
      c.is(mLdOf);
      c.iv(mCuBetw);
      c.put({0x88, 0x60, 0x10, 122});  // 29 + 1 + 28 + 1 + 1 + 60 + 2 = 122
      c.condBit(0, 0xa0, 32);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testAll", "()I", 12, 4, std::move(c.b), std::move(ex));
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL Core4LangTimeTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    JClass* tc = rt.findClass("Core4LangTimeTest");
    if (!runInterpAndJit(rt, tc, "testAll", "()I", 63))
      return 1;
    gHeap.freeAll();
  }

  // C4-3: java.util.function combinators (Function/Predicate/Consumer/BiFunction/BiPredicate/BinaryOperator),
  //       CopyOnWriteArrayList, ConcurrentLinkedQueue, ReentrantReadWriteLock, CyclicBarrier,
  //       LongAdder/DoubleAdder, Atomic*Array, ScheduledExecutorService.
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("Core4FuncConcTest", "java/lang/Object");
    uint16_t mLmf = cw.mref("java/lang/invoke/LambdaMetafactory", "metafactory",
                            "(Ljava/lang/invoke/MethodHandles$Lookup;Ljava/lang/String;Ljava/lang/invoke/MethodType;"
                            "Ljava/lang/invoke/MethodType;Ljava/lang/invoke/MethodHandle;Ljava/lang/invoke/MethodType;)"
                            "Ljava/lang/invoke/CallSite;");
    uint16_t mhLmf = cw.addMethodHandle(6, mLmf);
    uint16_t mtFn = cw.addMethodType("(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mtPred = cw.addMethodType("(Ljava/lang/Object;)Z");
    uint16_t mtCons = cw.addMethodType("(Ljava/lang/Object;)V");
    uint16_t mtRun = cw.addMethodType("()V");
    uint16_t mtCall = cw.addMethodType("()Ljava/lang/Object;");

    uint16_t mhAdd1 = cw.addMethodHandle(6, cw.m("Core4FuncConcTest.lamAdd1:(Ljava/lang/Object;)Ljava/lang/Object;"));
    uint16_t mhMul2 = cw.addMethodHandle(6, cw.m("Core4FuncConcTest.lamMul2:(Ljava/lang/Object;)Ljava/lang/Object;"));
    uint16_t mhEven = cw.addMethodHandle(6, cw.m("Core4FuncConcTest.lamEven:(Ljava/lang/Object;)Z"));
    uint16_t mhGt5 = cw.addMethodHandle(6, cw.m("Core4FuncConcTest.lamGt5:(Ljava/lang/Object;)Z"));
    uint16_t mhAcc = cw.addMethodHandle(6, cw.m("Core4FuncConcTest.lamAcc:([ILjava/lang/Object;)V"));
    uint16_t mhBarTask = cw.addMethodHandle(6, cw.m("Core4FuncConcTest.lamBarTask:(Ljava/util/concurrent/CyclicBarrier;Ljava/util/concurrent/atomic/LongAdder;)V"));
    uint16_t mhBarAct = cw.addMethodHandle(6, cw.m("Core4FuncConcTest.lamBarAct:(Ljava/util/concurrent/atomic/LongAdder;)V"));
    uint16_t mhSchedCall = cw.addMethodHandle(6, cw.m("Core4FuncConcTest.lamSchedCall:()Ljava/lang/Object;"));

    uint16_t idAdd1 = cw.addInvokeDynamic(cw.addBootstrapMethod(mhLmf, {mtFn, mhAdd1, mtFn}), "apply", "()Ljava/util/function/Function;");
    uint16_t idMul2 = cw.addInvokeDynamic(cw.addBootstrapMethod(mhLmf, {mtFn, mhMul2, mtFn}), "apply", "()Ljava/util/function/Function;");
    uint16_t idEven = cw.addInvokeDynamic(cw.addBootstrapMethod(mhLmf, {mtPred, mhEven, mtPred}), "test", "()Ljava/util/function/Predicate;");
    uint16_t idGt5 = cw.addInvokeDynamic(cw.addBootstrapMethod(mhLmf, {mtPred, mhGt5, mtPred}), "test", "()Ljava/util/function/Predicate;");
    uint16_t idAcc = cw.addInvokeDynamic(cw.addBootstrapMethod(mhLmf, {mtCons, mhAcc, mtCons}), "accept", "([I)Ljava/util/function/Consumer;");
    uint16_t idBarTask = cw.addInvokeDynamic(cw.addBootstrapMethod(mhLmf, {mtRun, mhBarTask, mtRun}), "run", "(Ljava/util/concurrent/CyclicBarrier;Ljava/util/concurrent/atomic/LongAdder;)Ljava/lang/Runnable;");
    uint16_t idBarAct = cw.addInvokeDynamic(cw.addBootstrapMethod(mhLmf, {mtRun, mhBarAct, mtRun}), "run", "(Ljava/util/concurrent/atomic/LongAdder;)Ljava/lang/Runnable;");
    uint16_t idSchedCall = cw.addInvokeDynamic(cw.addBootstrapMethod(mhLmf, {mtCall, mhSchedCall, mtCall}), "call", "()Ljava/util/concurrent/Callable;");

    uint16_t mIntVal = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mIntUnbox = cw.m("java/lang/Integer.intValue:()I");
    uint16_t mFnAndThen = cw.im("java/util/function/Function.andThen:(Ljava/util/function/Function;)Ljava/util/function/Function;");
    uint16_t mFnComp = cw.im("java/util/function/Function.compose:(Ljava/util/function/Function;)Ljava/util/function/Function;");
    uint16_t mFnId = cw.im("java/util/function/Function.identity:()Ljava/util/function/Function;");
    uint16_t mFnApply = cw.im("java/util/function/Function.apply:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mPrAnd = cw.im("java/util/function/Predicate.and:(Ljava/util/function/Predicate;)Ljava/util/function/Predicate;");
    uint16_t mPrNeg = cw.im("java/util/function/Predicate.negate:()Ljava/util/function/Predicate;");
    uint16_t mPrNot = cw.im("java/util/function/Predicate.not:(Ljava/util/function/Predicate;)Ljava/util/function/Predicate;");
    uint16_t mPrEq = cw.im("java/util/function/Predicate.isEqual:(Ljava/lang/Object;)Ljava/util/function/Predicate;");
    uint16_t mPrTest = cw.im("java/util/function/Predicate.test:(Ljava/lang/Object;)Z");
    uint16_t mCoAndThen = cw.im("java/util/function/Consumer.andThen:(Ljava/util/function/Consumer;)Ljava/util/function/Consumer;");
    uint16_t mCoAccept = cw.im("java/util/function/Consumer.accept:(Ljava/lang/Object;)V");
    uint16_t mCmpNat = cw.im("java/util/Comparator.naturalOrder:()Ljava/util/Comparator;");
    uint16_t mBoMaxBy = cw.im("java/util/function/BinaryOperator.maxBy:(Ljava/util/Comparator;)Ljava/util/function/BinaryOperator;");
    uint16_t mBoApply = cw.im("java/util/function/BinaryOperator.apply:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");

    uint16_t cCow = cw.addClass("java/util/concurrent/CopyOnWriteArrayList");
    uint16_t cClq = cw.addClass("java/util/concurrent/ConcurrentLinkedQueue");
    uint16_t cRwl = cw.addClass("java/util/concurrent/locks/ReentrantReadWriteLock");
    uint16_t cCb = cw.addClass("java/util/concurrent/CyclicBarrier");
    uint16_t cLa = cw.addClass("java/util/concurrent/atomic/LongAdder");
    uint16_t cDa = cw.addClass("java/util/concurrent/atomic/DoubleAdder");
    uint16_t cAia = cw.addClass("java/util/concurrent/atomic/AtomicIntegerArray");
    uint16_t cAla = cw.addClass("java/util/concurrent/atomic/AtomicLongArray");
    uint16_t cAra = cw.addClass("java/util/concurrent/atomic/AtomicReferenceArray");
    uint16_t cThr = cw.addClass("java/lang/Thread");

    uint16_t mCowInit = cw.m("java/util/concurrent/CopyOnWriteArrayList.<init>:()V");
    uint16_t mCowAdd = cw.m("java/util/concurrent/CopyOnWriteArrayList.add:(Ljava/lang/Object;)Z");
    uint16_t mCowAddAbs = cw.m("java/util/concurrent/CopyOnWriteArrayList.addIfAbsent:(Ljava/lang/Object;)Z");
    uint16_t mCowItr = cw.m("java/util/concurrent/CopyOnWriteArrayList.iterator:()Ljava/util/Iterator;");
    uint16_t mItrHas = cw.im("java/util/Iterator.hasNext:()Z");
    uint16_t mItrNext = cw.im("java/util/Iterator.next:()Ljava/lang/Object;");
    uint16_t mClqInit = cw.m("java/util/concurrent/ConcurrentLinkedQueue.<init>:()V");
    uint16_t mClqOffer = cw.m("java/util/concurrent/ConcurrentLinkedQueue.offer:(Ljava/lang/Object;)Z");
    uint16_t mClqPoll = cw.m("java/util/concurrent/ConcurrentLinkedQueue.poll:()Ljava/lang/Object;");
    uint16_t mRwlInit = cw.m("java/util/concurrent/locks/ReentrantReadWriteLock.<init>:()V");
    uint16_t mRwlR = cw.m("java/util/concurrent/locks/ReentrantReadWriteLock.readLock:()Ljava/util/concurrent/locks/ReentrantReadWriteLock$ReadLock;");
    uint16_t mRwlW = cw.m("java/util/concurrent/locks/ReentrantReadWriteLock.writeLock:()Ljava/util/concurrent/locks/ReentrantReadWriteLock$WriteLock;");
    uint16_t mRwlRcnt = cw.m("java/util/concurrent/locks/ReentrantReadWriteLock.getReadLockCount:()I");
    uint16_t mRwlWcnt = cw.m("java/util/concurrent/locks/ReentrantReadWriteLock.getWriteHoldCount:()I");
    uint16_t mLkLock = cw.im("java/util/concurrent/locks/Lock.lock:()V");
    uint16_t mLkUnlock = cw.im("java/util/concurrent/locks/Lock.unlock:()V");
    uint16_t mCbInit = cw.m("java/util/concurrent/CyclicBarrier.<init>:(ILjava/lang/Runnable;)V");
    uint16_t mCbAwait = cw.m("java/util/concurrent/CyclicBarrier.await:()I");
    uint16_t mLaInit = cw.m("java/util/concurrent/atomic/LongAdder.<init>:()V");
    uint16_t mLaAdd = cw.m("java/util/concurrent/atomic/LongAdder.add:(J)V");
    uint16_t mLaInc = cw.m("java/util/concurrent/atomic/LongAdder.increment:()V");
    uint16_t mLaSum = cw.m("java/util/concurrent/atomic/LongAdder.sum:()J");
    uint16_t mDaInit = cw.m("java/util/concurrent/atomic/DoubleAdder.<init>:()V");
    uint16_t mDaAdd = cw.m("java/util/concurrent/atomic/DoubleAdder.add:(D)V");
    uint16_t mDaSum = cw.m("java/util/concurrent/atomic/DoubleAdder.sum:()D");
    uint16_t mAiaInit = cw.m("java/util/concurrent/atomic/AtomicIntegerArray.<init>:(I)V");
    uint16_t mAiaAdd = cw.m("java/util/concurrent/atomic/AtomicIntegerArray.addAndGet:(II)I");
    uint16_t mAiaCas = cw.m("java/util/concurrent/atomic/AtomicIntegerArray.compareAndSet:(III)Z");
    uint16_t mAlaInit = cw.m("java/util/concurrent/atomic/AtomicLongArray.<init>:(I)V");
    uint16_t mAlaAdd = cw.m("java/util/concurrent/atomic/AtomicLongArray.addAndGet:(IJ)J");
    uint16_t mAraInit = cw.m("java/util/concurrent/atomic/AtomicReferenceArray.<init>:(I)V");
    uint16_t mAraSet = cw.m("java/util/concurrent/atomic/AtomicReferenceArray.set:(ILjava/lang/Object;)V");
    uint16_t mAraGet = cw.m("java/util/concurrent/atomic/AtomicReferenceArray.get:(I)Ljava/lang/Object;");
    uint16_t mThrInit = cw.m("java/lang/Thread.<init>:(Ljava/lang/Runnable;)V");
    uint16_t mThrStart = cw.m("java/lang/Thread.start:()V");
    uint16_t mThrJoin = cw.m("java/lang/Thread.join:()V");
    uint16_t mNewSched = cw.m("java/util/concurrent/Executors.newScheduledThreadPool:(I)Ljava/util/concurrent/ScheduledExecutorService;");
    uint16_t mSchedCall = cw.im("java/util/concurrent/ScheduledExecutorService.schedule:(Ljava/util/concurrent/Callable;JLjava/util/concurrent/TimeUnit;)Ljava/util/concurrent/ScheduledFuture;");
    uint16_t mExecShut = cw.im("java/util/concurrent/ScheduledExecutorService.shutdown:()V");
    uint16_t mFutGet = cw.im("java/util/concurrent/Future.get:()Ljava/lang/Object;");
    uint16_t fTuMs = cw.f("java/util/concurrent/TimeUnit.MILLISECONDS:Ljava/util/concurrent/TimeUnit;");
    uint16_t dTwoHalf = cw.addDouble(2.5), dOneHalf = cw.addDouble(1.5);

    // Lambda helper bodies
    {  // lamAdd1(Object x) -> x + 1
      ByteBuf c;
      c.u1op(0x2a, 0xb6, mIntUnbox);
      c.put({0x04, 0x60});
      c.op2u1(0xb8, mIntVal, 0xb0);
      cw.addMethod(0x0009, "lamAdd1", "(Ljava/lang/Object;)Ljava/lang/Object;", 4, 1, std::move(c.b));
    }
    {  // lamMul2(Object x) -> x * 2
      ByteBuf c;
      c.u1op(0x2a, 0xb6, mIntUnbox);
      c.put({0x05, 0x68});
      c.op2u1(0xb8, mIntVal, 0xb0);
      cw.addMethod(0x0009, "lamMul2", "(Ljava/lang/Object;)Ljava/lang/Object;", 4, 1, std::move(c.b));
    }
    {  // lamEven(Object x) -> (x & 1) == 0
      ByteBuf c;
      c.u1op(0x2a, 0xb6, mIntUnbox);
      c.put({0x04, 0x7e});
      size_t nz = c.br(0x9a);
      c.put({0x04, 0xac});
      c.patchBrHere(nz);
      c.put({0x03, 0xac});
      cw.addMethod(0x0009, "lamEven", "(Ljava/lang/Object;)Z", 4, 1, std::move(c.b));
    }
    {  // lamGt5(Object x) -> x > 5
      ByteBuf c;
      c.u1op(0x2a, 0xb6, mIntUnbox);
      c.u1(0x08);
      size_t le = c.br(0xa4);
      c.put({0x04, 0xac});
      c.patchBrHere(le);
      c.put({0x03, 0xac});
      cw.addMethod(0x0009, "lamGt5", "(Ljava/lang/Object;)Z", 4, 1, std::move(c.b));
    }
    {  // lamAcc(int[] acc, Object x) { acc[0] += (Integer)x; }
      ByteBuf c;
      c.put({0x2a, 0x03, 0x2a, 0x03, 0x2e, 0x2b});
      c.iv(mIntUnbox);
      c.put({0x60, 0x4f, 0xb1});
      cw.addMethod(0x0009, "lamAcc", "([ILjava/lang/Object;)V", 5, 2, std::move(c.b));
    }
    {  // lamBarTask(CyclicBarrier cb, LongAdder la) { la.increment(); cb.await(); }
      ByteBuf c;
      c.u1op(0x2b, 0xb6, mLaInc);
      c.u1op(0x2a, 0xb6, mCbAwait);
      c.put({0x57, 0xb1});
      cw.addMethod(0x0009, "lamBarTask", "(Ljava/util/concurrent/CyclicBarrier;Ljava/util/concurrent/atomic/LongAdder;)V", 4, 2, std::move(c.b));
    }
    {  // lamBarAct(LongAdder la) { la.add(100L); }
      ByteBuf c;
      c.put({0x2a, 0x10, 100, 0x85});
      c.op2u1(0xb6, mLaAdd, 0xb1);
      cw.addMethod(0x0009, "lamBarAct", "(Ljava/util/concurrent/atomic/LongAdder;)V", 4, 1, std::move(c.b));
    }
    {  // lamSchedCall() -> Integer.valueOf(77)
      ByteBuf c;
      c.put({0x10, 77});
      c.op2u1(0xb8, mIntVal, 0xb0);
      cw.addMethod(0x0009, "lamSchedCall", "()Ljava/lang/Object;", 2, 0, std::move(c.b));
    }
    {  // testFuncAndConc(): returns bitmask 0x3F (63)
      ByteBuf c;
      // loc0=score, loc1..5 scratch
      c.put({0x03, 0x3b});

      // bit 1: Function.andThen / compose / identity + Predicate.and / negate / not / isEqual + Consumer.andThen + BinaryOperator.maxBy
      // add1.andThen(mul2).apply(3) == 8, add1.compose(mul2).apply(3) == 7, identity.apply(5) == 5
      c.op2(0xba, idAdd1);
      c.put({0x00, 0x00});
      c.op2(0xba, idMul2);
      c.put({0x00, 0x00});
      c.op2(0xb9, mFnAndThen);
      c.put({0x02, 0x00, 0x06});
      c.is(mIntVal);
      c.op2(0xb9, mFnApply);
      c.put({0x02, 0x00});
      c.iv(mIntUnbox);  // 8
      c.op2(0xba, idAdd1);
      c.put({0x00, 0x00});
      c.op2(0xba, idMul2);
      c.put({0x00, 0x00});
      c.op2(0xb9, mFnComp);
      c.put({0x02, 0x00, 0x06});
      c.is(mIntVal);
      c.op2(0xb9, mFnApply);
      c.put({0x02, 0x00});
      c.iv(mIntUnbox);  // 7
      c.u1op(0x60, 0xb8, mFnId);
      c.u1op(0x08, 0xb8, mIntVal);
      c.op2(0xb9, mFnApply);
      c.put({0x02, 0x00});
      c.iv(mIntUnbox);  // 5
      c.u1(0x60);
      // even.and(gt5).test(8) == 1, Predicate.not(even).test(7) == 1, even.negate().test(4) == 0, isEqual(9).test(9) == 1
      c.op2(0xba, idEven);
      c.put({0x00, 0x00});
      c.op2(0xba, idGt5);
      c.put({0x00, 0x00});
      c.op2(0xb9, mPrAnd);
      c.put({0x02, 0x00, 0x10, 8});
      c.is(mIntVal);
      c.op2(0xb9, mPrTest);
      c.put({0x02, 0x00, 0x60});
      c.op2(0xba, idEven);
      c.put({0x00, 0x00});
      c.is(mPrNot);
      c.put({0x10, 7});
      c.is(mIntVal);
      c.op2(0xb9, mPrTest);
      c.put({0x02, 0x00, 0x60});
      c.op2(0xba, idEven);
      c.put({0x00, 0x00});
      c.op2(0xb9, mPrNeg);
      c.put({0x01, 0x00, 0x07});
      c.is(mIntVal);
      c.op2(0xb9, mPrTest);
      c.put({0x02, 0x00, 0x60});
      c.put({0x10, 9});
      c.is(mIntVal);
      c.is(mPrEq);
      c.put({0x10, 9});
      c.is(mIntVal);
      c.op2(0xb9, mPrTest);
      c.put({0x02, 0x00, 0x60});
      // Consumer.andThen: acc twice with 6 -> acc[0] = 12
      c.put({0x04, 0xbc, 10, 0x4c, 0x2b});
      c.op2(0xba, idAcc);
      c.put({0x00, 0x00, 0x2b});
      c.op2(0xba, idAcc);
      c.put({0x00, 0x00});
      c.op2(0xb9, mCoAndThen);
      c.put({0x02, 0x00, 0x10, 6});
      c.is(mIntVal);
      c.op2(0xb9, mCoAccept);
      c.put({0x02, 0x00, 0x2b, 0x03, 0x2e, 0x60});  // + 12
      // BinaryOperator.maxBy(naturalOrder()).apply(11, 22) == 22
      c.is(mCmpNat);
      c.is(mBoMaxBy);
      c.put({0x10, 11});
      c.is(mIntVal);
      c.put({0x10, 22});
      c.is(mIntVal);
      c.op2(0xb9, mBoApply);
      c.put({0x03, 0x00});
      c.iv(mIntUnbox);
      c.put({0x60, 0x10, 57});  // 8+7+5 + 1+1+0+1 + 12 + 22 = 57
      c.condBit(0, 0xa0, 1);

      // bit 2: CopyOnWriteArrayList snapshot iterator + ConcurrentLinkedQueue
      c.newObj(cCow, mCowInit);
      c.put({0x4c, 0x2b, 0x10, 10});
      c.is(mIntVal);
      c.iv(mCowAdd);
      c.put({0x57, 0x2b, 0x10, 20});
      c.is(mIntVal);
      c.iv(mCowAddAbs);
      c.put({0x57, 0x2b, 0x10, 10});
      c.is(mIntVal);
      c.iv(mCowAddAbs);  // false (0)
      c.put({0x57, 0x2b});
      c.op2u1(0xb6, mCowItr, 0x4d);  // loc2 = snapshot iterator of [10, 20]
      c.put({0x2b, 0x10, 99});
      c.is(mIntVal);
      c.iv(mCowAdd);  // mutates list after iterator created!
      c.put({0x57, 0x03, 0x3e});
      size_t lpCow = c.b.size();
      c.u1op(0x2c, 0xb9, mItrHas);
      c.put({0x01, 0x00});
      size_t brCow = c.br(0x99);
      c.put({0x1d, 0x2c});
      c.op2(0xb9, mItrNext);
      c.put({0x01, 0x00});
      c.iv(mIntUnbox);
      c.put({0x60, 0x3e});
      c.patchBr(c.br(0xa7), lpCow);
      c.patchBrHere(brCow);
      // ConcurrentLinkedQueue offer 5, 7 -> poll -> 5
      c.newObj(cClq, mClqInit);
      c.put({0x4c, 0x2b, 0x08});
      c.is(mIntVal);
      c.iv(mClqOffer);
      c.put({0x57, 0x2b, 0x10, 7});
      c.is(mIntVal);
      c.iv(mClqOffer);
      c.put({0x57, 0x1d, 0x2b});
      c.iv(mClqPoll);
      c.iv(mIntUnbox);
      c.put({0x60, 0x10, 35});  // (10+20) + 5 = 35
      c.condBit(0, 0xa0, 2);

      // bit 4: ReentrantReadWriteLock reentrant read + write lock hold counts
      c.newObj(cRwl, mRwlInit);
      c.put({0x4c, 0x2b});
      c.iv(mRwlR);
      c.u1op(0x59, 0xb9, mLkLock);
      c.put({0x01, 0x00});
      c.op2(0xb9, mLkLock);
      c.put({0x01, 0x00, 0x2b});
      c.iv(mRwlRcnt);  // 2
      c.u1op(0x2b, 0xb6, mRwlR);
      c.u1op(0x59, 0xb9, mLkUnlock);
      c.put({0x01, 0x00});
      c.op2(0xb9, mLkUnlock);
      c.put({0x01, 0x00, 0x2b});
      c.iv(mRwlW);
      c.u1op(0x59, 0xb9, mLkLock);
      c.put({0x01, 0x00});
      c.op2(0xb9, mLkLock);
      c.put({0x01, 0x00, 0x2b});
      c.iv(mRwlWcnt);  // 2
      c.put({0x60, 0x2b});
      c.iv(mRwlW);
      c.u1op(0x59, 0xb9, mLkUnlock);
      c.put({0x01, 0x00});
      c.op2(0xb9, mLkUnlock);
      c.put({0x01, 0x00, 0x07});  // 2 + 2 = 4
      c.condBit(0, 0xa0, 4);

      // bit 8: CyclicBarrier(3, action) + LongAdder across 3 threads (2 spawned + main)
      c.newObj(cLa, mLaInit);
      c.u1(0x4c);  // loc1 = la
      c.op2(0xbb, cCb);
      c.put({0x59, 0x06, 0x2b});
      c.op2(0xba, idBarAct);
      c.put({0x00, 0x00});
      c.op2u1(0xb7, mCbInit, 0x4d);  // loc2 = cb
      // Spawn 2 threads
      c.op2(0xbb, cThr);
      c.put({0x59, 0x2c, 0x2b});
      c.op2(0xba, idBarTask);
      c.put({0x00, 0x00});
      c.isp(mThrInit);
      c.put({0x4e, 0x2d});
      c.iv(mThrStart);
      c.op2(0xbb, cThr);
      c.put({0x59, 0x2c, 0x2b});
      c.op2(0xba, idBarTask);
      c.put({0x00, 0x00});
      c.isp(mThrInit);
      c.put({0x3a, 4, 0x19, 4});
      c.iv(mThrStart);
      // Main thread also increments & awaits barrier
      c.u1op(0x2b, 0xb6, mLaInc);
      c.u1op(0x2c, 0xb6, mCbAwait);
      c.put({0x57, 0x2d});
      c.iv(mThrJoin);
      c.put({0x19, 4});
      c.iv(mThrJoin);
      c.u1op(0x2b, 0xb6, mLaSum);
      c.put({0x88, 0x10, 103});  // 3 increments + 100 barrierAction = 103
      c.condBit(0, 0xa0, 8);

      // bit 16: DoubleAdder + AtomicIntegerArray + AtomicLongArray + AtomicReferenceArray
      c.newObj(cDa, mDaInit);
      c.u1op(0x59, 0x14, dTwoHalf);
      c.iv(mDaAdd);
      c.u1op(0x59, 0x14, dOneHalf);
      c.iv(mDaAdd);
      c.op2u1(0xb6, mDaSum, 0x8e);  // 4
      c.op2(0xbb, cAia);
      c.put({0x59, 0x05});
      c.isp(mAiaInit);
      c.put({0x59, 0x03, 0x10, 10});
      c.iv(mAiaAdd);  // 10
      c.put({0x5f, 0x03, 0x10, 10, 0x10, 25});
      c.iv(mAiaCas);  // 1
      c.put({0x60, 0x60});
      c.op2(0xbb, cAla);
      c.put({0x59, 0x05});
      c.isp(mAlaInit);
      c.put({0x04, 0x10, 12, 0x85});
      c.iv(mAlaAdd);
      c.put({0x88, 0x60});  // +12
      c.op2(0xbb, cAra);
      c.put({0x59, 0x05});
      c.isp(mAraInit);
      c.put({0x59, 0x03, 0x10, 33});
      c.is(mIntVal);
      c.iv(mAraSet);
      c.u1op(0x03, 0xb6, mAraGet);
      c.iv(mIntUnbox);
      c.put({0x60, 0x10, 60});  // 4 + 10 + 1 + 12 + 33 = 60
      c.condBit(0, 0xa0, 16);

      // bit 32: ScheduledExecutorService.schedule(Callable, 5, MILLISECONDS).get() == 77
      c.u1op(0x05, 0xb8, mNewSched);
      c.put({0x4c, 0x2b});
      c.op2(0xba, idSchedCall);
      c.put({0x00, 0x00, 0x08, 0x85});
      c.op2(0xb2, fTuMs);
      c.op2(0xb9, mSchedCall);
      c.put({0x05, 0x00});
      c.op2(0xb9, mFutGet);
      c.put({0x01, 0x00});
      c.iv(mIntUnbox);
      c.u1op(0x2b, 0xb9, mExecShut);
      c.put({0x01, 0x00, 0x10, 77});
      c.condBit(0, 0xa0, 32);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testFuncAndConc", "()I", 10, 6, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL Core4FuncConcTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    JClass* tc = rt.findClass("Core4FuncConcTest");
    if (!runInterpAndJit(rt, tc, "testFuncAndConc", "()I", 63))
      return 1;
    gHeap.freeAll();
  }

  // C4-4: BufferedInputStream (mark/reset), SequenceInputStream, LineNumberReader,
  //       Files (createTempDirectory/createTempFile/readString/writeString/walk/mismatch),
  //       javax.crypto.Cipher (AES-256-GCM + tamper AEADBadTagException, AES-CBC-PKCS5, ChaCha20-Poly1305),
  //       KeyGenerator, KeyPairGenerator (Ed25519 + RSA) & Signature, Runtime.addShutdownHook, Class reflection.
  {
    mkdir("tmp", 0755);
    JvmRuntime rt;
    initRuntimeStreams(rt);
    // Helper classes for Class reflection: BaseReflect, SubReflect extends BaseReflect implements Runnable
    {
      ClassWriter bw("Core4RefBase", "java/lang/Object");
      bw.addField(0x0001, "pubBase", "I");
      bw.addField(0x0002, "privBase", "I");
      {
        ByteBuf c;
        c.u1(0x2a);
        c.isp(bw.m("java/lang/Object.<init>:()V"));
        c.u1(0xb1);
        bw.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      }
      if (!bw.loadInto(rt))
        return fprintf(stderr, "FAIL Core4RefBase load\n"), 1;
    }
    {
      ClassWriter sw("Core4RefSub", "Core4RefBase");
      sw.addInterface("java/lang/Runnable");
      sw.addField(0x0001, "pubSub", "I");
      sw.addField(0x0002, "privSub", "I");
      {
        ByteBuf c;
        c.u1(0x2a);
        c.isp(sw.m("Core4RefBase.<init>:()V"));
        c.u1(0xb1);
        sw.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      }
      {
        ByteBuf c;
        c.u1(0xb1);
        sw.addMethod(0x0001, "run", "()V", 1, 1, c);
      }
      if (!sw.loadInto(rt))
        return fprintf(stderr, "FAIL Core4RefSub load\n"), 1;
    }

    ClassWriter cw("Core4IoCryptoTest", "java/lang/Object");
    uint16_t cBais = cw.addClass("java/io/ByteArrayInputStream"), cBis = cw.addClass("java/io/BufferedInputStream");
    uint16_t cSis = cw.addClass("java/io/SequenceInputStream"), cSr = cw.addClass("java/io/StringReader");
    uint16_t cLnr = cw.addClass("java/io/LineNumberReader");
    uint16_t cGcm = cw.addClass("javax/crypto/spec/GCMParameterSpec"), cIv = cw.addClass("javax/crypto/spec/IvParameterSpec");
    uint16_t cAead = cw.addClass("javax/crypto/AEADBadTagException"), cThr = cw.addClass("java/lang/Thread");
    uint16_t cBase = cw.addClass("Core4RefBase"), cSub = cw.addClass("Core4RefSub"), cRun = cw.addClass("java/lang/Runnable");
    uint16_t cMonth = cw.addClass("java/time/Month"), cCce = cw.addClass("java/lang/ClassCastException");

    uint16_t mStrBytes = cw.m("java/lang/String.getBytes:()[B");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mArrEq = cw.m("java/util/Arrays.equals:([B[B)Z");
    uint16_t mBaisInit = cw.m("java/io/ByteArrayInputStream.<init>:([B)V");
    uint16_t mBisInit = cw.m("java/io/BufferedInputStream.<init>:(Ljava/io/InputStream;I)V");
    uint16_t mBisRead = cw.m("java/io/BufferedInputStream.read:()I");
    uint16_t mBisMark = cw.m("java/io/BufferedInputStream.mark:(I)V");
    uint16_t mBisReset = cw.m("java/io/BufferedInputStream.reset:()V");
    uint16_t mSisInit = cw.m("java/io/SequenceInputStream.<init>:(Ljava/io/InputStream;Ljava/io/InputStream;)V");
    uint16_t mSisAll = cw.m("java/io/InputStream.readAllBytes:()[B");
    uint16_t mSrInit = cw.m("java/io/StringReader.<init>:(Ljava/lang/String;)V");
    uint16_t mLnrInit = cw.m("java/io/LineNumberReader.<init>:(Ljava/io/Reader;)V");
    uint16_t mLnrLine = cw.m("java/io/LineNumberReader.readLine:()Ljava/lang/String;");
    uint16_t mLnrNum = cw.m("java/io/LineNumberReader.getLineNumber:()I");

    // Files
    uint16_t mPathOf = cw.m("java/nio/file/Path.of:(Ljava/lang/String;)Ljava/nio/file/Path;");
    uint16_t mPathRes = cw.m("java/nio/file/Path.resolve:(Ljava/lang/String;)Ljava/nio/file/Path;");
    uint16_t mFilesMkTmpD = cw.m("java/nio/file/Files.createTempDirectory:(Ljava/nio/file/Path;Ljava/lang/String;[Ljava/nio/file/attribute/FileAttribute;)Ljava/nio/file/Path;");
    uint16_t mFilesMkTmpF = cw.m("java/nio/file/Files.createTempFile:(Ljava/nio/file/Path;Ljava/lang/String;Ljava/lang/String;[Ljava/nio/file/attribute/FileAttribute;)Ljava/nio/file/Path;");
    uint16_t mFilesWrS = cw.m("java/nio/file/Files.writeString:(Ljava/nio/file/Path;Ljava/lang/CharSequence;)Ljava/nio/file/Path;");
    uint16_t mFilesRdS = cw.m("java/nio/file/Files.readString:(Ljava/nio/file/Path;)Ljava/lang/String;");
    uint16_t mFilesWalk = cw.m("java/nio/file/Files.walk:(Ljava/nio/file/Path;)Ljava/util/stream/Stream;");
    uint16_t mStreamCnt = cw.im("java/util/stream/Stream.count:()J");
    uint16_t mFilesMis = cw.m("java/nio/file/Files.mismatch:(Ljava/nio/file/Path;Ljava/nio/file/Path;)J");
    uint16_t mFilesDel = cw.m("java/nio/file/Files.deleteIfExists:(Ljava/nio/file/Path;)Z");

    // Crypto
    uint16_t mKgGet = cw.m("javax/crypto/KeyGenerator.getInstance:(Ljava/lang/String;)Ljavax/crypto/KeyGenerator;");
    uint16_t mKgInit = cw.m("javax/crypto/KeyGenerator.init:(I)V");
    uint16_t mKgGen = cw.m("javax/crypto/KeyGenerator.generateKey:()Ljavax/crypto/SecretKey;");
    uint16_t mCipGet = cw.m("javax/crypto/Cipher.getInstance:(Ljava/lang/String;)Ljavax/crypto/Cipher;");
    uint16_t mCipInit = cw.m("javax/crypto/Cipher.init:(ILjava/security/Key;Ljava/security/spec/AlgorithmParameterSpec;)V");
    uint16_t mCipAad = cw.m("javax/crypto/Cipher.updateAAD:([B)V");
    uint16_t mCipFin = cw.m("javax/crypto/Cipher.doFinal:([B)[B");
    uint16_t mGcmInit = cw.m("javax/crypto/spec/GCMParameterSpec.<init>:(I[B)V");
    uint16_t mIvInit = cw.m("javax/crypto/spec/IvParameterSpec.<init>:([B)V");
    uint16_t mKpgGet = cw.m("java/security/KeyPairGenerator.getInstance:(Ljava/lang/String;)Ljava/security/KeyPairGenerator;");
    uint16_t mKpgInit = cw.m("java/security/KeyPairGenerator.initialize:(I)V");
    uint16_t mKpgGen = cw.m("java/security/KeyPairGenerator.generateKeyPair:()Ljava/security/KeyPair;");
    uint16_t mKpPub = cw.m("java/security/KeyPair.getPublic:()Ljava/security/PublicKey;");
    uint16_t mKpPriv = cw.m("java/security/KeyPair.getPrivate:()Ljava/security/PrivateKey;");
    uint16_t mSigGet = cw.m("java/security/Signature.getInstance:(Ljava/lang/String;)Ljava/security/Signature;");
    uint16_t mSigInitS = cw.m("java/security/Signature.initSign:(Ljava/security/PrivateKey;)V");
    uint16_t mSigInitV = cw.m("java/security/Signature.initVerify:(Ljava/security/PublicKey;)V");
    uint16_t mSigUpd = cw.m("java/security/Signature.update:([B)V");
    uint16_t mSigSign = cw.m("java/security/Signature.sign:()[B");
    uint16_t mSigVer = cw.m("java/security/Signature.verify:([B)Z");

    // Runtime & Reflection
    uint16_t mRtGet = cw.m("java/lang/Runtime.getRuntime:()Ljava/lang/Runtime;");
    uint16_t mRtAddH = cw.m("java/lang/Runtime.addShutdownHook:(Ljava/lang/Thread;)V");
    uint16_t mRtRemH = cw.m("java/lang/Runtime.removeShutdownHook:(Ljava/lang/Thread;)Z");
    uint16_t mThrInit = cw.m("java/lang/Thread.<init>:()V");
    uint16_t mSubInit = cw.m("Core4RefSub.<init>:()V");
    uint16_t mBaseInit = cw.m("Core4RefBase.<init>:()V");
    uint16_t mClsAssign = cw.m("java/lang/Class.isAssignableFrom:(Ljava/lang/Class;)Z");
    uint16_t mClsInst = cw.m("java/lang/Class.isInstance:(Ljava/lang/Object;)Z");
    uint16_t mClsCast = cw.m("java/lang/Class.cast:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mClsEnums = cw.m("java/lang/Class.getEnumConstants:()[Ljava/lang/Object;");
    uint16_t mClsSup = cw.m("java/lang/Class.getSuperclass:()Ljava/lang/Class;");
    uint16_t mClsIfs = cw.m("java/lang/Class.getInterfaces:()[Ljava/lang/Class;");
    uint16_t mClsDflds = cw.m("java/lang/Class.getDeclaredFields:()[Ljava/lang/reflect/Field;");
    uint16_t mClsFlds = cw.m("java/lang/Class.getFields:()[Ljava/lang/reflect/Field;");
    uint16_t mClsDctors = cw.m("java/lang/Class.getDeclaredConstructors:()[Ljava/lang/reflect/Constructor;");

    uint16_t sAbcd = cw.addString("ABCD"), sHi = cw.addString("hi"), sBye = cw.addString("bye"), sHibye = cw.addString("hibye");
    uint16_t sLines = cw.addString("one\r\ntwo\nthree");
    uint16_t sTmp = cw.addString("tmp"), sPref = cw.addString("c4walk_"), sFpref = cw.addString("f_"), sTxt = cw.addString(".txt");
    uint16_t sContent1 = cw.addString("abcd1234"), sContent2 = cw.addString("abcdX234"), sSubName = cw.addString("b.txt");
    uint16_t sAes = cw.addString("AES"), sAesGcm = cw.addString("AES/GCM/NoPadding"), sAesCbc = cw.addString("AES/CBC/PKCS5Padding");
    uint16_t sChaCha = cw.addString("ChaCha20-Poly1305"), sChaKey = cw.addString("ChaCha20");
    uint16_t sEd = cw.addString("Ed25519"), sRsa = cw.addString("RSA"), sShaRsa = cw.addString("SHA256withRSA");
    uint16_t sPlain = cw.addString("The quick brown fox jumps over the lazy dog!");
    uint16_t sAad = cw.addString("header-aad"), sIv12 = cw.addString("0123456789ab"), sIv16 = cw.addString("0123456789abcdef");

    {  // testIoAndFiles(): returns bitmask 0x07 (7)
      ByteBuf c;
      // loc0=score, loc1=dir, loc2=f1, loc3=f2
      c.put({0x03, 0x3b});
      // bit 1: BufferedInputStream mark/reset + SequenceInputStream + LineNumberReader
      c.op2(0xbb, cBis);
      c.u1op(0x59, 0xbb, cBais);
      c.u1op(0x59, 0x13, sAbcd);
      c.iv(mStrBytes);
      c.isp(mBaisInit);
      c.u1op(0x08, 0xb7, mBisInit);
      c.put({0x4c, 0x2b});
      c.iv(mBisRead);  // 'A' (65)
      c.put({0x2b, 0x10, 10});
      c.iv(mBisMark);
      c.u1op(0x2b, 0xb6, mBisRead);  // 'B' (66)
      c.u1op(0x2b, 0xb6, mBisReset);
      c.u1op(0x2b, 0xb6, mBisRead);  // 'B' (66) again!
      c.put({0x60, 0x60});           // 65 + 66 + 66 = 197
      c.op2(0xbb, cSis);
      c.u1op(0x59, 0xbb, cBais);
      c.u1op(0x59, 0x13, sHi);
      c.iv(mStrBytes);
      c.isp(mBaisInit);
      c.op2(0xbb, cBais);
      c.u1op(0x59, 0x13, sBye);
      c.iv(mStrBytes);
      c.isp(mBaisInit);
      c.isp(mSisInit);
      c.iv(mSisAll);
      c.ldc(sHibye);
      c.iv(mStrBytes);
      c.is(mArrEq);  // 1
      c.u1op(0x60, 0xbb, cLnr);
      c.u1op(0x59, 0xbb, cSr);
      c.u1op(0x59, 0x13, sLines);
      c.isp(mSrInit);
      c.isp(mLnrInit);
      c.put({0x4c, 0x2b});
      c.iv(mLnrLine);
      c.put({0x57, 0x2b});
      c.iv(mLnrLine);
      c.put({0x57, 0x2b});
      c.iv(mLnrNum);                // 2
      c.put({0x60, 0x11, 0, 200});  // 197 + 1 + 2 = 200
      c.condBit(0, 0xa0, 1);

      // bit 2: Files.createTempDirectory / createTempFile / writeString / readString / walk / mismatch
      c.ldc(sTmp);
      c.is(mPathOf);
      c.ldc(sPref);
      c.u1op(0x01, 0xb8, mFilesMkTmpD);
      c.u1(0x4c);  // loc1 = dir
      c.u1op(0x2b, 0x13, sFpref);
      c.ldc(sTxt);
      c.u1op(0x01, 0xb8, mFilesMkTmpF);
      c.u1(0x4d);  // loc2 = f1
      c.u1op(0x2b, 0x13, sSubName);
      c.op2u1(0xb6, mPathRes, 0x4e);  // loc3 = f2
      c.u1op(0x2c, 0x13, sContent1);
      c.is(mFilesWrS);
      c.put({0x57, 0x2d});
      c.ldc(sContent1);
      c.op2u1(0xb8, mFilesWrS, 0x57);
      // readString(f1).equals("abcd1234") (1) + mismatch(f1, f2)==-1 (1) + walk(dir).count()==3
      c.u1op(0x2c, 0xb8, mFilesRdS);
      c.ldc(sContent1);
      c.iv(mStrEq);
      c.put({0x2c, 0x2d});
      c.is(mFilesMis);
      c.put({0x88, 0x60});  // 1 + (-1) = 0
      c.u1op(0x2d, 0x13, sContent2);
      c.is(mFilesWrS);
      c.put({0x57, 0x2c, 0x2d});
      c.is(mFilesMis);
      c.put({0x88, 0x60});  // + 4
      c.u1op(0x2b, 0xb8, mFilesWalk);
      c.op2(0xb9, mStreamCnt);
      c.put({0x01, 0x00, 0x88, 0x60});  // + 3 = 7
      // Clean up temp files & dir
      c.u1op(0x2c, 0xb8, mFilesDel);
      c.put({0x57, 0x2d});
      c.is(mFilesDel);
      c.put({0x57, 0x2b});
      c.is(mFilesDel);
      c.put({0x57, 0x10, 7});
      c.condBit(0, 0xa0, 2);

      // bit 4: Runtime.addShutdownHook + removeShutdownHook
      c.op2u1(0xb8, mRtGet, 0x4c);
      c.newObj(cThr, mThrInit);
      c.put({0x4d, 0x2b, 0x2c});
      c.iv(mRtAddH);
      c.put({0x2b, 0x2c});
      c.iv(mRtRemH);  // true (1)
      c.condBit(0, 0x99, 4);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testIoAndFiles", "()I", 10, 5, c);
    }
    {  // testCryptoAndReflect(): returns bitmask 0x3F (63)
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      // loc0=score, loc1=key/kp, loc2=cipher/sig, loc3=ct/sigBytes, loc4=pt, loc5=spec
      c.put({0x03, 0x3b});
      c.ldc(sPlain);
      c.iv(mStrBytes);
      c.put({0x3a, 4});  // loc4 = plaintext bytes

      // bit 1: AES-256-GCM round-trip + tamper throws AEADBadTagException
      c.ldc(sAes);
      c.is(mKgGet);
      c.put({0x59, 0x11, 1, 0});  // init(256)
      c.iv(mKgInit);
      c.op2u1(0xb6, mKgGen, 0x4c);  // loc1 = AES-256 key
      c.op2(0xbb, cGcm);
      c.put({0x59, 0x11, 0, 128});
      c.ldc(sIv12);
      c.iv(mStrBytes);
      c.isp(mGcmInit);
      c.put({0x3a, 5});  // loc5 = GCMParameterSpec
      c.ldc(sAesGcm);
      c.is(mCipGet);
      c.put({0x4d, 0x2c, 0x04, 0x2b, 0x19, 5});
      c.iv(mCipInit);
      c.u1op(0x2c, 0x13, sAad);
      c.iv(mStrBytes);
      c.iv(mCipAad);
      c.put({0x2c, 0x19, 4});
      c.op2u1(0xb6, mCipFin, 0x4e);  // loc3 = ct
      // Decrypt
      c.put({0x2c, 0x05, 0x2b, 0x19, 5});
      c.iv(mCipInit);
      c.u1op(0x2c, 0x13, sAad);
      c.iv(mStrBytes);
      c.iv(mCipAad);
      c.put({0x2c, 0x19, 3});
      c.iv(mCipFin);
      c.put({0x19, 4});
      c.is(mArrEq);
      c.put({0x36, 6});  // loc6 = 1
      // Tamper ct[0] ^= 1 and decrypt -> must throw AEADBadTagException
      c.put({0x2d, 0x03, 0x2d, 0x03, 0x33, 0x04, 0x82, 0x54});
      uint16_t tGcm = (uint16_t)c.b.size();
      c.put({0x2c, 0x05, 0x2b, 0x19, 5});
      c.iv(mCipInit);
      c.u1op(0x2c, 0x13, sAad);
      c.iv(mStrBytes);
      c.iv(mCipAad);
      c.put({0x2c, 0x19, 3});
      c.iv(mCipFin);
      c.put({0x57, 0x03});
      size_t jGcm = c.br(0xa7);
      uint16_t eGcm = (uint16_t)c.b.size();
      uint16_t hGcm = (uint16_t)c.b.size();
      c.put({0x57, 0x04});
      c.patchBrHere(jGcm);
      ex.push_back({tGcm, eGcm, hGcm, cAead});
      c.put({0x15, 6, 0x60, 0x05});  // 1 + 1 = 2
      c.condBit(0, 0xa0, 1);

      // bit 2: AES-256-CBC/PKCS5Padding round-trip
      c.op2(0xbb, cIv);
      c.u1op(0x59, 0x13, sIv16);
      c.iv(mStrBytes);
      c.isp(mIvInit);
      c.put({0x3a, 5});
      c.ldc(sAesCbc);
      c.is(mCipGet);
      c.put({0x4d, 0x2c, 0x04, 0x2b, 0x19, 5});
      c.iv(mCipInit);
      c.put({0x2c, 0x19, 4});
      c.iv(mCipFin);
      c.put({0x4e, 0x2c, 0x05, 0x2b, 0x19, 5});
      c.iv(mCipInit);
      c.put({0x2c, 0x2d});
      c.iv(mCipFin);
      c.put({0x19, 4});
      c.is(mArrEq);
      c.condBit(0, 0x99, 2);

      // bit 4: ChaCha20-Poly1305 round-trip
      c.ldc(sChaKey);
      c.is(mKgGet);
      c.iv(mKgGen);
      c.u1op(0x4c, 0xbb, cIv);
      c.u1op(0x59, 0x13, sIv12);
      c.iv(mStrBytes);
      c.isp(mIvInit);
      c.put({0x3a, 5});
      c.ldc(sChaCha);
      c.is(mCipGet);
      c.put({0x4d, 0x2c, 0x04, 0x2b, 0x19, 5});
      c.iv(mCipInit);
      c.put({0x2c, 0x19, 4});
      c.iv(mCipFin);
      c.put({0x4e, 0x2c, 0x05, 0x2b, 0x19, 5});
      c.iv(mCipInit);
      c.put({0x2c, 0x2d});
      c.iv(mCipFin);
      c.put({0x19, 4});
      c.is(mArrEq);
      c.condBit(0, 0x99, 4);

      // bit 8: Ed25519 KeyPairGenerator + Signature sign & verify (+ tampered verify == false)
      c.ldc(sEd);
      c.is(mKpgGet);
      c.iv(mKpgGen);
      c.u1op(0x4c, 0x13, sEd);
      c.is(mSigGet);
      c.put({0x4d, 0x2c, 0x2b});
      c.iv(mKpPriv);
      c.iv(mSigInitS);
      c.put({0x2c, 0x19, 4});
      c.iv(mSigUpd);
      c.u1op(0x2c, 0xb6, mSigSign);
      c.put({0x4e, 0x2c, 0x2b});
      c.iv(mKpPub);
      c.iv(mSigInitV);
      c.put({0x2c, 0x19, 4});
      c.iv(mSigUpd);
      c.put({0x2c, 0x2d});
      c.iv(mSigVer);  // true (1)
      // Verify with wrong data -> false (0)
      c.put({0x2c, 0x2b});
      c.iv(mKpPub);
      c.iv(mSigInitV);
      c.u1op(0x2c, 0x13, sAad);
      c.iv(mStrBytes);
      c.iv(mSigUpd);
      c.put({0x2c, 0x2d});
      c.iv(mSigVer);        // false (0)
      c.put({0x64, 0x04});  // 1 - 0 == 1
      c.condBit(0, 0xa0, 8);

      // bit 16: RSA (1024-bit) KeyPairGenerator + SHA256withRSA Signature sign & verify
      c.ldc(sRsa);
      c.is(mKpgGet);
      c.put({0x59, 0x11, 4, 0});  // 1024 bits
      c.iv(mKpgInit);
      c.iv(mKpgGen);
      c.u1op(0x4c, 0x13, sShaRsa);
      c.is(mSigGet);
      c.put({0x4d, 0x2c, 0x2b});
      c.iv(mKpPriv);
      c.iv(mSigInitS);
      c.put({0x2c, 0x19, 4});
      c.iv(mSigUpd);
      c.u1op(0x2c, 0xb6, mSigSign);
      c.put({0x4e, 0x2c, 0x2b});
      c.iv(mKpPub);
      c.iv(mSigInitV);
      c.put({0x2c, 0x19, 4});
      c.iv(mSigUpd);
      c.put({0x2c, 0x2d});
      c.iv(mSigVer);
      c.condBit(0, 0x99, 16);

      // bit 32: Class reflection (isAssignableFrom, isInstance, cast+CCE, getEnumConstants, getSuperclass, getInterfaces, getDeclaredFields vs getFields, getDeclaredConstructors)
      c.ldc(cBase);
      c.ldc(cSub);
      c.iv(mClsAssign);  // 1
      c.ldc(cRun);
      c.newObj(cSub, mSubInit);
      c.iv(mClsInst);  // 1
      c.u1op(0x60, 0x13, cSub);
      c.iv(mClsSup);
      c.ldc(cBase);
      size_t okSup = c.br(0xa6);  // if_acmpne
      c.put({0x04, 0x60});
      c.patchBrHere(okSup);
      c.ldc(cSub);
      c.iv(mClsIfs);
      c.put({0xbe, 0x60});  // +1 (Runnable)
      c.ldc(cSub);
      c.iv(mClsDflds);
      c.put({0xbe, 0x60});  // +2 (pubSub, privSub)
      c.ldc(cSub);
      c.iv(mClsFlds);
      c.put({0xbe, 0x60});  // +2 (pubSub, pubBase)
      c.ldc(cSub);
      c.iv(mClsDctors);
      c.put({0xbe, 0x60});  // +1
      c.ldc(cMonth);
      c.iv(mClsEnums);
      c.put({0xbe, 0x60, 0x36, 6});  // loc6 = 21
      // Sub.class.cast(new Base()) throws ClassCastException -> +1
      uint16_t tCce = (uint16_t)c.b.size();
      c.ldc(cSub);
      c.newObj(cBase, mBaseInit);
      c.iv(mClsCast);
      c.put({0x57, 0x03});
      size_t jCce = c.br(0xa7);
      uint16_t eCce = (uint16_t)c.b.size();
      uint16_t hCce = (uint16_t)c.b.size();
      c.put({0x57, 0x04});
      c.patchBrHere(jCce);
      ex.push_back({tCce, eCce, hCce, cCce});
      c.put({0x15, 6, 0x60, 0x10, 22});  // 1+1+1+1+2+2+1+12+1 = 22
      c.condBit(0, 0xa0, 32);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testCryptoAndReflect", "()I", 10, 7, std::move(c.b), std::move(ex));
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL Core4IoCryptoTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    JClass* tc = rt.findClass("Core4IoCryptoTest");
    if (!runInterpAndJit(rt, tc, "testIoAndFiles", "()I", 7))
      return 1;
    if (!runInterpAndJit(rt, tc, "testCryptoAndReflect", "()I", 63))
      return 1;
    gHeap.freeAll();
  }

  return 0;
}

__attribute__((noinline, cold)) static int runJvmCore5Tests(bool verifyIr, bool dumpIr) {
  // 1. Offline loopback TLS (SSLSocket / SSLServerSocket / SSLContext / SSLSession), HTTPS (HttpsURLConnection + HttpClient),
  //    UDP (DatagramSocket / DatagramPacket / DatagramChannel), NetworkInterface, and FileChannel (lock / transferTo / transferFrom / map).
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    // Helper Runnable: TLS echo server (1 connection: reads line, replies "pong-tls\n")
    {
      ClassWriter srv("Core5TlsEchoSrv", "java/lang/Object");
      srv.addInterface("java/lang/Runnable");
      srv.addField(0x0001, "ss", "Ljavax/net/ssl/SSLServerSocket;");
      uint16_t fSs = srv.f("Core5TlsEchoSrv.ss:Ljavax/net/ssl/SSLServerSocket;");
      uint16_t mObjInit = srv.m("java/lang/Object.<init>:()V");
      uint16_t mAcc = srv.m("javax/net/ssl/SSLServerSocket.accept:()Ljava/net/Socket;");
      uint16_t cSslSock = srv.addClass("javax/net/ssl/SSLSocket");
      uint16_t mHs = srv.m("javax/net/ssl/SSLSocket.startHandshake:()V");
      uint16_t mIn = srv.m("javax/net/ssl/SSLSocket.getInputStream:()Ljava/io/InputStream;");
      uint16_t mOut = srv.m("javax/net/ssl/SSLSocket.getOutputStream:()Ljava/io/OutputStream;");
      uint16_t mClose = srv.m("javax/net/ssl/SSLSocket.close:()V");
      uint16_t cIsr = srv.addClass("java/io/InputStreamReader"), cBr = srv.addClass("java/io/BufferedReader");
      uint16_t mIsrInit = srv.m("java/io/InputStreamReader.<init>:(Ljava/io/InputStream;)V");
      uint16_t mBrInit = srv.m("java/io/BufferedReader.<init>:(Ljava/io/Reader;)V");
      uint16_t mBrRl = srv.m("java/io/BufferedReader.readLine:()Ljava/lang/String;");
      uint16_t mStrEq = srv.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
      uint16_t mStrBytes = srv.m("java/lang/String.getBytes:()[B");
      uint16_t mOsWr = srv.m("java/io/OutputStream.write:([B)V");
      uint16_t mOsFl = srv.m("java/io/OutputStream.flush:()V");
      uint16_t sPing = srv.addString("ping-tls"), sPong = srv.addString("pong-tls\n"), sBad = srv.addString("bad\n");
      {
        ByteBuf c;
        c.u1(0x2a);
        c.isp(mObjInit);
        c.put({0x2a, 0x2b});
        c.pf(fSs);
        c.u1(0xb1);
        srv.addMethod(0x0001, "<init>", "(Ljavax/net/ssl/SSLServerSocket;)V", 2, 2, c);
      }
      {
        ByteBuf c;
        c.u1(0x2a);
        c.gf(fSs);
        c.iv(mAcc);
        c.op2(0xc0, cSslSock);
        c.put({0x4c, 0x2b});
        c.iv(mHs);
        c.op2(0xbb, cBr);
        c.u1(0x59);
        c.op2(0xbb, cIsr);
        c.put({0x59, 0x2b});
        c.iv(mIn);
        c.isp(mIsrInit);
        c.isp(mBrInit);
        c.iv(mBrRl);
        c.ldc(sPing);
        c.iv(mStrEq);
        size_t neq = c.br(0x99);
        c.u1(0x2b);
        c.iv(mOut);
        c.u1(0x59);
        c.ldc(sPong);
        c.iv(mStrBytes);
        c.iv(mOsWr);
        c.iv(mOsFl);
        size_t done = c.br(0xa7);
        c.patchBrHere(neq);
        c.u1(0x2b);
        c.iv(mOut);
        c.ldc(sBad);
        c.iv(mStrBytes);
        c.iv(mOsWr);
        c.patchBrHere(done);
        c.u1(0x2b);
        c.iv(mClose);
        c.u1(0xb1);
        srv.addMethod(0x0001, "run", "()V", 6, 3, c);
      }
      if (!srv.loadInto(rt))
        return fprintf(stderr, "FAIL Core5TlsEchoSrv load\n"), 1;
    }

    // Helper Runnable: HTTPS/1.1 server (serves 2 requests over SSLServerSocket)
    {
      ClassWriter hsrv("Core5HttpsSrv", "java/lang/Object");
      hsrv.addInterface("java/lang/Runnable");
      hsrv.addField(0x0001, "ss", "Ljavax/net/ssl/SSLServerSocket;");
      uint16_t fSs = hsrv.f("Core5HttpsSrv.ss:Ljavax/net/ssl/SSLServerSocket;");
      uint16_t mObjInit = hsrv.m("java/lang/Object.<init>:()V");
      uint16_t mAcc = hsrv.m("javax/net/ssl/SSLServerSocket.accept:()Ljava/net/Socket;");
      uint16_t cSslSock = hsrv.addClass("javax/net/ssl/SSLSocket");
      uint16_t mIn = hsrv.m("javax/net/ssl/SSLSocket.getInputStream:()Ljava/io/InputStream;");
      uint16_t mOut = hsrv.m("javax/net/ssl/SSLSocket.getOutputStream:()Ljava/io/OutputStream;");
      uint16_t mClose = hsrv.m("javax/net/ssl/SSLSocket.close:()V");
      uint16_t cIsr = hsrv.addClass("java/io/InputStreamReader"), cBr = hsrv.addClass("java/io/BufferedReader");
      uint16_t mIsrInit = hsrv.m("java/io/InputStreamReader.<init>:(Ljava/io/InputStream;)V");
      uint16_t mBrInit = hsrv.m("java/io/BufferedReader.<init>:(Ljava/io/Reader;)V");
      uint16_t mBrRl = hsrv.m("java/io/BufferedReader.readLine:()Ljava/lang/String;");
      uint16_t mStrLen = hsrv.m("java/lang/String.length:()I");
      uint16_t mStrCont = hsrv.m("java/lang/String.contains:(Ljava/lang/CharSequence;)Z");
      uint16_t mStrBytes = hsrv.m("java/lang/String.getBytes:()[B");
      uint16_t mOsWr = hsrv.m("java/io/OutputStream.write:([B)V");
      uint16_t sHc = hsrv.addString("/hc");
      uint16_t sResp1 = hsrv.addString("HTTP/1.1 200 OK\r\nContent-Length: 8\r\nConnection: close\r\n\r\nok-https");
      uint16_t sResp2 = hsrv.addString("HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nok-hc");
      {
        ByteBuf c;
        c.u1(0x2a);
        c.isp(mObjInit);
        c.put({0x2a, 0x2b});
        c.pf(fSs);
        c.u1(0xb1);
        hsrv.addMethod(0x0001, "<init>", "(Ljavax/net/ssl/SSLServerSocket;)V", 2, 2, c);
      }
      {
        ByteBuf c;
        c.put({0x03, 0x3c});  // int i = 0
        size_t loopTop = c.b.size();
        c.put({0x1b, 0x05});  // i < 2
        size_t loopEnd = c.br(0xa2);
        c.u1(0x2a);
        c.gf(fSs);
        c.iv(mAcc);
        c.op2(0xc0, cSslSock);
        c.u1(0x4d);  // loc2 = sock
        c.op2(0xbb, cBr);
        c.u1(0x59);
        c.op2(0xbb, cIsr);
        c.put({0x59, 0x2c});
        c.iv(mIn);
        c.isp(mIsrInit);
        c.isp(mBrInit);
        c.put({0x4e, 0x2d});  // loc3 = br
        c.iv(mBrRl);
        c.put({0x3a, 4});  // loc4 = reqLine
        size_t hdrLoop = c.b.size();
        c.u1(0x2d);
        c.iv(mBrRl);
        c.u1(0x59);
        size_t hdrEnd1 = c.br(0xc6);
        c.iv(mStrLen);
        size_t hdrMore = c.br(0x9a);
        size_t hdrDone = c.br(0xa7);
        c.patchBrHere(hdrEnd1);
        c.u1(0x57);
        size_t hdrDone2 = c.br(0xa7);
        c.patchBrHere(hdrMore);
        size_t back = c.br(0xa7);
        c.patchBr(back, hdrLoop);
        c.patchBrHere(hdrDone);
        c.patchBrHere(hdrDone2);
        c.put({0x19, 4});
        c.ldc(sHc);
        c.iv(mStrCont);
        size_t isFirst = c.br(0x99);
        c.u1(0x2c);
        c.iv(mOut);
        c.ldc(sResp2);
        c.iv(mStrBytes);
        c.iv(mOsWr);
        size_t afterWr = c.br(0xa7);
        c.patchBrHere(isFirst);
        c.u1(0x2c);
        c.iv(mOut);
        c.ldc(sResp1);
        c.iv(mStrBytes);
        c.iv(mOsWr);
        c.patchBrHere(afterWr);
        c.u1(0x2c);
        c.iv(mClose);
        c.put({0x84, 1, 1});
        size_t goTop = c.br(0xa7);
        c.patchBr(goTop, loopTop);
        c.patchBrHere(loopEnd);
        c.u1(0xb1);
        hsrv.addMethod(0x0001, "run", "()V", 6, 5, c);
      }
      if (!hsrv.loadInto(rt))
        return fprintf(stderr, "FAIL Core5HttpsSrv load\n"), 1;
    }

    ClassWriter cw("Core5TlsNetNioTest", "java/lang/Object");
    uint16_t cSrv = cw.addClass("Core5TlsEchoSrv"), cHsrv = cw.addClass("Core5HttpsSrv");
    uint16_t cTh = cw.addClass("java/lang/Thread"), cSslSock = cw.addClass("javax/net/ssl/SSLSocket");
    uint16_t cSslSrv = cw.addClass("javax/net/ssl/SSLServerSocket"), cHttpsConn = cw.addClass("javax/net/ssl/HttpsURLConnection");
    uint16_t cStr = cw.addClass("java/lang/String"), cIsr = cw.addClass("java/io/InputStreamReader");
    uint16_t cBr = cw.addClass("java/io/BufferedReader"), cUrl = cw.addClass("java/net/URL");
    uint16_t cDs = cw.addClass("java/net/DatagramSocket"), cDp = cw.addClass("java/net/DatagramPacket");
    uint16_t cIsa = cw.addClass("java/net/InetSocketAddress"), cOpenOpt = cw.addClass("java/nio/file/OpenOption");
    uint16_t mSrvInit = cw.m("Core5TlsEchoSrv.<init>:(Ljavax/net/ssl/SSLServerSocket;)V");
    uint16_t mHsrvInit = cw.m("Core5HttpsSrv.<init>:(Ljavax/net/ssl/SSLServerSocket;)V");
    uint16_t mThInit = cw.m("java/lang/Thread.<init>:(Ljava/lang/Runnable;)V");
    uint16_t mThStart = cw.m("java/lang/Thread.start:()V"), mThJoin = cw.m("java/lang/Thread.join:()V");
    uint16_t mCtxDef = cw.m("javax/net/ssl/SSLContext.getDefault:()Ljavax/net/ssl/SSLContext;");
    uint16_t mCtxInst = cw.m("javax/net/ssl/SSLContext.getInstance:(Ljava/lang/String;)Ljavax/net/ssl/SSLContext;");
    uint16_t mCtxInit = cw.m("javax/net/ssl/SSLContext.init:([Ljavax/net/ssl/KeyManager;[Ljavax/net/ssl/TrustManager;Ljava/security/SecureRandom;)V");
    uint16_t mCtxSsf = cw.m("javax/net/ssl/SSLContext.getServerSocketFactory:()Ljavax/net/ssl/SSLServerSocketFactory;");
    uint16_t mCtxSf = cw.m("javax/net/ssl/SSLContext.getSocketFactory:()Ljavax/net/ssl/SSLSocketFactory;");
    uint16_t mSsfCreate = cw.m("javax/net/ssl/SSLServerSocketFactory.createServerSocket:(I)Ljava/net/ServerSocket;");
    uint16_t mSfCreate = cw.m("javax/net/ssl/SSLSocketFactory.createSocket:(Ljava/lang/String;I)Ljava/net/Socket;");
    uint16_t mSssPort = cw.m("javax/net/ssl/SSLServerSocket.getLocalPort:()I");
    uint16_t mSssClose = cw.m("javax/net/ssl/SSLServerSocket.close:()V");
    uint16_t mSsProtos = cw.m("javax/net/ssl/SSLSocket.setEnabledProtocols:([Ljava/lang/String;)V");
    uint16_t mSsHs = cw.m("javax/net/ssl/SSLSocket.startHandshake:()V");
    uint16_t mSsSess = cw.m("javax/net/ssl/SSLSocket.getSession:()Ljavax/net/ssl/SSLSession;");
    uint16_t mSsIn = cw.m("javax/net/ssl/SSLSocket.getInputStream:()Ljava/io/InputStream;");
    uint16_t mSsOut = cw.m("javax/net/ssl/SSLSocket.getOutputStream:()Ljava/io/OutputStream;");
    uint16_t mSsClose = cw.m("javax/net/ssl/SSLSocket.close:()V");
    uint16_t mSesProto = cw.m("javax/net/ssl/SSLSession.getProtocol:()Ljava/lang/String;");
    uint16_t mSesCip = cw.m("javax/net/ssl/SSLSession.getCipherSuite:()Ljava/lang/String;");
    uint16_t mSesPort = cw.m("javax/net/ssl/SSLSession.getPeerPort:()I");
    uint16_t mIsrInit = cw.m("java/io/InputStreamReader.<init>:(Ljava/io/InputStream;)V");
    uint16_t mBrInit = cw.m("java/io/BufferedReader.<init>:(Ljava/io/Reader;)V");
    uint16_t mBrRl = cw.m("java/io/BufferedReader.readLine:()Ljava/lang/String;");
    uint16_t mOsWr = cw.m("java/io/OutputStream.write:([B)V");
    uint16_t mStrBytes = cw.m("java/lang/String.getBytes:()[B"), mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mStrSw = cw.m("java/lang/String.startsWith:(Ljava/lang/String;)Z"), mStrLen = cw.m("java/lang/String.length:()I");
    uint16_t mStrValI = cw.m("java/lang/String.valueOf:(I)Ljava/lang/String;"), mStrCat = cw.m("java/lang/String.concat:(Ljava/lang/String;)Ljava/lang/String;");
    uint16_t mStrInitB = cw.m("java/lang/String.<init>:([BII)V");
    uint16_t mUrlInit = cw.m("java/net/URL.<init>:(Ljava/lang/String;)V"), mUrlOpen = cw.m("java/net/URL.openConnection:()Ljava/net/URLConnection;");
    uint16_t mHcCode = cw.m("javax/net/ssl/HttpsURLConnection.getResponseCode:()I");
    uint16_t mHcCip = cw.m("javax/net/ssl/HttpsURLConnection.getCipherSuite:()Ljava/lang/String;");
    uint16_t mHcIn = cw.m("javax/net/ssl/HttpsURLConnection.getInputStream:()Ljava/io/InputStream;");
    uint16_t mUriCreate = cw.m("java/net/URI.create:(Ljava/lang/String;)Ljava/net/URI;");
    uint16_t mHttpNew = cw.m("java/net/http/HttpClient.newHttpClient:()Ljava/net/http/HttpClient;");
    uint16_t mHttpSend = cw.m("java/net/http/HttpClient.send:(Ljava/net/http/HttpRequest;Ljava/net/http/HttpResponse$BodyHandler;)Ljava/net/http/HttpResponse;");
    uint16_t mReqNb = cw.m("java/net/http/HttpRequest.newBuilder:(Ljava/net/URI;)Ljava/net/http/HttpRequest$Builder;");
    uint16_t mReqBuild = cw.m("java/net/http/HttpRequest$Builder.build:()Ljava/net/http/HttpRequest;");
    uint16_t mBhStr = cw.m("java/net/http/HttpResponse$BodyHandlers.ofString:()Ljava/net/http/HttpResponse$BodyHandler;");
    uint16_t mRespCode = cw.m("java/net/http/HttpResponse.statusCode:()I"), mRespBody = cw.m("java/net/http/HttpResponse.body:()Ljava/lang/Object;");

    uint16_t sTls = cw.addString("TLS"), sTls12 = cw.addString("TLSv1.2"), sTls13 = cw.addString("TLSv1.3");
    uint16_t sLoIp = cw.addString("127.0.0.1"), sPing = cw.addString("ping-tls\n"), sPong = cw.addString("pong-tls");
    uint16_t sHttpsPre = cw.addString("https://127.0.0.1:"), sPathHi = cw.addString("/hi"), sPathHc = cw.addString("/hc");
    uint16_t sOkHttps = cw.addString("ok-https"), sOkHc = cw.addString("ok-hc");

    // testTlsAndHttps() -> bits 1|2|4 = 7
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // loc0 = score
      // bit 1: SSLServerSocket + SSLSocket TLS loopback handshake + SSLSession + echo
      c.is(mCtxDef);
      c.iv(mCtxSsf);
      c.u1(0x03);
      c.iv(mSsfCreate);
      c.op2(0xc0, cSslSrv);
      c.put({0x4c, 0x2b});  // loc1 = ss
      c.iv(mSssPort);
      c.u1(0x3d);  // loc2 = port
      c.op2(0xbb, cTh);
      c.u1(0x59);
      c.op2(0xbb, cSrv);
      c.put({0x59, 0x2b});
      c.isp(mSrvInit);
      c.isp(mThInit);
      c.put({0x4e, 0x2d});  // loc3 = th
      c.iv(mThStart);
      c.ldc(sTls);
      c.is(mCtxInst);
      c.put({0x59, 0x01, 0x01, 0x01});
      c.iv(mCtxInit);
      c.iv(mCtxSf);
      c.ldc(sLoIp);
      c.u1(0x1c);
      c.iv(mSfCreate);
      c.op2(0xc0, cSslSock);
      c.put({0x3a, 4, 0x19, 4, 0x05});
      c.op2(0xbd, cStr);
      c.put({0x59, 0x03});
      c.ldc(sTls12);
      c.put({0x53, 0x59, 0x04});
      c.ldc(sTls13);
      c.u1(0x53);
      c.iv(mSsProtos);
      c.put({0x19, 4});
      c.iv(mSsHs);
      c.put({0x19, 4});
      c.iv(mSsSess);
      c.put({0x3a, 5, 0x19, 5});  // loc5 = session
      c.iv(mSesProto);
      c.ldc(sTls);
      c.iv(mStrSw);  // 1
      c.put({0x19, 5});
      c.iv(mSesCip);
      c.iv(mStrLen);
      size_t okCip = c.br(0x9e);
      c.put({0x04, 0x60});
      c.patchBrHere(okCip);
      c.put({0x19, 5});
      c.iv(mSesPort);
      c.u1(0x1c);
      size_t okPort = c.br(0xa0);
      c.put({0x04, 0x60});
      c.patchBrHere(okPort);
      // Send "ping-tls\n" and read "pong-tls"
      c.put({0x19, 4});
      c.iv(mSsOut);
      c.ldc(sPing);
      c.iv(mStrBytes);
      c.iv(mOsWr);
      c.op2(0xbb, cBr);
      c.u1(0x59);
      c.op2(0xbb, cIsr);
      c.put({0x59, 0x19, 4});
      c.iv(mSsIn);
      c.isp(mIsrInit);
      c.isp(mBrInit);
      c.iv(mBrRl);
      c.ldc(sPong);
      c.iv(mStrEq);
      c.u1(0x60);  // expected 4
      c.put({0x19, 4});
      c.iv(mSsClose);
      c.u1(0x2d);
      c.iv(mThJoin);
      c.u1(0x2b);
      c.iv(mSssClose);
      c.u1(0x07);  // 4
      c.condBit(0, 0xa0, 1);

      // bit 2 & bit 4: Loopback HTTPS via HttpsURLConnection + java.net.http.HttpClient
      c.is(mCtxDef);
      c.iv(mCtxSsf);
      c.u1(0x03);
      c.iv(mSsfCreate);
      c.op2(0xc0, cSslSrv);
      c.put({0x4c, 0x2b});
      c.iv(mSssPort);
      c.u1(0x3d);  // loc2 = port
      c.op2(0xbb, cTh);
      c.u1(0x59);
      c.op2(0xbb, cHsrv);
      c.put({0x59, 0x2b});
      c.isp(mHsrvInit);
      c.isp(mThInit);
      c.put({0x4e, 0x2d});
      c.iv(mThStart);
      // loc4 = "https://127.0.0.1:" + port
      c.ldc(sHttpsPre);
      c.u1(0x1c);
      c.is(mStrValI);
      c.iv(mStrCat);
      c.put({0x3a, 4});
      // HttpsURLConnection on /hi
      c.op2(0xbb, cUrl);
      c.put({0x59, 0x19, 4});
      c.ldc(sPathHi);
      c.iv(mStrCat);
      c.isp(mUrlInit);
      c.iv(mUrlOpen);
      c.op2(0xc0, cHttpsConn);
      c.put({0x3a, 5, 0x19, 5});
      c.iv(mHcCode);  // 200
      c.op2(0xbb, cBr);
      c.u1(0x59);
      c.op2(0xbb, cIsr);
      c.put({0x59, 0x19, 5});
      c.iv(mHcIn);
      c.isp(mIsrInit);
      c.isp(mBrInit);
      c.iv(mBrRl);
      c.ldc(sOkHttps);
      c.iv(mStrEq);  // 1
      c.u1(0x60);
      c.put({0x19, 5});
      c.iv(mHcCip);
      c.iv(mStrLen);
      size_t okHc = c.br(0x9e);
      c.put({0x04, 0x60});
      c.patchBrHere(okHc);
      c.put({0x11, 0, 202});
      c.condBit(0, 0xa0, 2);

      // HttpClient on /hc
      c.is(mHttpNew);
      c.put({0x19, 4});
      c.ldc(sPathHc);
      c.iv(mStrCat);
      c.is(mUriCreate);
      c.is(mReqNb);
      c.iv(mReqBuild);
      c.is(mBhStr);
      c.iv(mHttpSend);
      c.put({0x3a, 6, 0x19, 6});
      c.iv(mRespCode);  // 200
      c.put({0x19, 6});
      c.iv(mRespBody);
      c.ldc(sOkHc);
      c.iv(mStrEq);
      c.u1(0x60);
      c.u1(0x2d);
      c.iv(mThJoin);
      c.u1(0x2b);
      c.iv(mSssClose);
      c.put({0x11, 0, 201});
      c.condBit(0, 0xa0, 4);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testTlsAndHttps", "()I", 10, 7, c);
    }

    // testUdpNetIfNio() -> bits 1|2|4|8 = 15
    {
      uint16_t mDsInit = cw.m("java/net/DatagramSocket.<init>:()V");
      uint16_t mDsPort = cw.m("java/net/DatagramSocket.getLocalPort:()I");
      uint16_t mDsTmo = cw.m("java/net/DatagramSocket.setSoTimeout:(I)V");
      uint16_t mDsConn = cw.m("java/net/DatagramSocket.connect:(Ljava/net/InetAddress;I)V");
      uint16_t mDsSend = cw.m("java/net/DatagramSocket.send:(Ljava/net/DatagramPacket;)V");
      uint16_t mDsRecv = cw.m("java/net/DatagramSocket.receive:(Ljava/net/DatagramPacket;)V");
      uint16_t mDsClose = cw.m("java/net/DatagramSocket.close:()V");
      uint16_t mDpInitR = cw.m("java/net/DatagramPacket.<init>:([BI)V");
      uint16_t mDpInitS = cw.m("java/net/DatagramPacket.<init>:([BILjava/net/InetAddress;I)V");
      uint16_t mDpLen = cw.m("java/net/DatagramPacket.getLength:()I");
      uint16_t mIaLo = cw.m("java/net/InetAddress.getLoopbackAddress:()Ljava/net/InetAddress;");
      uint16_t mNiByNm = cw.m("java/net/NetworkInterface.getByName:(Ljava/lang/String;)Ljava/net/NetworkInterface;");
      uint16_t mNiAll = cw.m("java/net/NetworkInterface.getNetworkInterfaces:()Ljava/util/Enumeration;");
      uint16_t mNiLo = cw.m("java/net/NetworkInterface.isLoopback:()Z");
      uint16_t mNiUp = cw.m("java/net/NetworkInterface.isUp:()Z");
      uint16_t mNiNm = cw.m("java/net/NetworkInterface.getName:()Ljava/lang/String;");
      uint16_t mNiAddrs = cw.m("java/net/NetworkInterface.getInetAddresses:()Ljava/util/Enumeration;");
      uint16_t mEnHas = cw.im("java/util/Enumeration.hasMoreElements:()Z");
      uint16_t mDcOpen = cw.m("java/nio/channels/DatagramChannel.open:()Ljava/nio/channels/DatagramChannel;");
      uint16_t mDcBind = cw.m("java/nio/channels/DatagramChannel.bind:(Ljava/net/SocketAddress;)Ljava/nio/channels/DatagramChannel;");
      uint16_t mDcLaddr = cw.m("java/nio/channels/DatagramChannel.getLocalAddress:()Ljava/net/SocketAddress;");
      uint16_t mDcBlock = cw.m("java/nio/channels/DatagramChannel.configureBlocking:(Z)Ljava/nio/channels/SelectableChannel;");
      uint16_t mDcSend = cw.m("java/nio/channels/DatagramChannel.send:(Ljava/nio/ByteBuffer;Ljava/net/SocketAddress;)I");
      uint16_t mDcRecv = cw.m("java/nio/channels/DatagramChannel.receive:(Ljava/nio/ByteBuffer;)Ljava/net/SocketAddress;");
      uint16_t mDcClose = cw.m("java/nio/channels/DatagramChannel.close:()V");
      uint16_t mIsaInit = cw.m("java/net/InetSocketAddress.<init>:(Ljava/lang/String;I)V");
      uint16_t mBbWrap = cw.m("java/nio/ByteBuffer.wrap:([B)Ljava/nio/ByteBuffer;");
      uint16_t mBbAlloc = cw.m("java/nio/ByteBuffer.allocate:(I)Ljava/nio/ByteBuffer;");
      uint16_t mBbPos = cw.m("java/nio/ByteBuffer.position:()I");
      uint16_t mBbPutB = cw.m("java/nio/MappedByteBuffer.put:(IB)Ljava/nio/ByteBuffer;");
      uint16_t mBbGetB = cw.m("java/nio/MappedByteBuffer.get:(I)B");
      uint16_t mMbbLoad = cw.m("java/nio/MappedByteBuffer.load:()Ljava/nio/MappedByteBuffer;");
      uint16_t mMbbIsL = cw.m("java/nio/MappedByteBuffer.isLoaded:()Z");
      uint16_t mMbbForce = cw.m("java/nio/MappedByteBuffer.force:()Ljava/nio/MappedByteBuffer;");
      uint16_t mPathOf = cw.m("java/nio/file/Path.of:(Ljava/lang/String;[Ljava/lang/String;)Ljava/nio/file/Path;");
      uint16_t mFcOpen = cw.m("java/nio/channels/FileChannel.open:(Ljava/nio/file/Path;[Ljava/nio/file/OpenOption;)Ljava/nio/channels/FileChannel;");
      uint16_t mFcWr = cw.m("java/nio/channels/FileChannel.write:(Ljava/nio/ByteBuffer;)I");
      uint16_t mFcPos0 = cw.m("java/nio/channels/FileChannel.position:(J)Ljava/nio/channels/FileChannel;");
      uint16_t mFcLock = cw.m("java/nio/channels/FileChannel.tryLock:()Ljava/nio/channels/FileLock;");
      uint16_t mFlValid = cw.m("java/nio/channels/FileLock.isValid:()Z");
      uint16_t mFlShared = cw.m("java/nio/channels/FileLock.isShared:()Z");
      uint16_t mFlRel = cw.m("java/nio/channels/FileLock.release:()V");
      uint16_t mFcXferTo = cw.m("java/nio/channels/FileChannel.transferTo:(JJLjava/nio/channels/WritableByteChannel;)J");
      uint16_t mFcXferFrom = cw.m("java/nio/channels/FileChannel.transferFrom:(Ljava/nio/channels/ReadableByteChannel;JJ)J");
      uint16_t mFcMap = cw.m("java/nio/channels/FileChannel.map:(Ljava/nio/channels/FileChannel$MapMode;JJ)Ljava/nio/MappedByteBuffer;");
      uint16_t mFcClose = cw.m("java/nio/channels/FileChannel.close:()V");
      uint16_t mFilesRd = cw.m("java/nio/file/Files.readAllBytes:(Ljava/nio/file/Path;)[B");
      uint16_t mFilesDel = cw.m("java/nio/file/Files.deleteIfExists:(Ljava/nio/file/Path;)Z");
      uint16_t fOptRd = cw.f("java/nio/file/StandardOpenOption.READ:Ljava/nio/file/StandardOpenOption;");
      uint16_t fOptWr = cw.f("java/nio/file/StandardOpenOption.WRITE:Ljava/nio/file/StandardOpenOption;");
      uint16_t fOptCr = cw.f("java/nio/file/StandardOpenOption.CREATE:Ljava/nio/file/StandardOpenOption;");
      uint16_t fOptTr = cw.f("java/nio/file/StandardOpenOption.TRUNCATE_EXISTING:Ljava/nio/file/StandardOpenOption;");
      uint16_t fMmRw = cw.f("java/nio/channels/FileChannel$MapMode.READ_WRITE:Ljava/nio/channels/FileChannel$MapMode;");
      uint16_t sUdpMsg = cw.addString("udp-ok"), sLo = cw.addString("lo"), sDcMsg = cw.addString("dgram-ch");
      uint16_t sTmp1 = cw.addString("tmp/rivr_core5_fc1.dat"), sTmp2 = cw.addString("tmp/rivr_core5_fc2.dat");
      uint16_t sFcData = cw.addString("0123456789ABCDEF");

      ByteBuf c;
      c.put({0x03, 0x3b});  // loc0 = score
      // bit 1: DatagramSocket + DatagramPacket loopback send/receive
      c.newObj(cDs, mDsInit);
      c.put({0x4c, 0x2b, 0x11, 7, 0xd0});  // setSoTimeout(2000)
      c.iv(mDsTmo);
      c.newObj(cDs, mDsInit);
      c.u1(0x4d);  // loc2 = client
      c.u1(0x2c);
      c.is(mIaLo);
      c.u1(0x2b);
      c.iv(mDsPort);
      c.iv(mDsConn);
      c.ldc(sUdpMsg);
      c.iv(mStrBytes);
      c.u1(0x4e);  // loc3 = payload
      c.op2(0xbb, cDp);
      c.put({0x59, 0x2d, 0x2d, 0xbe});
      c.is(mIaLo);
      c.u1(0x2b);
      c.iv(mDsPort);
      c.isp(mDpInitS);
      c.put({0x3a, 4, 0x2c, 0x19, 4});
      c.iv(mDsSend);
      c.put({0x10, 64, 0xbc, 8, 0x3a, 5});  // loc5 = byte[64]
      c.op2(0xbb, cDp);
      c.put({0x59, 0x19, 5, 0x10, 64});
      c.isp(mDpInitR);
      c.put({0x3a, 6, 0x2b, 0x19, 6});
      c.iv(mDsRecv);
      c.op2(0xbb, cStr);
      c.put({0x59, 0x19, 5, 0x03, 0x19, 6});
      c.iv(mDpLen);
      c.isp(mStrInitB);
      c.ldc(sUdpMsg);
      c.iv(mStrEq);
      c.u1(0x2b);
      c.iv(mDsClose);
      c.u1(0x2c);
      c.iv(mDsClose);
      c.condBit(0, 0x99, 1);

      // bit 2: NetworkInterface (getNetworkInterfaces, getByName("lo"), isLoopback, isUp, getName, getInetAddresses)
      c.is(mNiAll);
      c.op2(0xb9, mEnHas);
      c.put({1, 0});  // 1
      c.ldc(sLo);
      c.is(mNiByNm);
      c.put({0x4c, 0x2b});
      c.iv(mNiLo);
      c.put({0x60, 0x2b});
      c.iv(mNiUp);
      c.put({0x60, 0x2b});
      c.iv(mNiNm);
      c.ldc(sLo);
      c.iv(mStrEq);
      c.put({0x60, 0x2b});
      c.iv(mNiAddrs);
      c.op2(0xb9, mEnHas);
      c.put({1, 0, 0x60, 0x08});  // 1+1+1+1+1 = 5
      c.condBit(0, 0xa0, 2);

      // bit 4: DatagramChannel (open, bind, configureBlocking, send, receive, close)
      c.is(mDcOpen);
      c.u1(0x4c);
      c.u1(0x2b);
      c.op2(0xbb, cIsa);
      c.u1(0x59);
      c.ldc(sLoIp);
      c.u1(0x03);
      c.isp(mIsaInit);
      c.iv(mDcBind);
      c.put({0x57, 0x2b, 0x03});
      c.iv(mDcBlock);
      c.u1(0x57);
      c.is(mDcOpen);
      c.u1(0x4d);
      c.u1(0x2c);
      c.ldc(sDcMsg);
      c.iv(mStrBytes);
      c.is(mBbWrap);
      c.u1(0x2b);
      c.iv(mDcLaddr);
      c.iv(mDcSend);  // 8
      c.put({0x10, 32});
      c.is(mBbAlloc);
      c.put({0x4e, 0x2b, 0x2d});
      c.iv(mDcRecv);
      c.u1(0x57);  // sender addr
      c.u1(0x2d);
      c.iv(mBbPos);  // 8
      c.u1(0x60);    // 16
      c.u1(0x2b);
      c.iv(mDcClose);
      c.u1(0x2c);
      c.iv(mDcClose);
      c.put({0x10, 16});
      c.condBit(0, 0xa0, 4);

      // bit 8: FileChannel lock/tryLock + FileLock + transferTo + transferFrom + map/MappedByteBuffer
      c.put({0x07});
      c.op2(0xbd, cOpenOpt);
      c.put({0x59, 0x03});
      c.op2(0xb2, fOptRd);
      c.put({0x53, 0x59, 0x04});
      c.op2(0xb2, fOptWr);
      c.put({0x53, 0x59, 0x05});
      c.op2(0xb2, fOptCr);
      c.put({0x53, 0x59, 0x06});
      c.op2(0xb2, fOptTr);
      c.put({0x53, 0x4c});  // loc1 = opts
      c.ldc(sTmp1);
      c.u1(0x03);
      c.op2(0xbd, cStr);
      c.is(mPathOf);
      c.u1(0x4d);  // loc2 = p1
      c.ldc(sTmp2);
      c.u1(0x03);
      c.op2(0xbd, cStr);
      c.is(mPathOf);
      c.u1(0x4e);  // loc3 = p2
      c.put({0x2c, 0x2b});
      c.is(mFcOpen);
      c.put({0x3a, 4, 0x2d, 0x2b});  // loc4 = fc1
      c.is(mFcOpen);
      c.put({0x3a, 5});  // loc5 = fc2
      c.put({0x19, 4});
      c.ldc(sFcData);
      c.iv(mStrBytes);
      c.is(mBbWrap);
      c.iv(mFcWr);
      c.u1(0x57);
      // lock + isValid + !isShared + release + !isValid
      c.put({0x19, 4});
      c.iv(mFcLock);
      c.put({0x3a, 6, 0x19, 6});  // loc6 = lock
      c.iv(mFlValid);             // 1
      c.put({0x19, 6});
      c.iv(mFlShared);  // 0
      c.put({0x64, 0x19, 6});
      c.iv(mFlRel);
      c.put({0x19, 6});
      c.iv(mFlValid);  // 0
      c.u1(0x64);      // 1
      // transferTo(0, 16, fc2) == 16
      c.put({0x19, 4, 0x09, 0x10, 16, 0x85, 0x19, 5});
      c.iv(mFcXferTo);
      c.put({0x88, 0x60});  // +16 = 17
      // fc2.position(0); fc1.transferFrom(fc2, 0, 8) == 8
      c.put({0x19, 5, 0x09});
      c.iv(mFcPos0);
      c.put({0x57, 0x19, 4, 0x19, 5, 0x09, 0x10, 8, 0x85});
      c.iv(mFcXferFrom);
      c.put({0x88, 0x60});  // +8 = 25
      // map(READ_WRITE, 0, 16), load(), isLoaded(), put(0, 'Z'), force(), readAllBytes[0] == 'Z'
      c.put({0x19, 4});
      c.op2(0xb2, fMmRw);
      c.put({0x09, 0x10, 16, 0x85});
      c.iv(mFcMap);
      c.put({0x3a, 7, 0x19, 7});
      c.iv(mMbbLoad);
      c.put({0x57, 0x19, 7});
      c.iv(mMbbIsL);  // +1 = 26
      c.put({0x60, 0x19, 7, 0x03, 0x10, 'Z'});
      c.iv(mBbPutB);
      c.put({0x57, 0x19, 7});
      c.iv(mMbbForce);
      c.put({0x57, 0x19, 7, 0x03});
      c.iv(mBbGetB);  // 'Z'
      c.put({0x60, 0x19, 4});
      c.iv(mFcClose);
      c.put({0x19, 5});
      c.iv(mFcClose);
      c.u1(0x2c);
      c.is(mFilesRd);
      c.put({0x03, 0x33, 0x60});  // +'Z'
      c.u1(0x2c);
      c.is(mFilesDel);
      c.put({0x57, 0x2d});
      c.is(mFilesDel);
      c.u1(0x57);
      c.put({0x11, 0, 26 + 'Z' + 'Z'});
      c.condBit(0, 0xa0, 8);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testUdpNetIfNio", "()I", 10, 8, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL Core5TlsNetNioTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    JClass* tc = rt.findClass("Core5TlsNetNioTest");
    if (!runInterpAndJit(rt, tc, "testTlsAndHttps", "()I", 7))
      return 1;
    if (!runInterpAndJit(rt, tc, "testUdpNetIfNio", "()I", 15))
      return 1;
    gThreadStates.clear();
    gHeap.freeAll();
  }

  // 2. Formatter / String.format, Spliterator / Spliterators, Timer / TimerTask, Locale, Currency, Collator, BreakIterator, HexFormat
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    // Helper Consumer: sums Integer items into a static field
    {
      ClassWriter cons("Core5SumCons", "java/lang/Object");
      cons.addInterface("java/util/function/Consumer");
      cons.addField(0x0001, "sum", "I");
      uint16_t fSum = cons.f("Core5SumCons.sum:I"), mObjInit = cons.m("java/lang/Object.<init>:()V");
      uint16_t cInt = cons.addClass("java/lang/Integer"), mIntVal = cons.m("java/lang/Integer.intValue:()I");
      {
        ByteBuf c;
        c.u1(0x2a);
        c.isp(mObjInit);
        c.u1(0xb1);
        cons.addMethod(0x0001, "<init>", "()V", 1, 1, c);
      }
      {
        ByteBuf c;
        c.put({0x2a, 0x2a});
        c.gf(fSum);
        c.u1(0x2b);
        c.op2(0xc0, cInt);
        c.iv(mIntVal);
        c.u1(0x60);
        c.pf(fSum);
        c.u1(0xb1);
        cons.addMethod(0x0001, "accept", "(Ljava/lang/Object;)V", 3, 2, c);
      }
      if (!cons.loadInto(rt))
        return fprintf(stderr, "FAIL Core5SumCons load\n"), 1;
    }
    // Helper TimerTask subclass: increments AtomicInteger + counts down latch
    {
      ClassWriter tt("Core5TickTask", "java/util/TimerTask");
      tt.addField(0x0001, "cnt", "Ljava/util/concurrent/atomic/AtomicInteger;");
      tt.addField(0x0001, "latch", "Ljava/util/concurrent/CountDownLatch;");
      uint16_t fCnt = tt.f("Core5TickTask.cnt:Ljava/util/concurrent/atomic/AtomicInteger;");
      uint16_t fLat = tt.f("Core5TickTask.latch:Ljava/util/concurrent/CountDownLatch;");
      uint16_t mTtInit = tt.m("java/util/TimerTask.<init>:()V");
      uint16_t mInc = tt.m("java/util/concurrent/atomic/AtomicInteger.incrementAndGet:()I");
      uint16_t mCd = tt.m("java/util/concurrent/CountDownLatch.countDown:()V");
      {
        ByteBuf c;
        c.u1(0x2a);
        c.isp(mTtInit);
        c.put({0x2a, 0x2b});
        c.pf(fCnt);
        c.put({0x2a, 0x2c});
        c.pf(fLat);
        c.u1(0xb1);
        tt.addMethod(0x0001, "<init>", "(Ljava/util/concurrent/atomic/AtomicInteger;Ljava/util/concurrent/CountDownLatch;)V", 2, 3, c);
      }
      {
        ByteBuf c;
        c.u1(0x2a);
        c.gf(fCnt);
        c.iv(mInc);
        c.put({0x57, 0x2a});
        c.gf(fLat);
        c.iv(mCd);
        c.u1(0xb1);
        tt.addMethod(0x0001, "run", "()V", 2, 1, c);
      }
      if (!tt.loadInto(rt))
        return fprintf(stderr, "FAIL Core5TickTask load\n"), 1;
    }

    ClassWriter cw("Core5FmtUtilTextTest", "java/lang/Object");
    uint16_t cObj = cw.addClass("java/lang/Object"), cFmt = cw.addClass("java/util/Formatter");
    uint16_t cCons = cw.addClass("Core5SumCons"), cTick = cw.addClass("Core5TickTask");
    uint16_t cTimer = cw.addClass("java/util/Timer"), cAi = cw.addClass("java/util/concurrent/atomic/AtomicInteger");
    uint16_t cCdl = cw.addClass("java/util/concurrent/CountDownLatch");
    uint16_t mStrFmt = cw.m("java/lang/String.format:(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mIntBox = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mDblBox = cw.m("java/lang/Double.valueOf:(D)Ljava/lang/Double;");
    uint16_t mBoolBox = cw.m("java/lang/Boolean.valueOf:(Z)Ljava/lang/Boolean;");
    uint16_t mLdtOf = cw.m("java/time/LocalDateTime.of:(IIIIII)Ljava/time/LocalDateTime;");
    uint16_t mFmtInit = cw.m("java/util/Formatter.<init>:()V");
    uint16_t mFmtFmt = cw.m("java/util/Formatter.format:(Ljava/lang/String;[Ljava/lang/Object;)Ljava/util/Formatter;");
    uint16_t mFmtToS = cw.m("java/util/Formatter.toString:()Ljava/lang/String;");
    uint16_t mFmtClose = cw.m("java/util/Formatter.close:()V");
    uint16_t mSpOf = cw.m("java/util/Spliterators.spliterator:([Ljava/lang/Object;I)Ljava/util/Spliterator;");
    uint16_t mSpSplit = cw.im("java/util/Spliterator.trySplit:()Ljava/util/Spliterator;");
    uint16_t mSpEst = cw.im("java/util/Spliterator.estimateSize:()J");
    uint16_t mSpAdv = cw.im("java/util/Spliterator.tryAdvance:(Ljava/util/function/Consumer;)Z");
    uint16_t mSpFor = cw.im("java/util/Spliterator.forEachRemaining:(Ljava/util/function/Consumer;)V");
    uint16_t mConsInit = cw.m("Core5SumCons.<init>:()V"), fConsSum = cw.f("Core5SumCons.sum:I");
    uint16_t mTmInit = cw.m("java/util/Timer.<init>:()V");
    uint16_t mTmSched = cw.m("java/util/Timer.schedule:(Ljava/util/TimerTask;J)V");
    uint16_t mTmPurge = cw.m("java/util/Timer.purge:()I"), mTmCancel = cw.m("java/util/Timer.cancel:()V");
    uint16_t mTtCancel = cw.m("java/util/TimerTask.cancel:()Z");
    uint16_t mTickInit = cw.m("Core5TickTask.<init>:(Ljava/util/concurrent/atomic/AtomicInteger;Ljava/util/concurrent/CountDownLatch;)V");
    uint16_t mAiInit = cw.m("java/util/concurrent/atomic/AtomicInteger.<init>:(I)V");
    uint16_t mAiGet = cw.m("java/util/concurrent/atomic/AtomicInteger.get:()I");
    uint16_t mCdlInit = cw.m("java/util/concurrent/CountDownLatch.<init>:(I)V");
    uint16_t mCdlAwait = cw.m("java/util/concurrent/CountDownLatch.await:()V");
    uint16_t mLocForTag = cw.m("java/util/Locale.forLanguageTag:(Ljava/lang/String;)Ljava/util/Locale;");
    uint16_t mLocToTag = cw.m("java/util/Locale.toLanguageTag:()Ljava/lang/String;");
    uint16_t mLocLang = cw.m("java/util/Locale.getLanguage:()Ljava/lang/String;");
    uint16_t mLocCtry = cw.m("java/util/Locale.getCountry:()Ljava/lang/String;");
    uint16_t fLocJp = cw.f("java/util/Locale.JAPAN:Ljava/util/Locale;");
    uint16_t mCurCode = cw.m("java/util/Currency.getInstance:(Ljava/lang/String;)Ljava/util/Currency;");
    uint16_t mCurLoc = cw.m("java/util/Currency.getInstance:(Ljava/util/Locale;)Ljava/util/Currency;");
    uint16_t mCurGetC = cw.m("java/util/Currency.getCurrencyCode:()Ljava/lang/String;");
    uint16_t mCurSym = cw.m("java/util/Currency.getSymbol:()Ljava/lang/String;");
    uint16_t mCurFrac = cw.m("java/util/Currency.getDefaultFractionDigits:()I");
    uint16_t mColInst = cw.m("java/text/Collator.getInstance:()Ljava/text/Collator;");
    uint16_t mColStrg = cw.m("java/text/Collator.setStrength:(I)V");
    uint16_t mColCmp = cw.m("java/text/Collator.compare:(Ljava/lang/String;Ljava/lang/String;)I");
    uint16_t mBiWord = cw.m("java/text/BreakIterator.getWordInstance:()Ljava/text/BreakIterator;");
    uint16_t mBiChar = cw.m("java/text/BreakIterator.getCharacterInstance:()Ljava/text/BreakIterator;");
    uint16_t mBiSet = cw.m("java/text/BreakIterator.setText:(Ljava/lang/String;)V");
    uint16_t mBiFirst = cw.m("java/text/BreakIterator.first:()I");
    uint16_t mBiNext = cw.m("java/text/BreakIterator.next:()I");
    uint16_t mBiCur = cw.m("java/text/BreakIterator.current:()I");
    uint16_t mHfOf = cw.m("java/util/HexFormat.of:()Ljava/util/HexFormat;");
    uint16_t mHfDel = cw.m("java/util/HexFormat.withDelimiter:(Ljava/lang/String;)Ljava/util/HexFormat;");
    uint16_t mHfPre = cw.m("java/util/HexFormat.withPrefix:(Ljava/lang/String;)Ljava/util/HexFormat;");
    uint16_t mHfSuf = cw.m("java/util/HexFormat.withSuffix:(Ljava/lang/String;)Ljava/util/HexFormat;");
    uint16_t mHfUp = cw.m("java/util/HexFormat.withUpperCase:()Ljava/util/HexFormat;");
    uint16_t mHfFmt = cw.m("java/util/HexFormat.formatHex:([B)Ljava/lang/String;");
    uint16_t mHfParse = cw.m("java/util/HexFormat.parseHex:(Ljava/lang/CharSequence;)[B");
    uint16_t mHfToH = cw.m("java/util/HexFormat.toHexDigits:(I)Ljava/lang/String;");
    uint16_t mHfFromH = cw.m("java/util/HexFormat.fromHexDigits:(Ljava/lang/CharSequence;)I");
    uint16_t mHfIsD = cw.m("java/util/HexFormat.isHexDigit:(I)Z");
    uint16_t mHfFromD = cw.m("java/util/HexFormat.fromHexDigit:(I)I");

    uint16_t sFmt1 = cw.addString("%2$s-%1$s-%<S %3$,d %4$(d %5$#x %6$B %%");
    uint16_t sExp1 = cw.addString("two-one-ONE 1,234,567 (42) 0x2a TRUE %");
    uint16_t sOne = cw.addString("one"), sTwo = cw.addString("two");
    uint16_t sFmtDt = cw.addString("%tF %tT %<tY/%<tm/%<td");
    uint16_t sExpDt = cw.addString("2026-12-27 14:05:09 2026/12/27");
    uint16_t sFmt2 = cw.addString("%.2f");
    uint16_t sExp2 = cw.addString("3.14");
    uint16_t sTag = cw.addString("de-DE"), sDe = cw.addString("de"), sDE = cw.addString("DE");
    uint16_t sUsd = cw.addString("USD"), sDollar = cw.addString("$"), sJpy = cw.addString("JPY");
    uint16_t sCafe1 = cw.addString("cafe"), sCafe2 = cw.addString("caf\xc3\xa9"), sCafe3 = cw.addString("Cafe");
    uint16_t sWords = cw.addString("hello, world!");
    uint16_t sCol = cw.addString(":"), sOx = cw.addString("0x"), sH = cw.addString("h");
    uint16_t sHexExp = cw.addString("0x0Ah:0xFFh"), sHexInt = cw.addString("000000FF");
    uint16_t dPi = cw.addDouble(3.14159);
    uint16_t iMil = cw.addInt(1234567);

    // testFormatterAndUtil() -> bits 1|2|4|8|16|32|64 = 127
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // loc0 = score
      // bit 1: String.format with indexing, relative <, grouping ',', negative '(', '#x', '%B', '%%', and %tF/%tT
      c.ldc(sFmt1);
      c.put({0x10, 6});
      c.op2(0xbd, cObj);
      c.put({0x59, 0x03});
      c.ldc(sOne);
      c.put({0x53, 0x59, 0x04});
      c.ldc(sTwo);
      c.put({0x53, 0x59, 0x05});
      c.ldc(iMil);
      c.is(mIntBox);
      c.put({0x53, 0x59, 0x06, 0x10, (uint8_t)-42});
      c.is(mIntBox);
      c.put({0x53, 0x59, 0x07, 0x10, 42});
      c.is(mIntBox);
      c.put({0x53, 0x59, 0x08, 0x04});
      c.is(mBoolBox);
      c.u1(0x53);
      c.is(mStrFmt);
      c.ldc(sExp1);
      c.iv(mStrEq);
      // Date/time %tF %tT %<tY/%<tm/%<td
      c.ldc(sFmtDt);
      c.u1(0x05);
      c.op2(0xbd, cObj);
      c.put({0x59, 0x03, 0x11, 7, 0xea, 0x10, 12, 0x10, 27, 0x10, 14, 0x08, 0x10, 9});
      c.is(mLdtOf);
      c.put({0x59, 0x4c, 0x53, 0x59, 0x04, 0x2b, 0x53});
      c.is(mStrFmt);
      c.ldc(sExpDt);
      c.iv(mStrEq);
      c.u1(0x60);
      // Formatter instance
      c.newObj(cFmt, mFmtInit);
      c.put({0x4c, 0x2b});
      c.ldc(sFmt2);
      c.u1(0x04);
      c.op2(0xbd, cObj);
      c.put({0x59, 0x03});
      c.op2(0x14, dPi);
      c.is(mDblBox);
      c.u1(0x53);
      c.iv(mFmtFmt);
      c.iv(mFmtToS);
      c.ldc(sExp2);
      c.iv(mStrEq);
      c.put({0x60, 0x2b});
      c.iv(mFmtClose);
      c.u1(0x06);  // 3
      c.condBit(0, 0xa0, 1);

      // bit 2: Spliterator + Spliterators (trySplit, estimateSize, tryAdvance, forEachRemaining)
      c.u1(0x07);
      c.op2(0xbd, cObj);
      for (uint8_t k = 0; k < 4; k++) {
        c.put({0x59, (uint8_t)(0x03 + k), 0x10, (uint8_t)((k + 1) * 10)});
        c.is(mIntBox);
        c.u1(0x53);
      }
      c.put({0x10, 0x10});
      c.is(mSpOf);
      c.put({0x4c, 0x2b});  // loc1 = sp1
      c.op2(0xb9, mSpSplit);
      c.put({1, 0, 0x4d, 0x2c});  // loc2 = sp2 (first half: 10, 20)
      c.op2(0xb9, mSpEst);
      c.put({1, 0, 0x88, 0x2b});  // 2
      c.op2(0xb9, mSpEst);
      c.put({1, 0, 0x88, 0x60});  // +2 = 4
      c.newObj(cCons, mConsInit);
      c.put({0x4e, 0x2c, 0x2d});
      c.op2(0xb9, mSpAdv);
      c.put({2, 0, 0x57, 0x2c, 0x2d});
      c.op2(0xb9, mSpFor);
      c.put({2, 0, 0x2b, 0x2d});
      c.op2(0xb9, mSpFor);
      c.put({2, 0, 0x2d});
      c.gf(fConsSum);  // 10+20+30+40 = 100
      c.put({0x60, 0x10, 104});
      c.condBit(0, 0xa0, 2);

      // bit 4: Timer & TimerTask (schedule, cancel, purge)
      c.newObj(cTimer, mTmInit);
      c.u1(0x4c);  // loc1 = timer
      c.op2(0xbb, cAi);
      c.put({0x59, 0x03});
      c.isp(mAiInit);
      c.u1(0x4d);  // loc2 = cnt
      c.op2(0xbb, cCdl);
      c.put({0x59, 0x04});
      c.isp(mCdlInit);
      c.u1(0x4e);  // loc3 = latch
      // Task 1: runs in 5ms
      c.op2(0xbb, cTick);
      c.put({0x59, 0x2c, 0x2d});
      c.isp(mTickInit);
      c.put({0x3a, 4, 0x2b, 0x19, 4, 0x08, 0x85});  // 5ms
      c.iv(mTmSched);
      // Task 2: scheduled far out (60000ms), then cancelled + purged
      c.op2(0xbb, cTick);
      c.put({0x59, 0x2c, 0x2d});
      c.isp(mTickInit);
      c.put({0x3a, 5, 0x2b, 0x19, 5, 0x11, 0x75, 0x30, 0x85});
      c.iv(mTmSched);
      c.put({0x19, 5});
      c.iv(mTtCancel);  // 1
      c.u1(0x2b);
      c.iv(mTmPurge);  // 1
      c.put({0x60, 0x2d});
      c.iv(mCdlAwait);
      c.u1(0x2c);
      c.iv(mAiGet);  // 1
      c.put({0x60, 0x2b});
      c.iv(mTmCancel);
      c.u1(0x06);  // 3
      c.condBit(0, 0xa0, 4);

      // bit 8: Locale + Currency
      c.ldc(sTag);
      c.is(mLocForTag);
      c.put({0x4c, 0x2b});
      c.iv(mLocToTag);
      c.ldc(sTag);
      c.iv(mStrEq);  // 1
      c.u1(0x2b);
      c.iv(mLocLang);
      c.ldc(sDe);
      c.iv(mStrEq);
      c.put({0x60, 0x2b});
      c.iv(mLocCtry);
      c.ldc(sDE);
      c.iv(mStrEq);
      c.u1(0x60);  // 3
      c.ldc(sUsd);
      c.is(mCurCode);
      c.put({0x4c, 0x2b});
      c.iv(mCurSym);
      c.ldc(sDollar);
      c.iv(mStrEq);
      c.put({0x60, 0x2b});
      c.iv(mCurFrac);  // +2 = 6
      c.u1(0x60);
      c.op2(0xb2, fLocJp);
      c.is(mCurLoc);
      c.put({0x4c, 0x2b});
      c.iv(mCurGetC);
      c.ldc(sJpy);
      c.iv(mStrEq);
      c.put({0x60, 0x2b});
      c.iv(mCurFrac);  // +0
      c.put({0x60, 0x10, 7});
      c.condBit(0, 0xa0, 8);

      // bit 16: Collator (PRIMARY treats "cafe" == "café" == "Cafe"; TERTIARY distinguishes)
      c.is(mColInst);
      c.put({0x4c, 0x2b, 0x03});  // PRIMARY = 0
      c.iv(mColStrg);
      c.u1(0x2b);
      c.ldc(sCafe1);
      c.ldc(sCafe2);
      c.iv(mColCmp);  // 0
      c.u1(0x2b);
      c.ldc(sCafe1);
      c.ldc(sCafe3);
      c.iv(mColCmp);              // 0
      c.put({0x80, 0x2b, 0x05});  // TERTIARY = 2
      c.iv(mColStrg);
      c.u1(0x2b);
      c.ldc(sCafe1);
      c.ldc(sCafe2);
      c.iv(mColCmp);  // != 0
      size_t diffOk = c.br(0x99);
      c.put({0x04, 0x60});
      c.patchBrHere(diffOk);
      c.u1(0x04);
      c.condBit(0, 0xa0, 16);

      // bit 32: BreakIterator (word & character instances: setText, first, next, current)
      c.is(mBiWord);
      c.put({0x4c, 0x2b});
      c.ldc(sWords);
      c.iv(mBiSet);
      c.u1(0x2b);
      c.iv(mBiFirst);  // 0
      c.u1(0x2b);
      c.iv(mBiNext);  // 5 ("hello")
      c.put({0x60, 0x2b});
      c.iv(mBiCur);  // 5
      c.u1(0x60);    // 10
      c.is(mBiChar);
      c.put({0x4c, 0x2b});
      c.ldc(sOne);  // "one" (3 chars)
      c.iv(mBiSet);
      c.u1(0x2b);
      c.iv(mBiFirst);
      c.u1(0x57);
      c.u1(0x2b);
      c.iv(mBiNext);  // 1
      c.u1(0x60);     // 11
      c.put({0x10, 11});
      c.condBit(0, 0xa0, 32);

      // bit 64: HexFormat full API
      c.is(mHfOf);
      c.ldc(sCol);
      c.iv(mHfDel);
      c.ldc(sOx);
      c.iv(mHfPre);
      c.ldc(sH);
      c.iv(mHfSuf);
      c.iv(mHfUp);
      c.put({0x4c, 0x05, 0xbc, 8, 0x59, 0x03, 0x10, 0x0a, 0x54, 0x59, 0x04, 0x10, (uint8_t)0xff, 0x54, 0x4d});
      c.put({0x2b, 0x2c});
      c.iv(mHfFmt);
      c.ldc(sHexExp);
      c.iv(mStrEq);  // 1
      c.u1(0x2b);
      c.ldc(sHexExp);
      c.iv(mHfParse);
      c.u1(0xbe);  // +2 = 3
      c.put({0x60, 0x2b, 0x11, 0, 0xff});
      c.iv(mHfToH);
      c.ldc(sHexInt);
      c.iv(mStrEq);  // +1 = 4
      c.u1(0x60);
      c.ldc(sHexInt);
      c.is(mHfFromH);  // +255 = 259
      c.put({0x60, 0x10, 'f'});
      c.is(mHfIsD);  // +1 = 260
      c.put({0x60, 0x10, 'f'});
      c.is(mHfFromD);  // +15 = 275
      c.put({0x60, 0x11, 1, 19});
      c.condBit(0, 0xa0, 64);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testFormatterAndUtil", "()I", 10, 7, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL Core5FmtUtilTextTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    JClass* tc = rt.findClass("Core5FmtUtilTextTest");
    if (!runInterpAndJit(rt, tc, "testFormatterAndUtil", "()I", 127))
      return 1;
    gThreadStates.clear();
    gHeap.freeAll();
  }

  // 3. Concurrent (ForkJoinPool+RecursiveTask/Action, Phaser, Exchanger, SynchronousQueue, PBQ, ThreadLocalRandom),
  //    String Java 11-21, ProcessHandle, StackWalker, ScopedValue, SecretKeyFactory(PBKDF2), KeyFactory, MessageDigest.isEqual
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    // Helper RecursiveTask<Integer>: parallel FibTask(n)
    {
      ClassWriter fib("Core5FibTask", "java/util/concurrent/RecursiveTask");
      fib.addField(0x0001, "n", "I");
      uint16_t cFib = fib.thisCls, fN = fib.f("Core5FibTask.n:I");
      uint16_t mRtInit = fib.m("java/util/concurrent/RecursiveTask.<init>:()V");
      uint16_t mSelfInit = fib.m("Core5FibTask.<init>:(I)V");
      uint16_t mFork = fib.m("java/util/concurrent/RecursiveTask.fork:()Ljava/util/concurrent/ForkJoinTask;");
      uint16_t mJoin = fib.m("java/util/concurrent/ForkJoinTask.join:()Ljava/lang/Object;");
      uint16_t mComp = fib.m("Core5FibTask.compute:()Ljava/lang/Object;");
      uint16_t cInt = fib.addClass("java/lang/Integer");
      uint16_t mBox = fib.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;"), mUnbox = fib.m("java/lang/Integer.intValue:()I");
      {
        ByteBuf c;
        c.u1(0x2a);
        c.isp(mRtInit);
        c.put({0x2a, 0x1b});
        c.pf(fN);
        c.u1(0xb1);
        fib.addMethod(0x0001, "<init>", "(I)V", 2, 2, c);
      }
      {
        ByteBuf c;
        c.u1(0x2a);
        c.gf(fN);
        c.put({0x59, 0x04});  // if (n <= 1) return Integer.valueOf(n)
        size_t recurse = c.br(0xa3);
        c.is(mBox);
        c.u1(0xb0);
        c.patchBrHere(recurse);
        c.u1(0x3c);  // loc1 = n
        c.op2(0xbb, cFib);
        c.put({0x59, 0x1b, 0x04, 0x64});
        c.isp(mSelfInit);
        c.iv(mFork);
        c.u1(0x4d);  // loc2 = f1
        c.op2(0xbb, cFib);
        c.put({0x59, 0x1b, 0x05, 0x64});
        c.isp(mSelfInit);
        c.iv(mComp);
        c.op2(0xc0, cInt);
        c.iv(mUnbox);
        c.u1(0x2c);
        c.iv(mJoin);
        c.op2(0xc0, cInt);
        c.iv(mUnbox);
        c.u1(0x60);
        c.is(mBox);
        c.u1(0xb0);
        fib.addMethod(0x0001, "compute", "()Ljava/lang/Object;", 5, 3, c);
      }
      if (!fib.loadInto(rt))
        return fprintf(stderr, "FAIL Core5FibTask load\n"), 1;
    }
    // Helper Peer Runnable for Phaser + Exchanger + SynchronousQueue
    {
      ClassWriter peer("Core5ConcPeer", "java/lang/Object");
      peer.addInterface("java/lang/Runnable");
      peer.addField(0x0001, "ph", "Ljava/util/concurrent/Phaser;");
      peer.addField(0x0001, "ex", "Ljava/util/concurrent/Exchanger;");
      peer.addField(0x0001, "sq", "Ljava/util/concurrent/SynchronousQueue;");
      peer.addField(0x0001, "got", "Ljava/lang/String;");
      uint16_t fPh = peer.f("Core5ConcPeer.ph:Ljava/util/concurrent/Phaser;");
      uint16_t fEx = peer.f("Core5ConcPeer.ex:Ljava/util/concurrent/Exchanger;");
      uint16_t fSq = peer.f("Core5ConcPeer.sq:Ljava/util/concurrent/SynchronousQueue;");
      uint16_t fGot = peer.f("Core5ConcPeer.got:Ljava/lang/String;");
      uint16_t mObjInit = peer.m("java/lang/Object.<init>:()V");
      uint16_t mPhArr = peer.m("java/util/concurrent/Phaser.arriveAndAwaitAdvance:()I");
      uint16_t mPhDereg = peer.m("java/util/concurrent/Phaser.arriveAndDeregister:()I");
      uint16_t mExEx = peer.m("java/util/concurrent/Exchanger.exchange:(Ljava/lang/Object;)Ljava/lang/Object;");
      uint16_t mSqPut = peer.m("java/util/concurrent/SynchronousQueue.put:(Ljava/lang/Object;)V");
      uint16_t cStr = peer.addClass("java/lang/String"), sBeta = peer.addString("beta"), sHandoff = peer.addString("handoff");
      {
        ByteBuf c;
        c.u1(0x2a);
        c.isp(mObjInit);
        c.put({0x2a, 0x2b});
        c.pf(fPh);
        c.put({0x2a, 0x2c});
        c.pf(fEx);
        c.put({0x2a, 0x2d});
        c.pf(fSq);
        c.u1(0xb1);
        peer.addMethod(0x0001, "<init>", "(Ljava/util/concurrent/Phaser;Ljava/util/concurrent/Exchanger;Ljava/util/concurrent/SynchronousQueue;)V", 2, 4, c);
      }
      {
        ByteBuf c;
        c.u1(0x2a);
        c.gf(fPh);
        c.iv(mPhArr);
        c.put({0x57, 0x2a, 0x2a});
        c.gf(fEx);
        c.ldc(sBeta);
        c.iv(mExEx);
        c.op2(0xc0, cStr);
        c.pf(fGot);
        c.u1(0x2a);
        c.gf(fSq);
        c.ldc(sHandoff);
        c.iv(mSqPut);
        c.u1(0x2a);
        c.gf(fPh);
        c.iv(mPhDereg);
        c.put({0x57, 0xb1});
        peer.addMethod(0x0001, "run", "()V", 3, 1, c);
      }
      if (!peer.loadInto(rt))
        return fprintf(stderr, "FAIL Core5ConcPeer load\n"), 1;
    }
    // Helper class for StackWalker.getCallerClass & String.transform & ScopedValue.call/run
    {
      ClassWriter hlp("Core5LangHelper", "java/lang/Object");
      hlp.addInterface("java/util/function/Function");
      hlp.addInterface("java/util/concurrent/Callable");
      hlp.addInterface("java/lang/Runnable");
      hlp.addField(0x0001, "sv", "Ljava/lang/ScopedValue;");
      hlp.addField(0x0001, "seen", "Ljava/lang/String;");
      uint16_t fSv = hlp.f("Core5LangHelper.sv:Ljava/lang/ScopedValue;"), fSeen = hlp.f("Core5LangHelper.seen:Ljava/lang/String;");
      uint16_t mObjInit = hlp.m("java/lang/Object.<init>:()V");
      uint16_t cStr = hlp.addClass("java/lang/String"), mUpper = hlp.m("java/lang/String.toUpperCase:()Ljava/lang/String;");
      uint16_t mSvGet = hlp.m("java/lang/ScopedValue.get:()Ljava/lang/Object;");
      uint16_t mSwInst = hlp.m("java/lang/StackWalker.getInstance:(Ljava/lang/StackWalker$Option;)Ljava/lang/StackWalker;");
      uint16_t mSwCaller = hlp.m("java/lang/StackWalker.getCallerClass:()Ljava/lang/Class;");
      uint16_t fOptRet = hlp.f("java/lang/StackWalker$Option.RETAIN_CLASS_REFERENCE:Ljava/lang/StackWalker$Option;");
      {
        ByteBuf c;
        c.u1(0x2a);
        c.isp(mObjInit);
        c.put({0x2a, 0x2b});
        c.pf(fSv);
        c.u1(0xb1);
        hlp.addMethod(0x0001, "<init>", "(Ljava/lang/ScopedValue;)V", 2, 2, c);
      }
      {
        ByteBuf c;
        c.u1(0x2b);
        c.op2(0xc0, cStr);
        c.iv(mUpper);
        c.u1(0xb0);
        hlp.addMethod(0x0001, "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", 2, 2, c);
      }
      {
        ByteBuf c;
        c.u1(0x2a);
        c.gf(fSv);
        c.iv(mSvGet);
        c.u1(0xb0);
        hlp.addMethod(0x0001, "call", "()Ljava/lang/Object;", 2, 1, c);
      }
      {
        ByteBuf c;
        c.put({0x2a, 0x2a});
        c.gf(fSv);
        c.iv(mSvGet);
        c.op2(0xc0, cStr);
        c.pf(fSeen);
        c.u1(0xb1);
        hlp.addMethod(0x0001, "run", "()V", 2, 1, c);
      }
      {
        ByteBuf c;
        c.op2(0xb2, fOptRet);
        c.is(mSwInst);
        c.iv(mSwCaller);
        c.u1(0xb0);
        hlp.addMethod(0x0009, "whoCalledMe", "()Ljava/lang/Class;", 2, 0, c);
      }
      if (!hlp.loadInto(rt))
        return fprintf(stderr, "FAIL Core5LangHelper load\n"), 1;
    }

    ClassWriter cw("Core5ConcLangCryptoTest", "java/lang/Object");
    uint16_t cSelf = cw.thisCls, cFib = cw.addClass("Core5FibTask"), cPeer = cw.addClass("Core5ConcPeer");
    uint16_t cHlp = cw.addClass("Core5LangHelper"), cTh = cw.addClass("java/lang/Thread");
    uint16_t cPh = cw.addClass("java/util/concurrent/Phaser"), cEx = cw.addClass("java/util/concurrent/Exchanger");
    uint16_t cSq = cw.addClass("java/util/concurrent/SynchronousQueue"), cPbq = cw.addClass("java/util/concurrent/PriorityBlockingQueue");
    uint16_t cInt = cw.addClass("java/lang/Integer"), cObj = cw.addClass("java/lang/Object");
    uint16_t cPbe = cw.addClass("javax/crypto/spec/PBEKeySpec");
    uint16_t cX509 = cw.addClass("java/security/spec/X509EncodedKeySpec"), cPkcs8 = cw.addClass("java/security/spec/PKCS8EncodedKeySpec");
    uint16_t mFjpCom = cw.m("java/util/concurrent/ForkJoinPool.commonPool:()Ljava/util/concurrent/ForkJoinPool;");
    uint16_t mFjpInv = cw.m("java/util/concurrent/ForkJoinPool.invoke:(Ljava/util/concurrent/ForkJoinTask;)Ljava/lang/Object;");
    uint16_t mFibInit = cw.m("Core5FibTask.<init>:(I)V");
    uint16_t mIntBox = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;"), mIntVal = cw.m("java/lang/Integer.intValue:()I");
    uint16_t mPhInit = cw.m("java/util/concurrent/Phaser.<init>:(I)V");
    uint16_t mPhReg = cw.m("java/util/concurrent/Phaser.register:()I");
    uint16_t mPhArr = cw.m("java/util/concurrent/Phaser.arriveAndAwaitAdvance:()I");
    uint16_t mPhGet = cw.m("java/util/concurrent/Phaser.getPhase:()I");
    uint16_t mExInit = cw.m("java/util/concurrent/Exchanger.<init>:()V");
    uint16_t mExEx = cw.m("java/util/concurrent/Exchanger.exchange:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mSqInit = cw.m("java/util/concurrent/SynchronousQueue.<init>:()V");
    uint16_t mSqTake = cw.m("java/util/concurrent/SynchronousQueue.take:()Ljava/lang/Object;");
    uint16_t mPbqInit = cw.m("java/util/concurrent/PriorityBlockingQueue.<init>:()V");
    uint16_t mPbqPut = cw.m("java/util/concurrent/PriorityBlockingQueue.put:(Ljava/lang/Object;)V");
    uint16_t mPbqTake = cw.m("java/util/concurrent/PriorityBlockingQueue.take:()Ljava/lang/Object;");
    uint16_t mTlrCur = cw.m("java/util/concurrent/ThreadLocalRandom.current:()Ljava/util/concurrent/ThreadLocalRandom;");
    uint16_t mTlrInt = cw.m("java/util/concurrent/ThreadLocalRandom.nextInt:(II)I");
    uint16_t mTlrLong = cw.m("java/util/concurrent/ThreadLocalRandom.nextLong:(J)J");
    uint16_t mTlrDbl = cw.m("java/util/concurrent/ThreadLocalRandom.nextDouble:()D");
    uint16_t mPeerInit = cw.m("Core5ConcPeer.<init>:(Ljava/util/concurrent/Phaser;Ljava/util/concurrent/Exchanger;Ljava/util/concurrent/SynchronousQueue;)V");
    uint16_t fPeerGot = cw.f("Core5ConcPeer.got:Ljava/lang/String;");
    uint16_t mThInit = cw.m("java/lang/Thread.<init>:(Ljava/lang/Runnable;)V");
    uint16_t mThStart = cw.m("java/lang/Thread.start:()V"), mThJoin = cw.m("java/lang/Thread.join:()V");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z"), mStrBytes = cw.m("java/lang/String.getBytes:()[B");
    uint16_t mStrChars = cw.m("java/lang/String.toCharArray:()[C");
    uint16_t mStrInd = cw.m("java/lang/String.indent:(I)Ljava/lang/String;");
    uint16_t mStrStripInd = cw.m("java/lang/String.stripIndent:()Ljava/lang/String;");
    uint16_t mStrEsc = cw.m("java/lang/String.translateEscapes:()Ljava/lang/String;");
    uint16_t mStrFmted = cw.m("java/lang/String.formatted:([Ljava/lang/Object;)Ljava/lang/String;");
    uint16_t mStrXform = cw.m("java/lang/String.transform:(Ljava/util/function/Function;)Ljava/lang/Object;");
    uint16_t mStrSwd = cw.m("java/lang/String.splitWithDelimiters:(Ljava/lang/String;I)[Ljava/lang/String;");
    uint16_t mStrChStr = cw.m("java/lang/String.chars:()Ljava/util/stream/IntStream;");
    uint16_t mStrCpStr = cw.m("java/lang/String.codePoints:()Ljava/util/stream/IntStream;");
    uint16_t mIsSum = cw.im("java/util/stream/IntStream.sum:()I"), mIsCnt = cw.im("java/util/stream/IntStream.count:()J");
    uint16_t mHlpInit = cw.m("Core5LangHelper.<init>:(Ljava/lang/ScopedValue;)V");
    uint16_t fHlpSeen = cw.f("Core5LangHelper.seen:Ljava/lang/String;");
    uint16_t mWhoCalled = cw.m("Core5LangHelper.whoCalledMe:()Ljava/lang/Class;");
    uint16_t mPhCur = cw.m("java/lang/ProcessHandle.current:()Ljava/lang/ProcessHandle;");
    uint16_t mPhPid = cw.m("java/lang/ProcessHandle.pid:()J"), mPhAlive = cw.m("java/lang/ProcessHandle.isAlive:()Z");
    uint16_t mPhInfo = cw.m("java/lang/ProcessHandle.info:()Ljava/lang/ProcessHandle$Info;");
    uint16_t mInfoCmd = cw.m("java/lang/ProcessHandle$Info.command:()Ljava/util/Optional;");
    uint16_t mOptPres = cw.m("java/util/Optional.isPresent:()Z");
    uint16_t mSvNew = cw.m("java/lang/ScopedValue.newInstance:()Ljava/lang/ScopedValue;");
    uint16_t mSvIsB = cw.m("java/lang/ScopedValue.isBound:()Z");
    uint16_t mSvOr = cw.m("java/lang/ScopedValue.orElse:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mSvWhere = cw.m("java/lang/ScopedValue.where:(Ljava/lang/ScopedValue;Ljava/lang/Object;)Ljava/lang/ScopedValue$Carrier;");
    uint16_t mSvCall = cw.m("java/lang/ScopedValue$Carrier.call:(Ljava/util/concurrent/Callable;)Ljava/lang/Object;");
    uint16_t mSvRun = cw.m("java/lang/ScopedValue$Carrier.run:(Ljava/lang/Runnable;)V");
    uint16_t mSkfInst = cw.m("javax/crypto/SecretKeyFactory.getInstance:(Ljava/lang/String;)Ljavax/crypto/SecretKeyFactory;");
    uint16_t mSkfGen = cw.m("javax/crypto/SecretKeyFactory.generateSecret:(Ljava/security/spec/KeySpec;)Ljavax/crypto/SecretKey;");
    uint16_t mSkEnc = cw.im("javax/crypto/SecretKey.getEncoded:()[B");
    uint16_t mPbeInit = cw.m("javax/crypto/spec/PBEKeySpec.<init>:([C[BII)V");
    uint16_t mHfOf = cw.m("java/util/HexFormat.of:()Ljava/util/HexFormat;");
    uint16_t mHfFmt = cw.m("java/util/HexFormat.formatHex:([B)Ljava/lang/String;");
    uint16_t mKpgGet = cw.m("java/security/KeyPairGenerator.getInstance:(Ljava/lang/String;)Ljava/security/KeyPairGenerator;");
    uint16_t mKpgGen = cw.m("java/security/KeyPairGenerator.generateKeyPair:()Ljava/security/KeyPair;");
    uint16_t mKpPub = cw.m("java/security/KeyPair.getPublic:()Ljava/security/PublicKey;");
    uint16_t mKpPriv = cw.m("java/security/KeyPair.getPrivate:()Ljava/security/PrivateKey;");
    uint16_t mPubEnc = cw.im("java/security/PublicKey.getEncoded:()[B");
    uint16_t mPrivEnc = cw.im("java/security/PrivateKey.getEncoded:()[B");
    uint16_t mKfGet = cw.m("java/security/KeyFactory.getInstance:(Ljava/lang/String;)Ljava/security/KeyFactory;");
    uint16_t mKfPub = cw.m("java/security/KeyFactory.generatePublic:(Ljava/security/spec/KeySpec;)Ljava/security/PublicKey;");
    uint16_t mKfPriv = cw.m("java/security/KeyFactory.generatePrivate:(Ljava/security/spec/KeySpec;)Ljava/security/PrivateKey;");
    uint16_t mX509Init = cw.m("java/security/spec/X509EncodedKeySpec.<init>:([B)V");
    uint16_t mPkcs8Init = cw.m("java/security/spec/PKCS8EncodedKeySpec.<init>:([B)V");
    uint16_t mSigGet = cw.m("java/security/Signature.getInstance:(Ljava/lang/String;)Ljava/security/Signature;");
    uint16_t mSigInitS = cw.m("java/security/Signature.initSign:(Ljava/security/PrivateKey;)V");
    uint16_t mSigInitV = cw.m("java/security/Signature.initVerify:(Ljava/security/PublicKey;)V");
    uint16_t mSigUpd = cw.m("java/security/Signature.update:([B)V");
    uint16_t mSigSign = cw.m("java/security/Signature.sign:()[B"), mSigVer = cw.m("java/security/Signature.verify:([B)Z");
    uint16_t mMdEq = cw.m("java/security/MessageDigest.isEqual:([B[B)Z");

    uint16_t sAlpha = cw.addString("alpha"), sBeta = cw.addString("beta"), sHandoff = cw.addString("handoff");
    uint16_t sIndIn = cw.addString("a\nb"), sIndOut = cw.addString("  a\n  b\n");
    uint16_t sSiIn = cw.addString("    x\n      y\n    z"), sSiOut = cw.addString("x\n  y\nz");
    uint16_t sEscIn = cw.addString("a\\tb\\nc\\s\\101"), sEscOut = cw.addString("a\tb\nc A");
    uint16_t sFmtedIn = cw.addString("n=%d"), sFmtedOut = cw.addString("n=7");
    uint16_t sHi = cw.addString("hi"), sHI = cw.addString("HI");
    uint16_t sSwdIn = cw.addString("a,b;c"), sSwdRx = cw.addString("[,;]"), sSemi = cw.addString(";");
    uint16_t sUtf = cw.addString("A\xc3\xa9");  // "Aé" -> 2 codePoints
    uint16_t sDef = cw.addString("def"), sV1 = cw.addString("v1"), sV2 = cw.addString("v2");
    uint16_t sPbkdf256 = cw.addString("PBKDF2WithHmacSHA256"), sPbkdf512 = cw.addString("PBKDF2WithHmacSHA512");
    uint16_t sPass = cw.addString("password"), sSalt = cw.addString("salt");
    uint16_t sRfcVec = cw.addString("120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b");
    uint16_t sEd = cw.addString("Ed25519"), sMsg = cw.addString("kf-msg");

    // testConcurrent() -> bits 1|2|4|8 = 15
    {
      ByteBuf c;
      c.put({0x03, 0x3b});
      // bit 1: ForkJoinPool.commonPool().invoke(new Core5FibTask(10)) == 55
      c.is(mFjpCom);
      c.op2(0xbb, cFib);
      c.put({0x59, 0x10, 10});
      c.isp(mFibInit);
      c.iv(mFjpInv);
      c.op2(0xc0, cInt);
      c.iv(mIntVal);
      c.put({0x10, 55});
      c.condBit(0, 0xa0, 1);

      // bit 2: Phaser + Exchanger + SynchronousQueue across 2 threads
      c.op2(0xbb, cPh);
      c.put({0x59, 0x04});
      c.isp(mPhInit);
      c.put({0x4c, 0x2b});
      c.iv(mPhReg);
      c.u1(0x57);  // 2 parties
      c.newObj(cEx, mExInit);
      c.u1(0x4d);
      c.newObj(cSq, mSqInit);
      c.u1(0x4e);
      c.op2(0xbb, cPeer);
      c.put({0x59, 0x2b, 0x2c, 0x2d});
      c.isp(mPeerInit);
      c.put({0x3a, 4});
      c.op2(0xbb, cTh);
      c.put({0x59, 0x19, 4});
      c.isp(mThInit);
      c.put({0x3a, 5, 0x19, 5});
      c.iv(mThStart);
      c.u1(0x2b);
      c.iv(mPhArr);  // phase 1
      c.u1(0x2c);
      c.ldc(sAlpha);
      c.iv(mExEx);
      c.ldc(sBeta);
      c.iv(mStrEq);  // +1
      c.put({0x60, 0x2d});
      c.iv(mSqTake);
      c.ldc(sHandoff);
      c.iv(mStrEq);  // +1
      c.put({0x60, 0x19, 5});
      c.iv(mThJoin);
      c.put({0x19, 4});
      c.gf(fPeerGot);
      c.ldc(sAlpha);
      c.iv(mStrEq);  // +1
      c.put({0x60, 0x2b});
      c.iv(mPhGet);         // +1 (phase still 1; peer deregistered)
      c.put({0x60, 0x08});  // 1+1+1+1+1 = 5
      c.condBit(0, 0xa0, 2);

      // bit 4: PriorityBlockingQueue ordering (30, 10, 20 -> 10, 20, 30)
      c.newObj(cPbq, mPbqInit);
      c.put({0x4c, 0x2b, 0x10, 30});
      c.is(mIntBox);
      c.iv(mPbqPut);
      c.put({0x2b, 0x10, 10});
      c.is(mIntBox);
      c.iv(mPbqPut);
      c.put({0x2b, 0x10, 20});
      c.is(mIntBox);
      c.iv(mPbqPut);
      c.u1(0x2b);
      c.iv(mPbqTake);
      c.op2(0xc0, cInt);
      c.iv(mIntVal);  // 10
      c.put({0x10, 100, 0x68, 0x2b});
      c.iv(mPbqTake);
      c.op2(0xc0, cInt);
      c.iv(mIntVal);  // 20
      c.put({0x60, 0x2b});
      c.iv(mPbqTake);
      c.op2(0xc0, cInt);
      c.iv(mIntVal);  // 30 -> 1000 + 20 + 30 = 1050
      c.put({0x60, 0x11, 4, 26});
      c.condBit(0, 0xa0, 4);

      // bit 8: ThreadLocalRandom bounds
      c.is(mTlrCur);
      c.put({0x4c, 0x2b, 0x10, 10, 0x10, 20});
      c.iv(mTlrInt);
      c.put({0x59, 0x10, 10});
      size_t ok1 = c.br(0xa1);
      c.put({0x10, 20});
      size_t ok2 = c.br(0xa2);
      c.u1(0x2b);
      c.put({0x10, 100, 0x85});
      c.iv(mTlrLong);
      c.put({0x09, 0x94});
      size_t ok3 = c.br(0x9b);
      c.u1(0x2b);
      c.iv(mTlrDbl);
      c.put({0x0e, 0x97});
      size_t ok4 = c.br(0x9b);
      c.put({0x1a, 0x10, 8, 0x80, 0x3b});
      size_t doneTlr = c.br(0xa7);
      c.patchBrHere(ok1);
      c.u1(0x57);
      c.patchBrHere(ok2);
      c.patchBrHere(ok3);
      c.patchBrHere(ok4);
      c.patchBrHere(doneTlr);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testConcurrent", "()I", 8, 6, c);
    }

    // testStringLangCrypto() -> bits 1|2|4|8|16|32 = 63
    {
      ByteBuf c;
      c.put({0x03, 0x3b});
      // bit 1: String Java 11-21 (indent, stripIndent, translateEscapes, formatted, transform, splitWithDelimiters, chars, codePoints)
      c.ldc(sIndIn);
      c.u1(0x05);
      c.iv(mStrInd);
      c.ldc(sIndOut);
      c.iv(mStrEq);  // 1
      c.ldc(sSiIn);
      c.iv(mStrStripInd);
      c.ldc(sSiOut);
      c.iv(mStrEq);
      c.u1(0x60);  // 2
      c.ldc(sEscIn);
      c.iv(mStrEsc);
      c.ldc(sEscOut);
      c.iv(mStrEq);
      c.u1(0x60);  // 3
      c.ldc(sFmtedIn);
      c.u1(0x04);
      c.op2(0xbd, cObj);
      c.put({0x59, 0x03, 0x10, 7});
      c.is(mIntBox);
      c.u1(0x53);
      c.iv(mStrFmted);
      c.ldc(sFmtedOut);
      c.iv(mStrEq);
      c.u1(0x60);  // 4
      c.ldc(sHi);
      c.op2(0xbb, cHlp);
      c.put({0x59, 0x01});
      c.isp(mHlpInit);
      c.iv(mStrXform);
      c.ldc(sHI);
      c.iv(mStrEq);
      c.u1(0x60);  // 5
      c.ldc(sSwdIn);
      c.ldc(sSwdRx);
      c.u1(0x03);
      c.iv(mStrSwd);
      c.put({0x4c, 0x2b, 0xbe, 0x60, 0x2b, 0x06, 0x32});  // +5 (len), arr[3] == ";"
      c.ldc(sSemi);
      c.iv(mStrEq);
      c.u1(0x60);  // 11
      c.ldc(sHi);
      c.iv(mStrChStr);
      c.op2(0xb9, mIsSum);
      c.put({1, 0, 0x60});  // +'h'+'i' (104+105=209)
      c.ldc(sUtf);
      c.iv(mStrCpStr);
      c.op2(0xb9, mIsCnt);
      c.put({1, 0, 0x88, 0x60});  // +2 -> 11 + 209 + 2 = 222
      c.put({0x11, 0, 222});
      c.condBit(0, 0xa0, 1);

      // bit 2: ProcessHandle (current, pid > 0, isAlive, info.command.isPresent)
      c.is(mPhCur);
      c.put({0x4c, 0x2b});
      c.iv(mPhPid);
      c.put({0x09, 0x94});
      size_t pidBad = c.br(0x9e);
      c.u1(0x04);
      size_t pidDone = c.br(0xa7);
      c.patchBrHere(pidBad);
      c.u1(0x03);
      c.patchBrHere(pidDone);
      c.u1(0x2b);
      c.iv(mPhAlive);
      c.put({0x60, 0x2b});
      c.iv(mPhInfo);
      c.iv(mInfoCmd);
      c.iv(mOptPres);
      c.put({0x60, 0x06});  // 3
      c.condBit(0, 0xa0, 2);

      // bit 4: StackWalker.getCallerClass() from Core5LangHelper.whoCalledMe() == Core5ConcLangCryptoTest.class
      c.is(mWhoCalled);
      c.ldc(cSelf);
      c.condBit(0, 0xa6, 4);

      // bit 8: ScopedValue (unbound -> orElse, where.call -> v1, where.run -> v2, unbound after)
      c.is(mSvNew);
      c.put({0x4c, 0x2b});  // loc1 = sv
      c.ldc(sDef);
      c.iv(mSvOr);
      c.ldc(sDef);
      c.iv(mStrEq);  // 1
      c.u1(0x2b);
      c.iv(mSvIsB);  // 0
      c.u1(0x64);    // 1 - 0 = 1
      c.op2(0xbb, cHlp);
      c.put({0x59, 0x2b});
      c.isp(mHlpInit);
      c.put({0x4d, 0x2b});  // loc2 = hlp
      c.ldc(sV1);
      c.is(mSvWhere);
      c.u1(0x2c);
      c.iv(mSvCall);
      c.ldc(sV1);
      c.iv(mStrEq);  // +1 = 2
      c.put({0x60, 0x2b});
      c.ldc(sV2);
      c.is(mSvWhere);
      c.u1(0x2c);
      c.iv(mSvRun);
      c.u1(0x2c);
      c.gf(fHlpSeen);
      c.ldc(sV2);
      c.iv(mStrEq);  // +1 = 3
      c.put({0x60, 0x2b});
      c.iv(mSvIsB);         // 0 after scope exit
      c.put({0x64, 0x06});  // 3 - 0 == 3
      c.condBit(0, 0xa0, 8);

      // bit 16: SecretKeyFactory PBKDF2WithHmacSHA256 (exact RFC test vector!) + PBKDF2WithHmacSHA512 + MessageDigest.isEqual
      c.ldc(sPbkdf256);
      c.is(mSkfInst);
      c.op2(0xbb, cPbe);
      c.u1(0x59);
      c.ldc(sPass);
      c.iv(mStrChars);
      c.ldc(sSalt);
      c.iv(mStrBytes);
      c.put({0x04, 0x11, 1, 0});  // iter=1, keyLen=256 bits
      c.isp(mPbeInit);
      c.iv(mSkfGen);
      c.op2(0xb9, mSkEnc);
      c.put({1, 0, 0x4c});  // loc1 = dk256
      c.is(mHfOf);
      c.u1(0x2b);
      c.iv(mHfFmt);
      c.ldc(sRfcVec);
      c.iv(mStrEq);  // 1
      // PBKDF2WithHmacSHA512 -> 64 bytes
      c.ldc(sPbkdf512);
      c.is(mSkfInst);
      c.op2(0xbb, cPbe);
      c.u1(0x59);
      c.ldc(sPass);
      c.iv(mStrChars);
      c.ldc(sSalt);
      c.iv(mStrBytes);
      c.put({0x04, 0x11, 2, 0});  // 512 bits = 64 bytes
      c.isp(mPbeInit);
      c.iv(mSkfGen);
      c.op2(0xb9, mSkEnc);
      c.put({1, 0, 0x4d, 0x2c, 0xbe, 0x60});  // +64 = 65
      // MessageDigest.isEqual(dk256, dk256) == 1 && !isEqual(dk256, dk512)
      c.put({0x2b, 0x2b});
      c.is(mMdEq);
      c.put({0x60, 0x2b, 0x2c});
      c.is(mMdEq);
      c.put({0x64, 0x10, 66});  // 65 + 1 - 0 == 66
      c.condBit(0, 0xa0, 16);

      // bit 32: KeyFactory + X509EncodedKeySpec + PKCS8EncodedKeySpec round-trip with Ed25519 Signature
      c.ldc(sEd);
      c.is(mKpgGet);
      c.iv(mKpgGen);
      c.u1(0x4c);  // loc1 = kp
      c.ldc(sEd);
      c.is(mKfGet);
      c.put({0x4d, 0x2c});  // loc2 = kf
      c.op2(0xbb, cX509);
      c.put({0x59, 0x2b});
      c.iv(mKpPub);
      c.op2(0xb9, mPubEnc);
      c.put({1, 0});
      c.isp(mX509Init);
      c.iv(mKfPub);
      c.put({0x4e, 0x2c});  // loc3 = pub2
      c.op2(0xbb, cPkcs8);
      c.put({0x59, 0x2b});
      c.iv(mKpPriv);
      c.op2(0xb9, mPrivEnc);
      c.put({1, 0});
      c.isp(mPkcs8Init);
      c.iv(mKfPriv);
      c.put({0x3a, 4});  // loc4 = priv2
      c.ldc(sEd);
      c.is(mSigGet);
      c.put({0x3a, 5, 0x19, 5, 0x19, 4});
      c.iv(mSigInitS);
      c.put({0x19, 5});
      c.ldc(sMsg);
      c.iv(mStrBytes);
      c.iv(mSigUpd);
      c.put({0x19, 5});
      c.iv(mSigSign);
      c.put({0x3a, 6, 0x19, 5, 0x2d});
      c.iv(mSigInitV);
      c.put({0x19, 5});
      c.ldc(sMsg);
      c.iv(mStrBytes);
      c.iv(mSigUpd);
      c.put({0x19, 5, 0x19, 6});
      c.iv(mSigVer);
      c.condBit(0, 0x99, 32);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testStringLangCrypto", "()I", 10, 7, c);
    }
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL Core5ConcLangCryptoTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return 1;
    JClass* tc = rt.findClass("Core5ConcLangCryptoTest");
    if (!runInterpAndJit(rt, tc, "testConcurrent", "()I", 15))
      return 1;
    if (!runInterpAndJit(rt, tc, "testStringLangCrypto", "()I", 63))
      return 1;
    gThreadStates.clear();
    gHeap.freeAll();
  }

  return 0;
}

// --- Round 6: Correctness Audit & Core 6 Stdlib Tests (interp == JIT --verify-ir) ---
__attribute__((noinline, cold)) static int runJvmCore6Tests(bool verifyIr, bool dumpIr) {
  auto runBoth = [&](JvmRuntime& rt, JClass* tc, const char* mn, const char* md, const std::vector<JVal>& args, int32_t expect) -> bool {
    JMethod* m = rt.findMethod(tc, mn, md);
    if (!m || !m->jitFn)
      return fprintf(stderr, "FAIL Core6 %s.%s: missing or not JITted\n", tc->name.c_str(), mn), false;
    bool savedJit = rt.jitEnabled;
    rt.jitEnabled = false;
    int32_t iv = interpret(rt, *tc, *m, args).i();
    rt.jitEnabled = savedJit;
    JVal jv;
    if (!callJitFn(m, args, jv))
      return fprintf(stderr, "FAIL Core6 %s.%s: callJitFn failed\n", tc->name.c_str(), mn), false;
    if (iv != expect || jv.i() != expect)
      return fprintf(stderr, "FAIL Core6 %s.%s: interp=%d jit=%d expected=%d\n", tc->name.c_str(), mn, iv, jv.i(), expect), false;
    return true;
  };

  // === Part A: JVMS & JIT Correctness Audit ===
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);

    // Helper class Core6Body { double x, vx; }
    {
      ClassWriter bw("Core6Body");
      uint16_t mObjInit = bw.m("java/lang/Object.<init>:()V");
      uint16_t fx = bw.f("Core6Body.x:D"), fvx = bw.f("Core6Body.vx:D");
      bw.addField(0x0001, "x", "D");
      bw.addField(0x0001, "vx", "D");
      ByteBuf c;
      c.u1(0x2a);
      c.isp(mObjInit);
      c.put({0x2a, 0x27});
      c.pf(fx);
      c.put({0x2a, 0x29});
      c.pf(fvx);
      c.u1(0xb1);
      bw.addMethod(0x0001, "<init>", "(DD)V", 4, 5, c);
      if (!bw.loadInto(rt))
        return 1;
    }

    // Helper class BadClinit6 { static int val; static { throw new RuntimeException("boom"); } }
    {
      ClassWriter cw("BadClinit6");
      uint16_t cRe = cw.addClass("java/lang/RuntimeException");
      uint16_t mReInit = cw.m("java/lang/RuntimeException.<init>:(Ljava/lang/String;)V");
      uint16_t sBoom = cw.addString("boom");
      cw.addField(0x0009, "val", "I");
      ByteBuf c;
      c.op2(0xbb, cRe);
      c.u1(0x59);
      c.ldc(sBoom);
      c.isp(mReInit);
      c.u1(0xbf);
      cw.addMethod(0x0008, "<clinit>", "()V", 3, 1, c);
      if (!cw.loadInto(rt))
        return 1;
    }

    ClassWriter cw("Core6CorrectTest");
    uint16_t cAe = cw.addClass("java/lang/ArithmeticException");
    uint16_t cAse = cw.addClass("java/lang/ArrayStoreException");
    uint16_t cNase = cw.addClass("java/lang/NegativeArraySizeException");
    uint16_t cNpe = cw.addClass("java/lang/NullPointerException");
    uint16_t cEiie = cw.addClass("java/lang/ExceptionInInitializerError");
    uint16_t cNcdfe = cw.addClass("java/lang/NoClassDefFoundError");
    uint16_t cObjArr = cw.addClass("[Ljava/lang/Object;");
    uint16_t cClonArr = cw.addClass("[Ljava/lang/Cloneable;");
    uint16_t cStrArr = cw.addClass("[Ljava/lang/String;");
    uint16_t cInt2D = cw.addClass("[[I");
    uint16_t cClone = cw.addClass("java/lang/Cloneable");
    uint16_t cSer = cw.addClass("java/io/Serializable");
    uint16_t cStr = cw.addClass("java/lang/String");
    uint16_t cBody = cw.addClass("Core6Body");
    uint16_t mBodyInit = cw.m("Core6Body.<init>:(DD)V");
    uint16_t fBodyX = cw.f("Core6Body.x:D");
    uint16_t fBodyVx = cw.f("Core6Body.vx:D");
    uint16_t fBadVal = cw.f("BadClinit6.val:I");
    uint16_t mIntBox = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mThrCause = cw.m("java/lang/Throwable.getCause:()Ljava/lang/Throwable;");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mPromoLoop = cw.m("Core6CorrectTest.promoLoop:(LCore6Body;[LCore6Body;)V");
    uint16_t mNestedPromo = cw.m("Core6CorrectTest.nestedPromo:([LCore6Body;)D");
    uint16_t kIntMin = cw.addInt(INT32_MIN);
    uint16_t kIntMax = cw.addInt(INT32_MAX);
    uint16_t kLongMin = cw.addLong(INT64_MIN);
    uint16_t kLongMax = cw.addLong(INT64_MAX);
    uint16_t kD2e31 = cw.addDouble(2147483648.0);
    uint16_t kDn2e31 = cw.addDouble(-2147483649.0);
    uint16_t kD1e30 = cw.addDouble(1e30);
    uint16_t kDn1e30 = cw.addDouble(-1e30);
    uint16_t kD429 = cw.addDouble(42.9);
    uint16_t kDn429 = cw.addDouble(-42.9);
    uint16_t kD1e20 = cw.addDouble(1e20);
    uint16_t kDn1e20 = cw.addDouble(-1e20);
    uint16_t kD2 = cw.addDouble(2.0);
    uint16_t kD3 = cw.addDouble(3.0);
    uint16_t kD5 = cw.addDouble(5.0);
    uint16_t kD7 = cw.addDouble(7.0);
    uint16_t kD11 = cw.addDouble(11.0);
    uint16_t sOk = cw.addString("ok");
    uint16_t sWide = cw.addString("wide!");

    // 1. testDivRem(int neg1, int zero, long lneg1, long lzero) -> 63
    {
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      c.put({0x03, 0x36, 6});  // score = 0 (loc 6)
      // bit 1: INT32_MIN / neg1 == INT32_MIN && INT32_MIN % neg1 == 0
      c.ldc(kIntMin);
      c.put({0x1a, 0x6c});  // idiv
      c.ldc(kIntMin);
      c.condBit(6, 0xa0, 1);
      c.ldc(kIntMin);
      c.put({0x1a, 0x70});  // irem
      c.condBit(6, 0x9a, 2);
      // bit 4: INT32_MIN / -1 (const) == INT32_MIN && INT32_MIN % -1 (const) == 0
      c.ldc(kIntMin);
      c.put({0x02, 0x6c});
      c.ldc(kIntMin);
      c.u1(0x64);  // 0
      c.ldc(kIntMin);
      c.put({0x02, 0x70, 0x60});  // + 0 = 0
      c.condBit(6, 0x9a, 4);
      // bit 8: INT64_MIN / lneg1 == INT64_MIN && INT64_MIN % lneg1 == 0L
      c.op2(0x14, kLongMin);
      c.put({0x20, 0x6d});  // ldiv (loc 2..3)
      c.op2(0x14, kLongMin);
      c.u1(0x94);
      c.condBit(6, 0x9a, 8);
      c.op2(0x14, kLongMin);
      c.put({0x20, 0x71, 0x09, 0x94});  // lrem == 0L
      c.condBit(6, 0x9a, 16);
      // bit 32: 1 / zero throws ArithmeticException AND 1L / lzero throws ArithmeticException
      size_t t1s = c.b.size();
      c.put({0x04, 0x1b, 0x6c, 0x57});  // 1 / zero; pop
      size_t t1e = c.b.size();
      size_t j1 = c.br(0xa7);
      size_t h1 = c.b.size();
      ex.push_back({(uint16_t)t1s, (uint16_t)t1e, (uint16_t)h1, cAe});
      c.u1(0x57);
      size_t t2s = c.b.size();
      c.put({0x0a, 0x16, 4, 0x6d, 0x58});  // 1L / lzero; pop2
      size_t t2e = c.b.size();
      size_t j2 = c.br(0xa7);
      size_t h2 = c.b.size();
      ex.push_back({(uint16_t)t2s, (uint16_t)t2e, (uint16_t)h2, cAe});
      c.put({0x57, 0x15, 6, 0x10, 32, 0x80, 0x36, 6});
      c.patchBrHere(j1);
      c.patchBrHere(j2);
      c.put({0x15, 6, 0xac});
      cw.addMethod(0x0009, "testDivRem", "(IIJJ)I", 6, 8, std::move(c.b), std::move(ex));
    }

    // 2. testFloatConv() -> 255 (f2i, f2l, d2i, d2l on NaN, +Inf, -Inf, overflow, normal)
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // loc0 = score
      // loc1 = 0.0f / 0.0f (fNaN), loc2 = 1.0f / 0.0f (+fInf), loc3 = -1.0f / 0.0f (-fInf)
      c.put({0x0b, 0x0b, 0x6e, 0x44, 0x0c, 0x0b, 0x6e, 0x45, 0x0c, 0x76, 0x0b, 0x6e, 0x46});
      // loc4..5 = 0.0 / 0.0 (dNaN), loc6..7 = +dInf, loc8..9 = -dInf
      c.put({0x0e, 0x0e, 0x6f, 0x39, 4, 0x0f, 0x0e, 0x6f, 0x39, 6, 0x0f, 0x77, 0x0e, 0x6f, 0x39, 8});
      // bit 1: f2i(NaN) == 0 && d2i(NaN) == 0
      c.put({0x23, 0x8b, 0x18, 4, 0x8e, 0x80});
      c.condBit(0, 0x9a, 1);
      // bit 2: f2i(+Inf) == MAX && f2i(-Inf) == MIN
      c.put({0x24, 0x8b});
      c.ldc(kIntMax);
      c.u1(0x64);
      c.put({0x25, 0x8b});
      c.ldc(kIntMin);
      c.put({0x64, 0x80});
      c.condBit(0, 0x9a, 2);
      // bit 4: d2i(+Inf) == MAX && d2i(-Inf) == MIN && d2i(2^31) == MAX && d2i(-2^31-1) == MIN
      c.put({0x18, 6, 0x8e});
      c.ldc(kIntMax);
      c.u1(0x64);
      c.put({0x18, 8, 0x8e});
      c.ldc(kIntMin);
      c.put({0x64, 0x80});
      c.op2(0x14, kD2e31);
      c.u1(0x8e);
      c.ldc(kIntMax);
      c.put({0x64, 0x80});
      c.op2(0x14, kDn2e31);
      c.u1(0x8e);
      c.ldc(kIntMin);
      c.put({0x64, 0x80});
      c.condBit(0, 0x9a, 4);
      // bit 8: f2l(NaN) == 0L && d2l(NaN) == 0L
      c.put({0x23, 0x8c, 0x18, 4, 0x8f, 0x81, 0x09, 0x94});
      c.condBit(0, 0x9a, 8);
      // bit 16: f2l(+Inf) == LMAX && f2l(-Inf) == LMIN
      c.put({0x24, 0x8c});
      c.op2(0x14, kLongMax);
      c.u1(0x94);
      c.put({0x25, 0x8c});
      c.op2(0x14, kLongMin);
      c.put({0x94, 0x80});
      c.condBit(0, 0x9a, 16);
      // bit 32: d2l(+Inf) == LMAX && d2l(-Inf) == LMIN && d2l(1e30) == LMAX && d2l(-1e30) == LMIN
      c.put({0x18, 6, 0x8f});
      c.op2(0x14, kLongMax);
      c.u1(0x94);
      c.put({0x18, 8, 0x8f});
      c.op2(0x14, kLongMin);
      c.put({0x94, 0x80});
      c.op2(0x14, kD1e30);
      c.u1(0x8f);
      c.op2(0x14, kLongMax);
      c.put({0x94, 0x80});
      c.op2(0x14, kDn1e30);
      c.u1(0x8f);
      c.op2(0x14, kLongMin);
      c.put({0x94, 0x80});
      c.condBit(0, 0x9a, 32);
      // bit 64: f2i(d2f(1e20)) == MAX && f2i(d2f(-1e20)) == MIN
      c.op2(0x14, kD1e20);
      c.put({0x90, 0x8b});
      c.ldc(kIntMax);
      c.u1(0x64);
      c.op2(0x14, kDn1e20);
      c.put({0x90, 0x8b});
      c.ldc(kIntMin);
      c.put({0x64, 0x80});
      c.condBit(0, 0x9a, 64);
      // bit 128: normal truncation d2i(42.9)==42, d2i(-42.9)==-42, d2l(42.9)==42L, d2l(-42.9)==-42L
      c.op2(0x14, kD429);
      c.put({0x8e, 0x10, 42, 0x64});
      c.op2(0x14, kDn429);
      c.put({0x8e, 0x10, (uint8_t)-42, 0x64, 0x80});
      c.op2(0x14, kD429);
      c.put({0x8f, 0x10, 42, 0x85, 0x94, 0x80});
      c.op2(0x14, kDn429);
      c.put({0x8f, 0x10, (uint8_t)-42, 0x85, 0x94, 0x80});
      c.condBit(0, 0x9a, 128);
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testFloatConv", "()I", 6, 12, c);
    }

    // 3. testNanCmpShifts(int s32, int s33, int s64, int s65) -> 63
    {
      ByteBuf c;
      c.put({0x03, 0x36, 4});  // score = loc 4
      // loc 5 = fNaN, loc 6..7 = dNaN
      c.put({0x0b, 0x0b, 0x6e, 0x38, 5, 0x0e, 0x0e, 0x6f, 0x39, 6});
      // bit 1: unfused fcmpl(NaN,1)==-1, fcmpg(NaN,1)==1, dcmpl(1,NaN)==-1, dcmpg(1,NaN)==1
      c.put({0x17, 5, 0x0c, 0x95, 0x02, 0x64});  // -1 - (-1) = 0
      c.put({0x17, 5, 0x0c, 0x96, 0x04, 0x64, 0x80});
      c.put({0x0f, 0x18, 6, 0x97, 0x02, 0x64, 0x80});
      c.put({0x0f, 0x18, 6, 0x98, 0x04, 0x64, 0x80});
      c.condBit(4, 0x9a, 1);
      // bit 2: fused fcmpl + iflt TAKEN on NaN; fcmpl + ifgt NOT taken on NaN
      c.put({0x17, 5, 0x0c, 0x95});
      size_t ok1 = c.br(0x9b);  // iflt
      size_t fail2 = c.br(0xa7);
      c.patchBrHere(ok1);
      c.put({0x17, 5, 0x0c, 0x95});
      size_t bad2 = c.br(0x9d);  // ifgt (must NOT jump)
      c.put({0x15, 4, 0x05, 0x80, 0x36, 4});
      c.patchBrHere(fail2);
      c.patchBrHere(bad2);
      // bit 4: fused dcmpg + ifgt TAKEN on NaN; dcmpl + ifeq NOT taken; dcmpg + ifne TAKEN
      c.put({0x18, 6, 0x0f, 0x98});
      size_t ok3 = c.br(0x9d);  // ifgt
      size_t fail4 = c.br(0xa7);
      c.patchBrHere(ok3);
      c.put({0x18, 6, 0x0f, 0x97});
      size_t bad4a = c.br(0x99);  // ifeq (must NOT jump)
      c.put({0x18, 6, 0x0f, 0x98});
      size_t ok4 = c.br(0x9a);  // ifne (MUST jump)
      size_t fail4b = c.br(0xa7);
      c.patchBrHere(ok4);
      c.put({0x15, 4, 0x07, 0x80, 0x36, 4});
      c.patchBrHere(fail4);
      c.patchBrHere(bad4a);
      c.patchBrHere(fail4b);
      // bit 8: int shifts & 31: (1 << s32)==1, (1 << s33)==2, (-8 >> s33)==-4, (-1 >>> s32)==-1
      c.put({0x04, 0x1a, 0x78, 0x04, 0x64});
      c.put({0x04, 0x1b, 0x78, 0x05, 0x64, 0x80});
      c.put({0x10, (uint8_t)-8, 0x1b, 0x7a, 0x10, (uint8_t)-4, 0x64, 0x80});
      c.put({0x02, 0x1a, 0x7c, 0x02, 0x64, 0x80});
      c.condBit(4, 0x9a, 8);
      // bit 16: long shifts & 63: (1L << s64)==1L, (1L << s65)==2L, (-8L >> s65)==-4L, (-1L >>> s64)==-1L
      c.put({0x0a, 0x1c, 0x79, 0x0a, 0x94});
      c.put({0x0a, 0x1d, 0x79, 0x05, 0x85, 0x94, 0x80});
      c.put({0x10, (uint8_t)-8, 0x85, 0x1d, 0x7b, 0x10, (uint8_t)-4, 0x85, 0x94, 0x80});
      c.put({0x02, 0x85, 0x1c, 0x7d, 0x02, 0x85, 0x94, 0x80});
      c.condBit(4, 0x9a, 16);
      // bit 32: -1 >>> 31 == 1 and -1L >>> 63 == 1L
      c.put({0x02, 0x10, 31, 0x7c, 0x04, 0x64});
      c.put({0x02, 0x85, 0x10, 63, 0x7d, 0x0a, 0x94, 0x80});
      c.condBit(4, 0x9a, 32);
      c.put({0x15, 4, 0xac});
      cw.addMethod(0x0009, "testNanCmpShifts", "(IIII)I", 6, 10, c);
    }

    // 4. testWideLocals() -> 15 (ALL 11 wide sub-opcodes with locals >= 256!)
    {
      ByteBuf c;
      auto wideOp = [&](uint8_t sub, uint16_t loc) {
        c.u1(0xc4);
        c.u1(sub);
        c.u2(loc);
      };
      // wide istore 260 = 10; wide iinc 260 +7; wide iinc 260 -2 => 15
      c.put({0x10, 10});
      wideOp(0x36, 260);
      c.put({0xc4, 0x84, 1, 4, 0, 7});
      c.put({0xc4, 0x84, 1, 4, 0xff, 0xfe});
      // wide lstore 262 = 100L
      c.put({0x10, 100, 0x85});
      wideOp(0x37, 262);
      // wide fstore 264 = 2.0f
      c.u1(0x0d);
      wideOp(0x38, 264);
      // wide dstore 266 = 3.0
      c.op2(0x14, kD3);
      wideOp(0x39, 266);
      // wide astore 268 = "wide!"
      c.ldc(sWide);
      wideOp(0x3a, 268);
      // Read all back via wide loads: 15 + (100L == 100L ? 0 : 1000) + (int)2.0f + (int)3.0 + ("wide!".equals("wide!") ? 1 : 0) = 21
      wideOp(0x15, 260);    // 15
      wideOp(0x16, 262);    // 100L
      c.u1(0x88);           // 100
      c.u1(0x60);           // 115
      wideOp(0x17, 264);    // 2.0f
      c.put({0x8b, 0x60});  // 117
      wideOp(0x18, 266);    // 3.0
      c.put({0x8e, 0x60});  // 120
      wideOp(0x19, 268);
      c.ldc(sWide);
      c.iv(mStrEq);         // 1
      c.put({0x60, 0xac});  // 121
      cw.addMethod(0x0009, "testWideLocals", "()I", 6, 272, c);
    }

    // 5. testArrayTypes() -> 255 (covariance, Cloneable/Serializable, checkcast, ArrayStoreException, NegativeArraySizeException)
    {
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      c.put({0x03, 0x3b});  // score = loc0
      // loc1 = new int[2][2], loc2 = new String[2], loc3 = new int[2]
      c.put({0x05, 0x05});
      c.op2u1(0xc5, cInt2D, 2);
      c.u1(0x4c);
      c.u1(0x05);
      c.op2(0xbd, cStr);
      c.u1(0x4d);
      c.put({0x05, 0xbc, 10, 0x4e});
      // bit 1: int[][] instanceof Object[] && int[][] instanceof Cloneable[]
      c.u1(0x2b);
      c.op2(0xc1, cObjArr);
      c.u1(0x2b);
      c.op2(0xc1, cClonArr);
      c.put({0x60, 0x05});
      c.condBit(0, 0xa0, 1);
      // bit 2: String[] instanceof Object[] && instanceof Cloneable && instanceof Serializable
      c.u1(0x2c);
      c.op2(0xc1, cObjArr);
      c.u1(0x2c);
      c.op2(0xc1, cClone);
      c.put({0x60, 0x2c});
      c.op2(0xc1, cSer);
      c.put({0x60, 0x06});
      c.condBit(0, 0xa0, 2);
      // bit 4: int[] instanceof Cloneable && instanceof Serializable && !(int[] instanceof Object[])
      c.u1(0x2d);
      c.op2(0xc1, cClone);
      c.u1(0x2d);
      c.op2(0xc1, cSer);
      c.put({0x60, 0x2d});
      c.op2(0xc1, cObjArr);
      c.put({0x64, 0x05});
      c.condBit(0, 0xa0, 4);
      // bit 8: (Object[])strArr -> (String[])oa succeeds & oa[0]="ok" works
      c.u1(0x2c);
      c.op2(0xc0, cObjArr);
      c.u1(0x59);
      c.op2(0xc0, cStrArr);
      c.put({0x57, 0x59, 0x03});
      c.ldc(sOk);
      c.put({0x53, 0x03, 0x32});
      c.ldc(sOk);
      c.iv(mStrEq);
      c.condBit(0, 0x99, 8);
      // bit 16: oa[1] = Integer.valueOf(7) throws ArrayStoreException
      size_t ts1 = c.b.size();
      c.u1(0x2c);
      c.op2(0xc0, cObjArr);
      c.put({0x04, 0x10, 7});
      c.is(mIntBox);
      c.u1(0x53);
      size_t te1 = c.b.size();
      size_t sk1 = c.br(0xa7);
      size_t h1 = c.b.size();
      ex.push_back({(uint16_t)ts1, (uint16_t)te1, (uint16_t)h1, cAse});
      c.put({0x57, 0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(sk1);
      // bit 32: newarray(-1) throws NegativeArraySizeException
      size_t ts2 = c.b.size();
      c.put({0x02, 0xbc, 10, 0x57});
      size_t te2 = c.b.size();
      size_t sk2 = c.br(0xa7);
      size_t h2 = c.b.size();
      ex.push_back({(uint16_t)ts2, (uint16_t)te2, (uint16_t)h2, cNase});
      c.put({0x57, 0x1a, 0x10, 32, 0x80, 0x3b});
      c.patchBrHere(sk2);
      // bit 64: anewarray(-2) throws NegativeArraySizeException
      size_t ts3 = c.b.size();
      c.put({0x10, (uint8_t)-2});
      c.op2(0xbd, cStr);
      c.u1(0x57);
      size_t te3 = c.b.size();
      size_t sk3 = c.br(0xa7);
      size_t h3 = c.b.size();
      ex.push_back({(uint16_t)ts3, (uint16_t)te3, (uint16_t)h3, cNase});
      c.put({0x57, 0x1a, 0x10, 64, 0x80, 0x3b});
      c.patchBrHere(sk3);
      // bit 128: multianewarray(2, -1) throws NegativeArraySizeException
      size_t ts4 = c.b.size();
      c.put({0x05, 0x02});
      c.op2u1(0xc5, cInt2D, 2);
      c.u1(0x57);
      size_t te4 = c.b.size();
      size_t sk4 = c.br(0xa7);
      size_t h4 = c.b.size();
      ex.push_back({(uint16_t)ts4, (uint16_t)te4, (uint16_t)h4, cNase});
      c.put({0x57, 0x1a, 0x11, 0, 128, 0x80, 0x3b});
      c.patchBrHere(sk4);
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testArrayTypes", "()I", 6, 5, std::move(c.b), std::move(ex));
    }

    // 6a. promoLoop(Core6Body bi, Core6Body[] arr) -> promotes bi.vx; null element mid-loop MUST flush bi.vx before NPE!
    {
      ByteBuf c;
      c.put({0x03, 0x3d});  // j = 0 (loc2)
      size_t hdr = c.b.size();
      c.put({0x1c, 0x2b, 0xbe});        // j, arr.length
      size_t exitBr = c.br(0xa2);       // if_icmpge exit
      c.put({0x2b, 0x1c, 0x32, 0x4e});  // bj = arr[j] (loc3)
      // bi.vx = bi.vx + bj.x
      c.put({0x2a, 0x2a});
      c.gf(fBodyVx);
      c.u1(0x2d);
      c.gf(fBodyX);
      c.u1(0x63);
      c.pf(fBodyVx);
      // bj.vx = bj.vx + bi.x
      c.put({0x2d, 0x2d});
      c.gf(fBodyVx);
      c.u1(0x2a);
      c.gf(fBodyX);
      c.u1(0x63);
      c.pf(fBodyVx);
      c.put({0x84, 2, 1});
      size_t back = c.br(0xa7);
      c.patchBr(back, hdr);
      c.patchBrHere(exitBr);
      c.u1(0xb1);
      cw.addMethod(0x0009, "promoLoop", "(LCore6Body;[LCore6Body;)V", 6, 5, c);
    }

    // 6b. nestedPromo(Core6Body[] arr) -> outer i / inner j=i+1 FieldPromo + ValidatedDistinctRefArr; returns sum of vx
    {
      ByteBuf c;
      c.put({0x2a, 0xbe, 0x3c, 0x03, 0x3d});  // n = arr.length (loc1), i = 0 (loc2)
      size_t oHdr = c.b.size();
      c.put({0x1c, 0x1b});
      size_t oExit = c.br(0xa2);
      c.put({0x2a, 0x1c, 0x32, 0x4e});     // bi = arr[i] (loc3)
      c.put({0x1c, 0x04, 0x60, 0x36, 4});  // j = i + 1 (loc4)
      size_t iHdr = c.b.size();
      c.put({0x15, 4, 0x1b});
      size_t iExit = c.br(0xa2);
      c.put({0x2a, 0x15, 4, 0x32, 0x3a, 5});  // bj = arr[j] (loc5)
      c.put({0x2d, 0x2d});
      c.gf(fBodyVx);
      c.put({0x19, 5});
      c.gf(fBodyX);
      c.u1(0x63);
      c.pf(fBodyVx);
      c.put({0x19, 5, 0x19, 5});
      c.gf(fBodyVx);
      c.u1(0x2d);
      c.gf(fBodyX);
      c.u1(0x63);
      c.pf(fBodyVx);
      c.put({0x84, 4, 1});
      size_t iBack = c.br(0xa7);
      c.patchBr(iBack, iHdr);
      c.patchBrHere(iExit);
      c.put({0x84, 2, 1});
      size_t oBack = c.br(0xa7);
      c.patchBr(oBack, oHdr);
      c.patchBrHere(oExit);
      // sum arr[0..n-1].vx (handles distinct & aliased!)
      c.put({0x0e, 0x39, 6, 0x03, 0x3d});  // sum = 0.0 (loc6..7), i = 0
      size_t sHdr = c.b.size();
      c.put({0x1c, 0x1b});
      size_t sExit = c.br(0xa2);
      c.put({0x18, 6, 0x2a, 0x1c, 0x32});
      c.gf(fBodyVx);
      c.put({0x63, 0x39, 6, 0x84, 2, 1});
      size_t sBack = c.br(0xa7);
      c.patchBr(sBack, sHdr);
      c.patchBrHere(sExit);
      c.put({0x18, 6, 0xaf});
      cw.addMethod(0x0009, "nestedPromo", "([LCore6Body;)D", 6, 9, c);
    }

    // 6c. testPromoAndClinit() -> 15
    {
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      auto newBody = [&](uint16_t kx) {
        c.op2(0xbb, cBody);
        c.u1(0x59);
        c.op2(0x14, kx);
        c.u1(0x0e);
        c.isp(mBodyInit);
      };
      c.put({0x03, 0x3b});  // score = loc0
      // bit 1: promoLoop with {b0(3), b1(5), null} throws NPE AND flushes bi.vx == 8.0!
      newBody(kD2);
      c.u1(0x4c);  // loc1 = bi(x=2, vx=0)
      c.u1(0x06);
      c.op2(0xbd, cBody);
      c.put({0x59, 0x03});
      newBody(kD3);
      c.put({0x53, 0x59, 0x04});
      newBody(kD5);
      c.put({0x53, 0x59, 0x05, 0x01, 0x53, 0x4d});  // loc2 = {b0(3), b1(5), null}
      size_t ts1 = c.b.size();
      c.put({0x2b, 0x2c});
      c.is(mPromoLoop);
      size_t te1 = c.b.size();
      size_t sk1 = c.br(0xa7);
      size_t h1 = c.b.size();
      ex.push_back({(uint16_t)ts1, (uint16_t)te1, (uint16_t)h1, cNpe});
      c.put({0x57, 0x2b});
      c.gf(fBodyVx);
      c.put({0x8e, 0x10, 8});  // (int)bi.vx == 8
      c.condBit(0, 0xa0, 1);
      c.patchBrHere(sk1);

      // bit 2: nestedPromo on distinct 5-body array {2,3,5,7,11}: sum = 4*(2+3+5+7+11) = 112
      c.u1(0x08);
      c.op2(0xbd, cBody);
      uint16_t ks[5] = {kD2, kD3, kD5, kD7, kD11};
      for (int i = 0; i < 5; i++) {
        c.put({0x59, (uint8_t)(0x03 + i)});
        newBody(ks[i]);
        c.u1(0x53);
      }
      c.is(mNestedPromo);
      c.put({0x8e, 0x10, 112});
      c.condBit(0, 0xa0, 2);

      // bit 4: nestedPromo on aliased array {b0(3), b0(3), b1(5)}:
      // (0,1): b0.vx += 3, b0.vx += 3 -> 6; (0,2): b0.vx += 5 -> 11, b1.vx += 3 -> 3;
      // (1,2): b0.vx += 5 -> 16, b1.vx += 3 -> 6; sum = 16 + 16 + 6 = 38!
      newBody(kD3);
      c.u1(0x4c);  // loc1 = b0
      c.u1(0x06);
      c.op2(0xbd, cBody);
      c.put({0x59, 0x03, 0x2b, 0x53, 0x59, 0x04, 0x2b, 0x53, 0x59, 0x05});
      newBody(kD5);
      c.u1(0x53);
      c.is(mNestedPromo);
      c.put({0x8e, 0x10, 38});
      c.condBit(0, 0xa0, 4);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testPromoAndClinit", "()I", 8, 5, std::move(c.b), std::move(ex));
    }

    // 6d. testBadClinitFirst() -> 1 (catches ExceptionInInitializerError with cause), testBadClinitSecond() -> 1 (catches NoClassDefFoundError)
    {
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      size_t ts = c.b.size();
      c.op2(0xb2, fBadVal);
      c.put({0x57, 0x03, 0xac});
      size_t te = c.b.size();
      size_t h = c.b.size();
      ex.push_back({(uint16_t)ts, (uint16_t)te, (uint16_t)h, cEiie});
      c.iv(mThrCause);
      size_t bad = c.br(0xc6);
      c.put({0x04, 0xac});
      c.patchBrHere(bad);
      c.put({0x03, 0xac});
      cw.addMethod(0x0009, "testBadClinitFirst", "()I", 4, 2, std::move(c.b), std::move(ex));
    }
    {
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      size_t ts = c.b.size();
      c.op2(0xb2, fBadVal);
      c.put({0x57, 0x03, 0xac});
      size_t te = c.b.size();
      size_t h = c.b.size();
      ex.push_back({(uint16_t)ts, (uint16_t)te, (uint16_t)h, cNcdfe});
      c.put({0x57, 0x04, 0xac});
      cw.addMethod(0x0009, "testBadClinitSecond", "()I", 4, 2, std::move(c.b), std::move(ex));
    }

    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL Core6CorrectTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return fprintf(stderr, "FAIL Core6CorrectTest JIT compile\n"), 1;
    JClass* tc = rt.findClass("Core6CorrectTest");
    if (!runBoth(rt, tc, "testDivRem", "(IIJJ)I", {JVal::ofInt(-1), JVal::ofInt(0), JVal::ofLong(-1), JVal::ofLong(0)}, 63))
      return 1;
    if (!runBoth(rt, tc, "testFloatConv", "()I", {}, 255))
      return 1;
    if (!runBoth(rt, tc, "testNanCmpShifts", "(IIII)I", {JVal::ofInt(32), JVal::ofInt(33), JVal::ofInt(64), JVal::ofInt(65)}, 63))
      return 1;
    if (!runBoth(rt, tc, "testWideLocals", "()I", {}, 121))
      return 1;
    if (!runBoth(rt, tc, "testArrayTypes", "()I", {}, 255))
      return 1;
    if (!runBoth(rt, tc, "testPromoAndClinit", "()I", {}, 7))
      return 1;
    // Test <clinit> failure state transition (ExceptionInInitializerError -> NoClassDefFoundError) under JIT:
    {
      JMethod* m1 = rt.findMethod(tc, "testBadClinitFirst", "()I");
      JMethod* m2 = rt.findMethod(tc, "testBadClinitSecond", "()I");
      JVal r1, r2;
      if (!callJitFn(m1, {}, r1) || r1.i() != 1)
        return fprintf(stderr, "FAIL Core6 BadClinitFirst (JIT): got=%d\n", r1.i()), 1;
      if (!callJitFn(m2, {}, r2) || r2.i() != 1)
        return fprintf(stderr, "FAIL Core6 BadClinitSecond (JIT): got=%d\n", r2.i()), 1;
      // Reset clinit state and test identical behavior under interpreter:
      JClass* bc = rt.findClass("BadClinit6");
      bc->clinitState = 0;
      bc->clinitDone = false;
      bool savedJit = rt.jitEnabled;
      rt.jitEnabled = false;
      int32_t ir1 = interpret(rt, *tc, *m1, {}).i();
      int32_t ir2 = interpret(rt, *tc, *m2, {}).i();
      rt.jitEnabled = savedJit;
      if (ir1 != 1 || ir2 != 1)
        return fprintf(stderr, "FAIL Core6 BadClinit (interp): r1=%d r2=%d\n", ir1, ir2), 1;
    }
    gHeap.freeAll();
  }

  // === Part B: Core 6 Stdlib Features (WatchService, BitSet, Matcher Java 9+, ClassValue, StringTokenizer, Base64 MIME, File, ManagementFactory, ObjectIO) ===
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);

    // Helper class Core6Cv extends java/lang/ClassValue
    {
      ClassWriter w("Core6Cv", "java/lang/ClassValue");
      uint16_t mSupInit = w.m("java/lang/ClassValue.<init>:()V");
      uint16_t fCnt = w.f("Core6Cv.calls:I");
      uint16_t mClsNm = w.m("java/lang/Class.getName:()Ljava/lang/String;");
      w.addField(0x0009, "calls", "I");
      {
        ByteBuf c;
        c.u1(0x2a);
        c.isp(mSupInit);
        c.u1(0xb1);
        w.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      }
      {
        ByteBuf c;
        c.op2(0xb2, fCnt);
        c.put({0x04, 0x60});
        c.op2(0xb3, fCnt);
        c.u1(0x2b);
        c.iv(mClsNm);
        c.u1(0xb0);
        w.addMethod(0x0004, "computeValue", "(Ljava/lang/Class;)Ljava/lang/Object;", 3, 2, c);
      }
      if (!w.loadInto(rt))
        return 1;
    }

    // Helper class Core6MrFn implements Function<MatchResult, String> -> "[" + mr.group() + "]"
    {
      ClassWriter w("Core6MrFn");
      w.addInterface("java/util/function/Function");
      uint16_t mObjInit = w.m("java/lang/Object.<init>:()V");
      uint16_t cMr = w.addClass("java/util/regex/MatchResult");
      uint16_t mMrGrp = w.im("java/util/regex/MatchResult.group:()Ljava/lang/String;");
      uint16_t mStrCat = w.m("java/lang/String.concat:(Ljava/lang/String;)Ljava/lang/String;");
      uint16_t sL = w.addString("["), sR = w.addString("]");
      {
        ByteBuf c;
        c.u1(0x2a);
        c.isp(mObjInit);
        c.u1(0xb1);
        w.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      }
      {
        ByteBuf c;
        c.ldc(sL);
        c.u1(0x2b);
        c.op2(0xc0, cMr);
        c.op2(0xb9, mMrGrp);
        c.put({1, 0});
        c.iv(mStrCat);
        c.ldc(sR);
        c.iv(mStrCat);
        c.u1(0xb0);
        w.addMethod(0x0001, "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", 4, 2, c);
      }
      if (!w.loadInto(rt))
        return 1;
    }

    // Helper class Core6Ser implements Serializable (primitive arrays + transient field)
    {
      ClassWriter w("Core6Ser");
      w.addInterface("java/io/Serializable");
      uint16_t mObjInit = w.m("java/lang/Object.<init>:()V");
      w.addField(0x0001, "keep", "I");
      w.addField(0x0081, "secret", "I");  // ACC_PUBLIC | ACC_TRANSIENT
      w.addField(0x0001, "ia", "[I");
      w.addField(0x0001, "da", "[D");
      w.addField(0x0001, "za", "[Z");
      ByteBuf c;
      c.u1(0x2a);
      c.isp(mObjInit);
      c.u1(0xb1);
      w.addMethod(0x0001, "<init>", "()V", 2, 1, c);
      if (!w.loadInto(rt))
        return 1;
    }

    ClassWriter cw("Core6StdlibTest");
    // BitSet refs
    uint16_t cBs = cw.addClass("java/util/BitSet");
    uint16_t mBsInit = cw.m("java/util/BitSet.<init>:()V");
    uint16_t mBsSet1 = cw.m("java/util/BitSet.set:(I)V");
    uint16_t mBsSet2 = cw.m("java/util/BitSet.set:(II)V");
    uint16_t mBsSet3 = cw.m("java/util/BitSet.set:(IIZ)V");
    uint16_t mBsFlip2 = cw.m("java/util/BitSet.flip:(II)V");
    uint16_t mBsGet2 = cw.m("java/util/BitSet.get:(II)Ljava/util/BitSet;");
    uint16_t mBsCard = cw.m("java/util/BitSet.cardinality:()I");
    uint16_t mBsLen = cw.m("java/util/BitSet.length:()I");
    uint16_t mBsPrevSet = cw.m("java/util/BitSet.previousSetBit:(I)I");
    uint16_t mBsPrevClr = cw.m("java/util/BitSet.previousClearBit:(I)I");
    uint16_t mBsStream = cw.m("java/util/BitSet.stream:()Ljava/util/stream/IntStream;");
    uint16_t mBsToLong = cw.m("java/util/BitSet.toLongArray:()[J");
    uint16_t mBsToByte = cw.m("java/util/BitSet.toByteArray:()[B");
    uint16_t mBsValLong = cw.m("java/util/BitSet.valueOf:([J)Ljava/util/BitSet;");
    uint16_t mBsValByte = cw.m("java/util/BitSet.valueOf:([B)Ljava/util/BitSet;");
    uint16_t mBsClone = cw.m("java/util/BitSet.clone:()Ljava/lang/Object;");
    uint16_t mBsEq = cw.m("java/util/BitSet.equals:(Ljava/lang/Object;)Z");
    uint16_t mBsHash = cw.m("java/util/BitSet.hashCode:()I");
    uint16_t mIsSum = cw.im("java/util/stream/IntStream.sum:()I");
    // Matcher refs
    uint16_t cMrFn = cw.addClass("Core6MrFn");
    uint16_t mMrFnInit = cw.m("Core6MrFn.<init>:()V");
    uint16_t mPatComp = cw.m("java/util/regex/Pattern.compile:(Ljava/lang/String;)Ljava/util/regex/Pattern;");
    uint16_t mPatMat = cw.m("java/util/regex/Pattern.matcher:(Ljava/lang/CharSequence;)Ljava/util/regex/Matcher;");
    uint16_t mMatRes = cw.m("java/util/regex/Matcher.results:()Ljava/util/stream/Stream;");
    uint16_t mMatRepAllFn = cw.m("java/util/regex/Matcher.replaceAll:(Ljava/util/function/Function;)Ljava/lang/String;");
    uint16_t mMatRep1Fn = cw.m("java/util/regex/Matcher.replaceFirst:(Ljava/util/function/Function;)Ljava/lang/String;");
    uint16_t mMatReg = cw.m("java/util/regex/Matcher.region:(II)Ljava/util/regex/Matcher;");
    uint16_t mMatRegS = cw.m("java/util/regex/Matcher.regionStart:()I");
    uint16_t mMatRegE = cw.m("java/util/regex/Matcher.regionEnd:()I");
    uint16_t mMatLook = cw.m("java/util/regex/Matcher.lookingAt:()Z");
    uint16_t mMatHit = cw.m("java/util/regex/Matcher.hitEnd:()Z");
    uint16_t mMatUseP = cw.m("java/util/regex/Matcher.usePattern:(Ljava/util/regex/Pattern;)Ljava/util/regex/Matcher;");
    uint16_t mMatFind = cw.m("java/util/regex/Matcher.find:()Z");
    uint16_t mMatQr = cw.m("java/util/regex/Matcher.quoteReplacement:(Ljava/lang/String;)Ljava/lang/String;");
    uint16_t mStCnt = cw.im("java/util/stream/Stream.count:()J");
    // ClassValue, StringTokenizer, Base64 MIME, File, ManagementFactory, WatchService, ObjectIO refs
    uint16_t cCv = cw.addClass("Core6Cv");
    uint16_t mCvInit = cw.m("Core6Cv.<init>:()V");
    uint16_t mCvGet = cw.m("java/lang/ClassValue.get:(Ljava/lang/Class;)Ljava/lang/Object;");
    uint16_t mCvRem = cw.m("java/lang/ClassValue.remove:(Ljava/lang/Class;)V");
    uint16_t fCvCalls = cw.f("Core6Cv.calls:I");
    uint16_t cStr = cw.addClass("java/lang/String");
    uint16_t cStok = cw.addClass("java/util/StringTokenizer");
    uint16_t mStokInit = cw.m("java/util/StringTokenizer.<init>:(Ljava/lang/String;Ljava/lang/String;Z)V");
    uint16_t mStokCnt = cw.m("java/util/StringTokenizer.countTokens:()I");
    uint16_t mStokNext = cw.m("java/util/StringTokenizer.nextToken:()Ljava/lang/String;");
    uint16_t mB64MimeE = cw.m("java/util/Base64.getMimeEncoder:()Ljava/util/Base64$Encoder;");
    uint16_t mB64MimeD = cw.m("java/util/Base64.getMimeDecoder:()Ljava/util/Base64$Decoder;");
    uint16_t mB64EncS = cw.m("java/util/Base64$Encoder.encodeToString:([B)Ljava/lang/String;");
    uint16_t mB64DecS = cw.m("java/util/Base64$Decoder.decode:(Ljava/lang/String;)[B");
    uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
    uint16_t mStrIdx = cw.m("java/lang/String.indexOf:(Ljava/lang/String;)I");
    uint16_t mStrIdxC = cw.m("java/lang/String.indexOf:(I)I");
    uint16_t cFile = cw.addClass("java/io/File");
    uint16_t mFileInit = cw.m("java/io/File.<init>:(Ljava/lang/String;)V");
    uint16_t mFileCnf = cw.m("java/io/File.createNewFile:()Z");
    uint16_t mFileCanP = cw.m("java/io/File.getCanonicalPath:()Ljava/lang/String;");
    uint16_t mFileToP = cw.m("java/io/File.toPath:()Ljava/nio/file/Path;");
    uint16_t mFileSetX = cw.m("java/io/File.setExecutable:(Z)Z");
    uint16_t mFileCanX = cw.m("java/io/File.canExecute:()Z");
    uint16_t mFileSetW = cw.m("java/io/File.setWritable:(Z)Z");
    uint16_t mFileSetR = cw.m("java/io/File.setReadable:(Z)Z");
    uint16_t mFileRoots = cw.m("java/io/File.listRoots:()[Ljava/io/File;");
    uint16_t mFileDel = cw.m("java/io/File.delete:()Z");
    uint16_t mFileMkdir = cw.m("java/io/File.mkdirs:()Z");
    uint16_t mMfRt = cw.m("java/lang/management/ManagementFactory.getRuntimeMXBean:()Ljava/lang/management/RuntimeMXBean;");
    uint16_t mMfMem = cw.m("java/lang/management/ManagementFactory.getMemoryMXBean:()Ljava/lang/management/MemoryMXBean;");
    uint16_t mRtPid = cw.m("java/lang/management/RuntimeMXBean.getPid:()J");
    uint16_t mRtNm = cw.m("java/lang/management/RuntimeMXBean.getName:()Ljava/lang/String;");
    uint16_t mRtUp = cw.m("java/lang/management/RuntimeMXBean.getUptime:()J");
    uint16_t mMemHeap = cw.m("java/lang/management/MemoryMXBean.getHeapMemoryUsage:()Ljava/lang/management/MemoryUsage;");
    uint16_t mMuCom = cw.m("java/lang/management/MemoryUsage.getCommitted:()J");
    uint16_t mMuMax = cw.m("java/lang/management/MemoryUsage.getMax:()J");
    // WatchService refs
    uint16_t mFsDef = cw.m("java/nio/file/FileSystems.getDefault:()Ljava/nio/file/FileSystem;");
    uint16_t mFsWs = cw.m("java/nio/file/FileSystem.newWatchService:()Ljava/nio/file/WatchService;");
    uint16_t cWkKind = cw.addClass("java/nio/file/WatchEvent$Kind");
    uint16_t fEvCreate = cw.f("java/nio/file/StandardWatchEventKinds.ENTRY_CREATE:Ljava/nio/file/WatchEvent$Kind;");
    uint16_t fEvModify = cw.f("java/nio/file/StandardWatchEventKinds.ENTRY_MODIFY:Ljava/nio/file/WatchEvent$Kind;");
    uint16_t fEvDelete = cw.f("java/nio/file/StandardWatchEventKinds.ENTRY_DELETE:Ljava/nio/file/WatchEvent$Kind;");
    uint16_t fTuMs = cw.f("java/util/concurrent/TimeUnit.MILLISECONDS:Ljava/util/concurrent/TimeUnit;");
    uint16_t mPathReg = cw.m("java/nio/file/Path.register:(Ljava/nio/file/WatchService;[Ljava/nio/file/WatchEvent$Kind;)Ljava/nio/file/WatchKey;");
    uint16_t mPathRes = cw.m("java/nio/file/Path.resolve:(Ljava/lang/String;)Ljava/nio/file/Path;");
    uint16_t mFilesWs = cw.m("java/nio/file/Files.writeString:(Ljava/nio/file/Path;Ljava/lang/CharSequence;[Ljava/nio/file/OpenOption;)Ljava/nio/file/Path;");
    uint16_t mFilesDel = cw.m("java/nio/file/Files.delete:(Ljava/nio/file/Path;)V");
    uint16_t mWsPoll = cw.m("java/nio/file/WatchService.poll:(JLjava/util/concurrent/TimeUnit;)Ljava/nio/file/WatchKey;");
    uint16_t mWsClose = cw.m("java/nio/file/WatchService.close:()V");
    uint16_t mWkPoll = cw.m("java/nio/file/WatchKey.pollEvents:()Ljava/util/List;");
    uint16_t mWkReset = cw.m("java/nio/file/WatchKey.reset:()Z");
    uint16_t mListSz = cw.im("java/util/List.size:()I");
    uint16_t mListGet = cw.im("java/util/List.get:(I)Ljava/lang/Object;");
    uint16_t cWev = cw.addClass("java/nio/file/WatchEvent");
    uint16_t mWevKind = cw.m("java/nio/file/WatchEvent.kind:()Ljava/nio/file/WatchEvent$Kind;");
    // ObjectIO refs
    uint16_t cSer6 = cw.addClass("Core6Ser");
    uint16_t mSer6Init = cw.m("Core6Ser.<init>:()V");
    uint16_t fSerKeep = cw.f("Core6Ser.keep:I");
    uint16_t fSerSec = cw.f("Core6Ser.secret:I");
    uint16_t fSerIa = cw.f("Core6Ser.ia:[I");
    uint16_t fSerDa = cw.f("Core6Ser.da:[D");
    uint16_t fSerZa = cw.f("Core6Ser.za:[Z");
    uint16_t cBaos = cw.addClass("java/io/ByteArrayOutputStream");
    uint16_t mBaosInit = cw.m("java/io/ByteArrayOutputStream.<init>:()V");
    uint16_t mBaosBytes = cw.m("java/io/ByteArrayOutputStream.toByteArray:()[B");
    uint16_t cBais = cw.addClass("java/io/ByteArrayInputStream");
    uint16_t mBaisInit = cw.m("java/io/ByteArrayInputStream.<init>:([B)V");
    uint16_t cOos = cw.addClass("java/io/ObjectOutputStream");
    uint16_t mOosInit = cw.m("java/io/ObjectOutputStream.<init>:(Ljava/io/OutputStream;)V");
    uint16_t mOosWr = cw.m("java/io/ObjectOutputStream.writeObject:(Ljava/lang/Object;)V");
    uint16_t cOis = cw.addClass("java/io/ObjectInputStream");
    uint16_t mOisInit = cw.m("java/io/ObjectInputStream.<init>:(Ljava/io/InputStream;)V");
    uint16_t mOisRd = cw.m("java/io/ObjectInputStream.readObject:()Ljava/lang/Object;");
    uint16_t kD314 = cw.addDouble(3.14);

    // String constants
    uint16_t sDig = cw.addString("\\d+");
    uint16_t sWord = cw.addString("[a-z]+");
    uint16_t sMatIn = cw.addString("a12b34c5");
    uint16_t sMatAll = cw.addString("a[12]b[34]c[5]");
    uint16_t sMat1st = cw.addString("a[12]b34c5");
    uint16_t sQrIn = cw.addString("$1\\a");
    uint16_t sQrOut = cw.addString("\\$1\\\\a");
    uint16_t sFooBar = cw.addString("foobar");
    uint16_t sFoo = cw.addString("foo");
    uint16_t sTokIn = cw.addString("a,b;c");
    uint16_t sTokDel = cw.addString(",;");
    uint16_t sComma = cw.addString(",");
    uint16_t sCrlf = cw.addString("\r\n");
    uint16_t sJavaStr = cw.addString("java.lang.String");
    std::string wsDir = "tmp/rivr-ws-" + std::to_string((long)getpid());
    std::string fPath = "tmp/rivr-f6-" + std::to_string((long)getpid()) + ".tmp";
    uint16_t sWsDir = cw.addString(wsDir.c_str());
    uint16_t sWsFile = cw.addString("hello.txt");
    uint16_t sHi1 = cw.addString("hi");
    uint16_t sHi2 = cw.addString("hello world");
    uint16_t sFPath = cw.addString(fPath.c_str());

    // testBitSet() -> 63
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // score = loc0
      c.newObj(cBs, mBsInit);
      c.u1(0x4c);  // loc1 = bs
      // set(1), set(5, 9), set(6, 8, false) -> bits {1, 5, 8}; flip(8, 10) -> {1, 5, 9}
      c.put({0x2b, 0x04});
      c.iv(mBsSet1);
      c.put({0x2b, 0x08, 0x10, 9});
      c.iv(mBsSet2);
      c.put({0x2b, 0x10, 6, 0x10, 8, 0x03});
      c.iv(mBsSet3);
      c.put({0x2b, 0x10, 8, 0x10, 10});
      c.iv(mBsFlip2);
      // bit 1: card==3, len==10, prevSet(8)==5, prevClr(9)==8
      c.u1(0x2b);
      c.iv(mBsCard);
      c.u1(0x2b);
      c.iv(mBsLen);
      c.put({0x60, 0x2b, 0x10, 8});
      c.iv(mBsPrevSet);
      c.put({0x60, 0x2b, 0x10, 9});
      c.iv(mBsPrevClr);
      c.put({0x60, 0x10, 26});  // 3+10+5+8 = 26
      c.condBit(0, 0xa0, 1);
      // bit 2: stream().sum() == 1 + 5 + 9 == 15
      c.u1(0x2b);
      c.iv(mBsStream);
      c.op2(0xb9, mIsSum);
      c.put({1, 0, 0x10, 15});
      c.condBit(0, 0xa0, 2);
      // bit 4: get(4, 10) slice has bits {1, 5} -> sum == 6
      c.put({0x2b, 0x07, 0x10, 10});
      c.iv(mBsGet2);
      c.iv(mBsStream);
      c.op2(0xb9, mIsSum);
      c.put({1, 0, 0x10, 6});
      c.condBit(0, 0xa0, 4);
      // bit 8: valueOf(toLongArray()).equals(bs) && hashCode matches
      c.u1(0x2b);
      c.iv(mBsToLong);
      c.is(mBsValLong);
      c.put({0x59, 0x2b});
      c.iv(mBsEq);
      c.u1(0x5f);
      c.iv(mBsHash);
      c.u1(0x2b);
      c.iv(mBsHash);
      c.u1(0x64);           // 0 if equal hashes
      c.put({0x64, 0x04});  // 1 - 0 == 1
      c.condBit(0, 0xa0, 8);
      // bit 16: valueOf(toByteArray()).equals(bs)
      c.u1(0x2b);
      c.iv(mBsToByte);
      c.is(mBsValByte);
      c.u1(0x2b);
      c.iv(mBsEq);
      c.condBit(0, 0x99, 16);
      // bit 32: clone() is equal and independent
      c.u1(0x2b);
      c.iv(mBsClone);
      c.op2(0xc0, cBs);
      c.put({0x4d, 0x2c, 0x2b});
      c.iv(mBsEq);  // 1
      c.put({0x2c, 0x10, 20});
      c.iv(mBsSet1);
      c.put({0x2c, 0x2b});
      c.iv(mBsEq);  // 0 (independent!)
      c.put({0x64, 0x04});
      c.condBit(0, 0xa0, 32);
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testBitSet", "()I", 6, 4, c);
    }

    // testMatcherMisc() -> 255 (Matcher Java 9+, ClassValue, StringTokenizer, Base64 MIME, File, ManagementFactory, ObjectIO)
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // score = loc0
      // bit 1: Matcher results().count()==3, replaceAll(Fn), replaceFirst(Fn), quoteReplacement
      c.ldc(sDig);
      c.is(mPatComp);
      c.ldc(sMatIn);
      c.iv(mPatMat);
      c.put({0x4c, 0x2b});  // loc1 = matcher
      c.iv(mMatRes);
      c.op2(0xb9, mStCnt);
      c.put({1, 0, 0x88});  // 3
      c.u1(0x2b);
      c.newObj(cMrFn, mMrFnInit);
      c.iv(mMatRepAllFn);
      c.ldc(sMatAll);
      c.iv(mStrEq);
      c.put({0x60, 0x2b});  // +1 = 4
      c.newObj(cMrFn, mMrFnInit);
      c.iv(mMatRep1Fn);
      c.ldc(sMat1st);
      c.iv(mStrEq);
      c.u1(0x60);  // +1 = 5
      c.ldc(sQrIn);
      c.is(mMatQr);
      c.ldc(sQrOut);
      c.iv(mStrEq);
      c.put({0x60, 0x10, 6});
      c.condBit(0, 0xa0, 1);

      // bit 2: Matcher region(3, 6), regionStart()==3, regionEnd()==6, usePattern([a-z]+), lookingAt(), hitEnd()
      c.put({0x2b, 0x06, 0x10, 6});
      c.iv(mMatReg);
      c.u1(0x57);
      c.u1(0x2b);
      c.iv(mMatRegS);  // 3
      c.u1(0x2b);
      c.iv(mMatRegE);  // 6 -> 9
      c.put({0x60, 0x2b});
      c.ldc(sWord);
      c.is(mPatComp);
      c.iv(mMatUseP);
      c.u1(0x57);
      c.u1(0x2b);
      c.iv(mMatLook);  // "b34" starts with 'b' -> true (1) -> 10
      c.u1(0x60);
      c.ldc(sFooBar);
      c.is(mPatComp);
      c.ldc(sFoo);
      c.iv(mPatMat);
      c.put({0x59});
      c.iv(mMatFind);  // false (0)
      c.put({0x5f});
      c.iv(mMatHit);           // hitEnd() == true (1)
      c.put({0x64, 0x10, 9});  // 10 - (0 - 1)? wait: stack has [10, find(0), hit(1)] -> 0 - 1 = -1 -> let's swap cleanly:
      c.b.pop_back();
      c.b.pop_back();
      c.b.pop_back();                 // remove 0x64, 0x10, 9
      c.put({0x60, 0x60, 0x10, 11});  // 10 + 0 + 1 == 11
      c.condBit(0, 0xa0, 2);

      // bit 4: ClassValue caches on 2nd get, recomputes after remove
      c.put({0x03});
      c.op2(0xb3, fCvCalls);  // reset static counter for interp + JIT runs
      c.newObj(cCv, mCvInit);
      c.put({0x4c, 0x2b});
      c.ldc(cStr);
      c.iv(mCvGet);
      c.ldc(sJavaStr);
      c.iv(mStrEq);  // 1
      c.u1(0x2b);
      c.ldc(cStr);
      c.iv(mCvGet);
      c.u1(0x57);
      c.op2(0xb2, fCvCalls);  // 1 (cached!)
      c.put({0x60, 0x2b});    // 2
      c.ldc(cStr);
      c.iv(mCvRem);
      c.u1(0x2b);
      c.ldc(cStr);
      c.iv(mCvGet);
      c.u1(0x57);
      c.op2(0xb2, fCvCalls);  // 2 (recomputed!)
      c.put({0x60, 0x07});    // 4
      c.condBit(0, 0xa0, 4);

      // bit 8: StringTokenizer with retDelims=true -> countTokens==5, 2nd token==","
      c.op2(0xbb, cStok);
      c.u1(0x59);
      c.ldc(sTokIn);
      c.ldc(sTokDel);
      c.u1(0x04);
      c.isp(mStokInit);
      c.put({0x4c, 0x2b});
      c.iv(mStokCnt);  // 5
      c.u1(0x2b);
      c.iv(mStokNext);
      c.put({0x57, 0x2b});
      c.iv(mStokNext);
      c.ldc(sComma);
      c.iv(mStrEq);  // 1
      c.put({0x60, 0x10, 6});
      c.condBit(0, 0xa0, 8);

      // bit 16: Base64 MIME 76-char CRLF wrap & decode round-trip
      c.put({0x10, 80, 0xbc, 8, 0x4c});  // loc1 = new byte[80]
      c.put({0x03, 0x3d});               // i = 0 (loc2)
      size_t b64H = c.b.size();
      c.put({0x1c, 0x10, 80});
      size_t b64E = c.br(0xa2);
      c.put({0x2b, 0x1c, 0x1c, 0x54, 0x84, 2, 1});
      size_t b64B = c.br(0xa7);
      c.patchBr(b64B, b64H);
      c.patchBrHere(b64E);
      c.is(mB64MimeE);
      c.u1(0x2b);
      c.iv(mB64EncS);
      c.put({0x4e, 0x2d});  // loc3 = encoded MIME string
      c.ldc(sCrlf);
      c.iv(mStrIdx);  // MUST be 76!
      c.is(mB64MimeD);
      c.u1(0x2d);
      c.iv(mB64DecS);
      c.put({0x59, 0xbe, 0x60, 0x5f, 0x10, 79, 0x33, 0x60});  // 76 + 80 + 79 = 235? wait: stack [76, dec, 80] -> swap wrong, store in loc3
      c.b.resize(c.b.size() - 8);
      c.put({0x4e, 0x2d, 0xbe, 0x60, 0x2d, 0x10, 79, 0x33, 0x60, 0x11, 0, 235});  // 76 + 80 + 79 == 235
      c.condBit(0, 0xa0, 16);

      // bit 32: File (createNewFile, getCanonicalPath, toPath, setExecutable/canExecute, setReadable/setWritable, listRoots, delete)
      c.op2(0xbb, cFile);
      c.u1(0x59);
      c.ldc(sFPath);
      c.isp(mFileInit);
      c.put({0x4c, 0x2b});
      c.iv(mFileDel);
      c.put({0x57, 0x2b});
      c.iv(mFileCnf);  // 1
      c.u1(0x2b);
      c.iv(mFileCanP);
      c.put({0x57, 0x2b});
      c.iv(mFileToP);
      c.put({0x57, 0x2b, 0x04});
      c.iv(mFileSetX);
      c.put({0x57, 0x2b});
      c.iv(mFileCanX);  // 1 -> 2
      c.put({0x60, 0x2b, 0x04});
      c.iv(mFileSetR);
      c.put({0x57, 0x2b, 0x04});
      c.iv(mFileSetW);
      c.u1(0x60);  // +1 = 3
      c.is(mFileRoots);
      c.put({0xbe, 0x60, 0x2b});  // +1 = 4
      c.iv(mFileDel);             // +1 = 5
      c.put({0x60, 0x08});
      c.condBit(0, 0xa0, 32);

      // bit 64: ManagementFactory (pid > 0, name contains '@', uptime >= 0, heap committed > 0, max >= committed)
      c.is(mMfRt);
      c.put({0x4c, 0x2b});
      c.iv(mRtPid);
      c.put({0x09, 0x94});  // 1 if pid > 0
      c.u1(0x2b);
      c.iv(mRtNm);
      c.put({0x10, '@'});
      c.iv(mStrIdxC);                                     // > 0
      c.put({0x9e, 0, 7, 0x04, 0xa7, 0, 4, 0x03, 0x60});  // +1 = 2
      c.u1(0x2b);
      c.iv(mRtUp);
      c.put({0x09, 0x94});                                // >= 0
      c.put({0x9b, 0, 7, 0x04, 0xa7, 0, 4, 0x03, 0x60});  // +1 = 3
      c.is(mMfMem);
      c.iv(mMemHeap);
      c.put({0x4d, 0x2c});
      c.iv(mMuCom);
      c.put({0x09, 0x94, 0x60});  // +1 = 4
      c.u1(0x2c);
      c.iv(mMuMax);
      c.u1(0x2c);
      c.iv(mMuCom);
      c.put({0x94, 0x9b, 0, 7, 0x04, 0xa7, 0, 4, 0x03, 0x60, 0x08});  // 5
      c.condBit(0, 0xa0, 64);

      // bit 128: ObjectIO primitive arrays (int[], double[], boolean[]) + transient field skipped (== 0)
      c.newObj(cSer6, mSer6Init);
      c.put({0x4c, 0x2b, 0x10, 42});
      c.pf(fSerKeep);
      c.put({0x2b, 0x10, 99});
      c.pf(fSerSec);
      c.put({0x2b, 0x05, 0xbc, 10, 0x59, 0x03, 0x10, 7, 0x4f, 0x59, 0x04, 0x10, 13, 0x4f});
      c.pf(fSerIa);
      c.put({0x2b, 0x04, 0xbc, 7, 0x59, 0x03});
      c.op2(0x14, kD314);
      c.u1(0x52);
      c.pf(fSerDa);
      c.put({0x2b, 0x05, 0xbc, 4, 0x59, 0x03, 0x04, 0x54, 0x59, 0x04, 0x03, 0x54});
      c.pf(fSerZa);
      c.newObj(cBaos, mBaosInit);
      c.u1(0x4d);  // loc2 = baos
      c.op2(0xbb, cOos);
      c.put({0x59, 0x2c});
      c.isp(mOosInit);
      c.u1(0x2b);
      c.iv(mOosWr);
      c.op2(0xbb, cOis);
      c.u1(0x59);
      c.op2(0xbb, cBais);
      c.put({0x59, 0x2c});
      c.iv(mBaosBytes);
      c.isp(mBaisInit);
      c.isp(mOisInit);
      c.iv(mOisRd);
      c.op2(0xc0, cSer6);
      c.put({0x4e, 0x2d});  // loc3 = restored
      c.gf(fSerKeep);       // 42
      c.u1(0x2d);
      c.gf(fSerSec);  // 0 (transient skipped!)
      c.put({0x60, 0x2d});
      c.gf(fSerIa);
      c.put({0x04, 0x2e, 0x60, 0x2d});  // +13 = 55
      c.gf(fSerDa);
      c.put({0x03, 0x31, 0x8e, 0x60, 0x2d});  // +3 = 58
      c.gf(fSerZa);
      c.put({0x03, 0x33, 0x60, 0x10, 59});  // +1 = 59
      c.condBit(0, 0xa0, 128);

      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testMatcherMisc", "()I", 8, 6, c);
    }

    // testWatchService() -> 7 (Linux inotify: ENTRY_CREATE | ENTRY_MODIFY | ENTRY_DELETE)
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // score = loc0
      c.op2(0xbb, cFile);
      c.u1(0x59);
      c.ldc(sWsDir);
      c.isp(mFileInit);
      c.put({0x4c, 0x2b});  // loc1 = dirFile
      c.iv(mFileMkdir);
      c.put({0x57, 0x2b});
      c.iv(mFileToP);
      c.u1(0x4d);  // loc2 = dirPath
      c.is(mFsDef);
      c.iv(mFsWs);
      c.u1(0x4e);  // loc3 = ws
      // register(ws, new WatchEvent.Kind[]{ENTRY_CREATE, ENTRY_MODIFY, ENTRY_DELETE})
      c.put({0x2c, 0x2d, 0x06});
      c.op2(0xbd, cWkKind);
      c.put({0x59, 0x03});
      c.op2(0xb2, fEvCreate);
      c.put({0x53, 0x59, 0x04});
      c.op2(0xb2, fEvModify);
      c.put({0x53, 0x59, 0x05});
      c.op2(0xb2, fEvDelete);
      c.u1(0x53);
      c.iv(mPathReg);
      c.u1(0x57);
      // loc4 = dirPath.resolve("hello.txt")
      c.u1(0x2c);
      c.ldc(sWsFile);
      c.iv(mPathRes);
      c.put({0x3a, 4});

      auto pollAndScan = [&](uint16_t wantKindField, int32_t bit) {
        c.put({0x2d, 0x11, 0x01, 0xf4, 0x85});  // 500L
        c.op2(0xb2, fTuMs);
        c.iv(mWsPoll);
        c.put({0x3a, 5, 0x19, 5});  // loc5 = key
        size_t nullK = c.br(0xc6);
        c.put({0x19, 5});
        c.iv(mWkPoll);
        c.put({0x3a, 6, 0x03, 0x36, 7});  // loc6 = list, loc7 = i
        size_t lh = c.b.size();
        c.put({0x15, 7, 0x19, 6});
        c.op2(0xb9, mListSz);
        c.put({1, 0});
        size_t le = c.br(0xa2);
        c.put({0x19, 6, 0x15, 7});
        c.op2(0xb9, mListGet);
        c.put({2, 0});
        c.op2(0xc0, cWev);
        c.iv(mWevKind);
        c.op2(0xb2, wantKindField);
        c.condBit(0, 0xa6, bit);
        c.put({0x84, 7, 1});
        size_t lb = c.br(0xa7);
        c.patchBr(lb, lh);
        c.patchBrHere(le);
        c.put({0x19, 5});
        c.iv(mWkReset);
        c.u1(0x57);
        c.patchBrHere(nullK);
      };

      // 1) CREATE
      c.put({0x19, 4});
      c.ldc(sHi1);
      c.u1(0x01);
      c.is(mFilesWs);
      c.u1(0x57);
      pollAndScan(fEvCreate, 1);
      // 2) MODIFY
      c.put({0x19, 4});
      c.ldc(sHi2);
      c.u1(0x01);
      c.is(mFilesWs);
      c.u1(0x57);
      pollAndScan(fEvModify, 2);
      // 3) DELETE
      c.put({0x19, 4});
      c.is(mFilesDel);
      pollAndScan(fEvDelete, 4);
      // close ws & remove temp dir
      c.u1(0x2d);
      c.iv(mWsClose);
      c.u1(0x2b);
      c.iv(mFileDel);
      c.put({0x57, 0x1a, 0xac});
      cw.addMethod(0x0009, "testWatchService", "()I", 8, 9, c);
    }

    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL Core6StdlibTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return fprintf(stderr, "FAIL Core6StdlibTest JIT compile\n"), 1;
    JClass* tc = rt.findClass("Core6StdlibTest");
    if (!runBoth(rt, tc, "testBitSet", "()I", {}, 63))
      return 1;
    if (!runBoth(rt, tc, "testMatcherMisc", "()I", {}, 255))
      return 1;
    if (!runBoth(rt, tc, "testWatchService", "()I", {}, 7))
      return 1;
    gHeap.freeAll();
  }

  return 0;
}

__attribute__((noinline, cold)) static int runJvmCore7Tests(bool verifyIr, bool dumpIr) {
  auto runBoth = [](JvmRuntime& rt, JClass* c, const char* nm, const char* desc,
                    const std::vector<JVal>& args, int32_t expect) -> bool {
    JMethod* m = rt.findMethod(c, nm, desc);
    if (!m || !m->jitFn)
      return fprintf(stderr, "FAIL %s.%s: not JIT-compiled\n", c->name.c_str(), nm), false;
    bool savedJit = rt.jitEnabled;
    rt.jitEnabled = false;
    int32_t iv = interpret(rt, *c, *m, args).i();
    rt.jitEnabled = savedJit;
    JVal jval;
    if (!callJitFn(m, args, jval))
      return fprintf(stderr, "FAIL %s.%s: callJitFn failed\n", c->name.c_str(), nm), false;
    int32_t jv = jval.i();
    if (iv != expect || jv != expect)
      return fprintf(stderr, "FAIL %s.%s: interp=%d jit=%d expect=%d\n", c->name.c_str(), nm, iv, jv, expect), false;
    return true;
  };

  // --- 1. JVMS Correctness Hardening (interp == JIT --verify-ir) ---
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);

    // Diamond default-method hierarchy:
    // IfaceA { default int val() { return 10; } }
    // IfaceB extends IfaceA { default int val() { return 20; } }
    // ImplAB implements IfaceA, IfaceB {} -> must resolve to IfaceB.val() == 20
    // SuperC { public int val() { return 30; } }
    // SubWins extends SuperC implements IfaceB {} -> superclass must win == 30
    {
      ClassWriter ia("C7IfaceA", "java/lang/Object", 0x0601);
      ByteBuf c;
      c.put({0x10, 10, 0xac});
      ia.addMethod(0x0001, "val", "()I", 2, 1, c);
      if (!ia.loadInto(rt))
        return 1;
    }
    {
      ClassWriter ib("C7IfaceB", "java/lang/Object", 0x0601);
      ib.addInterface("C7IfaceA");
      ByteBuf c;
      c.put({0x10, 20, 0xac});
      ib.addMethod(0x0001, "val", "()I", 2, 1, c);
      if (!ib.loadInto(rt))
        return 1;
    }
    {
      ClassWriter impl("C7ImplAB");
      impl.addInterface("C7IfaceA");
      impl.addInterface("C7IfaceB");
      impl.addDefaultCtor();
      if (!impl.loadInto(rt))
        return 1;
    }
    {
      ClassWriter sup("C7SuperC");
      sup.addDefaultCtor();
      ByteBuf c;
      c.put({0x10, 30, 0xac});
      sup.addMethod(0x0001, "val", "()I", 2, 1, c);
      if (!sup.loadInto(rt))
        return 1;
    }
    {
      ClassWriter sub("C7SubWins", "C7SuperC");
      sub.addInterface("C7IfaceB");
      uint16_t mSupInit = sub.m("C7SuperC.<init>:()V");
      ByteBuf ci;
      ci.u1(0x2a);
      ci.isp(mSupInit);
      ci.u1(0xb1);
      sub.addMethod(0x0001, "<init>", "()V", 2, 1, ci);
      if (!sub.loadInto(rt))
        return 1;
    }

    ClassWriter cw("Core7Correctness");
    cw.addDefaultCtor();
    uint16_t cObj = cw.addClass("java/lang/Object");
    uint16_t cNpe = cw.addClass("java/lang/NullPointerException");
    uint16_t cImse = cw.addClass("java/lang/IllegalMonitorStateException");
    uint16_t cRte = cw.addClass("java/lang/RuntimeException");
    uint16_t cIae = cw.addClass("java/lang/IllegalArgumentException");
    uint16_t cAe = cw.addClass("java/lang/ArithmeticException");
    uint16_t mObjInit = cw.m("java/lang/Object.<init>:()V");
    uint16_t mRteInit = cw.m("java/lang/RuntimeException.<init>:()V");
    uint16_t mAeInit = cw.m("java/lang/ArithmeticException.<init>:()V");
    uint16_t cSelf = cw.addClass("Core7Correctness");
    uint16_t mSelfInit = cw.m("Core7Correctness.<init>:()V");
    uint16_t mSyncInstThrow = cw.m("Core7Correctness.syncInstThrow:()V");
    uint16_t mSyncStatThrow = cw.m("Core7Correctness.syncStatThrow:()V");
    uint16_t mThrowNullCallee = cw.m("Core7Correctness.throwNullCallee:()V");

    // ACC_SYNCHRONIZED instance method that throws RuntimeException
    {
      ByteBuf c;
      c.nw(cRte);
      c.u1(0x59);
      c.isp(mRteInit);
      c.u1(0xbf);
      cw.addMethod(0x0021, "syncInstThrow", "()V", 3, 1, c);  // public synchronized
    }
    // ACC_SYNCHRONIZED static method with non-matching try/catch that unwinds ArithmeticException
    {
      ByteBuf c;
      uint16_t t0 = (uint16_t)c.pos();
      c.nw(cAe);
      c.u1(0x59);
      c.isp(mAeInit);
      c.u1(0xbf);
      uint16_t t1 = (uint16_t)c.pos();
      uint16_t h0 = (uint16_t)c.pos();
      c.put({0x57, 0xb1});                                                          // catch IAE (won't match AE!)
      cw.addMethod(0x0029, "syncStatThrow", "()V", 3, 1, c, {{t0, t1, h0, cIae}});  // public static synchronized
    }
    // Callee that throws null (no local try)
    {
      ByteBuf c;
      c.put({0x01, 0xbf});
      cw.addMethod(0x0009, "throwNullCallee", "()V", 2, 0, c);
    }
    // testMonitorAndAthrow(): bitmask of 7 checks -> expect 127
    {
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ehs;
      c.put({0x03, 0x3b});  // int mask = 0 (loc 0)
      // 1) monitorenter(null) -> NPE (+1)
      uint16_t s0 = (uint16_t)c.pos();
      c.put({0x01, 0xc2});
      uint16_t e0 = (uint16_t)c.pos();
      size_t j0 = c.br(0xa7);
      uint16_t h0 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x04, 0x80, 0x3b});
      c.patchBrHere(j0);
      ehs.push_back({s0, e0, h0, cNpe});
      // 2) monitorexit(null) -> NPE (+2)
      uint16_t s1 = (uint16_t)c.pos();
      c.put({0x01, 0xc3});
      uint16_t e1 = (uint16_t)c.pos();
      size_t j1 = c.br(0xa7);
      uint16_t h1 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x05, 0x80, 0x3b});
      c.patchBrHere(j1);
      ehs.push_back({s1, e1, h1, cNpe});
      // 3) athrow(null) inside try -> NPE (+4)
      uint16_t s2 = (uint16_t)c.pos();
      c.put({0x01, 0xbf});
      uint16_t e2 = (uint16_t)c.pos();
      size_t j2 = c.br(0xa7);
      uint16_t h2 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x07, 0x80, 0x3b});
      c.patchBrHere(j2);
      ehs.push_back({s2, e2, h2, cNpe});
      // 4) athrow(null) from callee -> NPE (+8)
      uint16_t s3 = (uint16_t)c.pos();
      c.is(mThrowNullCallee);
      uint16_t e3 = (uint16_t)c.pos();
      size_t j3 = c.br(0xa7);
      uint16_t h3 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x10, 8, 0x80, 0x3b});
      c.patchBrHere(j3);
      ehs.push_back({s3, e3, h3, cNpe});
      // 5) ACC_SYNCHRONIZED instance method throws -> caught (+16), then monitorexit(obj) MUST throw IMSE (+32) proving unlock!
      c.nw(cSelf);
      c.u1(0x59);
      c.isp(mSelfInit);
      c.u1(0x4c);  // loc 1 = inst
      uint16_t s4 = (uint16_t)c.pos();
      c.u1(0x2b);
      c.iv(mSyncInstThrow);
      uint16_t e4 = (uint16_t)c.pos();
      size_t j4 = c.br(0xa7);
      uint16_t h4 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(j4);
      ehs.push_back({s4, e4, h4, cRte});
      uint16_t s5 = (uint16_t)c.pos();
      c.put({0x2b, 0xc3});  // monitorexit(inst) -> IMSE if properly unlocked!
      uint16_t e5 = (uint16_t)c.pos();
      size_t j5 = c.br(0xa7);
      uint16_t h5 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x10, 32, 0x80, 0x3b});
      c.patchBrHere(j5);
      ehs.push_back({s5, e5, h5, cImse});
      // 6) ACC_SYNCHRONIZED static method with internal non-matching try unwinds -> caught & class monitor unlocked (+64)
      uint16_t s6 = (uint16_t)c.pos();
      c.is(mSyncStatThrow);
      uint16_t e6 = (uint16_t)c.pos();
      size_t j6 = c.br(0xa7);
      uint16_t h6 = (uint16_t)c.pos();
      c.put({0x57});
      c.ldc(cSelf);
      uint16_t s7 = (uint16_t)c.pos();
      c.u1(0xc3);  // monitorexit(Core7Correctness.class) -> IMSE if unlocked!
      uint16_t e7 = (uint16_t)c.pos();
      size_t j7 = c.br(0xa7);
      uint16_t h7 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x10, 64, 0x80, 0x3b});
      c.patchBrHere(j7);
      c.patchBrHere(j6);
      ehs.push_back({s6, e6, h6, cAe});
      ehs.push_back({s7, e7, h7, cImse});
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testMonitorAndAthrow", "()I", 4, 2, c, ehs);
    }

    // testFremDrem(): exact IEEE-754 frem/drem semantics -> expect 63
    {
      uint16_t mF2bits = cw.m("java/lang/Float.floatToRawIntBits:(F)I");
      uint16_t mD2bits = cw.m("java/lang/Double.doubleToRawLongBits:(D)J");
      uint16_t fM5 = cw.addFloat(-5.0f), f2 = cw.addFloat(2.0f), fM0 = cw.addFloat(-0.0f);
      uint16_t dM5 = cw.addDouble(-5.0), d2 = cw.addDouble(2.0), dM0 = cw.addDouble(-0.0), dInf = cw.addDouble(INFINITY);
      ByteBuf c;
      c.put({0x03, 0x3b});  // mask = 0
      // 1) -5.0f % 2.0f == -1.0f (+1)
      c.ldc(fM5);
      c.ldc(f2);
      c.put({0x72, 0x0c, 0x76, 0x95});  // frem, -1.0f, fcmpl
      size_t b1 = c.br(0x9a);
      c.put({0x1a, 0x04, 0x80, 0x3b});
      c.patchBrHere(b1);
      // 2) -0.0f % 1.0f has exact sign bit 0x80000000 (+2)
      c.ldc(fM0);
      c.put({0x0c, 0x72});
      c.is(mF2bits);
      c.ldc(cw.addInt((int32_t)0x80000000u));
      size_t b2 = c.br(0xa0);
      c.put({0x1a, 0x05, 0x80, 0x3b});
      c.patchBrHere(b2);
      // 3) 2.0f % 0.0f is NaN (x != x) (+4)
      c.ldc(f2);
      c.put({0x0b, 0x72, 0x59, 0x95});  // fcmpl(NaN, NaN) == -1 != 0
      size_t b3 = c.br(0x99);
      c.put({0x1a, 0x07, 0x80, 0x3b});
      c.patchBrHere(b3);
      // 4) -5.0 % 2.0 == -1.0 (+8)
      c.ldc2(dM5);
      c.ldc2(d2);
      c.put({0x73, 0x0f, 0x77, 0x97});
      size_t b4 = c.br(0x9a);
      c.put({0x1a, 0x10, 8, 0x80, 0x3b});
      c.patchBrHere(b4);
      // 5) -0.0 % 1.0 == -0.0 exact bits 0x8000000000000000L (+16)
      c.ldc2(dM0);
      c.put({0x0f, 0x73});
      c.is(mD2bits);
      c.ldc2(cw.addLong((int64_t)0x8000000000000000ULL));
      c.u1(0x94);
      size_t b5 = c.br(0x9a);
      c.put({0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(b5);
      // 6) Inf % 2.0 is NaN && -5.0 % Inf == -5.0 (+32)
      c.ldc2(dInf);
      c.ldc2(d2);
      c.put({0x73, 0x5c, 0x97});
      size_t b6a = c.br(0x99);
      c.ldc2(dM5);
      c.ldc2(dInf);
      c.put({0x73});
      c.ldc2(dM5);
      c.u1(0x97);
      size_t b6b = c.br(0x9a);
      c.put({0x1a, 0x10, 32, 0x80, 0x3b});
      c.patchBrHere(b6a);
      c.patchBrHere(b6b);
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testFremDrem", "()I", 6, 1, c);
    }

    // testNarrowAndBoolArr(int x): boolean[] bastore masks & 1, byte[]/char[]/short[], i2b/i2c/i2s -> expect 63
    {
      ByteBuf c;
      c.put({0x03, 0x3c});  // loc 1 = mask = 0 (arg0 = loc 0 = x = 254)
      // boolean[4] za; za[0]=x(254)->0, za[1]=x+1(255)->1, za[2]=-2->0, za[3]=-1->1
      c.put({0x07, 0xbc, 4, 0x4d});  // loc 2 = new boolean[4]
      c.put({0x2c, 0x03, 0x1a, 0x54});
      c.put({0x2c, 0x04, 0x1a, 0x04, 0x60, 0x54});
      c.put({0x2c, 0x05, 0x10, (uint8_t)-2, 0x54});
      c.put({0x2c, 0x06, 0x02, 0x54});
      // sum = za[0]*1000 + za[1]*100 + za[2]*10 + za[3] == 101 (+1)
      c.put({0x2c, 0x03, 0x33, 0x11, 3, 232, 0x68});
      c.put({0x2c, 0x04, 0x33, 0x10, 100, 0x68, 0x60});
      c.put({0x2c, 0x05, 0x33, 0x10, 10, 0x68, 0x60});
      c.put({0x2c, 0x06, 0x33, 0x60});
      c.put({0x10, 101});
      size_t b1 = c.br(0xa0);
      c.put({0x1b, 0x04, 0x80, 0x3c});
      c.patchBrHere(b1);
      // byte[2] ba; ba[0] = x(254) -> -2; ba[1] = 128 -> -128 (+2)
      c.put({0x05, 0xbc, 8, 0x4e});  // loc 3 = new byte[2]
      c.put({0x2d, 0x03, 0x1a, 0x54});
      c.put({0x2d, 0x04, 0x11, 0, 128, 0x54});
      c.put({0x2d, 0x03, 0x33, 0x2d, 0x04, 0x33, 0x60, 0x11, 0xff, (uint8_t)-130});
      size_t b2 = c.br(0xa0);
      c.put({0x1b, 0x05, 0x80, 0x3c});
      c.patchBrHere(b2);
      // char[1] ca; ca[0] = -1 -> 65535 (+4)
      c.put({0x04, 0xbc, 5, 0x59, 0x03, 0x02, 0x55, 0x03, 0x34});
      c.ldc(cw.addInt(65535));
      size_t b3 = c.br(0xa0);
      c.put({0x1b, 0x07, 0x80, 0x3c});
      c.patchBrHere(b3);
      // short[1] sa; sa[0] = 0x8000 -> -32768 (+8)
      c.put({0x04, 0xbc, 9, 0x59, 0x03});
      c.ldc(cw.addInt(0x8000));
      c.put({0x56, 0x03, 0x35});
      c.ldc(cw.addInt(-32768));
      size_t b4 = c.br(0xa0);
      c.put({0x1b, 0x10, 8, 0x80, 0x3c});
      c.patchBrHere(b4);
      // i2b(0x180) == -128 && i2c(-1) == 65535 (+16)
      c.ldc(cw.addInt(0x180));
      c.put({0x91, 0x10, (uint8_t)-128});
      size_t b5a = c.br(0xa0);
      c.put({0x02, 0x92});
      c.ldc(cw.addInt(65535));
      size_t b5b = c.br(0xa0);
      c.put({0x1b, 0x10, 16, 0x80, 0x3c});
      c.patchBrHere(b5a);
      c.patchBrHere(b5b);
      // i2s(0x18000) == -32768 (+32)
      c.ldc(cw.addInt(0x18000));
      c.u1(0x93);
      c.ldc(cw.addInt(-32768));
      size_t b6 = c.br(0xa0);
      c.put({0x1b, 0x10, 32, 0x80, 0x3c});
      c.patchBrHere(b6);
      c.put({0x1b, 0xac});
      cw.addMethod(0x0009, "testNarrowAndBoolArr", "(I)I", 6, 4, c);
    }

    // Switch edge cases: tableswitch(INT_MIN..INT_MIN+2), lookupswitch(MIN/neg/0/MAX), empty lookupswitch(npairs=0)
    {
      auto emitI4 = [](ByteBuf& c, int32_t v) {
        c.u1((uint8_t)((uint32_t)v >> 24));
        c.u1((uint8_t)((uint32_t)v >> 16));
        c.u1((uint8_t)((uint32_t)v >> 8));
        c.u1((uint8_t)v);
      };
      // tsMin(int k): tableswitch lo=INT_MIN hi=INT_MIN+2 -> 10,20,30 default 99
      ByteBuf c1;
      c1.u1(0x1a);
      size_t sw1 = c1.pos();
      c1.u1(0xaa);
      while (c1.pos() & 3)
        c1.u1(0);
      size_t off1 = c1.pos();
      emitI4(c1, 0);              // default
      emitI4(c1, INT32_MIN);      // lo
      emitI4(c1, INT32_MIN + 2);  // hi
      emitI4(c1, 0);
      emitI4(c1, 0);
      emitI4(c1, 0);
      auto patch4 = [&](ByteBuf& cb, size_t at, size_t base) {
        int32_t d = (int32_t)(cb.pos() - base);
        cb.b[at] = (uint8_t)((uint32_t)d >> 24);
        cb.b[at + 1] = (uint8_t)((uint32_t)d >> 16);
        cb.b[at + 2] = (uint8_t)((uint32_t)d >> 8);
        cb.b[at + 3] = (uint8_t)d;
      };
      patch4(c1, off1 + 12, sw1);
      c1.put({0x10, 10, 0xac});
      patch4(c1, off1 + 16, sw1);
      c1.put({0x10, 20, 0xac});
      patch4(c1, off1 + 20, sw1);
      c1.put({0x10, 30, 0xac});
      patch4(c1, off1 + 0, sw1);
      c1.put({0x10, 99, 0xac});
      cw.addMethod(0x0009, "tsMin", "(I)I", 2, 1, c1);

      // lsExt(int k): lookupswitch {INT_MIN->1, -5->2, INT_MAX->3} default 7
      ByteBuf c2;
      c2.u1(0x1a);
      size_t sw2 = c2.pos();
      c2.u1(0xab);
      while (c2.pos() & 3)
        c2.u1(0);
      size_t off2 = c2.pos();
      emitI4(c2, 0);
      emitI4(c2, 3);
      emitI4(c2, INT32_MIN);
      emitI4(c2, 0);
      emitI4(c2, -5);
      emitI4(c2, 0);
      emitI4(c2, INT32_MAX);
      emitI4(c2, 0);
      patch4(c2, off2 + 12, sw2);
      c2.put({0x04, 0xac});
      patch4(c2, off2 + 20, sw2);
      c2.put({0x05, 0xac});
      patch4(c2, off2 + 28, sw2);
      c2.put({0x06, 0xac});
      patch4(c2, off2 + 0, sw2);
      c2.put({0x10, 7, 0xac});
      cw.addMethod(0x0009, "lsExt", "(I)I", 2, 1, c2);

      // lsEmpty(int k): lookupswitch npairs=0 -> default 55
      ByteBuf c3;
      c3.u1(0x1a);
      size_t sw3 = c3.pos();
      c3.u1(0xab);
      while (c3.pos() & 3)
        c3.u1(0);
      size_t off3 = c3.pos();
      emitI4(c3, 0);
      emitI4(c3, 0);
      patch4(c3, off3, sw3);
      c3.put({0x10, 55, 0xac});
      cw.addMethod(0x0009, "lsEmpty", "(I)I", 2, 1, c3);

      uint16_t mTsMin = cw.m("Core7Correctness.tsMin:(I)I");
      uint16_t mLsExt = cw.m("Core7Correctness.lsExt:(I)I");
      uint16_t mLsEmpty = cw.m("Core7Correctness.lsEmpty:(I)I");
      ByteBuf ct;
      ct.ldc(cw.addInt(INT32_MIN));
      ct.is(mTsMin);  // 10
      ct.ldc(cw.addInt(INT32_MIN + 2));
      ct.is(mTsMin);  // 30
      ct.u1(0x60);
      ct.u1(0x03);
      ct.is(mTsMin);  // 99 (default for 0!)
      ct.u1(0x60);
      ct.ldc(cw.addInt(INT32_MIN));
      ct.is(mLsExt);  // 1
      ct.u1(0x60);
      ct.put({0x10, (uint8_t)-5});
      ct.is(mLsExt);  // 2
      ct.u1(0x60);
      ct.ldc(cw.addInt(INT32_MAX));
      ct.is(mLsExt);  // 3
      ct.u1(0x60);
      ct.put({0x10, 42});
      ct.is(mLsExt);  // 7
      ct.u1(0x60);
      ct.put({0x10, 123});
      ct.is(mLsEmpty);  // 55
      ct.put({0x60, 0xac});
      // 10 + 30 + 99 + 1 + 2 + 3 + 7 + 55 = 207
      cw.addMethod(0x0009, "testSwitches", "()I", 4, 0, ct);
    }

    // testDefaultsAndString(): diamond defaults + String compareTo/indexOf/lastIndexOf/substring/split -> expect 511
    {
      uint16_t cImplAB = cw.addClass("C7ImplAB");
      uint16_t mImplABInit = cw.m("C7ImplAB.<init>:()V");
      uint16_t cSubWins = cw.addClass("C7SubWins");
      uint16_t mSubWinsInit = cw.m("C7SubWins.<init>:()V");
      uint16_t mIaVal = cw.im("C7IfaceA.val:()I");
      uint16_t mStrCmp = cw.m("java/lang/String.compareTo:(Ljava/lang/String;)I");
      uint16_t mStrIdxC = cw.m("java/lang/String.indexOf:(I)I");
      uint16_t mStrIdxCI = cw.m("java/lang/String.indexOf:(II)I");
      uint16_t mStrIdxSI = cw.m("java/lang/String.indexOf:(Ljava/lang/String;I)I");
      uint16_t mStrLidxC = cw.m("java/lang/String.lastIndexOf:(I)I");
      uint16_t mStrLidxSI = cw.m("java/lang/String.lastIndexOf:(Ljava/lang/String;I)I");
      uint16_t mStrSub2 = cw.m("java/lang/String.substring:(II)Ljava/lang/String;");
      uint16_t mStrSplit1 = cw.m("java/lang/String.split:(Ljava/lang/String;)[Ljava/lang/String;");
      uint16_t mStrSplit2 = cw.m("java/lang/String.split:(Ljava/lang/String;I)[Ljava/lang/String;");
      uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
      uint16_t sAbc = cw.addString("abc"), sEmpty = cw.addString(""), sAbaba = cw.addString("ababa"), sBa = cw.addString("ba");
      uint16_t sSp = cw.addString("a,b,,"), sComma = cw.addString(","), sBcc = cw.addString("b,,");
      uint16_t s7f = cw.addString("\x7f"), s80 = cw.addString("\xC2\x80");  // U+007F vs U+0080

      ByteBuf c;
      c.put({0x03, 0x3b});  // loc 0 = mask = 0
      // 1) Diamond default: C7ImplAB (implements A, B) -> 20 (+1)
      c.nw(cImplAB);
      c.u1(0x59);
      c.isp(mImplABInit);
      c.ii(mIaVal, 1);
      c.put({0x10, 20});
      size_t b1 = c.br(0xa0);
      c.put({0x1a, 0x04, 0x80, 0x3b});
      c.patchBrHere(b1);
      // 2) Superclass wins over interface default: C7SubWins -> 30 (+2)
      c.nw(cSubWins);
      c.u1(0x59);
      c.isp(mSubWinsInit);
      c.ii(mIaVal, 1);
      c.put({0x10, 30});
      size_t b2 = c.br(0xa0);
      c.put({0x1a, 0x05, 0x80, 0x3b});
      c.patchBrHere(b2);
      // 3) String.compareTo unsigned UTF-16: "\u007f".compareTo("\u0080") == -1 (+4)
      c.ldc(s7f);
      c.ldc(s80);
      c.iv(mStrCmp);
      c.u1(0x02);  // -1
      size_t b3 = c.br(0xa0);
      c.put({0x1a, 0x07, 0x80, 0x3b});
      c.patchBrHere(b3);
      // 4) indexOf('a' + 256) == -1 && lastIndexOf('a' + 256) == -1 (+8)
      c.ldc(sAbc);
      c.ldc(cw.addInt('a' + 256));
      c.iv(mStrIdxC);
      c.u1(0x02);
      size_t b4a = c.br(0xa0);
      c.ldc(sAbc);
      c.ldc(cw.addInt('a' + 256));
      c.iv(mStrLidxC);
      c.u1(0x02);
      size_t b4b = c.br(0xa0);
      c.put({0x1a, 0x10, 8, 0x80, 0x3b});
      c.patchBrHere(b4a);
      c.patchBrHere(b4b);
      // 5) indexOf/lastIndexOf out-of-range fromIndex: indexOf('a', -5)==0, indexOf("", 10)==3, lastIndexOf("ba", 2)==1, lastIndexOf("ba", -1)==-1 (+16)
      c.ldc(sAbc);
      c.put({0x10, 'a', 0x10, (uint8_t)-5});
      c.iv(mStrIdxCI);
      size_t b5a = c.br(0x9a);
      c.ldc(sAbc);
      c.ldc(sEmpty);
      c.put({0x10, 10});
      c.iv(mStrIdxSI);
      c.u1(0x06);
      size_t b5b = c.br(0xa0);
      c.ldc(sAbaba);
      c.ldc(sBa);
      c.u1(0x05);
      c.iv(mStrLidxSI);
      c.u1(0x04);
      size_t b5c = c.br(0xa0);
      c.ldc(sAbaba);
      c.ldc(sBa);
      c.u1(0x02);
      c.iv(mStrLidxSI);
      c.u1(0x02);
      size_t b5d = c.br(0xa0);
      c.put({0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(b5a);
      c.patchBrHere(b5b);
      c.patchBrHere(b5c);
      c.patchBrHere(b5d);
      // 6) substring(len, len) == "" (+32)
      c.ldc(sAbc);
      c.put({0x06, 0x06});
      c.iv(mStrSub2);
      c.ldc(sEmpty);
      c.iv(mStrEq);
      size_t b6 = c.br(0x99);
      c.put({0x1a, 0x10, 32, 0x80, 0x3b});
      c.patchBrHere(b6);
      // 7) split limit == 0: "a,b,,".split(",") -> len 2; "".split(",") -> len 1; ",".split(",") -> len 0 (+64)
      c.ldc(sSp);
      c.ldc(sComma);
      c.iv(mStrSplit1);
      c.put({0xbe, 0x05});
      size_t b7a = c.br(0xa0);
      c.ldc(sEmpty);
      c.ldc(sComma);
      c.iv(mStrSplit1);
      c.put({0xbe, 0x04});
      size_t b7b = c.br(0xa0);
      c.ldc(sComma);
      c.ldc(sComma);
      c.iv(mStrSplit1);
      c.u1(0xbe);
      size_t b7c = c.br(0x9a);
      c.put({0x1a, 0x10, 64, 0x80, 0x3b});
      c.patchBrHere(b7a);
      c.patchBrHere(b7b);
      c.patchBrHere(b7c);
      // 8) split limit < 0: "a,b,,".split(",", -1) -> len 4 (+128)
      c.ldc(sSp);
      c.ldc(sComma);
      c.u1(0x02);
      c.iv(mStrSplit2);
      c.put({0xbe, 0x07});
      size_t b8 = c.br(0xa0);
      c.put({0x1a, 0x11, 0, 128, 0x80, 0x3b});
      c.patchBrHere(b8);
      // 9) split limit > 0: "a,b,,".split(",", 2) -> len 2, arr[1].equals("b,,") (+256)
      c.ldc(sSp);
      c.ldc(sComma);
      c.u1(0x05);
      c.iv(mStrSplit2);
      c.put({0x59, 0xbe, 0x05});
      size_t b9a = c.br(0xa0);
      c.put({0x04, 0x32});
      c.ldc(sBcc);
      c.iv(mStrEq);
      size_t b9b = c.br(0x99);
      c.put({0x1a, 0x11, 1, 0, 0x80, 0x3b});
      size_t b9e = c.br(0xa7);
      c.patchBrHere(b9a);
      c.u1(0x57);
      c.patchBrHere(b9b);
      c.patchBrHere(b9e);
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testDefaultsAndString", "()I", 6, 1, c);
    }

    (void)cObj;
    (void)mObjInit;
    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL Core7Correctness load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return fprintf(stderr, "FAIL Core7Correctness JIT compile\n"), 1;
    JClass* tc = rt.findClass("Core7Correctness");
    if (!runBoth(rt, tc, "testMonitorAndAthrow", "()I", {}, 127))
      return 1;
    if (!runBoth(rt, tc, "testFremDrem", "()I", {}, 63))
      return 1;
    if (!runBoth(rt, tc, "testNarrowAndBoolArr", "(I)I", {JVal::ofInt(254)}, 63))
      return 1;
    if (!runBoth(rt, tc, "testSwitches", "()I", {}, 207))
      return 1;
    if (!runBoth(rt, tc, "testDefaultsAndString", "()I", {}, 511))
      return 1;
    gHeap.freeAll();
  }

  // --- 2. Core 7 Stdlib Features (Stream 9-16, CompletableFuture, Charsets/IO/Properties/Scanner, Virtual Threads & Runtime.version) ---
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);

    // Helper functional classes for Stream, Collectors, CompletableFuture, Virtual Threads
    // C7PredLt(int lim): Predicate<Integer> { x < lim }
    {
      ClassWriter w("C7PredLt");
      w.addInterface("java/util/function/Predicate");
      w.addField(0x0001, "lim", "I");
      uint16_t fLim = w.f("C7PredLt.lim:I");
      uint16_t mObjInit = w.m("java/lang/Object.<init>:()V");
      uint16_t mIntVal = w.m("java/lang/Integer.intValue:()I");
      ByteBuf ci;
      ci.u1(0x2a);
      ci.isp(mObjInit);
      ci.put({0x2a, 0x1b});
      ci.pf(fLim);
      ci.u1(0xb1);
      w.addMethod(0x0001, "<init>", "(I)V", 3, 2, ci);
      ByteBuf ct;
      ct.u1(0x2b);
      ct.iv(mIntVal);
      ct.u1(0x2a);
      ct.gf(fLim);
      size_t j = ct.br(0xa2);  // if_icmpge -> 0
      ct.put({0x04, 0xac});
      ct.patchBrHere(j);
      ct.put({0x03, 0xac});
      w.addMethod(0x0001, "test", "(Ljava/lang/Object;)Z", 3, 2, ct);
      if (!w.loadInto(rt))
        return 1;
    }
    // C7UnaryAdd(int d): UnaryOperator<Integer> { x + d }
    {
      ClassWriter w("C7UnaryAdd");
      w.addInterface("java/util/function/UnaryOperator");
      w.addField(0x0001, "d", "I");
      uint16_t fD = w.f("C7UnaryAdd.d:I");
      uint16_t mObjInit = w.m("java/lang/Object.<init>:()V");
      uint16_t mIntVal = w.m("java/lang/Integer.intValue:()I");
      uint16_t mValOf = w.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
      ByteBuf ci;
      ci.u1(0x2a);
      ci.isp(mObjInit);
      ci.put({0x2a, 0x1b});
      ci.pf(fD);
      ci.u1(0xb1);
      w.addMethod(0x0001, "<init>", "(I)V", 3, 2, ci);
      ByteBuf ca;
      ca.u1(0x2b);
      ca.iv(mIntVal);
      ca.u1(0x2a);
      ca.gf(fD);
      ca.u1(0x60);
      ca.is(mValOf);
      ca.u1(0xb0);
      w.addMethod(0x0001, "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", 3, 2, ca);
      if (!w.loadInto(rt))
        return 1;
    }
    // C7MapMultiDup: BiConsumer<Integer, Consumer<Integer>> { sink.accept(x); sink.accept(x*10); }
    {
      ClassWriter w("C7MapMultiDup");
      w.addInterface("java/util/function/BiConsumer");
      w.addDefaultCtor();
      uint16_t mIntVal = w.m("java/lang/Integer.intValue:()I");
      uint16_t mValOf = w.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
      uint16_t mAcc = w.im("java/util/function/Consumer.accept:(Ljava/lang/Object;)V");
      ByteBuf c;
      c.put({0x2c, 0x2b});
      c.ii(mAcc, 2);
      c.put({0x2c, 0x2b});
      c.iv(mIntVal);
      c.put({0x10, 10, 0x68});
      c.is(mValOf);
      c.ii(mAcc, 2);
      c.u1(0xb1);
      w.addMethod(0x0001, "accept", "(Ljava/lang/Object;Ljava/lang/Object;)V", 4, 3, c);
      if (!w.loadInto(rt))
        return 1;
    }
    // C7ToInt: ToIntFunction<Integer> { x.intValue() }
    {
      ClassWriter w("C7ToInt");
      w.addInterface("java/util/function/ToIntFunction");
      w.addDefaultCtor();
      uint16_t mIntVal = w.m("java/lang/Integer.intValue:()I");
      ByteBuf c;
      c.u1(0x2b);
      c.iv(mIntVal);
      c.u1(0xac);
      w.addMethod(0x0001, "applyAsInt", "(Ljava/lang/Object;)I", 2, 2, c);
      if (!w.loadInto(rt))
        return 1;
    }
    // C7Mod2: Function<Integer, Integer> { x & 1 }
    {
      ClassWriter w("C7Mod2");
      w.addInterface("java/util/function/Function");
      w.addDefaultCtor();
      uint16_t mIntVal = w.m("java/lang/Integer.intValue:()I");
      uint16_t mValOf = w.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
      ByteBuf c;
      c.u1(0x2b);
      c.iv(mIntVal);
      c.put({0x04, 0x7e});
      c.is(mValOf);
      c.u1(0xb0);
      w.addMethod(0x0001, "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", 3, 2, c);
      if (!w.loadInto(rt))
        return 1;
    }
    // C7FlatStream: Function<Integer, Stream<Integer>> { Stream.of(new Integer[]{x, x+100}) }
    {
      ClassWriter w("C7FlatStream");
      w.addInterface("java/util/function/Function");
      w.addDefaultCtor();
      uint16_t cInt = w.addClass("java/lang/Integer");
      uint16_t mIntVal = w.m("java/lang/Integer.intValue:()I");
      uint16_t mValOf = w.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
      uint16_t mStOf = w.m("java/util/stream/Stream.of:([Ljava/lang/Object;)Ljava/util/stream/Stream;");
      ByteBuf c;
      c.u1(0x05);
      c.anew(cInt);
      c.put({0x59, 0x03, 0x2b, 0x53, 0x59, 0x04, 0x2b});
      c.iv(mIntVal);
      c.put({0x10, 100, 0x60});
      c.is(mValOf);
      c.u1(0x53);
      c.is(mStOf);
      c.u1(0xb0);
      w.addMethod(0x0001, "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", 5, 2, c);
      if (!w.loadInto(rt))
        return 1;
    }
    // C7BiAdd: BiFunction<Number, Number, Integer> { a.intValue() + b.intValue() }
    {
      ClassWriter w("C7BiAdd");
      w.addInterface("java/util/function/BiFunction");
      w.addDefaultCtor();
      uint16_t mNumI = w.m("java/lang/Number.intValue:()I");
      uint16_t mValOf = w.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
      ByteBuf c;
      c.u1(0x2b);
      c.iv(mNumI);
      c.u1(0x2c);
      c.iv(mNumI);
      c.u1(0x60);
      c.is(mValOf);
      c.u1(0xb0);
      w.addMethod(0x0001, "apply", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;", 4, 3, c);
      if (!w.loadInto(rt))
        return 1;
    }
    // C7CfHandle: BiFunction<Integer, Throwable, Integer> { exc != null ? 99 : val + 1 }
    {
      ClassWriter w("C7CfHandle");
      w.addInterface("java/util/function/BiFunction");
      w.addDefaultCtor();
      uint16_t mIntVal = w.m("java/lang/Integer.intValue:()I");
      uint16_t mValOf = w.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
      ByteBuf c;
      c.u1(0x2c);
      size_t noExc = c.br(0xc6);
      c.put({0x10, 99});
      c.is(mValOf);
      c.u1(0xb0);
      c.patchBrHere(noExc);
      c.u1(0x2b);
      c.iv(mIntVal);
      c.put({0x04, 0x60});
      c.is(mValOf);
      c.u1(0xb0);
      w.addMethod(0x0001, "apply", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;", 3, 3, c);
      if (!w.loadInto(rt))
        return 1;
    }
    // C7CfWhen: BiConsumer<Object, Throwable> { sets static int seen = (exc != null ? 2 : 1); }
    {
      ClassWriter w("C7CfWhen");
      w.addInterface("java/util/function/BiConsumer");
      w.addField(0x0009, "seen", "I");
      w.addDefaultCtor();
      uint16_t fSeen = w.f("C7CfWhen.seen:I");
      ByteBuf c;
      c.u1(0x2c);
      size_t noExc = c.br(0xc6);
      c.u1(0x05);
      c.ps(fSeen);
      c.u1(0xb1);
      c.patchBrHere(noExc);
      c.u1(0x04);
      c.ps(fSeen);
      c.u1(0xb1);
      w.addMethod(0x0001, "accept", "(Ljava/lang/Object;Ljava/lang/Object;)V", 2, 3, c);
      if (!w.loadInto(rt))
        return 1;
    }
    // C7CfCompose: Function<Integer, CompletableFuture<Integer>> { completedFuture(x * 3) }
    {
      ClassWriter w("C7CfCompose");
      w.addInterface("java/util/function/Function");
      w.addDefaultCtor();
      uint16_t mIntVal = w.m("java/lang/Integer.intValue:()I");
      uint16_t mValOf = w.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
      uint16_t mCfDone = w.m("java/util/concurrent/CompletableFuture.completedFuture:(Ljava/lang/Object;)Ljava/util/concurrent/CompletableFuture;");
      ByteBuf c;
      c.u1(0x2b);
      c.iv(mIntVal);
      c.put({0x06, 0x68});
      c.is(mValOf);
      c.is(mCfDone);
      c.u1(0xb0);
      w.addMethod(0x0001, "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", 3, 2, c);
      if (!w.loadInto(rt))
        return 1;
    }
    // C7SupInt(int v): Supplier<Integer> / Callable<Integer> returning v
    {
      ClassWriter w("C7SupInt");
      w.addInterface("java/util/function/Supplier");
      w.addInterface("java/util/concurrent/Callable");
      w.addField(0x0001, "v", "I");
      uint16_t fV = w.f("C7SupInt.v:I");
      uint16_t mObjInit = w.m("java/lang/Object.<init>:()V");
      uint16_t mValOf = w.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
      ByteBuf ci;
      ci.u1(0x2a);
      ci.isp(mObjInit);
      ci.put({0x2a, 0x1b});
      ci.pf(fV);
      ci.u1(0xb1);
      w.addMethod(0x0001, "<init>", "(I)V", 3, 2, ci);
      ByteBuf cg;
      cg.u1(0x2a);
      cg.gf(fV);
      cg.is(mValOf);
      cg.u1(0xb0);
      w.addMethod(0x0001, "get", "()Ljava/lang/Object;", 2, 1, cg);
      w.addMethod(0x0001, "call", "()Ljava/lang/Object;", 2, 1, cg);
      if (!w.loadInto(rt))
        return 1;
    }
    // C7VtTask: Runnable & Callable<Integer> checking Thread.currentThread().isVirtual()
    {
      ClassWriter w("C7VtTask");
      w.addInterface("java/lang/Runnable");
      w.addInterface("java/util/concurrent/Callable");
      w.addField(0x0001, "res", "I");
      w.addDefaultCtor();
      uint16_t fRes = w.f("C7VtTask.res:I");
      uint16_t mCurTh = w.m("java/lang/Thread.currentThread:()Ljava/lang/Thread;");
      uint16_t mIsVirt = w.m("java/lang/Thread.isVirtual:()Z");
      uint16_t mValOf = w.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
      ByteBuf cr;
      cr.u1(0x2a);
      cr.is(mCurTh);
      cr.iv(mIsVirt);
      cr.pf(fRes);
      cr.u1(0xb1);
      w.addMethod(0x0001, "run", "()V", 3, 1, cr);
      ByteBuf cc;
      cc.is(mCurTh);
      cc.iv(mIsVirt);
      cc.is(mValOf);
      cc.u1(0xb0);
      w.addMethod(0x0001, "call", "()Ljava/lang/Object;", 2, 1, cc);
      if (!w.loadInto(rt))
        return 1;
    }

    ClassWriter cw("Core7StdlibTest");
    uint16_t cUoe = cw.addClass("java/lang/UnsupportedOperationException");
    uint16_t cRte = cw.addClass("java/lang/RuntimeException");
    uint16_t mRteInit = cw.m("java/lang/RuntimeException.<init>:(Ljava/lang/String;)V");
    uint16_t mValOf = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
    uint16_t mIntVal = cw.m("java/lang/Integer.intValue:()I");
    uint16_t mLongVal = cw.m("java/lang/Long.longValue:()J");
    uint16_t mListSz = cw.im("java/util/List.size:()I");
    uint16_t mListGet = cw.im("java/util/List.get:(I)Ljava/lang/Object;");
    uint16_t mListAdd = cw.im("java/util/List.add:(Ljava/lang/Object;)Z");
    uint16_t mSetSz = cw.im("java/util/Set.size:()I");
    uint16_t mSetAdd = cw.im("java/util/Set.add:(Ljava/lang/Object;)Z");
    uint16_t mMapSz = cw.im("java/util/Map.size:()I");
    uint16_t mMapGet = cw.im("java/util/Map.get:(Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mMapPut = cw.im("java/util/Map.put:(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    uint16_t mBoolVal = cw.m("java/lang/Boolean.valueOf:(Z)Ljava/lang/Boolean;");

    // 1) testStream9to16(): iterate(3-arg), takeWhile, dropWhile, mapMulti, toList(unmod), Collectors teeing/filtering/flatMapping/partitioningBy/groupingBy/toUnmodifiable* -> expect 511
    {
      uint16_t cPred = cw.addClass("C7PredLt"), mPredInit = cw.m("C7PredLt.<init>:(I)V");
      uint16_t cUAdd = cw.addClass("C7UnaryAdd"), mUAddInit = cw.m("C7UnaryAdd.<init>:(I)V");
      uint16_t cMm = cw.addClass("C7MapMultiDup"), mMmInit = cw.m("C7MapMultiDup.<init>:()V");
      uint16_t cToI = cw.addClass("C7ToInt"), mToIInit = cw.m("C7ToInt.<init>:()V");
      uint16_t cMod2 = cw.addClass("C7Mod2"), mMod2Init = cw.m("C7Mod2.<init>:()V");
      uint16_t cFlat = cw.addClass("C7FlatStream"), mFlatInit = cw.m("C7FlatStream.<init>:()V");
      uint16_t cBiAdd = cw.addClass("C7BiAdd"), mBiAddInit = cw.m("C7BiAdd.<init>:()V");
      uint16_t mStIter3 = cw.m("java/util/stream/Stream.iterate:(Ljava/lang/Object;Ljava/util/function/Predicate;Ljava/util/function/UnaryOperator;)Ljava/util/stream/Stream;");
      uint16_t mStTake = cw.im("java/util/stream/Stream.takeWhile:(Ljava/util/function/Predicate;)Ljava/util/stream/Stream;");
      uint16_t mStDrop = cw.im("java/util/stream/Stream.dropWhile:(Ljava/util/function/Predicate;)Ljava/util/stream/Stream;");
      uint16_t mStMm = cw.im("java/util/stream/Stream.mapMulti:(Ljava/util/function/BiConsumer;)Ljava/util/stream/Stream;");
      uint16_t mStToList = cw.im("java/util/stream/Stream.toList:()Ljava/util/List;");
      uint16_t mStColl = cw.im("java/util/stream/Stream.collect:(Ljava/util/stream/Collector;)Ljava/lang/Object;");
      uint16_t mColCnt = cw.m("java/util/stream/Collectors.counting:()Ljava/util/stream/Collector;");
      uint16_t mColSumI = cw.m("java/util/stream/Collectors.summingInt:(Ljava/util/function/ToIntFunction;)Ljava/util/stream/Collector;");
      uint16_t mColTee = cw.m("java/util/stream/Collectors.teeing:(Ljava/util/stream/Collector;Ljava/util/stream/Collector;Ljava/util/function/BiFunction;)Ljava/util/stream/Collector;");
      uint16_t mColFilt = cw.m("java/util/stream/Collectors.filtering:(Ljava/util/function/Predicate;Ljava/util/stream/Collector;)Ljava/util/stream/Collector;");
      uint16_t mColFlat = cw.m("java/util/stream/Collectors.flatMapping:(Ljava/util/function/Function;Ljava/util/stream/Collector;)Ljava/util/stream/Collector;");
      uint16_t mColPart = cw.m("java/util/stream/Collectors.partitioningBy:(Ljava/util/function/Predicate;Ljava/util/stream/Collector;)Ljava/util/stream/Collector;");
      uint16_t mColGrp = cw.m("java/util/stream/Collectors.groupingBy:(Ljava/util/function/Function;Ljava/util/stream/Collector;)Ljava/util/stream/Collector;");
      uint16_t mColToL = cw.m("java/util/stream/Collectors.toList:()Ljava/util/stream/Collector;");
      uint16_t mColUnSet = cw.m("java/util/stream/Collectors.toUnmodifiableSet:()Ljava/util/stream/Collector;");
      uint16_t mColUnMap = cw.m("java/util/stream/Collectors.toUnmodifiableMap:(Ljava/util/function/Function;Ljava/util/function/Function;)Ljava/util/stream/Collector;");

      ByteBuf c;
      std::vector<ClassWriter::RawEx> ehs;
      auto emitIter1to6 = [&]() {
        // Stream.iterate(1, x < 7, x + 1) -> [1, 2, 3, 4, 5, 6]
        c.u1(0x04);
        c.is(mValOf);
        c.nw(cPred);
        c.put({0x59, 0x10, 7});
        c.isp(mPredInit);
        c.nw(cUAdd);
        c.put({0x59, 0x04});
        c.isp(mUAddInit);
        c.is(mStIter3);
      };
      c.put({0x03, 0x3b});  // loc 0 = mask = 0
      // 1) Stream.iterate(1, x<7, x+1).takeWhile(x<5).toList() -> [1,2,3,4] (sz==4) & unmodifiable (+1 +2)
      emitIter1to6();
      c.nw(cPred);
      c.put({0x59, 0x08});
      c.isp(mPredInit);
      c.ii(mStTake, 2);
      c.ii(mStToList, 1);
      c.u1(0x4c);  // loc 1 = list
      c.u1(0x2b);
      c.ii(mListSz, 1);
      c.u1(0x07);
      size_t b1 = c.br(0xa0);
      c.put({0x1a, 0x04, 0x80, 0x3b});
      c.patchBrHere(b1);
      uint16_t sU1 = (uint16_t)c.pos();
      c.put({0x2b, 0x04});
      c.is(mValOf);
      c.ii(mListAdd, 2);
      c.u1(0x57);
      uint16_t eU1 = (uint16_t)c.pos();
      size_t jU1 = c.br(0xa7);
      uint16_t hU1 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x05, 0x80, 0x3b});
      c.patchBrHere(jU1);
      ehs.push_back({sU1, eU1, hU1, cUoe});
      // 2) dropWhile(x<4).mapMulti(dup).toList() -> [4,40,5,50,6,60] (sz==6, get(1)==40) (+4)
      emitIter1to6();
      c.nw(cPred);
      c.put({0x59, 0x07});
      c.isp(mPredInit);
      c.ii(mStDrop, 2);
      c.nw(cMm);
      c.u1(0x59);
      c.isp(mMmInit);
      c.ii(mStMm, 2);
      c.ii(mStToList, 1);
      c.u1(0x4c);
      c.u1(0x2b);
      c.ii(mListSz, 1);
      c.put({0x10, 6});
      size_t b2a = c.br(0xa0);
      c.put({0x2b, 0x04});
      c.ii(mListGet, 2);
      c.iv(mIntVal);
      c.put({0x10, 40});
      size_t b2b = c.br(0xa0);
      c.put({0x1a, 0x07, 0x80, 0x3b});
      c.patchBrHere(b2a);
      c.patchBrHere(b2b);
      // 3) Collectors.teeing(counting(), summingInt(x->x), (c,s)->c+s) on 1..6 -> 6 + 21 = 27 (+8)
      emitIter1to6();
      c.is(mColCnt);
      c.nw(cToI);
      c.u1(0x59);
      c.isp(mToIInit);
      c.is(mColSumI);
      c.nw(cBiAdd);
      c.u1(0x59);
      c.isp(mBiAddInit);
      c.is(mColTee);
      c.ii(mStColl, 2);
      c.iv(mIntVal);
      c.put({0x10, 27});
      size_t b3 = c.br(0xa0);
      c.put({0x1a, 0x10, 8, 0x80, 0x3b});
      c.patchBrHere(b3);
      // 4) Collectors.filtering(x<4, toList()) on 1..6 -> sz 3 (+16)
      emitIter1to6();
      c.nw(cPred);
      c.put({0x59, 0x07});
      c.isp(mPredInit);
      c.is(mColToL);
      c.is(mColFilt);
      c.ii(mStColl, 2);
      c.ii(mListSz, 1);
      c.u1(0x06);
      size_t b4 = c.br(0xa0);
      c.put({0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(b4);
      // 5) Collectors.flatMapping(x->Stream.of(x,x+100), toList()) on 1..6 -> sz 12 (+32)
      emitIter1to6();
      c.nw(cFlat);
      c.u1(0x59);
      c.isp(mFlatInit);
      c.is(mColToL);
      c.is(mColFlat);
      c.ii(mStColl, 2);
      c.ii(mListSz, 1);
      c.put({0x10, 12});
      size_t b5 = c.br(0xa0);
      c.put({0x1a, 0x10, 32, 0x80, 0x3b});
      c.patchBrHere(b5);
      // 6) Collectors.partitioningBy(x<3, counting()) on 1..6 -> true:2, false:4 (+64)
      emitIter1to6();
      c.nw(cPred);
      c.put({0x59, 0x06});
      c.isp(mPredInit);
      c.is(mColCnt);
      c.is(mColPart);
      c.ii(mStColl, 2);
      c.u1(0x04);
      c.is(mBoolVal);
      c.ii(mMapGet, 2);
      c.iv(mLongVal);
      c.put({0x88, 0x05});
      size_t b6 = c.br(0xa0);
      c.put({0x1a, 0x10, 64, 0x80, 0x3b});
      c.patchBrHere(b6);
      // 7) Collectors.groupingBy(x&1, counting()) on 1..6 -> key 1 has 3 (+128)
      emitIter1to6();
      c.nw(cMod2);
      c.u1(0x59);
      c.isp(mMod2Init);
      c.is(mColCnt);
      c.is(mColGrp);
      c.ii(mStColl, 2);
      c.u1(0x04);
      c.is(mValOf);
      c.ii(mMapGet, 2);
      c.iv(mLongVal);
      c.put({0x88, 0x06});
      size_t b7 = c.br(0xa0);
      c.put({0x1a, 0x11, 0, 128, 0x80, 0x3b});
      c.patchBrHere(b7);
      // 8) Collectors.toUnmodifiableSet() & toUnmodifiableMap() -> sz 6 & UOE on mutation (+256)
      emitIter1to6();
      c.is(mColUnSet);
      c.ii(mStColl, 2);
      c.u1(0x4c);
      emitIter1to6();
      c.nw(cUAdd);
      c.put({0x59, 0x03});
      c.isp(mUAddInit);
      c.nw(cUAdd);
      c.put({0x59, 0x10, 10});
      c.isp(mUAddInit);
      c.is(mColUnMap);
      c.ii(mStColl, 2);
      c.u1(0x4d);
      c.u1(0x2b);
      c.ii(mSetSz, 1);
      c.put({0x10, 6});
      size_t b8a = c.br(0xa0);
      c.u1(0x2c);
      c.ii(mMapSz, 1);
      c.put({0x10, 6});
      size_t b8b = c.br(0xa0);
      uint16_t sU2 = (uint16_t)c.pos();
      c.put({0x2b, 0x04});
      c.is(mValOf);
      c.ii(mSetAdd, 2);
      c.u1(0x57);
      uint16_t eU2 = (uint16_t)c.pos();
      size_t jU2 = c.br(0xa7);
      uint16_t hU2 = (uint16_t)c.pos();
      c.u1(0x57);
      uint16_t sU3 = (uint16_t)c.pos();
      c.put({0x2c, 0x04});
      c.is(mValOf);
      c.u1(0x59);
      c.ii(mMapPut, 3);
      c.u1(0x57);
      uint16_t eU3 = (uint16_t)c.pos();
      size_t jU3 = c.br(0xa7);
      uint16_t hU3 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x11, 1, 0, 0x80, 0x3b});
      c.patchBrHere(jU3);
      c.patchBrHere(jU2);
      c.patchBrHere(b8a);
      c.patchBrHere(b8b);
      ehs.push_back({sU2, eU2, hU2, cUoe});
      ehs.push_back({sU3, eU3, hU3, cUoe});
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testStream9to16", "()I", 8, 3, c, ehs);
    }

    // 2) testCompletableFuture(): allOf, anyOf, thenCombine, thenCompose, exceptionally, handle, whenComplete, failedFuture, orTimeout, completeOnTimeout, supplyAsync(Supplier, Executor) -> expect 511
    {
      uint16_t cCf = cw.addClass("java/util/concurrent/CompletableFuture");
      uint16_t mCfInit = cw.m("java/util/concurrent/CompletableFuture.<init>:()V");
      uint16_t mCfDone = cw.m("java/util/concurrent/CompletableFuture.completedFuture:(Ljava/lang/Object;)Ljava/util/concurrent/CompletableFuture;");
      uint16_t mCfFail = cw.m("java/util/concurrent/CompletableFuture.failedFuture:(Ljava/lang/Throwable;)Ljava/util/concurrent/CompletableFuture;");
      uint16_t mCfAll = cw.m("java/util/concurrent/CompletableFuture.allOf:([Ljava/util/concurrent/CompletableFuture;)Ljava/util/concurrent/CompletableFuture;");
      uint16_t mCfAny = cw.m("java/util/concurrent/CompletableFuture.anyOf:([Ljava/util/concurrent/CompletableFuture;)Ljava/util/concurrent/CompletableFuture;");
      uint16_t mCfComb = cw.m("java/util/concurrent/CompletableFuture.thenCombine:(Ljava/util/concurrent/CompletionStage;Ljava/util/function/BiFunction;)Ljava/util/concurrent/CompletableFuture;");
      uint16_t mCfComp = cw.m("java/util/concurrent/CompletableFuture.thenCompose:(Ljava/util/function/Function;)Ljava/util/concurrent/CompletableFuture;");
      uint16_t mCfHand = cw.m("java/util/concurrent/CompletableFuture.handle:(Ljava/util/function/BiFunction;)Ljava/util/concurrent/CompletableFuture;");
      uint16_t mCfWhen = cw.m("java/util/concurrent/CompletableFuture.whenComplete:(Ljava/util/function/BiConsumer;)Ljava/util/concurrent/CompletableFuture;");
      uint16_t mCfOrTo = cw.m("java/util/concurrent/CompletableFuture.orTimeout:(JLjava/util/concurrent/TimeUnit;)Ljava/util/concurrent/CompletableFuture;");
      uint16_t mCfOnTo = cw.m("java/util/concurrent/CompletableFuture.completeOnTimeout:(Ljava/lang/Object;JLjava/util/concurrent/TimeUnit;)Ljava/util/concurrent/CompletableFuture;");
      uint16_t mCfSupEx = cw.m("java/util/concurrent/CompletableFuture.supplyAsync:(Ljava/util/function/Supplier;Ljava/util/concurrent/Executor;)Ljava/util/concurrent/CompletableFuture;");
      uint16_t mCfJoin = cw.m("java/util/concurrent/CompletableFuture.join:()Ljava/lang/Object;");
      uint16_t mCfGet = cw.m("java/util/concurrent/CompletableFuture.get:()Ljava/lang/Object;");
      uint16_t mExFix = cw.m("java/util/concurrent/Executors.newFixedThreadPool:(I)Ljava/util/concurrent/ExecutorService;");
      uint16_t mExSh = cw.im("java/util/concurrent/ExecutorService.shutdown:()V");
      uint16_t fTuMs = cw.f("java/util/concurrent/TimeUnit.MILLISECONDS:Ljava/util/concurrent/TimeUnit;");
      uint16_t cBiAdd = cw.addClass("C7BiAdd"), mBiAddInit = cw.m("C7BiAdd.<init>:()V");
      uint16_t cComp = cw.addClass("C7CfCompose"), mCompInit = cw.m("C7CfCompose.<init>:()V");
      uint16_t cHand = cw.addClass("C7CfHandle"), mHandInit = cw.m("C7CfHandle.<init>:()V");
      uint16_t cWhen = cw.addClass("C7CfWhen"), mWhenInit = cw.m("C7CfWhen.<init>:()V"), fWhenSeen = cw.f("C7CfWhen.seen:I");
      uint16_t cSup = cw.addClass("C7SupInt"), mSupInit = cw.m("C7SupInt.<init>:(I)V");
      uint16_t cExc = cw.addClass("java/lang/Exception");
      uint16_t sBoom = cw.addString("boom");

      ByteBuf c;
      std::vector<ClassWriter::RawEx> ehs;
      c.put({0x03, 0x3b});  // loc 0 = mask
      // 1) thenCombine(10, 32, +) == 42 (+1)
      c.put({0x10, 10});
      c.is(mValOf);
      c.is(mCfDone);
      c.put({0x10, 32});
      c.is(mValOf);
      c.is(mCfDone);
      c.nw(cBiAdd);
      c.u1(0x59);
      c.isp(mBiAddInit);
      c.iv(mCfComb);
      c.iv(mCfJoin);
      c.iv(mIntVal);
      c.put({0x10, 42});
      size_t b1 = c.br(0xa0);
      c.put({0x1a, 0x04, 0x80, 0x3b});
      c.patchBrHere(b1);
      // 2) thenCompose(7, x->3*x) == 21 (+2)
      c.put({0x10, 7});
      c.is(mValOf);
      c.is(mCfDone);
      c.nw(cComp);
      c.u1(0x59);
      c.isp(mCompInit);
      c.iv(mCfComp);
      c.iv(mCfJoin);
      c.iv(mIntVal);
      c.put({0x10, 21});
      size_t b2 = c.br(0xa0);
      c.put({0x1a, 0x05, 0x80, 0x3b});
      c.patchBrHere(b2);
      // 3) failedFuture + handle -> 99 (+4)
      c.nw(cRte);
      c.u1(0x59);
      c.ldc(sBoom);
      c.isp(mRteInit);
      c.is(mCfFail);
      c.nw(cHand);
      c.u1(0x59);
      c.isp(mHandInit);
      c.iv(mCfHand);
      c.iv(mCfJoin);
      c.iv(mIntVal);
      c.put({0x10, 99});
      size_t b3 = c.br(0xa0);
      c.put({0x1a, 0x07, 0x80, 0x3b});
      c.patchBrHere(b3);
      // 4) handle on normal future(10) -> 11 (+8)
      c.put({0x10, 10});
      c.is(mValOf);
      c.is(mCfDone);
      c.nw(cHand);
      c.u1(0x59);
      c.isp(mHandInit);
      c.iv(mCfHand);
      c.iv(mCfJoin);
      c.iv(mIntVal);
      c.put({0x10, 11});
      size_t b4 = c.br(0xa0);
      c.put({0x1a, 0x10, 8, 0x80, 0x3b});
      c.patchBrHere(b4);
      // 5) whenComplete on normal(5) preserves 5 and sets seen=1 (+16)
      c.put({0x08});
      c.is(mValOf);
      c.is(mCfDone);
      c.nw(cWhen);
      c.u1(0x59);
      c.isp(mWhenInit);
      c.iv(mCfWhen);
      c.iv(mCfJoin);
      c.iv(mIntVal);
      c.u1(0x08);
      size_t b5a = c.br(0xa0);
      c.gs(fWhenSeen);
      c.u1(0x04);
      size_t b5b = c.br(0xa0);
      c.put({0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(b5a);
      c.patchBrHere(b5b);
      // 6) allOf + anyOf (+32)
      c.u1(0x05);
      c.anew(cCf);
      c.u1(0x4c);  // loc 1 = arr[2]
      c.put({0x2b, 0x03});
      c.nw(cCf);
      c.u1(0x59);
      c.isp(mCfInit);
      c.u1(0x53);  // arr[0] = incomplete
      c.put({0x2b, 0x04, 0x10, 77});
      c.is(mValOf);
      c.is(mCfDone);
      c.u1(0x53);  // arr[1] = completed(77)
      c.u1(0x2b);
      c.is(mCfAny);
      c.iv(mCfJoin);
      c.iv(mIntVal);
      c.put({0x10, 77});
      size_t b6a = c.br(0xa0);
      c.u1(0x04);
      c.anew(cCf);
      c.put({0x59, 0x03, 0x04});
      c.is(mValOf);
      c.is(mCfDone);
      c.u1(0x53);
      c.is(mCfAll);
      c.iv(mCfJoin);
      size_t b6b = c.br(0xc7);  // must be null
      c.put({0x1a, 0x10, 32, 0x80, 0x3b});
      c.patchBrHere(b6a);
      c.patchBrHere(b6b);
      // 7) completeOnTimeout(88, 5, ms) -> 88 (+64)
      c.nw(cCf);
      c.u1(0x59);
      c.isp(mCfInit);
      c.put({0x10, 88});
      c.is(mValOf);
      c.ldc2(cw.addLong(5));
      c.gs(fTuMs);
      c.iv(mCfOnTo);
      c.iv(mCfJoin);
      c.iv(mIntVal);
      c.put({0x10, 88});
      size_t b7 = c.br(0xa0);
      c.put({0x1a, 0x10, 64, 0x80, 0x3b});
      c.patchBrHere(b7);
      // 8) orTimeout(5, ms).get() -> throws ExecutionException(TimeoutException) (+128)
      uint16_t sTo = (uint16_t)c.pos();
      c.nw(cCf);
      c.u1(0x59);
      c.isp(mCfInit);
      c.ldc2(cw.addLong(5));
      c.gs(fTuMs);
      c.iv(mCfOrTo);
      c.iv(mCfGet);
      c.u1(0x57);
      uint16_t eTo = (uint16_t)c.pos();
      size_t jTo = c.br(0xa7);
      uint16_t hTo = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x11, 0, 128, 0x80, 0x3b});
      c.patchBrHere(jTo);
      ehs.push_back({sTo, eTo, hTo, cExc});
      // 9) supplyAsync(Supplier(55), executor) == 55 (+256)
      c.u1(0x05);
      c.is(mExFix);
      c.u1(0x4d);  // loc 2 = exec
      c.nw(cSup);
      c.put({0x59, 0x10, 55});
      c.isp(mSupInit);
      c.u1(0x2c);
      c.is(mCfSupEx);
      c.iv(mCfJoin);
      c.iv(mIntVal);
      c.u1(0x2c);
      c.ii(mExSh, 1);
      c.put({0x10, 55});
      size_t b9 = c.br(0xa0);
      c.put({0x1a, 0x11, 1, 0, 0x80, 0x3b});
      c.patchBrHere(b9);
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testCompletableFuture", "()I", 8, 3, c, ehs);
    }

    // 3) testCharsetsIoPropsScanner(): UTF-16BE/LE/ISO-8859-1, CharsetEncoder/Decoder, CharArrayReader/Writer, StringWriter, Properties XML, Scanner radix/BigInt/BigDec -> expect 255
    {
      uint16_t fUtf16Be = cw.f("java/nio/charset/StandardCharsets.UTF_16BE:Ljava/nio/charset/Charset;");
      uint16_t fUtf16Le = cw.f("java/nio/charset/StandardCharsets.UTF_16LE:Ljava/nio/charset/Charset;");
      uint16_t fIso = cw.f("java/nio/charset/StandardCharsets.ISO_8859_1:Ljava/nio/charset/Charset;");
      uint16_t cStr = cw.addClass("java/lang/String");
      uint16_t mStrInitBCs = cw.m("java/lang/String.<init>:([BLjava/nio/charset/Charset;)V");
      uint16_t mStrGetBCs = cw.m("java/lang/String.getBytes:(Ljava/nio/charset/Charset;)[B");
      uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
      uint16_t mCsEnc = cw.m("java/nio/charset/Charset.newEncoder:()Ljava/nio/charset/CharsetEncoder;");
      uint16_t mCsDec = cw.m("java/nio/charset/Charset.newDecoder:()Ljava/nio/charset/CharsetDecoder;");
      uint16_t mCbWrap = cw.m("java/nio/CharBuffer.wrap:(Ljava/lang/CharSequence;)Ljava/nio/CharBuffer;");
      uint16_t mEnc1 = cw.m("java/nio/charset/CharsetEncoder.encode:(Ljava/nio/CharBuffer;)Ljava/nio/ByteBuffer;");
      uint16_t mDec1 = cw.m("java/nio/charset/CharsetDecoder.decode:(Ljava/nio/ByteBuffer;)Ljava/nio/CharBuffer;");
      uint16_t mCbToS = cw.m("java/nio/CharBuffer.toString:()Ljava/lang/String;");
      uint16_t cCar = cw.addClass("java/io/CharArrayReader"), mCarInit = cw.m("java/io/CharArrayReader.<init>:([C)V");
      uint16_t mCarRead = cw.m("java/io/CharArrayReader.read:()I"), mCarSkip = cw.m("java/io/CharArrayReader.skip:(J)J");
      uint16_t mCarMark = cw.m("java/io/CharArrayReader.mark:(I)V"), mCarReset = cw.m("java/io/CharArrayReader.reset:()V");
      uint16_t cCaw = cw.addClass("java/io/CharArrayWriter"), mCawInit = cw.m("java/io/CharArrayWriter.<init>:()V");
      uint16_t mCawApp = cw.m("java/io/CharArrayWriter.append:(Ljava/lang/CharSequence;)Ljava/io/CharArrayWriter;");
      uint16_t mCawToC = cw.m("java/io/CharArrayWriter.toCharArray:()[C");
      uint16_t mCawWto = cw.m("java/io/CharArrayWriter.writeTo:(Ljava/io/Writer;)V");
      uint16_t cSw = cw.addClass("java/io/StringWriter"), mSwInit = cw.m("java/io/StringWriter.<init>:()V");
      uint16_t mSwToS = cw.m("java/io/StringWriter.toString:()Ljava/lang/String;");
      uint16_t cProps = cw.addClass("java/util/Properties"), mPropsInit = cw.m("java/util/Properties.<init>:()V");
      uint16_t mPropsSet = cw.m("java/util/Properties.setProperty:(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/Object;");
      uint16_t mPropsGet = cw.m("java/util/Properties.getProperty:(Ljava/lang/String;)Ljava/lang/String;");
      uint16_t mPropsNames = cw.m("java/util/Properties.stringPropertyNames:()Ljava/util/Set;");
      uint16_t mPropsStXml = cw.m("java/util/Properties.storeToXML:(Ljava/io/OutputStream;Ljava/lang/String;)V");
      uint16_t mPropsLdXml = cw.m("java/util/Properties.loadFromXML:(Ljava/io/InputStream;)V");
      uint16_t cBaos = cw.addClass("java/io/ByteArrayOutputStream"), mBaosInit = cw.m("java/io/ByteArrayOutputStream.<init>:()V");
      uint16_t mBaosToB = cw.m("java/io/ByteArrayOutputStream.toByteArray:()[B");
      uint16_t cBais = cw.addClass("java/io/ByteArrayInputStream"), mBaisInit = cw.m("java/io/ByteArrayInputStream.<init>:([B)V");
      uint16_t cSc = cw.addClass("java/util/Scanner"), mScInit = cw.m("java/util/Scanner.<init>:(Ljava/lang/String;)V");
      uint16_t mScDel = cw.m("java/util/Scanner.useDelimiter:(Ljava/lang/String;)Ljava/util/Scanner;");
      uint16_t mScRad = cw.m("java/util/Scanner.useRadix:(I)Ljava/util/Scanner;");
      uint16_t mScGetRad = cw.m("java/util/Scanner.radix:()I");
      uint16_t mScNextI = cw.m("java/util/Scanner.nextInt:()I");
      uint16_t mScNextBi = cw.m("java/util/Scanner.nextBigInteger:()Ljava/math/BigInteger;");
      uint16_t mScNextBd = cw.m("java/util/Scanner.nextBigDecimal:()Ljava/math/BigDecimal;");
      uint16_t mBiToS = cw.m("java/math/BigInteger.toString:()Ljava/lang/String;");
      uint16_t mBdToS = cw.m("java/math/BigDecimal.toString:()Ljava/lang/String;");
      uint16_t sAB = cw.addString("AB"), sCafe = cw.addString("caf\xC3\xA9"), sHi = cw.addString("hello");
      uint16_t sK1 = cw.addString("k1"), sV1 = cw.addString("a&b<c>"), sCmt = cw.addString("cfg");
      uint16_t sScIn = cw.addString("ff,100,12.5"), sComma = cw.addString(","), s256 = cw.addString("256"), s125 = cw.addString("12.5");

      ByteBuf c;
      c.put({0x03, 0x3b});  // loc 0 = mask
      // 1) UTF-16BE: "AB".getBytes(UTF_16BE) -> len 4, [0, 65, 0, 66], round-trip equals("AB") (+1)
      c.ldc(sAB);
      c.gs(fUtf16Be);
      c.iv(mStrGetBCs);
      c.u1(0x4c);  // loc 1 = beBytes
      c.put({0x2b, 0xbe, 0x07});
      size_t b1a = c.br(0xa0);
      c.put({0x2b, 0x04, 0x33, 0x10, 65});
      size_t b1b = c.br(0xa0);
      c.nw(cStr);
      c.put({0x59, 0x2b});
      c.gs(fUtf16Be);
      c.isp(mStrInitBCs);
      c.ldc(sAB);
      c.iv(mStrEq);
      size_t b1c = c.br(0x99);
      c.put({0x1a, 0x04, 0x80, 0x3b});
      c.patchBrHere(b1a);
      c.patchBrHere(b1b);
      c.patchBrHere(b1c);
      // 2) UTF-16LE: "AB" -> [65, 0, 66, 0], round-trip equals("AB") (+2)
      c.ldc(sAB);
      c.gs(fUtf16Le);
      c.iv(mStrGetBCs);
      c.u1(0x4c);
      c.put({0x2b, 0x03, 0x33, 0x10, 65});
      size_t b2a = c.br(0xa0);
      c.nw(cStr);
      c.put({0x59, 0x2b});
      c.gs(fUtf16Le);
      c.isp(mStrInitBCs);
      c.ldc(sAB);
      c.iv(mStrEq);
      size_t b2b = c.br(0x99);
      c.put({0x1a, 0x05, 0x80, 0x3b});
      c.patchBrHere(b2a);
      c.patchBrHere(b2b);
      // 3) ISO-8859-1: "café" -> 4 bytes, round-trip equals("café") (+4)
      c.ldc(sCafe);
      c.gs(fIso);
      c.iv(mStrGetBCs);
      c.u1(0x4c);
      c.put({0x2b, 0xbe, 0x07});
      size_t b3a = c.br(0xa0);
      c.nw(cStr);
      c.put({0x59, 0x2b});
      c.gs(fIso);
      c.isp(mStrInitBCs);
      c.ldc(sCafe);
      c.iv(mStrEq);
      size_t b3b = c.br(0x99);
      c.put({0x1a, 0x07, 0x80, 0x3b});
      c.patchBrHere(b3a);
      c.patchBrHere(b3b);
      // 4) CharsetEncoder + CharsetDecoder round-trip UTF-16BE (+8)
      c.gs(fUtf16Be);
      c.iv(mCsEnc);
      c.ldc(sHi);
      c.is(mCbWrap);
      c.iv(mEnc1);
      c.u1(0x4c);
      c.gs(fUtf16Be);
      c.iv(mCsDec);
      c.u1(0x2b);
      c.iv(mDec1);
      c.iv(mCbToS);
      c.ldc(sHi);
      c.iv(mStrEq);
      size_t b4 = c.br(0x99);
      c.put({0x1a, 0x10, 8, 0x80, 0x3b});
      c.patchBrHere(b4);
      // 5) CharArrayWriter.append + writeTo(StringWriter) + CharArrayReader(skip/mark/reset) (+16)
      c.nw(cCaw);
      c.u1(0x59);
      c.isp(mCawInit);
      c.ldc(sHi);
      c.iv(mCawApp);
      c.u1(0x4c);  // loc 1 = caw
      c.nw(cSw);
      c.u1(0x59);
      c.isp(mSwInit);
      c.u1(0x4d);  // loc 2 = sw
      c.put({0x2b, 0x2c});
      c.iv(mCawWto);
      c.u1(0x2c);
      c.iv(mSwToS);
      c.ldc(sHi);
      c.iv(mStrEq);
      size_t b5a = c.br(0x99);
      c.nw(cCar);
      c.put({0x59, 0x2b});
      c.iv(mCawToC);
      c.isp(mCarInit);
      c.u1(0x4d);  // loc 2 = car
      c.put({0x2c, 0x0a});
      c.iv(mCarSkip);
      c.u1(0x58);  // skip(1) -> at 'e'
      c.put({0x2c, 0x10, 4});
      c.iv(mCarMark);
      c.u1(0x2c);
      c.iv(mCarRead);
      c.u1(0x57);
      c.u1(0x2c);
      c.iv(mCarReset);
      c.u1(0x2c);
      c.iv(mCarRead);
      c.put({0x10, 'e'});
      size_t b5b = c.br(0xa0);
      c.put({0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(b5a);
      c.patchBrHere(b5b);
      // 6) Properties.storeToXML -> loadFromXML + stringPropertyNames (+32)
      c.nw(cProps);
      c.u1(0x59);
      c.isp(mPropsInit);
      c.u1(0x4c);
      c.u1(0x2b);
      c.ldc(sK1);
      c.ldc(sV1);
      c.iv(mPropsSet);
      c.u1(0x57);
      c.nw(cBaos);
      c.u1(0x59);
      c.isp(mBaosInit);
      c.u1(0x4d);
      c.put({0x2b, 0x2c});
      c.ldc(sCmt);
      c.iv(mPropsStXml);
      c.nw(cProps);
      c.u1(0x59);
      c.isp(mPropsInit);
      c.u1(0x4c);  // loc 1 = p2
      c.u1(0x2b);
      c.nw(cBais);
      c.put({0x59, 0x2c});
      c.iv(mBaosToB);
      c.isp(mBaisInit);
      c.iv(mPropsLdXml);
      c.u1(0x2b);
      c.ldc(sK1);
      c.iv(mPropsGet);
      c.ldc(sV1);
      c.iv(mStrEq);
      size_t b6a = c.br(0x99);
      c.u1(0x2b);
      c.iv(mPropsNames);
      c.ii(mSetSz, 1);
      c.u1(0x04);
      size_t b6b = c.br(0xa0);
      c.put({0x1a, 0x10, 32, 0x80, 0x3b});
      c.patchBrHere(b6a);
      c.patchBrHere(b6b);
      // 7) Scanner: useDelimiter(",") + useRadix(16) + radix()==16 + nextInt()==255 (+64)
      c.nw(cSc);
      c.u1(0x59);
      c.ldc(sScIn);
      c.isp(mScInit);
      c.ldc(sComma);
      c.iv(mScDel);
      c.put({0x10, 16});
      c.iv(mScRad);
      c.u1(0x4c);  // loc 1 = sc
      c.u1(0x2b);
      c.iv(mScGetRad);
      c.put({0x10, 16});
      size_t b7a = c.br(0xa0);
      c.u1(0x2b);
      c.iv(mScNextI);
      c.put({0x11, 0, 255});
      size_t b7b = c.br(0xa0);
      c.put({0x1a, 0x10, 64, 0x80, 0x3b});
      c.patchBrHere(b7a);
      c.patchBrHere(b7b);
      // 8) Scanner: nextBigInteger() (hex "100" == "256") + nextBigDecimal() ("12.5") (+128)
      c.u1(0x2b);
      c.iv(mScNextBi);
      c.iv(mBiToS);
      c.ldc(s256);
      c.iv(mStrEq);
      size_t b8a = c.br(0x99);
      c.u1(0x2b);
      c.iv(mScNextBd);
      c.iv(mBdToS);
      c.ldc(s125);
      c.iv(mStrEq);
      size_t b8b = c.br(0x99);
      c.put({0x1a, 0x11, 0, 128, 0x80, 0x3b});
      c.patchBrHere(b8a);
      c.patchBrHere(b8b);
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testCharsetsIoPropsScanner", "()I", 6, 4, c);
    }

    // 4) testVirtualThreadsAndVersion(): Thread.startVirtualThread, Thread.ofVirtual().name(...).unstarted/start, Executors.newVirtualThreadPerTaskExecutor, Runtime.version() -> expect 63
    {
      uint16_t cVt = cw.addClass("C7VtTask"), mVtInit = cw.m("C7VtTask.<init>:()V"), fVtRes = cw.f("C7VtTask.res:I");
      uint16_t mStartVt = cw.m("java/lang/Thread.startVirtualThread:(Ljava/lang/Runnable;)Ljava/lang/Thread;");
      uint16_t mOfVt = cw.m("java/lang/Thread.ofVirtual:()Ljava/lang/Thread$Builder$OfVirtual;");
      uint16_t mTbName2 = cw.im("java/lang/Thread$Builder$OfVirtual.name:(Ljava/lang/String;J)Ljava/lang/Thread$Builder$OfVirtual;");
      uint16_t mTbUnst = cw.im("java/lang/Thread$Builder.unstarted:(Ljava/lang/Runnable;)Ljava/lang/Thread;");
      uint16_t mThStart = cw.m("java/lang/Thread.start:()V");
      uint16_t mThJoin = cw.m("java/lang/Thread.join:()V");
      uint16_t mThIsV = cw.m("java/lang/Thread.isVirtual:()Z");
      uint16_t mThGetN = cw.m("java/lang/Thread.getName:()Ljava/lang/String;");
      uint16_t mExVirt = cw.m("java/util/concurrent/Executors.newVirtualThreadPerTaskExecutor:()Ljava/util/concurrent/ExecutorService;");
      uint16_t mExSub = cw.im("java/util/concurrent/ExecutorService.submit:(Ljava/util/concurrent/Callable;)Ljava/util/concurrent/Future;");
      uint16_t mExSh = cw.im("java/util/concurrent/ExecutorService.shutdown:()V");
      uint16_t mFutGet = cw.im("java/util/concurrent/Future.get:()Ljava/lang/Object;");
      uint16_t mRtVer = cw.m("java/lang/Runtime.version:()Ljava/lang/Runtime$Version;");
      uint16_t mVerFeat = cw.m("java/lang/Runtime$Version.feature:()I");
      uint16_t mVerInt = cw.m("java/lang/Runtime$Version.interim:()I");
      uint16_t mVerUpd = cw.m("java/lang/Runtime$Version.update:()I");
      uint16_t mVerToS = cw.m("java/lang/Runtime$Version.toString:()Ljava/lang/String;");
      uint16_t mVerParse = cw.m("java/lang/Runtime$Version.parse:(Ljava/lang/String;)Ljava/lang/Runtime$Version;");
      uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
      uint16_t sPfx = cw.addString("vt-"), sVt1 = cw.addString("vt-1"), s21 = cw.addString("21"), s2104 = cw.addString("21.0.4");

      ByteBuf c;
      c.put({0x03, 0x3b});  // loc 0 = mask
      // 1) Thread.startVirtualThread(task) -> isVirtual() == true && task.res == 1 (+1)
      c.nw(cVt);
      c.u1(0x59);
      c.isp(mVtInit);
      c.u1(0x4c);  // loc 1 = task
      c.u1(0x2b);
      c.is(mStartVt);
      c.u1(0x4d);  // loc 2 = th
      c.u1(0x2c);
      c.iv(mThJoin);
      c.u1(0x2c);
      c.iv(mThIsV);
      size_t b1a = c.br(0x99);
      c.u1(0x2b);
      c.gf(fVtRes);
      size_t b1b = c.br(0x99);
      c.put({0x1a, 0x04, 0x80, 0x3b});
      c.patchBrHere(b1a);
      c.patchBrHere(b1b);
      // 2) Thread.ofVirtual().name("vt-", 1).unstarted(task) -> name=="vt-1", isVirtual, start+join (+2)
      c.nw(cVt);
      c.u1(0x59);
      c.isp(mVtInit);
      c.u1(0x4c);
      c.is(mOfVt);
      c.ldc(sPfx);
      c.u1(0x0a);  // 1L
      c.ii(mTbName2, 4);
      c.u1(0x2b);
      c.ii(mTbUnst, 2);
      c.u1(0x4d);  // loc 2 = th
      c.u1(0x2c);
      c.iv(mThGetN);
      c.ldc(sVt1);
      c.iv(mStrEq);
      size_t b2a = c.br(0x99);
      c.u1(0x2c);
      c.iv(mThStart);
      c.u1(0x2c);
      c.iv(mThJoin);
      c.u1(0x2b);
      c.gf(fVtRes);
      size_t b2b = c.br(0x99);
      c.put({0x1a, 0x05, 0x80, 0x3b});
      c.patchBrHere(b2a);
      c.patchBrHere(b2b);
      // 3) Executors.newVirtualThreadPerTaskExecutor().submit(C7VtTask).get() == 1 (+4)
      c.is(mExVirt);
      c.u1(0x4c);  // loc 1 = ex
      c.u1(0x2b);
      c.nw(cVt);
      c.u1(0x59);
      c.isp(mVtInit);
      c.ii(mExSub, 2);
      c.ii(mFutGet, 1);
      c.iv(mIntVal);
      c.u1(0x2b);
      c.ii(mExSh, 1);
      size_t b3 = c.br(0x99);
      c.put({0x1a, 0x07, 0x80, 0x3b});
      c.patchBrHere(b3);
      // 4) Runtime.version(): feature()==21, interim()==0, update()==0 (+8)
      c.is(mRtVer);
      c.u1(0x4c);
      c.u1(0x2b);
      c.iv(mVerFeat);
      c.put({0x10, 21});
      size_t b4a = c.br(0xa0);
      c.u1(0x2b);
      c.iv(mVerInt);
      size_t b4b = c.br(0x9a);
      c.u1(0x2b);
      c.iv(mVerUpd);
      size_t b4c = c.br(0x9a);
      c.put({0x1a, 0x10, 8, 0x80, 0x3b});
      c.patchBrHere(b4a);
      c.patchBrHere(b4b);
      c.patchBrHere(b4c);
      // 5) Runtime.version().toString().equals("21") (+16)
      c.u1(0x2b);
      c.iv(mVerToS);
      c.ldc(s21);
      c.iv(mStrEq);
      size_t b5 = c.br(0x99);
      c.put({0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(b5);
      // 6) Runtime.Version.parse("21.0.4"): update()==4 && toString().equals("21.0.4") (+32)
      c.ldc(s2104);
      c.is(mVerParse);
      c.u1(0x4c);
      c.u1(0x2b);
      c.iv(mVerUpd);
      c.u1(0x07);
      size_t b6a = c.br(0xa0);
      c.u1(0x2b);
      c.iv(mVerToS);
      c.ldc(s2104);
      c.iv(mStrEq);
      size_t b6b = c.br(0x99);
      c.put({0x1a, 0x10, 32, 0x80, 0x3b});
      c.patchBrHere(b6a);
      c.patchBrHere(b6b);
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testVirtualThreadsAndVersion", "()I", 6, 4, c);
    }

    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL Core7StdlibTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return fprintf(stderr, "FAIL Core7StdlibTest JIT compile\n"), 1;
    JClass* tc = rt.findClass("Core7StdlibTest");
    if (!runBoth(rt, tc, "testStream9to16", "()I", {}, 511))
      return 1;
    if (!runBoth(rt, tc, "testCompletableFuture", "()I", {}, 511))
      return 1;
    if (!runBoth(rt, tc, "testCharsetsIoPropsScanner", "()I", {}, 255))
      return 1;
    if (!runBoth(rt, tc, "testVirtualThreadsAndVersion", "()I", {}, 63))
      return 1;
    gHeap.freeAll();
  }

  return 0;
}

__attribute__((noinline, cold)) static int runJvmCore8Tests(bool verifyIr, bool dumpIr) {
  auto runBoth = [](JvmRuntime& rt, JClass* tc, const char* mn, const char* md,
                    const std::vector<JVal>& args, int32_t expected) -> bool {
    JMethod* m = rt.findMethod(tc, mn, md);
    if (!m || !m->jitFn)
      return fprintf(stderr, "FAIL Core8 %s: missing/not JITted\n", mn), false;
    bool saved = rt.jitEnabled;
    rt.jitEnabled = false;
    int32_t iv = interpret(rt, *tc, *m, args).i();
    rt.jitEnabled = saved;
    JVal jv{};
    if (!callJitFn(m, args, jv))
      return fprintf(stderr, "FAIL Core8 %s: callJitFn failed\n", mn), false;
    if (iv != expected || jv.i() != expected)
      return fprintf(stderr, "FAIL Core8 %s: interp=%d jit=%d expected=%d\n", mn, iv, jv.i(), expected), false;
    return true;
  };

  // Part A: JIT StackOverflowError, volatile visibility, <clinit> safety, dynamic checkcast/instanceof,
  //         System.arraycopy semantics+fast-path, invokedynamic method refs, jsr/ret
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);

    // Helper classes for <clinit> tests: LazyBase (with <clinit>), LazySub extends LazyBase (with <clinit>)
    {
      ClassWriter cb("C8LazyBase");
      cb.addField(0x0019, "VAL", "I");
      cb.addField(0x0009, "baseCnt", "I");
      uint16_t fVal = cb.f("C8LazyBase.VAL:I"), fCnt = cb.f("C8LazyBase.baseCnt:I");
      {
        ByteBuf c;
        c.ldc(cb.addInt(1234));
        c.ps(fVal);
        c.u1(0x04);
        c.ps(fCnt);
        c.u1(0xb1);
        cb.addMethod(0x0008, "<clinit>", "()V", 2, 0, c);
      }
      {
        ByteBuf c;
        c.gs(fVal);
        c.u1(0xac);
        cb.addMethod(0x0009, "getBase", "()I", 2, 0, c);
      }
      if (!cb.loadInto(rt))
        return fprintf(stderr, "FAIL C8LazyBase load\n"), 1;

      ClassWriter cs("C8LazySub", "C8LazyBase");
      cs.addField(0x0009, "subInited", "I");
      uint16_t fSub = cs.f("C8LazySub.subInited:I");
      {
        ByteBuf c;
        c.u1(0x04);
        c.ps(fSub);
        c.u1(0xb1);
        cs.addMethod(0x0008, "<clinit>", "()V", 2, 0, c);
      }
      if (!cs.loadInto(rt))
        return fprintf(stderr, "FAIL C8LazySub load\n"), 1;
    }

    // Helper classes for polymorphic method ref & dynamic subclass checkcast/instanceof
    {
      ClassWriter cb("C8PolyBase");
      cb.addDefaultCtor();
      {
        ByteBuf c;
        c.put({0x10, 10, 0xac});
        cb.addMethod(0x0001, "val", "()I", 2, 1, c);
      }
      if (!cb.loadInto(rt))
        return fprintf(stderr, "FAIL C8PolyBase load\n"), 1;

      ClassWriter cs("C8PolySub", "C8PolyBase");
      cs.addDefaultCtor();
      {
        ByteBuf c;
        c.put({0x10, 20, 0xac});
        cs.addMethod(0x0001, "val", "()I", 2, 1, c);
      }
      if (!cs.loadInto(rt))
        return fprintf(stderr, "FAIL C8PolySub load\n"), 1;

      ClassWriter db("C8DynBase");
      db.addDefaultCtor();
      if (!db.loadInto(rt))
        return fprintf(stderr, "FAIL C8DynBase load\n"), 1;
    }

    // Volatile worker Runnable: sleeps 5ms, writes payload=777, then volatile sFlag=1 & box.iFlag=1
    {
      ClassWriter vb("C8VolBox");
      vb.addField(0x0041, "iFlag", "I");  // ACC_PUBLIC | ACC_VOLATILE
      vb.addField(0x0001, "payload", "I");
      vb.addDefaultCtor();
      if (!vb.loadInto(rt))
        return fprintf(stderr, "FAIL C8VolBox load\n"), 1;

      ClassWriter vw("C8VolWriter");
      vw.addInterface("java/lang/Runnable");
      vw.addField(0x0001, "box", "LC8VolBox;");
      uint16_t fBox = vw.f("C8VolWriter.box:LC8VolBox;");
      uint16_t fPay = vw.f("C8VolBox.payload:I"), fIFlag = vw.f("C8VolBox.iFlag:I");
      uint16_t fSFlag = vw.f("Core8JitTest.sFlag:I");
      uint16_t mObjInit = vw.m("java/lang/Object.<init>:()V");
      uint16_t mSleep = vw.m("java/lang/Thread.sleep:(J)V");
      {
        ByteBuf c;
        c.u1(0x2a);
        c.isp(mObjInit);
        c.put({0x2a, 0x2b});
        c.pf(fBox);
        c.u1(0xb1);
        vw.addMethod(0x0001, "<init>", "(LC8VolBox;)V", 2, 2, c);
      }
      {
        ByteBuf c;
        c.ldc2(vw.addLong(5));
        c.is(mSleep);
        c.u1(0x2a);
        c.gf(fBox);
        c.ldc(vw.addInt(777));
        c.pf(fPay);
        c.u1(0x04);
        c.ps(fSFlag);
        c.u1(0x2a);
        c.gf(fBox);
        c.u1(0x04);
        c.pf(fIFlag);
        c.u1(0xb1);
        vw.addMethod(0x0001, "run", "()V", 4, 1, c);
      }
      if (!vw.loadInto(rt))
        return fprintf(stderr, "FAIL C8VolWriter load\n"), 1;
    }

    ClassWriter cw("Core8JitTest");
    cw.addField(0x0049, "sFlag", "I");  // ACC_PUBLIC | ACC_STATIC | ACC_VOLATILE
    cw.addDefaultCtor();

    // 1) Infinite recursion & tail-recursion -> StackOverflowError caught in JIT!
    {
      uint16_t mInfRec = cw.m("Core8JitTest.infRec:(I)I");
      uint16_t mInfTail = cw.m("Core8JitTest.infTail:(I)I");
      uint16_t cSof = cw.addClass("java/lang/StackOverflowError");
      uint16_t cNpe = cw.addClass("java/lang/NullPointerException");
      uint16_t cAe = cw.addClass("java/lang/ArithmeticException");
      uint16_t cNase = cw.addClass("java/lang/NegativeArraySizeException");
      {
        ByteBuf c;
        c.put({0x1a, 0x04, 0x60});
        c.is(mInfRec);
        c.put({0x04, 0x60, 0xac});
        cw.addMethod(0x0009, "infRec", "(I)I", 4, 1, c);
      }
      {
        ByteBuf c;
        c.put({0x1a, 0x04, 0x60});
        c.is(mInfTail);
        c.u1(0xac);
        cw.addMethod(0x0009, "infTail", "(I)I", 4, 1, c);
      }
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ehs;
      c.put({0x03, 0x3b});  // mask = 0
      // +1: non-tail recursion throws StackOverflowError
      uint16_t s0 = (uint16_t)c.pos();
      c.u1(0x03);
      c.is(mInfRec);
      c.u1(0x57);
      uint16_t e0 = (uint16_t)c.pos();
      size_t j0 = c.br(0xa7);
      uint16_t h0 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x04, 0x80, 0x3b});
      c.patchBrHere(j0);
      ehs.push_back({s0, e0, h0, cSof});
      // +2: direct self-tail-recursion also throws StackOverflowError
      uint16_t s1 = (uint16_t)c.pos();
      c.u1(0x03);
      c.is(mInfTail);
      c.u1(0x57);
      uint16_t e1 = (uint16_t)c.pos();
      size_t j1 = c.br(0xa7);
      uint16_t h1 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x05, 0x80, 0x3b});
      c.patchBrHere(j1);
      ehs.push_back({s1, e1, h1, cSof});
      // +4: monitorenter(null) inside try caught by NPE handler
      uint16_t s2 = (uint16_t)c.pos();
      c.put({0x01, 0xc2});
      uint16_t e2 = (uint16_t)c.pos();
      size_t j2 = c.br(0xa7);
      uint16_t h2 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x07, 0x80, 0x3b});
      c.patchBrHere(j2);
      ehs.push_back({s2, e2, h2, cNpe});
      // +8: long div by 0 throws ArithmeticException
      uint16_t s3 = (uint16_t)c.pos();
      c.put({0x0a, 0x09, 0x6d, 0x58});  // 1L / 0L, pop2
      uint16_t e3 = (uint16_t)c.pos();
      size_t j3 = c.br(0xa7);
      uint16_t h3 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x10, 8, 0x80, 0x3b});
      c.patchBrHere(j3);
      ehs.push_back({s3, e3, h3, cAe});
      // +16: multianewarray(2, -1) -> NegativeArraySizeException; +32: multianewarray(0, 3) -> len 0
      uint16_t cInt2D = cw.addClass("[[I");
      uint16_t s4 = (uint16_t)c.pos();
      c.put({0x05, 0x02, 0xc5});
      c.u2(cInt2D);
      c.u1(2);
      c.u1(0x57);
      uint16_t e4 = (uint16_t)c.pos();
      size_t j4 = c.br(0xa7);
      uint16_t h4 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(j4);
      ehs.push_back({s4, e4, h4, cNase});
      c.put({0x03, 0x06, 0xc5});
      c.u2(cInt2D);
      c.u1(2);
      c.u1(0xbe);
      size_t b5 = c.br(0x9a);
      c.put({0x1a, 0x10, 32, 0x80, 0x3b});
      c.patchBrHere(b5);
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testJitExcAndSof", "()I", 6, 2, c, ehs);
    }

    // 2) testJitVolatile(): spin on volatile static & volatile instance fields updated by worker thread -> expect 777
    {
      uint16_t fSFlag = cw.f("Core8JitTest.sFlag:I");
      uint16_t cBox = cw.addClass("C8VolBox"), mBoxInit = cw.m("C8VolBox.<init>:()V");
      uint16_t fIFlag = cw.f("C8VolBox.iFlag:I"), fPay = cw.f("C8VolBox.payload:I");
      uint16_t cWr = cw.addClass("C8VolWriter"), mWrInit = cw.m("C8VolWriter.<init>:(LC8VolBox;)V");
      uint16_t cThr = cw.addClass("java/lang/Thread");
      uint16_t mThrInit = cw.m("java/lang/Thread.<init>:(Ljava/lang/Runnable;)V");
      uint16_t mThrStart = cw.m("java/lang/Thread.start:()V");
      uint16_t mThrJoin = cw.m("java/lang/Thread.join:()V");
      ByteBuf c;
      c.u1(0x03);
      c.ps(fSFlag);
      c.nw(cBox);
      c.u1(0x59);
      c.isp(mBoxInit);
      c.u1(0x4b);  // loc 0 = box
      c.nw(cThr);
      c.u1(0x59);
      c.nw(cWr);
      c.put({0x59, 0x2a});
      c.isp(mWrInit);
      c.isp(mThrInit);
      c.u1(0x4c);  // loc 1 = thread
      c.u1(0x2b);
      c.iv(mThrStart);
      size_t lp1 = c.pos();
      c.gs(fSFlag);
      c.patchBr(c.br(0x99), lp1);  // while (sFlag == 0) {}
      size_t lp2 = c.pos();
      c.u1(0x2a);
      c.gf(fIFlag);
      c.patchBr(c.br(0x99), lp2);  // while (box.iFlag == 0) {}
      c.u1(0x2b);
      c.iv(mThrJoin);
      c.u1(0x2a);
      c.gf(fPay);
      c.u1(0xac);
      cw.addMethod(0x0009, "testJitVolatile", "()I", 6, 2, c);
    }

    // 3) testJitClinit(): loop over LazyBase.VAL + invokestatic LazySub.getBase() must NOT init LazySub! -> expect 6170
    {
      uint16_t fVal = cw.f("C8LazyBase.VAL:I");
      uint16_t fSubInited = cw.f("C8LazySub.subInited:I");
      uint16_t mSubGetBase = cw.m("C8LazySub.getBase:()I");
      ByteBuf c;
      // First invoke C8LazySub.getBase() (declaring class is C8LazyBase -> C8LazySub.<clinit> must NOT run!)
      c.is(mSubGetBase);
      c.u1(0x3b);  // loc 0 = sum = 1234
      // Loop 4 times adding C8LazyBase.VAL (total 5 * 1234 = 6170)
      c.put({0x03, 0x3c});  // i = 0
      size_t hdr = c.pos();
      c.put({0x1b, 0x07});
      size_t done = c.br(0xa2);
      c.u1(0x1a);
      c.gs(fVal);
      c.put({0x60, 0x3b, 0x84, 1, 1});
      c.patchBr(c.br(0xa7), hdr);
      c.patchBrHere(done);
      // Verify C8LazySub.clinitDone is still false BEFORE touching C8LazySub.subInited directly via reflection/check
      (void)fSubInited;
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testJitClinit", "()I", 4, 2, c);
    }

    // 4) testDynamicCast(Object): instanceof C8DynBase + checkcast C8DynBase
    {
      uint16_t cDynB = cw.addClass("C8DynBase");
      uint16_t cCce = cw.addClass("java/lang/ClassCastException");
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ehs;
      c.put({0x2a, 0xc1});
      c.u2(cDynB);
      c.u1(0x3c);  // loc 1 = instOf (0 or 1)
      uint16_t s0 = (uint16_t)c.pos();
      c.put({0x2a, 0xc0});
      c.u2(cDynB);
      c.u1(0x57);
      c.put({0x1b, 0x10, 10, 0x60, 0xac});  // cast succeeded: instOf + 10
      uint16_t e0 = (uint16_t)c.pos();
      uint16_t h0 = (uint16_t)c.pos();
      c.put({0x57, 0x1b, 0x10, 20, 0x60, 0xac});  // CCE: instOf + 20
      ehs.push_back({s0, e0, h0, cCce});
      cw.addMethod(0x0009, "testDynamicCast", "(Ljava/lang/Object;)I", 4, 2, c, ehs);
    }

    // 5) testArrayCopy(): fast-path prim copy, overlapping memmove, ASE non-array/prim-mismatch/ref-covar, AIOOBE overflow -> expect 127
    {
      uint16_t mAc = cw.m("java/lang/System.arraycopy:(Ljava/lang/Object;ILjava/lang/Object;II)V");
      uint16_t cAse = cw.addClass("java/lang/ArrayStoreException");
      uint16_t cAioobe = cw.addClass("java/lang/ArrayIndexOutOfBoundsException");
      uint16_t cObj = cw.addClass("java/lang/Object"), cStr = cw.addClass("java/lang/String");
      uint16_t mValOf = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
      uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
      uint16_t sOk = cw.addString("ok");
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ehs;
      c.put({0x03, 0x3b});  // loc 0 = mask
      // +1: distinct int[] copy (JIT inline MemCopy fast path)
      c.put({0x07, 0xbc, 10, 0x4c});  // loc 1 = a = new int[4]
      c.put({0x07, 0xbc, 10, 0x4d});  // loc 2 = b = new int[4]
      c.put({0x2b, 0x03, 0x10, 11, 0x4f, 0x2b, 0x04, 0x10, 22, 0x4f, 0x2b, 0x05, 0x10, 33, 0x4f, 0x2b, 0x06, 0x10, 44, 0x4f});
      c.put({0x2b, 0x03, 0x2c, 0x03, 0x07});
      c.is(mAc);
      c.put({0x2c, 0x03, 0x2e, 0x2c, 0x06, 0x2e, 0x60, 0x10, 55});  // b[0]+b[3] == 55
      size_t b1 = c.br(0xa0);
      c.put({0x1a, 0x04, 0x80, 0x3b});
      c.patchBrHere(b1);
      // +2: overlapping same-array forward copy a[0..2] -> a[1..3] => {11, 11, 22, 33}
      c.put({0x2b, 0x03, 0x2b, 0x04, 0x06});
      c.is(mAc);
      c.put({0x2b, 0x04, 0x2e, 0x2b, 0x06, 0x2e, 0x60, 0x10, 44});  // 11 + 33 == 44
      size_t b2 = c.br(0xa0);
      c.put({0x1a, 0x05, 0x80, 0x3b});
      c.patchBrHere(b2);
      // +4: non-array arg -> ArrayStoreException
      uint16_t s3 = (uint16_t)c.pos();
      c.ldc(sOk);
      c.put({0x03, 0x2b, 0x03, 0x04});
      c.is(mAc);
      uint16_t e3 = (uint16_t)c.pos();
      size_t j3 = c.br(0xa7);
      uint16_t h3 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x07, 0x80, 0x3b});
      c.patchBrHere(j3);
      ehs.push_back({s3, e3, h3, cAse});
      // +8: int[] -> long[] -> ArrayStoreException
      uint16_t s4 = (uint16_t)c.pos();
      c.put({0x2b, 0x03, 0x07, 0xbc, 11, 0x03, 0x04});
      c.is(mAc);
      uint16_t e4 = (uint16_t)c.pos();
      size_t j4 = c.br(0xa7);
      uint16_t h4 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x10, 8, 0x80, 0x3b});
      c.patchBrHere(j4);
      ehs.push_back({s4, e4, h4, cAse});
      // +16/+32: Object[]{"ok", Integer(1)} -> String[2] throws ASE AND copied dst[0]="ok"!
      c.u1(0x05);
      c.anew(cObj);
      c.u1(0x4e);  // loc 3 = src Object[2]
      c.put({0x2d, 0x03});
      c.ldc(sOk);
      c.put({0x53, 0x2d, 0x04, 0x04});
      c.is(mValOf);
      c.u1(0x53);
      c.u1(0x05);
      c.anew(cStr);
      c.put({0x3a, 4});  // loc 4 = dst String[2]
      uint16_t s5 = (uint16_t)c.pos();
      c.put({0x2d, 0x03, 0x19, 4, 0x03, 0x05});
      c.is(mAc);
      uint16_t e5 = (uint16_t)c.pos();
      size_t j5 = c.br(0xa7);
      uint16_t h5 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(j5);
      ehs.push_back({s5, e5, h5, cAse});
      c.put({0x19, 4, 0x03, 0x32});
      c.ldc(sOk);
      c.iv(mStrEq);
      size_t b6 = c.br(0x99);
      c.put({0x1a, 0x10, 32, 0x80, 0x3b});
      c.patchBrHere(b6);
      // +64: overflow-safe bounds srcPos=INT32_MAX, len=1 -> AIOOBE
      uint16_t s7 = (uint16_t)c.pos();
      c.u1(0x2b);
      c.ldc(cw.addInt(INT32_MAX));
      c.put({0x2c, 0x03, 0x04});
      c.is(mAc);
      uint16_t e7 = (uint16_t)c.pos();
      size_t j7 = c.br(0xa7);
      uint16_t h7 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x10, 64, 0x80, 0x3b});
      c.patchBrHere(j7);
      ehs.push_back({s7, e7, h7, cAioobe});
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testArrayCopy", "()I", 8, 5, c, ehs);
    }

    // 6) testIndyAndJsr(): polymorphic PolyBase::val, StringBuilder::new, CharSequence::length, String[]::new, jsr/ret -> expect 10 + 20 + 5 + 4 + 3 + 42 = 84
    {
      uint16_t lmfRef = cw.m("java/lang/invoke/LambdaMetafactory.metafactory:(Ljava/lang/invoke/MethodHandles$Lookup;Ljava/lang/String;Ljava/lang/invoke/MethodType;Ljava/lang/invoke/MethodType;Ljava/lang/invoke/MethodHandle;Ljava/lang/invoke/MethodType;)Ljava/lang/invoke/CallSite;");
      uint16_t lmfMh = cw.addMethodHandle(6, lmfRef);
      // PolyBase::val (implKind=5, unbound virtual!)
      uint16_t bsmPoly = cw.addBootstrapMethod(lmfMh, {cw.addMethodType("(Ljava/lang/Object;)I"),
                                                       cw.addMethodHandle(5, cw.m("C8PolyBase.val:()I")),
                                                       cw.addMethodType("(LC8PolyBase;)I")});
      uint16_t indyPoly = cw.addInvokeDynamic(bsmPoly, "applyAsInt", "()Ljava/util/function/ToIntFunction;");
      // StringBuilder::new (implKind=8, builtin ctor!)
      uint16_t bsmSb = cw.addBootstrapMethod(lmfMh, {cw.addMethodType("()Ljava/lang/Object;"),
                                                     cw.addMethodHandle(8, cw.m("java/lang/StringBuilder.<init>:()V")),
                                                     cw.addMethodType("()Ljava/lang/StringBuilder;")});
      uint16_t indySb = cw.addInvokeDynamic(bsmSb, "get", "()Ljava/util/function/Supplier;");
      // CharSequence::length (implKind=9, interface builtin hierarchy on String!)
      uint16_t bsmCs = cw.addBootstrapMethod(lmfMh, {cw.addMethodType("(Ljava/lang/Object;)I"),
                                                     cw.addMethodHandle(9, cw.im("java/lang/CharSequence.length:()I")),
                                                     cw.addMethodType("(Ljava/lang/CharSequence;)I")});
      uint16_t indyCs = cw.addInvokeDynamic(bsmCs, "applyAsInt", "()Ljava/util/function/ToIntFunction;");
      // String[]::new (implKind=8 on array class "[Ljava/lang/String;")
      uint16_t bsmArr = cw.addBootstrapMethod(lmfMh, {cw.addMethodType("(I)Ljava/lang/Object;"),
                                                      cw.addMethodHandle(8, cw.m("[Ljava/lang/String;.<init>:(I)V")),
                                                      cw.addMethodType("(I)[Ljava/lang/String;")});
      uint16_t indyArr = cw.addInvokeDynamic(bsmArr, "apply", "()Ljava/util/function/IntFunction;");

      // Legacy jsr/ret helper method: returns 42 via jsr subroutine
      {
        ByteBuf jc;
        jc.put({0x03, 0x3b});  // loc 0 = 0
        size_t jSub = jc.pos();
        jc.put({0xa8, 0, 0});  // jsr sub
        jc.put({0x1a, 0xac});  // ireturn loc 0
        size_t subPc = jc.pos();
        int16_t rel = (int16_t)(subPc - jSub);
        jc.b[jSub + 1] = (uint8_t)(rel >> 8);
        jc.b[jSub + 2] = (uint8_t)(rel & 0xff);
        jc.put({0x4c, 0x10, 42, 0x3b, 0xa9, 1});  // astore_1 (retAddr); bipush 42; istore_0; ret 1
        cw.addMethod(0x0009, "jsrHelper", "()I", 3, 2, jc);
      }

      uint16_t cPB = cw.addClass("C8PolyBase"), mPBInit = cw.m("C8PolyBase.<init>:()V");
      uint16_t cPS = cw.addClass("C8PolySub"), mPSInit = cw.m("C8PolySub.<init>:()V");
      uint16_t mTif = cw.im("java/util/function/ToIntFunction.applyAsInt:(Ljava/lang/Object;)I");
      uint16_t mSup = cw.im("java/util/function/Supplier.get:()Ljava/lang/Object;");
      uint16_t mIfn = cw.im("java/util/function/IntFunction.apply:(I)Ljava/lang/Object;");
      uint16_t mSbApp = cw.m("java/lang/StringBuilder.append:(Ljava/lang/String;)Ljava/lang/StringBuilder;");
      uint16_t mSbLen = cw.m("java/lang/StringBuilder.length:()I");
      uint16_t mJsr = cw.m("Core8JitTest.jsrHelper:()I");
      uint16_t sHello = cw.addString("hello"), sTest = cw.addString("test");
      ByteBuf c;
      // poly: f.applyAsInt(new PolyBase()) + f.applyAsInt(new PolySub()) == 10 + 20
      c.op2(0xba, indyPoly);
      c.u2(0);
      c.u1(0x4b);  // loc 0 = f
      c.u1(0x2a);
      c.nw(cPB);
      c.u1(0x59);
      c.isp(mPBInit);
      c.ii(mTif, 2);
      c.u1(0x2a);
      c.nw(cPS);
      c.u1(0x59);
      c.isp(mPSInit);
      c.ii(mTif, 2);
      c.u1(0x60);
      // StringBuilder::new -> append("hello").length() == 5
      c.op2(0xba, indySb);
      c.u2(0);
      c.ii(mSup, 1);
      c.ldc(sHello);
      c.iv(mSbApp);
      c.iv(mSbLen);
      c.u1(0x60);
      // CharSequence::length on "test" == 4
      c.op2(0xba, indyCs);
      c.u2(0);
      c.ldc(sTest);
      c.ii(mTif, 2);
      c.u1(0x60);
      // String[]::new apply(3).length == 3
      c.op2(0xba, indyArr);
      c.u2(0);
      c.u1(0x06);
      c.ii(mIfn, 2);
      c.u1(0xbe);
      c.u1(0x60);
      // jsrHelper() == 42
      c.is(mJsr);
      c.put({0x60, 0xac});
      cw.addMethod(0x0009, "testIndyAndJsr", "()I", 6, 2, c);
    }

    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL Core8JitTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return fprintf(stderr, "FAIL Core8JitTest JIT compile\n"), 1;
    JClass* tc = rt.findClass("Core8JitTest");

    // Verify <clinit> BEFORE LazyBase is initialized (JIT compiled before <clinit> ran!)
    if (!runBoth(rt, tc, "testJitClinit", "()I", {}, 6170))
      return 1;
    JClass* lsub = rt.findClass("C8LazySub");
    if (!lsub || lsub->clinitDone)
      return fprintf(stderr, "FAIL Core8 C8LazySub wrongly initialized by inherited invokestatic\n"), 1;

    // Verify dynamic subclass loaded AFTER JIT compilation of testDynamicCast!
    {
      ClassWriter ds("C8DynSub", "C8DynBase");
      ds.addDefaultCtor();
      if (!ds.loadInto(rt))
        return fprintf(stderr, "FAIL C8DynSub load\n"), 1;
      JHeader* subObj = jvmNewObjRaw(rt.findClass("C8DynSub"));
      JHeader* strObj = jvmNewString("nope", 4);
      // Subclass of C8DynBase: instanceof==1, cast ok (+10) => 11; String: instanceof==0, CCE (+20) => 20
      if (!runBoth(rt, tc, "testDynamicCast", "(Ljava/lang/Object;)I", {JVal::ofRef(subObj)}, 11))
        return 1;
      if (!runBoth(rt, tc, "testDynamicCast", "(Ljava/lang/Object;)I", {JVal::ofRef(strObj)}, 20))
        return 1;
    }

    if (!runBoth(rt, tc, "testJitExcAndSof", "()I", {}, 63))
      return 1;
    if (!runBoth(rt, tc, "testJitVolatile", "()I", {}, 777))
      return 1;
    if (!runBoth(rt, tc, "testArrayCopy", "()I", {}, 127))
      return 1;
    if (!runBoth(rt, tc, "testIndyAndJsr", "()I", {}, 84))
      return 1;
    gHeap.freeAll();
  }

  // Part B: Mandatory Java SE Core Features (Enum.valueOf, Collections, Arrays, Double/Float, BigInt, BigDec/MathContext, Path)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    auto colB = buildColorEnumClass();
    if (!rt.loadBytes(colB.data(), colB.size()))
      return fprintf(stderr, "FAIL Core8 Color load\n"), 1;

    // Functional helpers for Arrays.setAll and Arrays.parallelPrefix
    {
      ClassWriter cg("C8IntGen");
      cg.addInterface("java/util/function/IntUnaryOperator");
      cg.addDefaultCtor();
      ByteBuf c;
      c.put({0x1b, 0x05, 0x68, 0x04, 0x60, 0xac});  // i * 2 + 1
      cg.addMethod(0x0001, "applyAsInt", "(I)I", 3, 2, c);
      if (!cg.loadInto(rt))
        return 1;
    }
    {
      ClassWriter co("C8IntSum");
      co.addInterface("java/util/function/IntBinaryOperator");
      co.addDefaultCtor();
      ByteBuf c;
      c.put({0x1b, 0x1c, 0x60, 0xac});  // a + b
      co.addMethod(0x0001, "applyAsInt", "(II)I", 3, 3, c);
      if (!co.loadInto(rt))
        return 1;
    }

    ClassWriter cw("Core8StdlibTest");
    // 1) testEnumAndCollections(): Enum.valueOf/getDeclaringClass/IAE, Collections.binarySearch/reverseOrder/checkedList -> expect 63
    {
      uint16_t cColor = cw.addClass("Color");
      uint16_t cStr = cw.addClass("java/lang/String");
      uint16_t cAl = cw.addClass("java/util/ArrayList"), mAlInit = cw.m("java/util/ArrayList.<init>:()V");
      uint16_t mListAdd = cw.im("java/util/List.add:(Ljava/lang/Object;)Z");
      uint16_t mListSz = cw.im("java/util/List.size:()I");
      uint16_t mEnumValOf = cw.m("java/lang/Enum.valueOf:(Ljava/lang/Class;Ljava/lang/String;)Ljava/lang/Enum;");
      uint16_t mEnumOrd = cw.m("java/lang/Enum.ordinal:()I");
      uint16_t mEnumDecl = cw.m("java/lang/Enum.getDeclaringClass:()Ljava/lang/Class;");
      uint16_t mColBs2 = cw.m("java/util/Collections.binarySearch:(Ljava/util/List;Ljava/lang/Object;)I");
      uint16_t mColBs3 = cw.m("java/util/Collections.binarySearch:(Ljava/util/List;Ljava/lang/Object;Ljava/util/Comparator;)I");
      uint16_t mColRev = cw.m("java/util/Collections.reverseOrder:()Ljava/util/Comparator;");
      uint16_t mColSort2 = cw.m("java/util/Collections.sort:(Ljava/util/List;Ljava/util/Comparator;)V");
      uint16_t mColChk = cw.m("java/util/Collections.checkedList:(Ljava/util/List;Ljava/lang/Class;)Ljava/util/List;");
      uint16_t mValOf = cw.m("java/lang/Integer.valueOf:(I)Ljava/lang/Integer;");
      uint16_t cIae = cw.addClass("java/lang/IllegalArgumentException");
      uint16_t cCce = cw.addClass("java/lang/ClassCastException");
      uint16_t sGreen = cw.addString("GREEN"), sBad = cw.addString("PURPLE");
      uint16_t sA = cw.addString("a"), sB = cw.addString("b"), sC = cw.addString("c");
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ehs;
      c.put({0x03, 0x3b});  // mask = 0
      // +1: Enum.valueOf(Color.class, "GREEN").ordinal() == 1 && getDeclaringClass() == Color.class
      c.ldc(cColor);
      c.ldc(sGreen);
      c.is(mEnumValOf);
      c.u1(0x59);
      c.iv(mEnumOrd);
      c.u1(0x04);
      size_t b1a = c.br(0xa0);
      c.iv(mEnumDecl);
      c.ldc(cColor);
      size_t b1b = c.br(0xa6);
      c.put({0x1a, 0x04, 0x80, 0x3b});
      size_t j1 = c.br(0xa7);
      c.patchBrHere(b1a);
      c.u1(0x57);
      c.patchBrHere(b1b);
      c.patchBrHere(j1);
      // +2: Enum.valueOf invalid -> IAE
      uint16_t s2 = (uint16_t)c.pos();
      c.ldc(cColor);
      c.ldc(sBad);
      c.is(mEnumValOf);
      c.u1(0x57);
      uint16_t e2 = (uint16_t)c.pos();
      size_t j2 = c.br(0xa7);
      uint16_t h2 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x05, 0x80, 0x3b});
      c.patchBrHere(j2);
      ehs.push_back({s2, e2, h2, cIae});
      // +4/+8: Collections.binarySearch natural & reverseOrder
      c.nw(cAl);
      c.u1(0x59);
      c.isp(mAlInit);
      c.u1(0x4c);  // loc 1 = list
      c.u1(0x2b);
      c.ldc(sA);
      c.ii(mListAdd, 2);
      c.u1(0x57);
      c.u1(0x2b);
      c.ldc(sB);
      c.ii(mListAdd, 2);
      c.u1(0x57);
      c.u1(0x2b);
      c.ldc(sC);
      c.ii(mListAdd, 2);
      c.u1(0x57);
      c.u1(0x2b);
      c.ldc(sB);
      c.is(mColBs2);
      c.u1(0x04);
      size_t b3 = c.br(0xa0);
      c.put({0x1a, 0x07, 0x80, 0x3b});
      c.patchBrHere(b3);
      c.u1(0x2b);
      c.is(mColRev);
      c.is(mColSort2);
      c.u1(0x2b);
      c.ldc(sC);
      c.is(mColRev);
      c.is(mColBs3);
      size_t b4 = c.br(0x9a);  // "c" is at index 0 in reverseOrder!
      c.put({0x1a, 0x10, 8, 0x80, 0x3b});
      c.patchBrHere(b4);
      // +16/+32: Collections.checkedList(list, String.class) accepts String, rejects Integer with CCE
      c.u1(0x2b);
      c.ldc(cStr);
      c.is(mColChk);
      c.u1(0x4d);  // loc 2 = checked
      c.u1(0x2c);
      c.ldc(sA);
      c.ii(mListAdd, 2);
      c.u1(0x57);
      c.u1(0x2c);
      c.ii(mListSz, 1);
      c.u1(0x07);
      size_t b5 = c.br(0xa0);
      c.put({0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(b5);
      uint16_t s6 = (uint16_t)c.pos();
      c.put({0x2c, 0x08});
      c.is(mValOf);
      c.ii(mListAdd, 2);
      c.u1(0x57);
      uint16_t e6 = (uint16_t)c.pos();
      size_t j6 = c.br(0xa7);
      uint16_t h6 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x10, 32, 0x80, 0x3b});
      c.patchBrHere(j6);
      ehs.push_back({s6, e6, h6, cCce});
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testEnumAndCollections", "()I", 6, 3, c, ehs);
    }

    // 2) testArraysAndFloatDouble(): copyOfRange, mismatch, compare, compareUnsigned, deepEquals/HashCode/ToString, setAll, parallelPrefix, binarySearch, Double/Float -> expect 511
    {
      uint16_t mCopyRng = cw.m("java/util/Arrays.copyOfRange:([III)[I");
      uint16_t mMis = cw.m("java/util/Arrays.mismatch:([I[I)I");
      uint16_t mCmpU = cw.m("java/util/Arrays.compareUnsigned:([B[B)I");
      uint16_t mBs = cw.m("java/util/Arrays.binarySearch:([II)I");
      uint16_t mDeepEq = cw.m("java/util/Arrays.deepEquals:([Ljava/lang/Object;[Ljava/lang/Object;)Z");
      uint16_t mDeepHc = cw.m("java/util/Arrays.deepHashCode:([Ljava/lang/Object;)I");
      uint16_t mDeepStr = cw.m("java/util/Arrays.deepToString:([Ljava/lang/Object;)Ljava/lang/String;");
      uint16_t mSetAll = cw.m("java/util/Arrays.setAll:([ILjava/util/function/IntUnaryOperator;)V");
      uint16_t mPrefix = cw.m("java/util/Arrays.parallelPrefix:([ILjava/util/function/IntBinaryOperator;)V");
      uint16_t mSortD = cw.m("java/util/Arrays.sort:([D)V");
      uint16_t mD2bits = cw.m("java/lang/Double.doubleToLongBits:(D)J");
      uint16_t mD2raw = cw.m("java/lang/Double.doubleToRawLongBits:(D)J");
      uint16_t mBits2D = cw.m("java/lang/Double.longBitsToDouble:(J)D");
      uint16_t mDFin = cw.m("java/lang/Double.isFinite:(D)Z");
      uint16_t mDInf = cw.m("java/lang/Double.isInfinite:(D)Z");
      uint16_t mDMax = cw.m("java/lang/Double.max:(DD)D");
      uint16_t mFCmp = cw.m("java/lang/Float.compare:(FF)I");
      uint16_t mFParse = cw.m("java/lang/Float.parseFloat:(Ljava/lang/String;)F");
      uint16_t fDInf = cw.f("java/lang/Double.POSITIVE_INFINITY:D");
      uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
      uint16_t cGen = cw.addClass("C8IntGen"), mGenInit = cw.m("C8IntGen.<init>:()V");
      uint16_t cSum = cw.addClass("C8IntSum"), mSumInit = cw.m("C8IntSum.<init>:()V");
      uint16_t cObj = cw.addClass("java/lang/Object");
      uint16_t sDeepExp = cw.addString("[[1, 2]]"), sF35 = cw.addString("3.5");
      ByteBuf c;
      c.put({0x03, 0x3b});  // mask = 0
      // +1: setAll(new int[4], i->2*i+1) -> {1,3,5,7}; parallelPrefix(+) -> {1,4,9,16}
      c.put({0x07, 0xbc, 10, 0x4c});  // loc 1 = a[4]
      c.u1(0x2b);
      c.nw(cGen);
      c.u1(0x59);
      c.isp(mGenInit);
      c.is(mSetAll);
      c.u1(0x2b);
      c.nw(cSum);
      c.u1(0x59);
      c.isp(mSumInit);
      c.is(mPrefix);
      c.put({0x2b, 0x06, 0x2e, 0x10, 16});
      size_t b1 = c.br(0xa0);
      c.put({0x1a, 0x04, 0x80, 0x3b});
      c.patchBrHere(b1);
      // +2: copyOfRange(a, 1, 5) -> {4, 9, 16, 0} && binarySearch(a, 9) == 2
      c.put({0x2b, 0x04, 0x08});
      c.is(mCopyRng);
      c.u1(0x4d);                       // loc 2 = rng
      c.put({0x2c, 0x03, 0x2e, 0x07});  // rng[0] == 4
      size_t b2a = c.br(0xa0);
      c.put({0x2c, 0x06, 0x2e});  // rng[3] == 0
      size_t b2b = c.br(0x9a);
      c.put({0x2b, 0x10, 9});
      c.is(mBs);
      c.u1(0x05);
      size_t b2c = c.br(0xa0);
      c.put({0x1a, 0x05, 0x80, 0x3b});
      c.patchBrHere(b2a);
      c.patchBrHere(b2b);
      c.patchBrHere(b2c);
      // +4: mismatch({1,4,9,16}, {1,4,99,16}) == 2
      c.put({0x07, 0xbc, 10, 0x59, 0x03, 0x04, 0x4f, 0x59, 0x04, 0x07, 0x4f, 0x59, 0x05, 0x10, 99, 0x4f, 0x59, 0x06, 0x10, 16, 0x4f});
      c.u1(0x2b);
      c.is(mMis);
      c.u1(0x05);
      size_t b3 = c.br(0xa0);
      c.put({0x1a, 0x07, 0x80, 0x3b});
      c.patchBrHere(b3);
      // +8: compareUnsigned(byte[]{-1}, byte[]{1}) > 0 (0xff > 0x01!)
      c.put({0x04, 0xbc, 8, 0x59, 0x03, 0x02, 0x54});
      c.put({0x04, 0xbc, 8, 0x59, 0x03, 0x04, 0x54});
      c.is(mCmpU);
      size_t b4 = c.br(0x9e);  // <= 0 fails
      c.put({0x1a, 0x10, 8, 0x80, 0x3b});
      c.patchBrHere(b4);
      // +16: deepEquals / deepHashCode / deepToString on Object[]{int[]{1,2}}
      c.u1(0x04);
      c.anew(cObj);
      c.put({0x59, 0x03, 0x05, 0xbc, 10, 0x59, 0x03, 0x04, 0x4f, 0x59, 0x04, 0x05, 0x4f, 0x53, 0x4c});  // loc 1 = d1
      c.u1(0x04);
      c.anew(cObj);
      c.put({0x59, 0x03, 0x05, 0xbc, 10, 0x59, 0x03, 0x04, 0x4f, 0x59, 0x04, 0x05, 0x4f, 0x53, 0x4d});  // loc 2 = d2
      c.put({0x2b, 0x2c});
      c.is(mDeepEq);
      size_t b5a = c.br(0x99);
      c.u1(0x2b);
      c.is(mDeepHc);
      c.u1(0x2c);
      c.is(mDeepHc);
      size_t b5b = c.br(0xa0);
      c.u1(0x2b);
      c.is(mDeepStr);
      c.ldc(sDeepExp);
      c.iv(mStrEq);
      size_t b5c = c.br(0x99);
      c.put({0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(b5a);
      c.patchBrHere(b5b);
      c.patchBrHere(b5c);
      // +32: Double.doubleToLongBits canonicalizes payload NaN 0x7ff8000000000123L -> 0x7ff8000000000000L while Raw preserves it!
      c.ldc2(cw.addLong(0x7ff8000000000123LL));
      c.is(mBits2D);
      c.put({0x5c});  // dup2
      c.is(mD2bits);
      c.ldc2(cw.addLong(0x7ff8000000000000LL));
      c.u1(0x94);
      size_t b6a = c.br(0x9a);
      c.is(mD2raw);
      c.ldc2(cw.addLong(0x7ff8000000000123LL));
      c.u1(0x94);
      size_t b6b = c.br(0x9a);
      c.put({0x1a, 0x10, 32, 0x80, 0x3b});
      size_t j6 = c.br(0xa7);
      c.patchBrHere(b6a);
      c.u1(0x58);
      c.patchBrHere(b6b);
      c.patchBrHere(j6);
      // +64: Double.isFinite/isInfinite/POSITIVE_INFINITY/max
      c.gs(fDInf);
      c.is(mDInf);
      size_t b7a = c.br(0x99);
      c.gs(fDInf);
      c.is(mDFin);
      size_t b7b = c.br(0x9a);
      c.ldc2(cw.addDouble(-0.0));
      c.ldc2(cw.addDouble(0.0));
      c.is(mDMax);
      c.is(mD2raw);
      c.put({0x09, 0x94});  // max(-0.0, +0.0) == +0.0 (bits == 0)
      size_t b7c = c.br(0x9a);
      c.put({0x1a, 0x10, 64, 0x80, 0x3b});
      c.patchBrHere(b7a);
      c.patchBrHere(b7b);
      c.patchBrHere(b7c);
      // +128: Float.compare(-0.0f, +0.0f) < 0 && Float.parseFloat("3.5") == 3.5f
      c.ldc(cw.addFloat(-0.0f));
      c.ldc(cw.addFloat(0.0f));
      c.is(mFCmp);
      size_t b8a = c.br(0x9c);  // >= 0 fails
      c.ldc(sF35);
      c.is(mFParse);
      c.ldc(cw.addFloat(3.5f));
      c.u1(0x95);
      size_t b8b = c.br(0x9a);
      c.put({0x1a, 0x11, 0, 128, 0x80, 0x3b});
      c.patchBrHere(b8a);
      c.patchBrHere(b8b);
      // +256: Arrays.sort(double[]{NaN, +0.0, -0.0}) -> [-0.0, +0.0, NaN]
      c.put({0x06, 0xbc, 7, 0x4c});  // loc 1 = d[3]
      c.put({0x2b, 0x03});
      c.ldc2(cw.addDouble(NAN));
      c.put({0x52, 0x2b, 0x04, 0x0e, 0x52, 0x2b, 0x05});
      c.ldc2(cw.addDouble(-0.0));
      c.put({0x52, 0x2b});
      c.is(mSortD);
      c.put({0x2b, 0x03, 0x31});
      c.is(mD2raw);
      c.ldc2(cw.addLong(INT64_MIN));  // -0.0 first
      c.u1(0x94);
      size_t b9a = c.br(0x9a);
      c.put({0x2b, 0x05, 0x31});
      c.is(mD2bits);
      c.ldc2(cw.addLong(0x7ff8000000000000LL));  // NaN last
      c.u1(0x94);
      size_t b9b = c.br(0x9a);
      c.put({0x1a, 0x11, 1, 0, 0x80, 0x3b});
      c.patchBrHere(b9a);
      c.patchBrHere(b9b);
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testArraysAndFloatDouble", "()I", 10, 4, c);
    }

    // 3) testBigMathAndPath(): BigInteger modPow/modInverse/bitLength/testBit/setBit, BigDecimal stripTrailingZeros/MathContext, Path relativize/resolveSibling -> expect 255
    {
      uint16_t mBiVal = cw.m("java/math/BigInteger.valueOf:(J)Ljava/math/BigInteger;");
      uint16_t mBiModPow = cw.m("java/math/BigInteger.modPow:(Ljava/math/BigInteger;Ljava/math/BigInteger;)Ljava/math/BigInteger;");
      uint16_t mBiModInv = cw.m("java/math/BigInteger.modInverse:(Ljava/math/BigInteger;)Ljava/math/BigInteger;");
      uint16_t mBiBitLen = cw.m("java/math/BigInteger.bitLength:()I");
      uint16_t mBiTestB = cw.m("java/math/BigInteger.testBit:(I)Z");
      uint16_t mBiSetB = cw.m("java/math/BigInteger.setBit:(I)Ljava/math/BigInteger;");
      uint16_t mBiInt = cw.m("java/math/BigInteger.intValue:()I");
      uint16_t cBd = cw.addClass("java/math/BigDecimal"), mBdStr = cw.m("java/math/BigDecimal.<init>:(Ljava/lang/String;)V");
      uint16_t mBdStrip = cw.m("java/math/BigDecimal.stripTrailingZeros:()Ljava/math/BigDecimal;");
      uint16_t mBdScale = cw.m("java/math/BigDecimal.scale:()I");
      uint16_t mBdDivMc = cw.m("java/math/BigDecimal.divide:(Ljava/math/BigDecimal;Ljava/math/MathContext;)Ljava/math/BigDecimal;");
      uint16_t mBdPlain = cw.m("java/math/BigDecimal.toPlainString:()Ljava/lang/String;");
      uint16_t cMc = cw.addClass("java/math/MathContext"), mMcInit = cw.m("java/math/MathContext.<init>:(ILjava/math/RoundingMode;)V");
      uint16_t fRmHu = cw.f("java/math/RoundingMode.HALF_UP:Ljava/math/RoundingMode;");
      uint16_t mPathOf = cw.m("java/nio/file/Path.of:(Ljava/lang/String;[Ljava/lang/String;)Ljava/nio/file/Path;");
      uint16_t mPathRel = cw.im("java/nio/file/Path.relativize:(Ljava/nio/file/Path;)Ljava/nio/file/Path;");
      uint16_t mPathSib = cw.im("java/nio/file/Path.resolveSibling:(Ljava/lang/String;)Ljava/nio/file/Path;");
      uint16_t mPathToS = cw.im("java/nio/file/Path.toString:()Ljava/lang/String;");
      uint16_t mPathAbs = cw.im("java/nio/file/Path.isAbsolute:()Z");
      uint16_t mPathCnt = cw.im("java/nio/file/Path.getNameCount:()I");
      uint16_t mStrEq = cw.m("java/lang/String.equals:(Ljava/lang/Object;)Z");
      uint16_t s1200 = cw.addString("12.3400"), s1 = cw.addString("1"), s3 = cw.addString("3"), s03333 = cw.addString("0.3333");
      uint16_t sPa = cw.addString("/a/b/c"), sPb = cw.addString("/a/d/e"), sRelExp = cw.addString("../../d/e");
      uint16_t sSib = cw.addString("x.txt"), sSibExp = cw.addString("/a/b/x.txt");
      uint16_t cStr = cw.addClass("java/lang/String");
      ByteBuf c;
      c.put({0x03, 0x3b});  // mask = 0
      // +1: 2^10 mod 1000 == 24
      c.ldc2(cw.addLong(2));
      c.is(mBiVal);
      c.ldc2(cw.addLong(10));
      c.is(mBiVal);
      c.ldc2(cw.addLong(1000));
      c.is(mBiVal);
      c.iv(mBiModPow);
      c.iv(mBiInt);
      c.put({0x10, 24});
      size_t b1 = c.br(0xa0);
      c.put({0x1a, 0x04, 0x80, 0x3b});
      c.patchBrHere(b1);
      // +2: modInverse(3, 11) == 4 (3*4 == 12 == 1 mod 11)
      c.ldc2(cw.addLong(3));
      c.is(mBiVal);
      c.ldc2(cw.addLong(11));
      c.is(mBiVal);
      c.iv(mBiModInv);
      c.iv(mBiInt);
      c.u1(0x07);
      size_t b2 = c.br(0xa0);
      c.put({0x1a, 0x05, 0x80, 0x3b});
      c.patchBrHere(b2);
      // +4: bitLength(-8) == 3 && testBit(5, 2) == true && setBit(5, 1) == 7
      c.ldc2(cw.addLong(-8));
      c.is(mBiVal);
      c.iv(mBiBitLen);
      c.u1(0x06);
      size_t b3a = c.br(0xa0);
      c.ldc2(cw.addLong(5));
      c.is(mBiVal);
      c.u1(0x59);
      c.u1(0x05);
      c.iv(mBiTestB);
      size_t b3b = c.br(0x99);
      c.u1(0x04);
      c.iv(mBiSetB);
      c.iv(mBiInt);
      c.put({0x10, 7});
      size_t b3c = c.br(0xa0);
      c.put({0x1a, 0x07, 0x80, 0x3b});
      size_t j3 = c.br(0xa7);
      c.patchBrHere(b3b);
      c.u1(0x57);
      c.patchBrHere(b3a);
      c.patchBrHere(b3c);
      c.patchBrHere(j3);
      // +8: BigDecimal("12.3400").stripTrailingZeros().scale() == 2
      c.nw(cBd);
      c.u1(0x59);
      c.ldc(s1200);
      c.isp(mBdStr);
      c.iv(mBdStrip);
      c.iv(mBdScale);
      c.u1(0x05);
      size_t b4 = c.br(0xa0);
      c.put({0x1a, 0x10, 8, 0x80, 0x3b});
      c.patchBrHere(b4);
      // +16: BigDecimal("1").divide(BigDecimal("3"), new MathContext(4, HALF_UP)) == "0.3333"
      c.nw(cBd);
      c.u1(0x59);
      c.ldc(s1);
      c.isp(mBdStr);
      c.nw(cBd);
      c.u1(0x59);
      c.ldc(s3);
      c.isp(mBdStr);
      c.nw(cMc);
      c.put({0x59, 0x07});
      c.gs(fRmHu);
      c.isp(mMcInit);
      c.iv(mBdDivMc);
      c.iv(mBdPlain);
      c.ldc(s03333);
      c.iv(mStrEq);
      size_t b5 = c.br(0x99);
      c.put({0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(b5);
      // +32/+64/+128: Path.of("/a/b/c") relativize("/a/d/e") == "../../d/e", resolveSibling("x.txt") == "/a/b/x.txt", isAbsolute && getNameCount()==3
      c.ldc(sPa);
      c.u1(0x03);
      c.anew(cStr);
      c.is(mPathOf);
      c.u1(0x4c);  // loc 1 = pa
      c.ldc(sPb);
      c.u1(0x03);
      c.anew(cStr);
      c.is(mPathOf);
      c.u1(0x4d);  // loc 2 = pb
      c.put({0x2b, 0x2c});
      c.ii(mPathRel, 2);
      c.ii(mPathToS, 1);
      c.ldc(sRelExp);
      c.iv(mStrEq);
      size_t b6 = c.br(0x99);
      c.put({0x1a, 0x10, 32, 0x80, 0x3b});
      c.patchBrHere(b6);
      c.u1(0x2b);
      c.ldc(sSib);
      c.ii(mPathSib, 2);
      c.ii(mPathToS, 1);
      c.ldc(sSibExp);
      c.iv(mStrEq);
      size_t b7 = c.br(0x99);
      c.put({0x1a, 0x10, 64, 0x80, 0x3b});
      c.patchBrHere(b7);
      c.u1(0x2b);
      c.ii(mPathAbs, 1);
      size_t b8a = c.br(0x99);
      c.u1(0x2b);
      c.ii(mPathCnt, 1);
      c.u1(0x06);
      size_t b8b = c.br(0xa0);
      c.put({0x1a, 0x11, 0, 128, 0x80, 0x3b});
      c.patchBrHere(b8a);
      c.patchBrHere(b8b);
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "testBigMathAndPath", "()I", 10, 4, c);
    }

    if (!cw.loadInto(rt))
      return fprintf(stderr, "FAIL Core8StdlibTest load\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return fprintf(stderr, "FAIL Core8StdlibTest JIT compile\n"), 1;
    JClass* tc = rt.findClass("Core8StdlibTest");
    if (!runBoth(rt, tc, "testEnumAndCollections", "()I", {}, 63))
      return 1;
    if (!runBoth(rt, tc, "testArraysAndFloatDouble", "()I", {}, 511))
      return 1;
    if (!runBoth(rt, tc, "testBigMathAndPath", "()I", {}, 255))
      return 1;
    gHeap.freeAll();
  }

  // C8-6: Java 11+ JEP 181 invokevirtual on private methods, Boolean.TRUE/FALSE identity, Arrays.setAll lambda JIT
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter base("PrivBase");
    uint16_t mObjInit = base.mref("java/lang/Object", "<init>", "()V");
    uint16_t mPrivSecret = base.mref("PrivBase", "secret", "(I)I");
    {
      ByteBuf c;
      c.u1(0x2a);
      c.isp(mObjInit);
      c.u1(0xb1);
      base.addMethod(0x0001, "<init>", "()V", 2, 1, c);
    }
    {
      // private int secret(int x) { return x + 10; }
      ByteBuf c;
      c.put({0x1b, 0x10, 10, 0x60, 0xac});
      base.addMethod(0x0002, "secret", "(I)I", 2, 2, c);
    }
    {
      // public int callSecret(int x) { return this.secret(x); } using invokevirtual (0xb6) per JEP 181
      ByteBuf c;
      c.put({0x2a, 0x1b});
      c.iv(mPrivSecret);
      c.u1(0xac);
      base.addMethod(0x0001, "callSecret", "(I)I", 2, 2, c);
    }
    {
      // public static int callOn(PrivBase p, int x) { return p.secret(x); } using invokevirtual (0xb6)
      ByteBuf c;
      c.put({0x2a, 0x1b});
      c.iv(mPrivSecret);
      c.u1(0xac);
      base.addMethod(0x0009, "callOn", "(LPrivBase;I)I", 2, 2, c);
    }

    ClassWriter sub("PrivSub", "PrivBase");
    uint16_t mBaseInit = sub.mref("PrivBase", "<init>", "()V");
    {
      ByteBuf c;
      c.u1(0x2a);
      c.isp(mBaseInit);
      c.u1(0xb1);
      sub.addMethod(0x0001, "<init>", "()V", 2, 1, c);
    }
    {
      // public int secret(int x) { return x + 999; } (does NOT override PrivBase.secret)
      ByteBuf c;
      c.put({0x1b, 0x11, 0x03, 0xe7, 0x60, 0xac});
      sub.addMethod(0x0001, "secret", "(I)I", 2, 2, c);
    }

    ClassWriter cw("AwfyCompatTest");
    uint16_t cBase = cw.addClass("PrivBase"), cSub = cw.addClass("PrivSub");
    uint16_t cObj = cw.addClass("java/lang/Object"), cInt = cw.addClass("java/lang/Integer");
    uint16_t cNpe = cw.addClass("java/lang/NullPointerException");
    uint16_t mBInit = cw.mref("PrivBase", "<init>", "()V"), mSInit = cw.mref("PrivSub", "<init>", "()V");
    uint16_t mCallSec = cw.mref("PrivBase", "callSecret", "(I)I");
    uint16_t mCallOn = cw.mref("PrivBase", "callOn", "(LPrivBase;I)I");
    uint16_t mSubSec = cw.mref("PrivSub", "secret", "(I)I");
    uint16_t fBoolT = cw.fref("java/lang/Boolean", "TRUE", "Ljava/lang/Boolean;");
    uint16_t fBoolF = cw.fref("java/lang/Boolean", "FALSE", "Ljava/lang/Boolean;");
    uint16_t mBoolValOf = cw.mref("java/lang/Boolean", "valueOf", "(Z)Ljava/lang/Boolean;");
    uint16_t mBoolVal = cw.mref("java/lang/Boolean", "booleanValue", "()Z");
    uint16_t mIntValOf = cw.mref("java/lang/Integer", "valueOf", "(I)Ljava/lang/Integer;");
    uint16_t mIntVal = cw.mref("java/lang/Integer", "intValue", "()I");
    uint16_t mSetAllI = cw.mref("java/util/Arrays", "setAll", "([ILjava/util/function/IntUnaryOperator;)V");
    uint16_t mSetAllR = cw.mref("java/util/Arrays", "setAll", "([Ljava/lang/Object;Ljava/util/function/IntFunction;)V");
    uint16_t mLmf = cw.mref("java/lang/invoke/LambdaMetafactory", "metafactory",
                            "(Ljava/lang/invoke/MethodHandles$Lookup;Ljava/lang/String;Ljava/lang/invoke/MethodType;"
                            "Ljava/lang/invoke/MethodType;Ljava/lang/invoke/MethodHandle;Ljava/lang/invoke/MethodType;)"
                            "Ljava/lang/invoke/CallSite;");
    uint16_t mhLmf = cw.addMethodHandle(6, mLmf);
    uint16_t mhLamI = cw.addMethodHandle(6, cw.mref("AwfyCompatTest", "lamInt", "(II)I"));
    uint16_t bsmI = cw.addBootstrapMethod(mhLmf, {cw.addMethodType("(I)I"), mhLamI, cw.addMethodType("(I)I")});
    uint16_t idLamI = cw.addInvokeDynamic(bsmI, "applyAsInt", "(I)Ljava/util/function/IntUnaryOperator;");
    uint16_t mhLamR = cw.addMethodHandle(6, cw.mref("AwfyCompatTest", "lamRef", "(I)Ljava/lang/Object;"));
    uint16_t bsmR = cw.addBootstrapMethod(mhLmf, {cw.addMethodType("(I)Ljava/lang/Object;"), mhLamR, cw.addMethodType("(I)Ljava/lang/Object;")});
    uint16_t idLamR = cw.addInvokeDynamic(bsmR, "apply", "()Ljava/util/function/IntFunction;");
    {
      // private static int lamInt(int mul, int i) { return i * mul + 1; }
      ByteBuf c;
      c.put({0x1b, 0x1a, 0x68, 0x04, 0x60, 0xac});
      cw.addMethod(0x000a, "lamInt", "(II)I", 2, 2, c);
    }
    {
      // private static Object lamRef(int i) { return Integer.valueOf(i + 10); }
      ByteBuf c;
      c.put({0x1a, 0x10, 10, 0x60});
      c.is(mIntValOf);
      c.u1(0xb0);
      cw.addMethod(0x000a, "lamRef", "(I)Ljava/lang/Object;", 2, 1, c);
    }
    {
      ByteBuf c;
      c.put({0x03, 0x3b});  // loc 0 = mask
      // +1: new PrivBase().callSecret(5) == 15
      c.nw(cBase);
      c.u1(0x59);
      c.isp(mBInit);
      c.u1(0x08);
      c.iv(mCallSec);
      c.put({0x10, 15});
      size_t b0 = c.br(0xa0);
      c.put({0x1a, 0x04, 0x80, 0x3b});
      c.patchBrHere(b0);
      // +2: new PrivSub().callSecret(5) == 15 (NOT 1004!)
      c.nw(cSub);
      c.u1(0x59);
      c.isp(mSInit);
      c.u1(0x4c);  // loc 1 = sub
      c.put({0x2b, 0x08});
      c.iv(mCallSec);
      c.put({0x10, 15});
      size_t b1 = c.br(0xa0);
      c.put({0x1a, 0x05, 0x80, 0x3b});
      c.patchBrHere(b1);
      // +4: sub.secret(5) == 1004
      c.put({0x2b, 0x08});
      c.iv(mSubSec);
      c.put({0x11, 0x03, 0xec});
      size_t b2 = c.br(0xa0);
      c.put({0x1a, 0x07, 0x80, 0x3b});
      c.patchBrHere(b2);
      // +8: PrivBase.callOn(null, 5) throws NullPointerException
      uint16_t trySt = (uint16_t)c.pos();
      c.put({0x01, 0x08});
      c.is(mCallOn);
      c.u1(0x57);
      uint16_t tryEd = (uint16_t)c.pos();
      size_t gEnd = c.br(0xa7);
      uint16_t catchPc = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x10, 8, 0x80, 0x3b});
      c.patchBrHere(gEnd);
      // +16: Boolean.valueOf(true) == Boolean.TRUE && Boolean.valueOf(false) == Boolean.FALSE && TRUE != FALSE && TRUE.booleanValue() && !FALSE.booleanValue()
      c.u1(0x04);
      c.is(mBoolValOf);
      c.gs(fBoolT);
      size_t b3a = c.br(0xa6);
      c.u1(0x03);
      c.is(mBoolValOf);
      c.gs(fBoolF);
      size_t b3b = c.br(0xa6);
      c.gs(fBoolT);
      c.gs(fBoolF);
      size_t b3c = c.br(0xa5);
      c.gs(fBoolT);
      c.iv(mBoolVal);
      size_t b3d = c.br(0x99);
      c.gs(fBoolF);
      c.iv(mBoolVal);
      size_t b3e = c.br(0x9a);
      c.put({0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(b3a);
      c.patchBrHere(b3b);
      c.patchBrHere(b3c);
      c.patchBrHere(b3d);
      c.patchBrHere(b3e);
      // +32: Arrays.setAll(new int[5], i -> i * 3 + 1) -> sum == 35
      c.put({0x08, 0xbc, 10, 0x4d});  // loc 2 = int[5]
      c.put({0x2c, 0x06});
      c.op2(0xba, idLamI);
      c.u2(0);
      c.is(mSetAllI);
      c.put({0x03, 0x3e, 0x03, 0x36, 4});  // loc 3 = sum, loc 4 = i
      size_t lp1 = c.pos();
      c.put({0x15, 4, 0x08});
      size_t b4e = c.br(0xa2);
      c.put({0x1d, 0x2c, 0x15, 4, 0x2e, 0x60, 0x3e, 0x84, 4, 1});
      c.patchBr(c.br(0xa7), lp1);
      c.patchBrHere(b4e);
      c.put({0x1d, 0x10, 35});
      size_t b4 = c.br(0xa0);
      c.put({0x1a, 0x10, 32, 0x80, 0x3b});
      c.patchBrHere(b4);
      // +64: Arrays.setAll(new Object[4], i -> Integer.valueOf(i + 10)) -> sum == 46
      c.u1(0x07);
      c.anew(cObj);
      c.u1(0x4d);  // loc 2 = Object[4]
      c.u1(0x2c);
      c.op2(0xba, idLamR);
      c.u2(0);
      c.is(mSetAllR);
      c.put({0x03, 0x3e, 0x03, 0x36, 4});
      size_t lp2 = c.pos();
      c.put({0x15, 4, 0x07});
      size_t b5e = c.br(0xa2);
      c.put({0x1d, 0x2c, 0x15, 4, 0x32});
      c.u1(0xc0);
      c.u2(cInt);
      c.iv(mIntVal);
      c.put({0x60, 0x3e, 0x84, 4, 1});
      c.patchBr(c.br(0xa7), lp2);
      c.patchBrHere(b5e);
      c.put({0x1d, 0x10, 46});
      size_t b5 = c.br(0xa0);
      c.put({0x1a, 0x10, 64, 0x80, 0x3b});
      c.patchBrHere(b5);
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "test", "()I", 6, 5, c, {{trySt, tryEd, catchPc, cNpe}});
    }

    if (!base.loadInto(rt) || !sub.loadInto(rt) || !cw.loadInto(rt))
      return fprintf(stderr, "FAIL AwfyCompatTest load\n"), 1;
    rt.eagerJitAll = false;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return fprintf(stderr, "FAIL AwfyCompatTest JIT compile\n"), 1;
    JClass* tc = rt.findClass("AwfyCompatTest");
    if (!runBoth(rt, tc, "test", "()I", {}, 127))
      return 1;
    gHeap.freeAll();
  }

  return 0;
}

__attribute__((noinline, cold)) static int runJvmVrtlJitTests(bool verifyIr, bool dumpIr) {
  // 1. Implicit zero-branch Op::LoadTrap (getfield, arraylength) & Op::StoreTrap (putfield) NPE test
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("VrtlTrapTest");
    uint16_t cSelf = cw.addClass("VrtlTrapTest");
    uint16_t cNpe = cw.addClass("java/lang/NullPointerException");
    uint16_t fVal = cw.fref("VrtlTrapTest", "val", "I");
    uint16_t mInit = cw.mref("VrtlTrapTest", "<init>", "()V");
    uint16_t mObjInit = cw.mref("java/lang/Object", "<init>", "()V");
    uint16_t mRead = cw.mref("VrtlTrapTest", "readField", "(LVrtlTrapTest;)I");
    uint16_t mWrite = cw.mref("VrtlTrapTest", "writeField", "(LVrtlTrapTest;I)V");
    uint16_t mLen = cw.mref("VrtlTrapTest", "arrLen", "([I)I");
    cw.addField(0x0001, "val", "I");
    {
      ByteBuf c;
      c.u1(0x2a);
      c.isp(mObjInit);
      c.u1(0xb1);
      cw.addMethod(0x0001, "<init>", "()V", 1, 1, c);
    }
    {
      // static int readField(VrtlTrapTest x) { return x.val; }
      ByteBuf c;
      c.u1(0x2a);
      c.gf(fVal);
      c.u1(0xac);
      cw.addMethod(0x0009, "readField", "(LVrtlTrapTest;)I", 2, 1, c);
    }
    {
      // static void writeField(VrtlTrapTest x, int v) { x.val = v; }
      ByteBuf c;
      c.put({0x2a, 0x1b});
      c.pf(fVal);
      c.u1(0xb1);
      cw.addMethod(0x0009, "writeField", "(LVrtlTrapTest;I)V", 2, 2, c);
    }
    {
      // static int arrLen(int[] a) { return a.length; }
      ByteBuf c;
      c.put({0x2a, 0xbe, 0xac});
      cw.addMethod(0x0009, "arrLen", "([I)I", 2, 1, c);
    }
    {
      // static int run()
      ByteBuf c;
      std::vector<ClassWriter::RawEx> ex;
      c.put({0x03, 0x3b});  // loc 0 = mask
      // +1: non-null writeField + readField == 42
      c.nw(cSelf);
      c.u1(0x59);
      c.isp(mInit);
      c.u1(0x4c);  // loc 1 = obj
      c.put({0x2b, 0x10, 42});
      c.is(mWrite);
      c.u1(0x2b);
      c.is(mRead);
      c.put({0x10, 42});
      size_t b0 = c.br(0xa0);
      c.put({0x1a, 0x04, 0x80, 0x3b});
      c.patchBrHere(b0);
      // +2: non-null arrLen(new int[7]) == 7
      c.put({0x10, 7, 0xbc, 10});
      c.is(mLen);
      c.put({0x10, 7});
      size_t b1 = c.br(0xa0);
      c.put({0x1a, 0x05, 0x80, 0x3b});
      c.patchBrHere(b1);
      // +4: readField(null) -> NPE (via Op::LoadTrap!)
      uint16_t t1s = (uint16_t)c.pos();
      c.u1(0x01);
      c.is(mRead);
      c.u1(0x57);
      uint16_t t1e = (uint16_t)c.pos();
      size_t g1 = c.br(0xa7);
      uint16_t c1 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x07, 0x80, 0x3b});
      c.patchBrHere(g1);
      ex.push_back({t1s, t1e, c1, cNpe});
      // +8: writeField(null, 9) -> NPE (via Op::StoreTrap!)
      uint16_t t2s = (uint16_t)c.pos();
      c.put({0x01, 0x10, 9});
      c.is(mWrite);
      uint16_t t2e = (uint16_t)c.pos();
      size_t g2 = c.br(0xa7);
      uint16_t c2 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x10, 8, 0x80, 0x3b});
      c.patchBrHere(g2);
      ex.push_back({t2s, t2e, c2, cNpe});
      // +16: arrLen(null) -> NPE (via Op::LoadTrap!)
      uint16_t t3s = (uint16_t)c.pos();
      c.u1(0x01);
      c.is(mLen);
      c.u1(0x57);
      uint16_t t3e = (uint16_t)c.pos();
      size_t g3 = c.br(0xa7);
      uint16_t c3 = (uint16_t)c.pos();
      c.put({0x57, 0x1a, 0x10, 16, 0x80, 0x3b});
      c.patchBrHere(g3);
      ex.push_back({t3s, t3e, c3, cNpe});
      c.put({0x1a, 0xac});
      cw.addMethod(0x0009, "run", "()I", 4, 2, c, ex);
    }
    auto bytes = cw.finish();
    JClass* cls = rt.loadBytes(bytes.data(), bytes.size());
    if (!cls)
      return fprintf(stderr, "FAIL VrtlTrapTest: loadBytes\n"), 1;
    JvmJit jit;
    if (!jit.compile(rt, verifyIr, dumpIr))
      return fprintf(stderr, "FAIL VrtlTrapTest: jit.compile\n"), 1;
    JMethod* mRun = rt.findMethod(cls, "run", "()I");
    u64 trapsBefore = VmTrapRegistry::instance().trapsHandled();
    int32_t res = invokeMethod(rt, *cls, *mRun, {}).i();
    u64 trapsAfter = VmTrapRegistry::instance().trapsHandled();
    if (res != 31)
      return fprintf(stderr, "FAIL VrtlTrapTest: res=%d (expected 31)\n", res), 1;
    if (VmTrapRegistry::supported() && trapsAfter < trapsBefore + 3)
      return fprintf(stderr, "FAIL VrtlTrapTest: expected >=3 implicit traps, got %llu\n",
                     (unsigned long long)(trapsAfter - trapsBefore)),
             1;
    gHeap.freeAll();
  }

  // 2. Op::PatchJmp (jitPatchBranch) CHA stub invalidation + CMS VmSpecSiteTracker adaptive fallback
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cwBase("PatchBase");
    {
      ByteBuf c;
      c.put({0x10, 11, 0xac});
      cwBase.addMethod(0x0001, "val", "()I", 2, 1, c);
    }
    auto bBase = cwBase.finish();
    JClass* baseCls = rt.loadBytes(bBase.data(), bBase.size());
    if (!baseCls)
      return fprintf(stderr, "FAIL PatchJmp: load PatchBase\n"), 1;

    static auto fastFn = +[](intptr_t x) -> intptr_t { return x + 100; };
    static auto slowFn = +[](intptr_t x) -> intptr_t { return x + 200; };
    u64 siteKey = VmSpecSiteTracker::makeSiteKey(baseCls, 12);
    void* stub = rt.registerChaPatchStub(baseCls, "val", "()I", siteKey, IT_W, {IT_W}, (void*)fastFn, (void*)slowFn,
                                         nullptr);
    if (!stub)
      return fprintf(stderr, "FAIL PatchJmp: registerChaPatchStub returned null\n"), 1;
    auto callStub = (intptr_t (*)(intptr_t))stub;
    intptr_t r1 = callStub(5);
    if (r1 != 105)
      return fprintf(stderr, "FAIL PatchJmp: pre-patch got %lld (expected 105)\n", (long long)r1), 1;

    // Dynamically load an overriding subclass -> triggers CHA invalidation -> jitPatchBranch to slowFn!
    ClassWriter cwSub("PatchSub", "PatchBase");
    {
      ByteBuf c;
      c.put({0x10, 22, 0xac});
      cwSub.addMethod(0x0001, "val", "()I", 2, 1, c);
    }
    auto bSub = cwSub.finish();
    if (!rt.loadBytes(bSub.data(), bSub.size()))
      return fprintf(stderr, "FAIL PatchJmp: load PatchSub\n"), 1;
    intptr_t r2 = callStub(5);
    if (r2 != 205)
      return fprintf(stderr, "FAIL PatchJmp: post-patch got %lld (expected 205)\n", (long long)r2), 1;
    if (rt.specTracker.faultCount(siteKey) != 1 || !rt.specTracker.canSpeculate(siteKey))
      return fprintf(stderr, "FAIL CMS tracker: unexpected count=%u\n", rt.specTracker.faultCount(siteKey)), 1;
    // Two more faults cross kDefaultMaxFaults (3) and disable speculation permanently
    rt.specTracker.recordFault(siteKey);
    bool crossed = rt.specTracker.recordFault(siteKey);
    if (!crossed || rt.specTracker.canSpeculate(siteKey))
      return fprintf(stderr, "FAIL CMS tracker: did not disable speculation at threshold\n"), 1;
    gHeap.freeAll();
  }

  // 3. Lazy Tier-1 vmCompileSingleFunc (coldCodeCache) + async Tier-2 escalation (hotCodeCache)
  {
    JvmRuntime rt;
    initRuntimeStreams(rt);
    ClassWriter cw("LazyTier1Test");
    {
      // static int addMul(int a, int b) { return a * 3 + b; }
      ByteBuf c;
      c.put({0x1a, 0x06, 0x68, 0x1b, 0x60, 0xac});
      cw.addMethod(0x0009, "addMul", "(II)I", 2, 2, c);
    }
    auto bytes = cw.finish();
    JClass* cls = rt.loadBytes(bytes.data(), bytes.size());
    JMethod* m = cls ? rt.findMethod(cls, "addMul", "(II)I") : nullptr;
    if (!m)
      return fprintf(stderr, "FAIL LazyTier1Test: missing method\n"), 1;
    rt.jitEnabled = true;
    rt.compileMethodTier1(m);
    if (!m->jitFn || m->jitTier != 1)
      return fprintf(stderr, "FAIL LazyTier1Test: tier1 compile failed (tier=%u)\n", m->jitTier), 1;
    int32_t v1 = invokeMethod(rt, *cls, *m, {JVal::ofInt(7), JVal::ofInt(4)}).i();
    if (v1 != 25)
      return fprintf(stderr, "FAIL LazyTier1Test: tier1 res=%d (expected 25)\n", v1), 1;
    rt.enqueueAsyncMethod(m, 2);
    rt.asyncJit.flush();
    rt.installAsyncJit();
    int32_t v2 = invokeMethod(rt, *cls, *m, {JVal::ofInt(10), JVal::ofInt(5)}).i();
    if (m->jitTier != 2 || v2 != 35)
      return fprintf(stderr, "FAIL LazyTier1Test: tier2 res=%d tier=%u\n", v2, m->jitTier), 1;
    gHeap.freeAll();
  }
  return 0;
}

static int runSelfTest(bool bench, bool verifyIr, bool dumpIr) {
  i64 rem = -1;
  if (vm_rt_detail::divmoddi4(INT64_MIN, -1, &rem) != INT64_MIN || rem != 0)
    return fprintf(stderr, "FAIL divmoddi4 overflow\n"), 1;
  JvmRuntime rt;
  initRuntimeStreams(rt);
  auto ptB = buildPointClass();
  auto shBaseB = buildShapeBase();
  auto shAB = buildShapeSub("ShapeA", 3, 1);
  auto shBB = buildShapeSub("ShapeB", 5, 2);
  auto shCB = buildShapeSub("ShapeC", 7, 3);
  auto tnB = buildTreeNodeClass();
  auto colB = buildColorEnumClass();
  auto benchB = buildBenchClass();
  if (!rt.loadBytes(ptB.data(), ptB.size()) || !rt.loadBytes(shBaseB.data(), shBaseB.size()) ||
      !rt.loadBytes(shAB.data(), shAB.size()) || !rt.loadBytes(shBB.data(), shBB.size()) ||
      !rt.loadBytes(shCB.data(), shCB.size()) || !rt.loadBytes(tnB.data(), tnB.size()) ||
      !rt.loadBytes(colB.data(), colB.size()) || !rt.loadBytes(benchB.data(), benchB.size()))
    return fprintf(stderr, "jvm: failed to parse generated .class images\n"), 1;

  JClass* bc = rt.findClass("Bench");
  JMethod *mFib = rt.findMethod(bc, "fib", "(I)I"),
          *mSieve = rt.findMethod(bc, "sieve", "(I)I"),
          *mDot = rt.findMethod(bc, "dot", "([D[DI)D"),
          *mWalk = rt.findMethod(bc, "walk", "(I)I"),
          *mArith = rt.findMethod(bc, "arithTest", "(I)I"),
          *mPoly = rt.findMethod(bc, "polyTest", "(I)I"),
          *mFeat = rt.findMethod(bc, "featureTest", "()I"),
          *mTry = rt.findMethod(bc, "tryCatchTest", "()I"),
          *mGc = rt.findMethod(bc, "gcStress", "(I)I"),
          *mR2 = rt.findMethod(bc, "round2Test", "()I");

  double t0 = vmNowMs();
  JvmJit jit;
  if (!jit.compile(rt, verifyIr, dumpIr))
    return 1;
  double compileMs = vmNowMs() - t0;

  auto jitArith = (intptr_t (*)(intptr_t))mArith->jitFn;
  for (int x : {-1000, -7, 0, 13, 12345}) {
    int32_t iv = interpret(rt, *bc, *mArith, {JVal::ofInt(x)}).i(), jv = (int32_t)jitArith(x);
    if (iv != jv)
      return fprintf(stderr, "FAIL arithTest(%d): interp=%d jit=%d\n", x, iv, jv), 1;
  }

  // Test featureTest (<clinit>, ConstantValue, StringBuilder, invokedynamic, Math, Arrays.fill, Integer.parseInt)
  {
    int32_t iv = interpret(rt, *bc, *mFeat, {}).i();
    int32_t jv = (int32_t)((intptr_t (*)())mFeat->jitFn)();
    // 100 + 8 + 1 + 456 + (9 + 3 + 5 + 11) + 1 + 12 + 5 = 611
    if (iv != 611 || jv != 611)
      return fprintf(stderr, "FAIL featureTest: interp=%d jit=%d expected=611\n", iv, jv), 1;
  }

  // Test round2Test (LambdaMetafactory, ArrayList/Iterator, HashMap, HashSet, Arrays.sort, Enum, String)
  {
    bool savedJit = rt.jitEnabled;
    rt.jitEnabled = false;
    int32_t iv = interpret(rt, *bc, *mR2, {}).i();
    rt.jitEnabled = savedJit;
    int32_t jv = (int32_t)((intptr_t (*)())mR2->jitFn)();
    if (iv != 111 || jv != 111)
      return fprintf(stderr, "FAIL round2Test: interp=%d jit=%d expected=111\n", iv, jv), 1;
  }

  // Test try/catch + athrow + catching ArithmeticException thrown from JITted callee (BOTH interp & JIT!)
  {
    if (!mTry->jitFn)
      return fprintf(stderr, "FAIL tryCatchTest: method was not JIT-compiled!\n"), 1;
    bool savedJit = rt.jitEnabled;
    rt.jitEnabled = false;
    int32_t iv = interpret(rt, *bc, *mTry, {}).i();
    rt.jitEnabled = savedJit;
    int32_t jv = (int32_t)((intptr_t (*)())mTry->jitFn)();
    if (iv != 42 || jv != 42)
      return fprintf(stderr, "FAIL tryCatchTest: interp=%d jit=%d expected=42\n", iv, jv), 1;
  }

  // Test System.out.printf formatting helper directly
  {
    JHeader* fmt = jvmNewString("val=%8d %.3f %s%n", 17);
    JHeader* arr = (JHeader*)jvmNewRefArray(rt.resolveArrayClass("[Ljava/lang/Object;"), 3);
    JHeader** el = (JHeader**)(arr + 1);
    el[0] = (JHeader*)jvmBoxInt(42);
    el[1] = (JHeader*)jvmBoxDouble(3.14159);
    el[2] = jvmNewString("ok", 2);
    std::string out = javaFormat(jstrData(fmt), (size_t)fmt->len, arr);
    if (out != "val=      42 3.142 ok\n")
      return fprintf(stderr, "FAIL javaFormat: got='%s'\n", out.c_str()), 1;
  }

  const int dotN = 65536;
  void *arrA = jvmNewArray(7, dotN), *arrB = jvmNewArray(7, dotN);
  double *da = (double*)((JHeader*)arrA + 1), *db = (double*)((JHeader*)arrB + 1);
  for (int i = 0; i < dotN; i++) {
    da[i] = (double)((i & 7) - 3) * 0.25;
    db[i] = (double)(((i * 3) & 7) - 2) * 0.5;
  }

  printf("rivr JVM (.class loader + interpreter + GC + RIR JIT; compile=%.2f ms, verify-ir=%s)\n", compileMs, verifyIr ? "on" : "off");
  printf("%-24s %14s %11s %11s %10s\n", "Benchmark", "Result", "Interp(ms)", "JIT(ms)", "Speedup");
  printf("--------------------------------------------------------------------------\n");

  auto runI = [&](const char* label, JMethod* m, int n, int reps, int32_t expect) -> bool {
    bool savedJit = rt.jitEnabled;
    rt.jitEnabled = false;
    double ti0 = vmNowMs();
    int32_t iv = interpret(rt, *bc, *m, {JVal::ofInt(n)}).i();
    double ti = vmNowMs() - ti0;
    rt.jitEnabled = savedJit;
    auto fn = (intptr_t (*)(intptr_t))m->jitFn;
    int32_t jv = 0;
    double tj0 = vmNowMs();
    for (int r = 0; r < reps; r++)
      jv = (int32_t)fn(n);
    double tj = (vmNowMs() - tj0) / reps;
    if (iv != jv || (expect >= 0 && iv != expect))
      return fprintf(stderr, "FAIL %s: interp=%d jit=%d\n", label, iv, jv), false;
    printf("%-24s %14d %11.3f %11.3f %9.1fx\n", label, jv, ti, tj, ti / (tj > 1e-6 ? tj : 1e-6));
    return true;
  };
  if (!runI("fib(30)", mFib, 30, bench ? 20 : 1, 832040))
    return 1;
  if (!runI("sieve(100000)", mSieve, 100000, bench ? 50 : 1, 9592))
    return 1;
  {
    bool savedJit = rt.jitEnabled;
    rt.jitEnabled = false;
    double ti0 = vmNowMs();
    double iv = interpret(rt, *bc, *mDot, {JVal::ofRef(arrA), JVal::ofRef(arrB), JVal::ofInt(dotN)}).d();
    double ti = vmNowMs() - ti0;
    rt.jitEnabled = savedJit;
    auto fn = (double (*)(void*, void*, intptr_t))mDot->jitFn;
    int reps = bench ? 500 : 1;
    double jv = 0, tj0 = vmNowMs();
    for (int r = 0; r < reps; r++)
      jv = fn(arrA, arrB, dotN);
    double tj = (vmNowMs() - tj0) / reps;
    if (iv != jv)
      return fprintf(stderr, "FAIL dot(65536): interp=%.17g jit=%.17g\n", iv, jv), 1;
    printf("%-24s %14.3f %11.3f %11.3f %9.1fx\n", "dot(double[65536])", jv, ti, tj, ti / (tj > 1e-6 ? tj : 1e-6));
  }
  if (!runI("Point.walk(200000)", mWalk, 200000, bench ? 50 : 1, -1))
    return 1;
  if (!runI("Shape.poly(200000)", mPoly, 200000, bench ? 50 : 1, -1))
    return 1;
  if (!runI(bench ? "TreeNode.gc(800)" : "TreeNode.gc(400)", mGc, bench ? 800 : 400, 1, -1))
    return 1;
  // Verify multi-tier async re-JIT promotion (enqueueAsyncMethod -> flush -> installAsyncJit -> invoke)
  {
    mFib->jitTier = 1;
    rt.enqueueAsyncMethod(mFib, 2);
    rt.asyncJit.flush();
    rt.installAsyncJit();
    int32_t r20 = mFib->jitFn ? (int32_t)((intptr_t (*)(intptr_t))mFib->jitFn)(20) : -1;
    if (mFib->jitTier != 2 || rt.asyncJit.completed.load() < 1 || r20 != 6765)
      return fprintf(stderr, "FAIL JVM async re-JIT: tier=%u res=%d\n", mFib->jitTier, r20), 1;
  }

  printf("ALL TESTS PASSED (interpreter == RIR JIT; gcRuns=%zu, slabs=%zu)\n", gHeap.gcRuns, gHeap.slabs.size());
  gHeap.freeAll();
  if (!bench) {
    if (runJvmTextTests() != 0)
      return 1;
    if (runCoreFeatureTests(verifyIr, dumpIr) != 0)
      return 1;
    printf("CORE FEATURE TESTS PASSED (JAR/DEFLATE, threads/sync/wait-notify, reflection/LineNumberTable, java.io, collections/BigInteger/regex, JIT try/catch)\n");
    if (runModernJavaFeatureTests(verifyIr, dumpIr) != 0)
      return 1;
    printf("MODERN JAVA TESTS PASSED (streams/collectors, concurrent/executors/CompletableFuture, NIO/ByteBuffer, java.time, BigDecimal/collections/GZIP, record/switch/defaults/String11+/suppressed/annotations)\n");
    if (runRound2StdlibFeatureTests(verifyIr, dumpIr) != 0)
      return 1;
    printf("ROUND 2 STDLIB TESTS PASSED (crypto/HMAC/HexFormat/UUID, java.net/URI/URL/sockets, ProcessBuilder/Runtime, DataIO/RAF/ZIP/FileChannel/views, Dynamic Proxy, ThreadLocal/WeakRef/GC, Properties/ServiceLoader/Format/Collections)\n");
    if (runCore3Tests(verifyIr, dumpIr) != 0)
      return 1;
    printf("CORE 3 TESTS PASSED (Dynamic Lazy JIT, Object.clone/Cloneable, JVM exception checks, MethodHandles/VarHandle atomics, ClassLoader/Reflection/Array/Modifier, ObjectSerialization cycles, NIO Selector/Pipe, HttpClient/HttpURLConnection, Comparator combinators, Regex flags/quote/named groups/append, Logger/StringBuffer/StrictMath/Date/Calendar/SimpleDateFormat/Charset)\n");
    if (runJvmGapOptTests(verifyIr, dumpIr) != 0)
      return 1;
    printf("GAP OPT TESTS PASSED (cached String.hashCode, inline String/StringBuilder/HashMap/HashSet, lazy builtins, coalesced BCE, direct Math/StrictMath, strided/bit-shift BCE, dom non-null, dyn small newarray, FP/8-arg callJitFn, try-block direct/inline)\n");
    if (runJvmCore4Tests(verifyIr, dumpIr) != 0)
      return 1;
    printf("CORE 4 TESTS PASSED (TreeMap/NavigableMap, PriorityQueue, ArrayDeque/LinkedList/Stack/WeakHashMap GC, List/Set/Map.copyOf + Sequenced*, Optional*/StringJoiner/Objects, Math.*Exact/Integer/Long/Character, java.time Zoned/Offset/Clock/ChronoUnit, Function/Predicate combinators, COWList/CLQ/RWLock/CyclicBarrier/LongAdder/Atomic*Array/ScheduledExec, Buffered/Sequence/LineNumber IO, Files.walk/mismatch, OpenSSL Cipher AES-GCM/CBC/ChaCha20 + Ed25519/RSA Signature, Runtime.addShutdownHook, Class reflection)\n");
    if (runJvmCore5Tests(verifyIr, dumpIr) != 0)
      return 1;
    printf("CORE 5 TESTS PASSED (OpenSSL TLS/HTTPS SSLContext/SSLSocket/SSLServerSocket/HttpsURLConnection/HttpClient, UDP DatagramSocket/DatagramPacket/DatagramChannel, NetworkInterface, FileChannel lock/transferTo/transferFrom/MappedByteBuffer, full Formatter/String.format, Spliterator/Timer/Locale/Currency/Collator/BreakIterator/HexFormat, ForkJoinPool+RecursiveTask/Phaser/Exchanger/SynchronousQueue/PriorityBlockingQueue/ThreadLocalRandom, String Java 11-21, ProcessHandle/StackWalker/ScopedValue, PBKDF2 SecretKeyFactory/KeyFactory/MessageDigest.isEqual)\n");
    if (runJvmCore6Tests(verifyIr, dumpIr) != 0)
      return 1;
    printf("CORE 6 & CORRECTNESS TESTS PASSED (MIN_VALUE/-1, f2i/f2l/d2i/d2l NaN+saturation, fcmp/dcmp NaN, shift masking, wide>=256, array covariance/Cloneable/Serializable/NegativeArraySize, FieldPromo null-flush + ValidatedDistinctRefArr, <clinit> ExceptionInInitializerError, WatchService/inotify, BitSet, Matcher Java 9+, ClassValue, StringTokenizer, Base64 MIME, File, ManagementFactory, ObjectIO prim arrays+transient)\n");
    if (runJvmCore7Tests(verifyIr, dumpIr) != 0)
      return 1;
    printf("CORE 7 & CORRECTNESS TESTS PASSED (monitorenter/exit null+ACC_SYNCHRONIZED unwind, athrow null, frem/drem IEEE-754, boolean[] bastore &1 + i2b/i2c/i2s, tableswitch/lookupswitch MIN/MAX/empty, diamond defaults superclass-wins, String compareTo/indexOf/split, Stream 9-16 + Collectors teeing/filtering/flatMapping/unmod, CompletableFuture allOf/anyOf/handle/whenComplete/timeouts, UTF-16/ISO-8859-1 CharsetEncoder/Decoder, CharArrayIO/Properties XML/Scanner radix+BigInt/Dec, Thread.ofVirtual/Runtime.version)\n");
    if (runJvmCore8Tests(verifyIr, dumpIr) != 0)
      return 1;
    printf("CORE 8 & CORRECTNESS TESTS PASSED (JIT StackOverflowError/tail-rec/monitorenter-try/long-div0/multianewarray, ACC_VOLATILE fences+spin-wait, <clinit> non-RO/inherited-invokestatic, dynamic checkcast/instanceof, System.arraycopy ASE+covariance+inline-fast-path, indy poly/ctor/iface/array refs + jsr/ret, Enum.valueOf, Collections binarySearch/reverseOrder/checkedList, Arrays copyOfRange/mismatch/compareUnsigned/deep*/setAll/parallelPrefix/FP-sort, Double/Float canonical NaN+IEEE, BigInt modPow/modInverse/bits, BigDec stripTrailingZeros/MathContext, Path relativize/resolveSibling)\n");
    if (runJvmVrtlJitTests(verifyIr, dumpIr) != 0)
      return 1;
    printf("VRTL/CMS JIT PRIMITIVES TESTS PASSED (Op::LoadTrap/StoreTrap implicit NPE, Op::PatchJmp CHA invalidation + CMS fault-counted fallback, lazy Tier-1 jitCompileFunc + hot/cold arenas)\n");
  }
  return 0;
}
