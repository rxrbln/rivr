// rivr - WebAssembly 2.0 + SIMD + Threads standalone CLI & self-test suite
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "wasm.h"
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace {

using namespace rivr_wasm;

struct WasmEnc {
  std::vector<uint8_t> b;
  void u8(uint8_t v) { b.push_back(v); }
  void u32(uint32_t v) {
    do {
      uint8_t byte = v & 0x7F;
      v >>= 7;
      if (v)
        byte |= 0x80;
      b.push_back(byte);
    } while (v);
  }
  void i32(int32_t v) {
    bool more = true;
    while (more) {
      uint8_t byte = v & 0x7F;
      v >>= 7;
      if ((v == 0 && (byte & 0x40) == 0) || (v == -1 && (byte & 0x40) != 0))
        more = false;
      else
        byte |= 0x80;
      b.push_back(byte);
    }
  }
  void i64(int64_t v) {
    bool more = true;
    while (more) {
      uint8_t byte = v & 0x7F;
      v >>= 7;
      if ((v == 0 && (byte & 0x40) == 0) || (v == -1 && (byte & 0x40) != 0))
        more = false;
      else
        byte |= 0x80;
      b.push_back(byte);
    }
  }
  void f64(double v) {
    uint8_t raw[8];
    std::memcpy(raw, &v, 8);
    b.insert(b.end(), raw, raw + 8);
  }
  void str(const char* s) {
    size_t n = std::strlen(s);
    u32((uint32_t)n);
    b.insert(b.end(), (const uint8_t*)s, (const uint8_t*)s + n);
  }
  void section(uint8_t id, const WasmEnc& content) {
    u8(id);
    u32((uint32_t)content.b.size());
    b.insert(b.end(), content.b.begin(), content.b.end());
  }
  void header() { b.insert(b.end(), {0x00, 'a', 's', 'm', 0x01, 0x00, 0x00, 0x00}); }
};

static int runTests(bool verifyIR) {
  int pass = 0, fail = 0;
  auto check = [&](const char* name, bool cond) -> bool {
    if (cond) {
      pass++;
    } else {
      std::fprintf(stderr, "FAIL: %s\n", name);
      fail++;
    }
    return cond;
  };

  // --- Test 1: i32 arithmetic, loops, recursion (fib), bitops, div/rem & traps ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(2);
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7F);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);
    mod.section(1, types);

    WasmEnc funcs;
    funcs.u32(4);
    funcs.u32(0);
    funcs.u32(1);
    funcs.u32(1);
    funcs.u32(0);
    mod.section(3, funcs);

    WasmEnc exps;
    exps.u32(4);
    exps.str("fib");
    exps.u8(0);
    exps.u32(0);
    exps.str("div_s");
    exps.u8(0);
    exps.u32(1);
    exps.str("rotl");
    exps.u8(0);
    exps.u32(2);
    exps.str("sum");
    exps.u8(0);
    exps.u32(3);
    mod.section(7, exps);

    WasmEnc code;
    code.u32(4);
    // fn 0: fib
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x41);
      b.i32(2);
      b.u8(0x48);
      b.u8(0x04);
      b.u8(0x40);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x0F);
      b.u8(0x0B);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x41);
      b.i32(1);
      b.u8(0x6B);
      b.u8(0x10);
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x41);
      b.i32(2);
      b.u8(0x6B);
      b.u8(0x10);
      b.u32(0);
      b.u8(0x6A);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 1: div_s
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x6D);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 2: rotl
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x77);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 3: sum(n)
    {
      WasmEnc b;
      b.u32(1);
      b.u32(2);
      b.u8(0x7F);
      b.u8(0x02);
      b.u8(0x40);
      b.u8(0x03);
      b.u8(0x40);
      b.u8(0x20);
      b.u32(2);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x4A);
      b.u8(0x0D);
      b.u32(1);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x20);
      b.u32(2);
      b.u8(0x6A);
      b.u8(0x21);
      b.u32(1);
      b.u8(0x20);
      b.u32(2);
      b.u8(0x41);
      b.i32(1);
      b.u8(0x6A);
      b.u8(0x21);
      b.u32(2);
      b.u8(0x0C);
      b.u32(0);
      b.u8(0x0B);
      b.u8(0x0B);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_arith", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    if (!check("inst_arith", inst.instantiate(m, HostImports{}, &err, verifyIR)))
      std::fprintf(stderr, "  err: %s\n", err.c_str());
    std::vector<Val> res;
    check("fib(20)", inst.call("fib", {Val::makeI32(20)}, res, &err) && res.size() == 1 && res[0].u.i32 == 6765);
    check("sum(1000)", inst.call("sum", {Val::makeI32(1000)}, res, &err) && res[0].u.i32 == 500500);
    check("div_s(42,-7)", inst.call("div_s", {Val::makeI32(42), Val::makeI32(-7)}, res, &err) && res[0].u.i32 == -6);
    check("div_zero_trap", !inst.call("div_s", {Val::makeI32(1), Val::makeI32(0)}, res, &err));
    check("div_ovf_trap", !inst.call("div_s", {Val::makeI32(INT32_MIN), Val::makeI32(-1)}, res, &err));
    check("rotl", inst.call("rotl", {Val::makeI32(0x12345678), Val::makeI32(8)}, res, &err) &&
                      (uint32_t)res[0].u.i32 == 0x34567812u);
  }

  // --- Test 2: Linear memory, data segment, memory.grow, OOB trap ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(2);
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7F);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);
    mod.section(1, types);

    WasmEnc funcs;
    funcs.u32(3);
    funcs.u32(0);
    funcs.u32(1);
    funcs.u32(0);
    mod.section(3, funcs);

    WasmEnc mems;
    mems.u32(1);
    mems.u8(1);
    mems.u32(1);
    mems.u32(4);
    mod.section(5, mems);

    WasmEnc exps;
    exps.u32(3);
    exps.str("load32");
    exps.u8(0);
    exps.u32(0);
    exps.str("rw32");
    exps.u8(0);
    exps.u32(1);
    exps.str("grow");
    exps.u8(0);
    exps.u32(2);
    mod.section(7, exps);

    WasmEnc code;
    code.u32(3);
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x28);
      b.u32(2);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x36);
      b.u32(2);
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x28);
      b.u32(2);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x40);
      b.u8(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    WasmEnc datas;
    datas.u32(1);
    datas.u32(0);
    datas.u8(0x41);
    datas.i32(16);
    datas.u8(0x0B);
    datas.u32(4);
    datas.u8(0x78);
    datas.u8(0x56);
    datas.u8(0x34);
    datas.u8(0x12);
    mod.section(11, datas);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_mem", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    check("inst_mem", inst.instantiate(m, HostImports{}, &err, verifyIR));
    std::vector<Val> res;
    check("data_seg", inst.call("load32", {Val::makeI32(16)}, res, &err) && res[0].u.i32 == 0x12345678);
    check("mem_oob_trap", !inst.call("load32", {Val::makeI32(65536)}, res, &err));
    check("mem_grow", inst.call("grow", {Val::makeI32(1)}, res, &err) && res[0].u.i32 == 1);
    check("mem_after_grow", inst.call("rw32", {Val::makeI32(65536), Val::makeI32(999)}, res, &err) && res[0].u.i32 == 999);
  }

  // --- Test 3: Host imports, call_indirect, globals, f64.min, br_table ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(2);
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7C);
    types.u8(0x7C);
    types.u32(1);
    types.u8(0x7C);
    mod.section(1, types);

    WasmEnc imps;
    imps.u32(1);
    imps.str("env");
    imps.str("triple");
    imps.u8(0);
    imps.u32(0);
    mod.section(2, imps);

    WasmEnc funcs;
    funcs.u32(4);
    funcs.u32(0);
    funcs.u32(0);
    funcs.u32(1);
    funcs.u32(0);
    mod.section(3, funcs);

    WasmEnc tables;
    tables.u32(1);
    tables.u8(0x70);
    tables.u8(0);
    tables.u32(2);
    mod.section(4, tables);

    WasmEnc globals;
    globals.u32(1);
    globals.u8(0x7F);
    globals.u8(1);
    globals.u8(0x41);
    globals.i32(10);
    globals.u8(0x0B);
    mod.section(6, globals);

    WasmEnc exps;
    exps.u32(3);
    exps.str("dispatch");
    exps.u8(0);
    exps.u32(2);
    exps.str("fmin");
    exps.u8(0);
    exps.u32(3);
    exps.str("sw");
    exps.u8(0);
    exps.u32(4);
    mod.section(7, exps);

    WasmEnc elems;
    elems.u32(1);
    elems.u32(0);
    elems.u8(0x41);
    elems.i32(0);
    elems.u8(0x0B);
    elems.u32(2);
    elems.u32(0);
    elems.u32(1);
    mod.section(9, elems);

    WasmEnc code;
    code.u32(4);
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x23);
      b.u32(0);
      b.u8(0x6A);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(7);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x11);
      b.u32(0);
      b.u8(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0xA4);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x02);
      b.u8(0x40);
      b.u8(0x02);
      b.u8(0x40);
      b.u8(0x02);
      b.u8(0x40);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x0E);
      b.u32(2);
      b.u32(0);
      b.u32(1);
      b.u32(2);
      b.u8(0x0B);
      b.u8(0x41);
      b.i32(100);
      b.u8(0x0F);
      b.u8(0x0B);
      b.u8(0x41);
      b.i32(200);
      b.u8(0x0F);
      b.u8(0x0B);
      b.u8(0x41);
      b.i32(300);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_host", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    HostImports hi;
    hi.funcs["env.triple"] = [](const std::vector<Val>& a, std::vector<Val>& r) {
      r.push_back(Val::makeI32(a[0].u.i32 * 3));
      return true;
    };
    Instance inst;
    check("inst_host", inst.instantiate(m, hi, &err, verifyIR));
    std::vector<Val> res;
    check("indirect_host", inst.call("dispatch", {Val::makeI32(0)}, res, &err) && res[0].u.i32 == 21);
    check("indirect_wasm", inst.call("dispatch", {Val::makeI32(1)}, res, &err) && res[0].u.i32 == 17);
    check("indirect_oob", !inst.call("dispatch", {Val::makeI32(5)}, res, &err));
    check("f64_min", inst.call("fmin", {Val::makeF64(3.5), Val::makeF64(-2.0)}, res, &err) && res[0].u.f64 == -2.0);
    check("f64_min_nan", inst.call("fmin", {Val::makeF64(1.0), Val::makeF64(NAN)}, res, &err) && std::isnan(res[0].u.f64));
    check("br_table_0", inst.call("sw", {Val::makeI32(0)}, res, &err) && res[0].u.i32 == 100);
    check("br_table_1", inst.call("sw", {Val::makeI32(1)}, res, &err) && res[0].u.i32 == 200);
    check("br_table_def", inst.call("sw", {Val::makeI32(9)}, res, &err) && res[0].u.i32 == 300);
  }

  // --- Test 4: i64 rem_s edge, sign-ext, sat-trunc, select f64, bulk memory, start/global.set, unreachable ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(7);
    types.u8(0x60);
    types.u32(0);
    types.u32(0);
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7E);
    types.u8(0x7E);
    types.u32(1);
    types.u8(0x7E);
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7C);
    types.u32(1);
    types.u8(0x7F);
    types.u8(0x60);
    types.u32(3);
    types.u8(0x7C);
    types.u8(0x7C);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7C);
    types.u8(0x60);
    types.u32(0);
    types.u32(1);
    types.u8(0x7F);
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7D);
    types.u8(0x7D);
    types.u32(1);
    types.u8(0x7D);
    mod.section(1, types);

    WasmEnc funcs;
    funcs.u32(8);
    funcs.u32(0);
    funcs.u32(1);
    funcs.u32(2);
    funcs.u32(3);
    funcs.u32(4);
    funcs.u32(5);
    funcs.u32(6);
    funcs.u32(0);
    mod.section(3, funcs);

    WasmEnc mems;
    mems.u32(1);
    mems.u8(0);
    mems.u32(1);
    mod.section(5, mems);

    WasmEnc globals;
    globals.u32(1);
    globals.u8(0x7F);
    globals.u8(1);
    globals.u8(0x41);
    globals.i32(0);
    globals.u8(0x0B);
    mod.section(6, globals);

    WasmEnc exps;
    exps.u32(7);
    exps.str("rem64");
    exps.u8(0);
    exps.u32(1);
    exps.str("ext8");
    exps.u8(0);
    exps.u32(2);
    exps.str("tsat");
    exps.u8(0);
    exps.u32(3);
    exps.str("self64");
    exps.u8(0);
    exps.u32(4);
    exps.str("bulk");
    exps.u8(0);
    exps.u32(5);
    exps.str("f32op");
    exps.u8(0);
    exps.u32(6);
    exps.str("boom");
    exps.u8(0);
    exps.u32(7);
    mod.section(7, exps);

    WasmEnc startSec;
    startSec.u32(0);
    mod.section(8, startSec);

    WasmEnc code;
    code.u32(8);
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(77);
      b.u8(0x24);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x81);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0xC0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0xFC);
      b.u32(2);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x20);
      b.u32(2);
      b.u8(0x1B);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(0);
      b.u8(0x41);
      b.i32(5);
      b.u8(0x41);
      b.i32(16);
      b.u8(0xFC);
      b.u32(11);
      b.u8(0);
      b.u8(0x41);
      b.i32(32);
      b.u8(0x41);
      b.i32(0);
      b.u8(0x41);
      b.i32(16);
      b.u8(0xFC);
      b.u32(10);
      b.u8(0);
      b.u8(0);
      b.u8(0x41);
      b.i32(40);
      b.u8(0x2D);
      b.u32(0);
      b.u32(0);
      b.u8(0x23);
      b.u32(0);
      b.u8(0x6A);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x8D);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x98);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x00);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_ext", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    check("inst_ext", inst.instantiate(m, HostImports{}, &err, verifyIR));
    std::vector<Val> res;
    check("rem64_min", inst.call("rem64", {Val::makeI64(INT64_MIN), Val::makeI64(-1)}, res, &err) && res[0].u.i64 == 0);
    check("ext8_neg", inst.call("ext8", {Val::makeI32(0x80)}, res, &err) && res[0].u.i32 == -128);
    check("tsat_nan", inst.call("tsat", {Val::makeF64(NAN)}, res, &err) && res[0].u.i32 == 0);
    check("tsat_inf", inst.call("tsat", {Val::makeF64(1e30)}, res, &err) && res[0].u.i32 == INT32_MAX);
    check("tsat_ninf", inst.call("tsat", {Val::makeF64(-1e30)}, res, &err) && res[0].u.i32 == INT32_MIN);
    check("self64_t", inst.call("self64", {Val::makeF64(1.25), Val::makeF64(2.5), Val::makeI32(1)}, res, &err) && res[0].u.f64 == 1.25);
    check("self64_f", inst.call("self64", {Val::makeF64(1.25), Val::makeF64(2.5), Val::makeI32(0)}, res, &err) && res[0].u.f64 == 2.5);
    check("bulk_start", inst.call("bulk", {}, res, &err) && res[0].u.i32 == 82);
    check("f32_ceil_copysign", inst.call("f32op", {Val::makeF32(2.3f), Val::makeF32(-1.0f)}, res, &err) && res[0].u.f32 == -3.0f);
    check("unreach_trap", !inst.call("boom", {}, res, &err));
  }

  // --- Test 5: Multi-value returns & blocks + Extended Const Exprs ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(3);
    // type 0: (i32, i32) -> (i32, i32)
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7F);
    types.u8(0x7F);
    types.u32(2);
    types.u8(0x7F);
    types.u8(0x7F);
    // type 1: (i32) -> (i32, i32)
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7F);
    types.u32(2);
    types.u8(0x7F);
    types.u8(0x7F);
    // type 2: () -> (i32)
    types.u8(0x60);
    types.u32(0);
    types.u32(1);
    types.u8(0x7F);
    mod.section(1, types);

    WasmEnc funcs;
    funcs.u32(3);
    funcs.u32(0);
    funcs.u32(1);
    funcs.u32(2);
    mod.section(3, funcs);

    // Extended const expr: global[0] = 10 + 32 = 42
    WasmEnc globals;
    globals.u32(1);
    globals.u8(0x7F);
    globals.u8(0);
    globals.u8(0x41);
    globals.i32(10);
    globals.u8(0x41);
    globals.i32(32);
    globals.u8(0x6A);
    globals.u8(0x0B);
    mod.section(6, globals);

    WasmEnc exps;
    exps.u32(3);
    exps.str("sumdiff");
    exps.u8(0);
    exps.u32(0);
    exps.str("mvblk");
    exps.u8(0);
    exps.u32(1);
    exps.str("extconst");
    exps.u8(0);
    exps.u32(2);
    mod.section(7, exps);

    WasmEnc code;
    code.u32(3);
    // fn 0: (a, b) -> (a + b, a - b)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x6A);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x6B);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 1: block (type 1: i32 -> i32, i32) taking x and returning (x*2, x+5)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x02);
      b.i32(1);  // block type 1: (i32) -> (i32, i32)
      b.u8(0x22);
      b.u32(0);  // local.tee 0 (pop param, keep)
      b.u8(0x41);
      b.i32(2);
      b.u8(0x6C);  // x * 2
      b.u8(0x20);
      b.u32(0);
      b.u8(0x41);
      b.i32(5);
      b.u8(0x6A);  // x + 5
      b.u8(0x0B);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 2: return global[0]
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x23);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_mv", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    if (!check("inst_mv", inst.instantiate(m, HostImports{}, &err, verifyIR)))
      std::fprintf(stderr, "  mv err: %s\n", err.c_str());
    std::vector<Val> res;
    check("mv_ret", inst.call("sumdiff", {Val::makeI32(10), Val::makeI32(3)}, res, &err) &&
                        res.size() == 2 && res[0].u.i32 == 13 && res[1].u.i32 == 7);
    check("mv_block", inst.call("mvblk", {Val::makeI32(7)}, res, &err) &&
                          res.size() == 2 && res[0].u.i32 == 14 && res[1].u.i32 == 12);
    check("ext_const", inst.call("extconst", {}, res, &err) && res.size() == 1 && res[0].u.i32 == 42);
  }

  // --- Test 6: Passive Data + DataCount + Reference Types + Multi-Table ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(4);
    types.u8(0x60);
    types.u32(0);
    types.u32(1);
    types.u8(0x7F);  // 0: () -> i32
    types.u8(0x60);
    types.u32(1);
    types.u8(0x6F);
    types.u32(1);
    types.u8(0x6F);  // 1: (externref) -> externref
    types.u8(0x60);
    types.u32(1);
    types.u8(0x6F);
    types.u32(1);
    types.u8(0x7F);  // 2: (externref) -> i32
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);  // 3: (i32) -> i32
    mod.section(1, types);

    WasmEnc funcs;
    funcs.u32(4);
    funcs.u32(0);
    funcs.u32(1);
    funcs.u32(2);
    funcs.u32(3);
    mod.section(3, funcs);

    // Table 0: externref [2], Table 1: funcref [2]
    WasmEnc tables;
    tables.u32(2);
    tables.u8(0x6F);
    tables.u8(0);
    tables.u32(2);
    tables.u8(0x70);
    tables.u8(0);
    tables.u32(2);
    mod.section(4, tables);

    WasmEnc mems;
    mems.u32(1);
    mems.u8(0);
    mems.u32(1);
    mod.section(5, mems);

    WasmEnc exps;
    exps.u32(4);
    exps.str("init_drop");
    exps.u8(0);
    exps.u32(0);
    exps.str("ext_rt");
    exps.u8(0);
    exps.u32(1);
    exps.str("is_null");
    exps.u8(0);
    exps.u32(2);
    exps.str("t1_call");
    exps.u8(0);
    exps.u32(3);
    mod.section(7, exps);

    // Declarative elem segment declaring fn 3 for ref.func
    WasmEnc elems;
    elems.u32(1);
    elems.u32(3);
    elems.u8(0x00);
    elems.u32(1);
    elems.u32(3);
    mod.section(9, elems);

    // Section 12: DataCount = 1
    WasmEnc dcnt;
    dcnt.u32(1);
    mod.section(12, dcnt);

    WasmEnc code;
    code.u32(4);
    // fn 0: memory.init(data=0, dst=0, src=0, len=4); data.drop(0); return i32.load(0)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(0);
      b.u8(0x41);
      b.i32(0);
      b.u8(0x41);
      b.i32(4);
      b.u8(0xFC);
      b.u32(8);
      b.u32(0);
      b.u8(0);
      b.u8(0xFC);
      b.u32(9);
      b.u32(0);
      b.u8(0x41);
      b.i32(0);
      b.u8(0x28);
      b.u32(2);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 1: table.set(0, 1, arg0); return table.get(0, 1)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(1);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x26);
      b.u32(0);
      b.u8(0x41);
      b.i32(1);
      b.u8(0x25);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 2: ref.is_null(arg0)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0xD1);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 3: if (x == 0) return 99; table.set(1, 0, ref.func 3); return call_indirect(type=3, tbl=1, 0, idx=0)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x45);
      b.u8(0x04);
      b.u8(0x40);
      b.u8(0x41);
      b.i32(99);
      b.u8(0x0F);
      b.u8(0x0B);
      b.u8(0x41);
      b.i32(0);
      b.u8(0xD2);
      b.u32(3);
      b.u8(0x26);
      b.u32(1);
      b.u8(0x41);
      b.i32(0);
      b.u8(0x41);
      b.i32(0);
      b.u8(0x11);
      b.u32(3);
      b.u32(1);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    // Passive data segment 0 (flag=1): 4 bytes = 0xCAFEBABE
    WasmEnc datas;
    datas.u32(1);
    datas.u32(1);
    datas.u32(4);
    datas.u8(0xBE);
    datas.u8(0xBA);
    datas.u8(0xFE);
    datas.u8(0xCA);
    mod.section(11, datas);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_ref", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    if (!check("inst_ref", inst.instantiate(m, HostImports{}, &err, verifyIR)))
      std::fprintf(stderr, "  ref err: %s\n", err.c_str());
    std::vector<Val> res;
    check("passive_init", inst.call("init_drop", {}, res, &err) && (uint32_t)res[0].u.i32 == 0xCAFEBABEu);
    check("dropped_trap", !inst.call("init_drop", {}, res, &err));
    check("externref_tbl", inst.call("ext_rt", {Val::makeExternRef(0x123456789ABCull)}, res, &err) &&
                               res[0].u.raw == 0x123456789ABCull);
    check("ref_is_null_t", inst.call("is_null", {Val::makeExternRef(REF_NULL)}, res, &err) && res[0].u.i32 == 1);
    check("ref_is_null_f", inst.call("is_null", {Val::makeExternRef(42)}, res, &err) && res[0].u.i32 == 0);
    check("multi_tbl_call_ind", inst.call("t1_call", {Val::makeI32(1)}, res, &err) && res[0].u.i32 == 99);
  }

  // --- Test 7: 128-bit SIMD (0xFD) ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(2);
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7F);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);  // (i32,i32)->i32
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7D);
    types.u32(1);
    types.u8(0x7D);  // (f32)->f32
    mod.section(1, types);

    WasmEnc funcs;
    funcs.u32(2);
    funcs.u32(0);
    funcs.u32(1);
    mod.section(3, funcs);

    WasmEnc mems;
    mems.u32(1);
    mems.u8(0);
    mems.u32(1);
    mod.section(5, mems);

    WasmEnc exps;
    exps.u32(2);
    exps.str("vadd");
    exps.u8(0);
    exps.u32(0);
    exps.str("vf32");
    exps.u8(0);
    exps.u32(1);
    mod.section(7, exps);

    WasmEnc code;
    code.u32(2);
    // fn 0: i32x4.extract_lane 2 (i32x4.add(i32x4.splat(a), i32x4.splat(b)))
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0xFD);
      b.u32(17);  // i32x4.splat
      b.u8(0x20);
      b.u32(1);
      b.u8(0xFD);
      b.u32(17);  // i32x4.splat
      b.u8(0xFD);
      b.u32(174);  // i32x4.add
      b.u8(0xFD);
      b.u32(27);
      b.u8(2);  // i32x4.extract_lane 2
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 1: v128.store(0, f32x4.sqrt(f32x4.splat(x))); return f32x4.extract_lane 3 (v128.load(0))
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0xFD);
      b.u32(19);  // f32x4.splat
      b.u8(0xFD);
      b.u32(227);  // f32x4.sqrt
      b.u8(0xFD);
      b.u32(11);
      b.u32(4);
      b.u32(0);  // v128.store
      b.u8(0x41);
      b.i32(0);
      b.u8(0xFD);
      b.u32(0);
      b.u32(4);
      b.u32(0);  // v128.load
      b.u8(0xFD);
      b.u32(31);
      b.u8(3);  // f32x4.extract_lane 3
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_simd", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    if (!check("inst_simd", inst.instantiate(m, HostImports{}, &err, verifyIR)))
      std::fprintf(stderr, "  simd err: %s\n", err.c_str());
    std::vector<Val> res;
    check("simd_i32x4_add", inst.call("vadd", {Val::makeI32(17), Val::makeI32(25)}, res, &err) && res[0].u.i32 == 42);
    check("simd_f32x4_sqrt", inst.call("vf32", {Val::makeF32(16.0f)}, res, &err) && res[0].u.f32 == 4.0f);
  }

  // --- Test 8: Threads / Atomics (0xFE) + Shared Memory ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(2);
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7F);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);
    types.u8(0x60);
    types.u32(3);
    types.u8(0x7F);
    types.u8(0x7F);
    types.u8(0x7E);
    types.u32(1);
    types.u8(0x7F);
    mod.section(1, types);

    WasmEnc funcs;
    funcs.u32(3);
    funcs.u32(0);
    funcs.u32(1);
    funcs.u32(0);
    mod.section(3, funcs);

    // Shared memory: flags=0x03, min=1, max=2
    WasmEnc mems;
    mems.u32(1);
    mems.u8(0x03);
    mems.u32(1);
    mems.u32(2);
    mod.section(5, mems);

    WasmEnc exps;
    exps.u32(3);
    exps.str("aadd");
    exps.u8(0);
    exps.u32(0);
    exps.str("await32");
    exps.u8(0);
    exps.u32(1);
    exps.str("anotify");
    exps.u8(0);
    exps.u32(2);
    mod.section(7, exps);

    WasmEnc code;
    code.u32(3);
    // fn 0: atomic.fence; return i32.atomic.rmw.add(addr, delta)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0xFE);
      b.u32(3);
      b.u8(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0xFE);
      b.u32(0x1E);
      b.u32(2);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 1: memory.atomic.wait32(addr, expected, timeout)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x20);
      b.u32(2);
      b.u8(0xFE);
      b.u32(1);
      b.u32(2);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 2: memory.atomic.notify(addr, count)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0xFE);
      b.u32(0);
      b.u32(2);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_atomic", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    if (!check("inst_atomic", inst.instantiate(m, HostImports{}, &err, verifyIR)))
      std::fprintf(stderr, "  atomic err: %s\n", err.c_str());
    std::vector<Val> res;
    check("atomic_rmw_add1", inst.call("aadd", {Val::makeI32(0), Val::makeI32(10)}, res, &err) && res[0].u.i32 == 0);
    check("atomic_rmw_add2", inst.call("aadd", {Val::makeI32(0), Val::makeI32(5)}, res, &err) && res[0].u.i32 == 10);
    check("atomic_wait_neq",
          inst.call("await32", {Val::makeI32(0), Val::makeI32(99), Val::makeI64(0)}, res, &err) && res[0].u.i32 == 1);
    check("atomic_wait_timeout",
          inst.call("await32", {Val::makeI32(0), Val::makeI32(15), Val::makeI64(1000000)}, res, &err) && res[0].u.i32 == 2);
    check("atomic_notify_0", inst.call("anotify", {Val::makeI32(0), Val::makeI32(1)}, res, &err) && res[0].u.i32 == 0);

    // Cross-thread wait/notify wake-up test
    auto mem = inst.memory(0);
    int32_t woken = -1;
    std::thread waiter([&]() { woken = mem->atomicWait32(0, 15, 5000000000LL); });
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    uint32_t nw = mem->atomicNotify(0, 1);
    waiter.join();
    check("atomic_thread_wake", nw == 1 && woken == 0);
  }

  std::printf("wasmjit: %d passed, %d failed\n", pass, fail);
  return fail ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  bool test = false, verifyIR = false;
  const char* file = nullptr;
  const char* exportName = nullptr;
  std::vector<rivr_wasm::Val> args;
  for (int i = 1; i < argc; i++)
    if (std::strcmp(argv[i], "--test") == 0)
      test = true;
    else if (std::strcmp(argv[i], "--verify-ir") == 0)
      verifyIR = true;
    else if (!file)
      file = argv[i];
    else if (!exportName)
      exportName = argv[i];
    else
      args.push_back(rivr_wasm::Val::makeI32((int32_t)std::strtol(argv[i], nullptr, 0)));
  if (test)
    return runTests(verifyIR);
  if (!file) {
    std::fprintf(stderr, "usage: wasmjit [--test] [--verify-ir] [file.wasm [export [i32-args...]]]\n");
    return 1;
  }
  FILE* fp = std::fopen(file, "rb");
  if (!fp) {
    std::perror(file);
    return 1;
  }
  std::fseek(fp, 0, SEEK_END);
  long sz = std::ftell(fp);
  std::fseek(fp, 0, SEEK_SET);
  std::vector<uint8_t> bytes((size_t)(sz > 0 ? sz : 0));
  if (sz > 0 && std::fread(bytes.data(), 1, (size_t)sz, fp) != (size_t)sz) {
    std::fclose(fp);
    return 1;
  }
  std::fclose(fp);

  auto mod = std::make_shared<rivr_wasm::Module>();
  std::string err;
  if (!rivr_wasm::parseModule(bytes.data(), bytes.size(), *mod, &err)) {
    std::fprintf(stderr, "parse error: %s\n", err.c_str());
    return 1;
  }
  rivr_wasm::Instance inst;
  if (!inst.instantiate(mod, rivr_wasm::HostImports{}, &err, verifyIR)) {
    std::fprintf(stderr, "instantiate error: %s\n", err.c_str());
    return 1;
  }
  if (exportName) {
    std::vector<rivr_wasm::Val> res;
    if (!inst.call(exportName, args, res, &err)) {
      std::fprintf(stderr, "call error: %s\n", err.c_str());
      return 1;
    }
    for (const auto& v : res)
      if (v.type == rivr_wasm::ValType::I32)
        std::printf("%d\n", v.u.i32);
      else if (v.type == rivr_wasm::ValType::I64)
        std::printf("%lld\n", (long long)v.u.i64);
      else if (v.type == rivr_wasm::ValType::F32)
        std::printf("%g\n", (double)v.u.f32);
      else if (v.type == rivr_wasm::ValType::F64)
        std::printf("%g\n", v.u.f64);
  }
  return 0;
}
