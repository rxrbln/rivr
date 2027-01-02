// rivr - WebAssembly 2.0 + SIMD + Threads standalone CLI & self-test suite
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "vm_jit.h"
#include "wasm.h"
#include "wasm_spec.h"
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
  void u64(uint64_t v) {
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
    writeLeF64(raw, v);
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

// Modules of several tests, which are described there
static const uint8_t kPoll[] = {
    0, 97, 115, 109, 1, 0, 0, 0, 1, 9, 2, 96, 1, 127, 1, 127, 96, 0, 0, 3, 13, 12, 1, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 6, 6, 1, 127, 1, 65, 0, 11, 7, 47, 7, 1, 110, 3, 0, 4, 115, 112, 105, 110, 0, 0, 4, 116, 97, 105,
    108, 0, 1, 4, 112, 105, 110, 103, 0, 2, 3, 102, 105, 98, 0, 4, 4, 110, 101, 115, 116, 0, 10, 5, 99, 111,
    117, 110, 116, 0, 11, 10, 148, 2, 12, 15, 0, 3, 64, 35, 0, 65, 1, 106, 36, 0, 12, 0, 11, 0, 11, 9, 0, 32,
    0, 65, 1, 106, 18, 1, 11, 9, 0, 32, 0, 65, 1, 106, 18, 3, 11, 6, 0, 32, 0, 18, 2, 11, 28, 0, 32, 0, 65,
    2, 72, 4, 127, 32, 0, 5, 32, 0, 65, 1, 107, 16, 4, 32, 0, 65, 2, 107, 16, 4, 106, 11, 11, 28, 1, 1, 127,
    3, 64, 32, 1, 65, 3, 108, 32, 0, 106, 33, 1, 32, 0, 65, 1, 107, 34, 0, 13, 0, 11, 32, 1, 11, 27, 1, 1, 127,
    3, 64, 32, 1, 65, 5, 16, 5, 106, 33, 1, 32, 0, 65, 1, 107, 34, 0, 13, 0, 11, 32, 1, 11, 27, 1, 1, 127, 3,
    64, 32, 1, 65, 5, 16, 6, 106, 33, 1, 32, 0, 65, 1, 107, 34, 0, 13, 0, 11, 32, 1, 11, 27, 1, 1, 127, 3, 64,
    32, 1, 65, 5, 16, 7, 106, 33, 1, 32, 0, 65, 1, 107, 34, 0, 13, 0, 11, 32, 1, 11, 27, 1, 1, 127, 3, 64, 32,
    1, 65, 5, 16, 8, 106, 33, 1, 32, 0, 65, 1, 107, 34, 0, 13, 0, 11, 32, 1, 11, 27, 1, 1, 127, 3, 64, 32, 1,
    65, 5, 16, 9, 106, 33, 1, 32, 0, 65, 1, 107, 34, 0, 13, 0, 11, 32, 1, 11, 33, 1, 2, 127, 3, 64, 32, 2, 65,
    5, 108, 32, 1, 106, 33, 2, 32, 1, 65, 1, 106, 33, 1, 32, 1, 32, 0, 73, 13, 0, 11, 32, 2, 11};
static const uint8_t kHot[] = {
    0, 97, 115, 109, 1, 0, 0, 0, 1, 37, 5, 96, 1, 127, 1, 127, 96, 10, 127, 126, 125, 124, 127, 126, 124, 127,
    125, 126, 1, 124, 96, 2, 127, 126, 3, 126, 127, 124, 96, 1, 127, 0, 96, 1, 127, 1, 124, 3, 9, 8, 3, 1, 1,
    2, 0, 0, 0, 4, 4, 5, 1, 112, 1, 4, 4, 5, 3, 1, 0, 1, 6, 6, 1, 127, 1, 65, 0, 11, 7, 19, 3, 3, 115, 101,
    116, 0, 0, 3, 102, 105, 98, 0, 6, 3, 114, 117, 110, 0, 7, 9, 14, 2, 0, 65, 0, 11, 4, 1, 2, 3, 5, 3, 0, 1,
    4, 10, 206, 2, 8, 8, 0, 32, 0, 210, 4, 38, 0, 11, 46, 0, 35, 0, 65, 1, 106, 36, 0, 32, 0, 65, 252, 7, 113,
    32, 7, 54, 2, 0, 32, 0, 32, 4, 115, 183, 32, 1, 32, 5, 125, 185, 160, 32, 3, 32, 6, 162, 32, 2, 32, 8, 147,
    187, 160, 160, 11, 44, 0, 32, 9, 66, 3, 129, 80, 4, 64, 68, 0, 0, 0, 0, 0, 0, 224, 63, 15, 11, 32, 7, 32,
    9, 32, 8, 32, 6, 32, 4, 32, 5, 32, 3, 32, 0, 32, 2, 32, 1, 16, 1, 154, 11, 22, 0, 32, 1, 32, 0, 172, 124,
    32, 0, 65, 7, 108, 68, 0, 0, 0, 0, 0, 0, 248, 63, 11, 17, 0, 32, 0, 4, 127, 32, 0, 65, 1, 107, 16, 5, 5,
    65, 0, 11, 11, 17, 0, 32, 0, 4, 127, 32, 0, 65, 1, 107, 16, 4, 5, 65, 1, 11, 11, 28, 0, 32, 0, 65, 2, 72,
    4, 127, 32, 0, 5, 32, 0, 65, 1, 107, 16, 6, 32, 0, 65, 2, 107, 16, 6, 106, 11, 11, 142, 1, 3, 2, 124, 3,
    127, 2, 126, 3, 64, 32, 1, 32, 3, 66, 123, 67, 0, 0, 32, 64, 32, 3, 183, 65, 205, 0, 32, 3, 172, 68, 0,
    0, 0, 0, 0, 0, 208, 63, 65, 9, 67, 0, 0, 160, 63, 32, 3, 173, 32, 3, 65, 1, 113, 17, 1, 0, 160, 33, 1, 32,
    3, 66, 128, 128, 128, 128, 128, 32, 65, 2, 17, 2, 0, 33, 2, 33, 5, 34, 7, 32, 5, 32, 2, 26, 32, 4, 106,
    33, 4, 32, 6, 124, 33, 6, 32, 4, 32, 3, 65, 15, 113, 65, 3, 17, 0, 0, 106, 33, 4, 32, 3, 65, 1, 106, 34,
    3, 32, 0, 72, 13, 0, 11, 32, 1, 32, 4, 35, 0, 65, 8, 40, 2, 0, 106, 106, 183, 32, 6, 185, 160, 160, 11};
static const uint8_t kLoops[] = {
    0, 97, 115, 109, 1, 0, 0, 0, 1, 31, 6, 95, 1, 127, 1, 96, 1, 127, 1, 127, 96, 1, 127, 0, 96, 2, 127, 124,
    1, 124, 96, 1, 127, 2, 127, 126, 96, 0, 2, 127, 126, 3, 8, 7, 3, 4, 1, 2, 1, 1, 1, 13, 3, 1, 0, 2, 7, 48,
    6, 4, 110, 101, 115, 116, 0, 0, 5, 105, 110, 110, 101, 114, 0, 1, 6, 118, 97, 108, 117, 101, 115, 0, 2,
    4, 110, 111, 110, 101, 0, 3, 6, 99, 97, 117, 103, 104, 116, 0, 5, 4, 104, 101, 108, 100, 0, 6, 10, 226,
    2, 7, 138, 1, 4, 2, 127, 1, 126, 1, 125, 1, 99, 0, 65, 5, 251, 0, 0, 33, 6, 67, 0, 0, 0, 63, 33, 5, 66,
    125, 33, 4, 32, 0, 65, 0, 72, 4, 64, 68, 0, 0, 0, 0, 0, 0, 240, 191, 15, 5, 2, 64, 3, 64, 65, 0, 33, 3,
    3, 64, 32, 4, 66, 5, 126, 32, 3, 173, 124, 33, 4, 32, 1, 32, 5, 187, 160, 33, 1, 32, 3, 65, 1, 106, 34,
    3, 65, 172, 2, 73, 13, 0, 11, 32, 6, 32, 6, 251, 2, 0, 0, 32, 3, 106, 251, 5, 0, 0, 32, 2, 65, 1, 106, 34,
    2, 32, 0, 78, 13, 1, 12, 0, 11, 0, 11, 11, 32, 1, 32, 6, 251, 2, 0, 0, 183, 160, 32, 4, 167, 183, 160, 11,
    45, 1, 2, 127, 3, 64, 3, 64, 32, 1, 65, 3, 108, 32, 2, 106, 33, 1, 32, 2, 65, 1, 106, 34, 2, 32, 0, 71,
    13, 0, 11, 32, 1, 69, 4, 64, 12, 1, 11, 11, 32, 1, 32, 2, 172, 11, 24, 0, 32, 0, 65, 3, 108, 3, 127, 32,
    0, 65, 1, 107, 33, 0, 32, 0, 13, 0, 65, 11, 11, 106, 11, 14, 0, 3, 64, 32, 0, 65, 1, 107, 34, 0, 13, 0,
    11, 11, 17, 0, 32, 0, 65, 7, 112, 69, 4, 64, 32, 0, 8, 0, 11, 65, 1, 11, 51, 1, 2, 127, 3, 64, 2, 64, 2,
    127, 31, 64, 1, 0, 0, 0, 32, 2, 32, 1, 16, 4, 106, 33, 2, 12, 2, 11, 0, 11, 32, 2, 106, 33, 2, 11, 32, 1,
    65, 1, 106, 34, 1, 32, 0, 72, 13, 0, 11, 32, 2, 11, 56, 1, 2, 127, 2, 127, 31, 64, 1, 0, 0, 0, 3, 64, 32,
    2, 32, 1, 65, 7, 108, 65, 1, 106, 16, 4, 106, 33, 2, 32, 1, 65, 1, 106, 34, 1, 32, 0, 72, 13, 0, 11, 32,
    1, 65, 7, 108, 16, 4, 26, 11, 0, 11, 32, 2, 106, 11};

// ThreadSanitizer does not see that compiled code leaves functions by longjmp(), and has no room for many exceptions
#ifdef __SANITIZE_THREAD__
static constexpr bool kThrows = false;
#else
static constexpr bool kThrows = true;
#endif

// The optimized code comes from compiler threads while the quick one goes on
template <class Check>
static void testHelpers(Check& check, bool verifyIR) {
  // calls: a function that stores, calls through the table and lets memory and table grow; loop: the same in one call
  static const uint8_t kGrow[] = {
      0, 97, 115, 109, 1, 0, 0, 0, 1, 6, 1, 96, 1, 127, 1, 127, 3, 8, 7, 0, 0, 0, 0, 0, 0, 0, 4, 6, 1, 112, 1, 4,
      144, 3, 5, 5, 1, 1, 1, 144, 3, 6, 6, 1, 127, 1, 65, 0, 11, 7, 16, 2, 5, 99, 97, 108, 108, 115, 0, 5, 4, 108,
      111, 111, 112, 0, 6, 9, 14, 2, 0, 65, 0, 11, 4, 0, 1, 2, 0, 3, 0, 1, 3, 10, 233, 1, 7, 15, 0, 32, 0, 32, 0,
      65, 252, 255, 3, 113, 40, 2, 0, 106, 11, 7, 0, 32, 0, 65, 7, 108, 11, 11, 0, 35, 0, 65, 1, 106, 36, 0, 35, 0,
      11, 9, 0, 32, 0, 65, 213, 170, 1, 115, 11, 69, 1, 1, 127, 32, 0, 65, 255, 31, 113, 69, 4, 64, 65, 1, 64, 0,
      26, 210, 3, 65, 1, 252, 15, 0, 26, 11, 32, 0, 65, 52, 108, 63, 0, 65, 128, 128, 4, 108, 65, 4, 107, 113, 33,
      1, 32, 1, 32, 1, 40, 2, 0, 32, 0, 106, 54, 2, 0, 32, 0, 32, 0, 252, 16, 0, 112, 17, 0, 0, 11, 33, 1, 2, 127,
      3, 64, 32, 2, 65, 31, 108, 32, 1, 16, 4, 106, 33, 2, 32, 1, 65, 1, 106, 34, 1, 32, 0, 72, 13, 0, 11, 32, 2,
      11, 81, 1, 3, 127, 3, 64, 32, 1, 65, 255, 255, 0, 113, 69, 4, 64, 65, 1, 64, 0, 26, 11, 32, 1, 65, 52, 108,
      63, 0, 65, 128, 128, 4, 108, 65, 4, 107, 113, 33, 3, 32, 3, 32, 3, 40, 2, 0, 32, 1, 106, 54, 2, 0, 32, 2, 65,
      31, 108, 32, 3, 40, 2, 0, 106, 33, 2, 32, 1, 65, 1, 106, 34, 1, 32, 0, 72, 13, 0, 11, 32, 2, 11};
  std::string err;
  std::vector<Val> res;
  auto parse = [&](const uint8_t* data, size_t n) {
    auto m = std::make_shared<rivr_wasm::Module>();
    return parseModule(data, n, *m, &err) && validateModule(*m, &err) ? m : nullptr;
  };
  auto isI32 = [&](Instance& inst, const char* name, int32_t arg, int32_t expected) {
    return inst.call(name, {Val::makeI32(arg)}, res, &err) && res[0].u.i32 == expected;
  };
  VmAsyncJit pool;
  HostImports hi;
  hi.helpers = &pool;
  for (const bool isPolled : {false, true}) {
    if (isPolled)
      hi.poll = [] { return false; };
    Instance hot, loops, grow;
    check("helpers_inst", hot.instantiate(parse(kHot, sizeof kHot), hi, &err, verifyIR) &&
                              loops.instantiate(parse(kLoops, sizeof kLoops), hi, &err, verifyIR) &&
                              grow.instantiate(parse(kGrow, sizeof kGrow), hi, &err, verifyIR));
    check("helpers_first", isI32(hot, "fib", 5, 5));
    void* const quick = hot.codeOf(6, err);
    check("helpers_fib", isI32(hot, "fib", 27, 196418));
    pool.flush();
    check("helpers_fib_again", isI32(hot, "fib", 27, 196418) && quick && hot.codeOf(6, err) != quick);
    check("helpers_run", hot.call("run", {Val::makeI32(200000)}, res, &err) && res[0].u.f64 == 219902344649531230);
    check("helpers_nest", loops.call("nest", {Val::makeI32(2000), Val::makeF64(1.25)}, res, &err) && res[0].u.f64 == 323316803.25);
    check("helpers_inner", isI32(loops, "inner", 900000, 2093588304) && res[1].u.i64 == 900000);
    check("helpers_caught", (!kThrows || isI32(loops, "caught", 100000, 714349999)));
    check("helpers_grow", isI32(grow, "calls", 1000000, 1370264820) && isI32(grow, "calls", 1000000, -1387351149) &&
                              isI32(grow, "loop", 3000000, 1355638079));
    pool.flush();
    check("helpers_again", loops.call("nest", {Val::makeI32(2000), Val::makeF64(1.25)}, res, &err) && res[0].u.f64 == 323316803.25 &&
                               isI32(loops, "inner", 900000, 2093588304) && (!kThrows || isI32(loops, "caught", 100000, 714349999)));
  }
  // The host ends a loop that would wait for its code
  int polls = 0;
  HostImports ending = hi;
  ending.poll = [&] {
    pool.flush();
    return ++polls == 20;
  };
  Instance spin;
  check("helpers_inst_spin", spin.instantiate(parse(kPoll, sizeof kPoll), ending, &err, verifyIR));
  check("helpers_ends", !spin.call("spin", {}, res, &err) && err.find("ended by the host") != std::string::npos && polls == 20);
  // Instances and modules that go while their code is compiled, in several threads with the same helpers
  static const int32_t kFib[] = {17711, 28657, 46368};  // of 22 to 24
  std::atomic<int> wrong{0};
  std::vector<std::thread> users;
  for (int t = 0; t < 3; t++)
    users.emplace_back([&, t] {
      for (int i = 0; i < 20; i++) {
        auto m = std::make_shared<rivr_wasm::Module>();
        std::string why;
        std::vector<Val> got;
        Instance inst;
        if (!parseModule(kHot, sizeof kHot, *m, &why) || !validateModule(*m, &why) || !inst.instantiate(m, hi, &why, verifyIR) ||
            !inst.call("fib", {Val::makeI32(22 + (i + t) % 3)}, got, &why) || got[0].u.i32 != kFib[(i + t) % 3])
          wrong++;
      }
    });
  for (std::thread& t : users)
    t.join();
  check("helpers_gone", !wrong);
  // Helpers that end before the instance does, with work in their queue
  Instance left, alone;
  VmAsyncJit ended(true, 1);
  hi.helpers = &ended;
  check("helpers_inst_left", left.instantiate(parse(kHot, sizeof kHot), hi, &err, verifyIR) &&
                                 alone.instantiate(parse(kHot, sizeof kHot), HostImports{}, &err, verifyIR));
  for (int32_t n : {40000, 200000}) {
    double sums[2] = {};
    for (Instance* inst : {&left, &alone})
      if (inst->call("run", {Val::makeI32(n)}, res, &err))
        sums[inst == &alone] = res[0].u.f64;
    check("helpers_left", sums[0] == sums[1] && sums[0] != 0);
    ended.shutdown();
  }
  check("helpers_ended", isI32(left, "fib", 27, 196418));
}

static int runTests(bool verifyIR, bool helpersOnly) {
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
  auto report = [&] {
    std::printf("wasmjit: %d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
  };
  if (helpersOnly) {
    testHelpers(check, verifyIR);
    return report();
  }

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

    // Further instances use the code that is there, with imports of their own
    hi.funcs["env.triple"] = [](const std::vector<Val>& a, std::vector<Val>& r) {
      r.push_back(Val::makeI32(a[0].u.i32 * 5));
      return true;
    };
    auto again = [&](int& compiled) {
      Instance other;
      std::vector<Val> r;
      std::string why;
      other.compiled = [&](double) { compiled++; };
      return other.instantiate(m, hi, &why, verifyIR) && other.call("dispatch", {Val::makeI32(0)}, r, &why) && r[0].u.i32 == 35 &&
             other.call("dispatch", {Val::makeI32(1)}, r, &why) && r[0].u.i32 == 17 && !other.call("dispatch", {Val::makeI32(5)}, r, &why);
    };
    int compiled[3] = {};
    bool same[3] = {again(compiled[0])};
    check("instances_share_code", same[0] && compiled[0] == 0);
    check("first_instance_again", inst.call("dispatch", {Val::makeI32(0)}, res, &err) && res[0].u.i32 == 21);
    // Code of its own for a thread, which the next one takes over
    for (int t = 1; t < 3; t++)
      std::thread([&] { same[t] = again(compiled[t]); }).join();
    check("threads_own_code", same[1] && compiled[1] > 0 && same[2] && compiled[2] == 0);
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

  // --- Test 9: Tail calls (return_call, return_call_indirect) & Stack Overflow Guard ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(2);
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7E);
    types.u8(0x7E);
    types.u32(1);
    types.u8(0x7E);  // 0: (i64,i64)->i64
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);  // 1: (i32)->i32
    mod.section(1, types);

    WasmEnc funcs;
    funcs.u32(3);
    funcs.u32(0);
    funcs.u32(0);
    funcs.u32(1);
    mod.section(3, funcs);

    WasmEnc tables;
    tables.u32(1);
    tables.u8(0x70);
    tables.u8(0);
    tables.u32(1);
    mod.section(4, tables);

    WasmEnc exps;
    exps.u32(3);
    exps.str("sum_tail");
    exps.u8(0);
    exps.u32(0);
    exps.str("sum_ind");
    exps.u8(0);
    exps.u32(1);
    exps.str("inf_rec");
    exps.u8(0);
    exps.u32(2);
    mod.section(7, exps);

    WasmEnc elems;
    elems.u32(1);
    elems.u32(0);
    elems.u8(0x41);
    elems.i32(0);
    elems.u8(0x0B);
    elems.u32(1);
    elems.u32(0);
    mod.section(9, elems);

    WasmEnc code;
    code.u32(3);
    // fn 0: sum_tail(n, acc): if (n == 0) return acc; return_call 0(n - 1, acc + n)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x50);
      b.u8(0x04);
      b.u8(0x40);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x0F);
      b.u8(0x0B);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x42);
      b.i64(1);
      b.u8(0x7D);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x7C);
      b.u8(0x12);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 1: return_call_indirect type 0 tbl 0 (n, acc, idx=0)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x41);
      b.i32(0);
      b.u8(0x13);
      b.u32(0);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 2: non-tail infinite recursion: return inf_rec(x + 1) + 1
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x41);
      b.i32(1);
      b.u8(0x6A);
      b.u8(0x10);
      b.u32(2);
      b.u8(0x41);
      b.i32(1);
      b.u8(0x6A);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_tail", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    if (!check("inst_tail", inst.instantiate(m, HostImports{}, &err, verifyIR)))
      std::fprintf(stderr, "  tail err: %s\n", err.c_str());
    std::vector<Val> res;
    check("return_call_1M",
          inst.call("sum_tail", {Val::makeI64(1000000), Val::makeI64(0)}, res, &err) && res[0].u.i64 == 500000500000LL);
    check("return_call_ind",
          inst.call("sum_ind", {Val::makeI64(100), Val::makeI64(0)}, res, &err) && res[0].u.i64 == 5050);
    check("stack_overflow_trap", !inst.call("inf_rec", {Val::makeI32(0)}, res, &err));
  }

  // --- Test 10: Multi-Memory & Memory64 ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(2);
    types.u8(0x60);
    types.u32(2);
    types.u8(0x7E);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);  // 0: (i64,i32)->i32
    types.u8(0x60);
    types.u32(0);
    types.u32(1);
    types.u8(0x7E);  // 1: ()->i64
    mod.section(1, types);

    WasmEnc funcs;
    funcs.u32(3);
    funcs.u32(0);
    funcs.u32(1);
    funcs.u32(1);
    mod.section(3, funcs);

    // Memory 0: 32-bit (min=1), Memory 1: 64-bit (flags=0x04, min=1)
    WasmEnc mems;
    mems.u32(2);
    mems.u8(0x00);
    mems.u32(1);
    mems.u8(0x04);
    mems.u64(1);
    mod.section(5, mems);

    WasmEnc exps;
    exps.u32(3);
    exps.str("rw64");
    exps.u8(0);
    exps.u32(0);
    exps.str("sz64");
    exps.u8(0);
    exps.u32(1);
    exps.str("grow64");
    exps.u8(0);
    exps.u32(2);
    mod.section(7, exps);

    WasmEnc code;
    code.u32(3);
    // fn 0: i32.store mem=1 (addr64, val); memory.copy(dst=0, src=1, 0, addr64, 4); return i32.load mem=0 (0)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x20);
      b.u32(1);
      b.u8(0x36);
      b.u32(0x42);
      b.u32(1);
      b.u64(0);
      b.u8(0x41);
      b.i32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x41);
      b.i32(4);
      b.u8(0xFC);
      b.u32(10);
      b.u32(0);
      b.u32(1);  // memory.copy dstMem=0, srcMem=1
      b.u8(0x41);
      b.i32(0);
      b.u8(0x28);
      b.u32(2);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 1: memory.size 1 -> i64
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x3F);
      b.u32(1);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 2: memory.grow 1 (1n) -> i64
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x42);
      b.i64(1);
      b.u8(0x40);
      b.u32(1);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_mem64", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    if (!check("inst_mem64", inst.instantiate(m, HostImports{}, &err, verifyIR)))
      std::fprintf(stderr, "  mem64 err: %s\n", err.c_str());
    std::vector<Val> res;
    check("mem64_size1", inst.call("sz64", {}, res, &err) && res[0].u.i64 == 1);
    check("mem64_grow", inst.call("grow64", {}, res, &err) && res[0].u.i64 == 1);
    check("mem64_size2", inst.call("sz64", {}, res, &err) && res[0].u.i64 == 2);
    check("multimem_rw_copy",
          inst.call("rw64", {Val::makeI64(65536), Val::makeI32(0x13572468)}, res, &err) && res[0].u.i32 == 0x13572468);
  }

  // --- Test 11: Exception Handling (Tag section 13, try_table, throw, throw_ref) ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(3);
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7F);
    types.u32(0);  // 0: (i32)->()  [tag0]
    types.u8(0x60);
    types.u32(0);
    types.u32(0);  // 1: ()->()     [tag1]
    types.u8(0x60);
    types.u32(1);
    types.u8(0x7F);
    types.u32(1);
    types.u8(0x7F);  // 2: (i32)->i32
    mod.section(1, types);

    WasmEnc funcs;
    funcs.u32(3);
    funcs.u32(2);
    funcs.u32(2);
    funcs.u32(2);
    mod.section(3, funcs);

    // Tag section 13 (after mem 5, before global 6)
    WasmEnc tags;
    tags.u32(2);
    tags.u8(0);
    tags.u32(0);  // tag 0: (i32)
    tags.u8(0);
    tags.u32(1);  // tag 1: ()
    mod.section(13, tags);

    WasmEnc exps;
    exps.u32(3);
    exps.str("catch_tag");
    exps.u8(0);
    exps.u32(0);
    exps.str("catch_rethrow");
    exps.u8(0);
    exps.u32(1);
    exps.str("uncaught");
    exps.u8(0);
    exps.u32(2);
    mod.section(7, exps);

    WasmEnc code;
    code.u32(3);
    // fn 0: block (result i32) { try_table (catch tag0 -> 0) { if (x) throw tag0(x+10); return 5; } }
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x02);
      b.u8(0x7F);  // block (result i32) [label 0]
      b.u8(0x1F);
      b.u8(0x40);  // try_table void
      b.u32(1);
      b.u8(0x00);
      b.u32(0);
      b.u32(0);  // catch tag=0 label=0
      b.u8(0x20);
      b.u32(0);
      b.u8(0x04);
      b.u8(0x40);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x41);
      b.i32(10);
      b.u8(0x6A);
      b.u8(0x08);
      b.u32(0);
      b.u8(0x0B);
      b.u8(0x41);
      b.i32(5);
      b.u8(0x0F);
      b.u8(0x0B);  // end try_table
      b.u8(0x41);
      b.i32(0);
      b.u8(0x0B);  // end block
      b.u8(0x0B);  // end func
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 1: outer catch tag0 -> inner catch_all_ref -> throw_ref
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x02);
      b.u8(0x7F);  // outer block (result i32) [label 1 from inner]
      b.u8(0x1F);
      b.u8(0x40);
      b.u32(1);
      b.u8(0x00);
      b.u32(0);
      b.u32(0);  // outer catch tag0 -> outer block
      b.u8(0x02);
      b.u8(0x69);  // inner block (result exnref)
      b.u8(0x1F);
      b.u8(0x40);
      b.u32(1);
      b.u8(0x03);
      b.u32(0);  // inner catch_all_ref -> inner block
      b.u8(0x20);
      b.u32(0);
      b.u8(0x08);
      b.u32(0);    // throw tag0(x)
      b.u8(0x0B);  // end inner try_table
      b.u8(0xD0);
      b.u8(0x69);  // ref.null exnref
      b.u8(0x0B);  // end inner block (exnref on stack)
      b.u8(0x0A);  // throw_ref
      b.u8(0x0B);  // end outer try_table
      b.u8(0x41);
      b.i32(-1);
      b.u8(0x0B);  // end outer block
      b.u8(0x0B);  // end func
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 2: uncaught throw tag0(x)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0x08);
      b.u32(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_eh", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    if (!check("inst_eh", inst.instantiate(m, HostImports{}, &err, verifyIR)))
      std::fprintf(stderr, "  eh err: %s\n", err.c_str());
    std::vector<Val> res;
    check("eh_normal", inst.call("catch_tag", {Val::makeI32(0)}, res, &err) && res[0].u.i32 == 5);
    check("eh_catch", inst.call("catch_tag", {Val::makeI32(32)}, res, &err) && res[0].u.i32 == 42);
    check("eh_throw_ref", inst.call("catch_rethrow", {Val::makeI32(777)}, res, &err) && res[0].u.i32 == 777);
    check("eh_uncaught", !inst.call("uncaught", {Val::makeI32(123)}, res, &err) && inst.lastException() != nullptr &&
                             inst.lastException()->payload.size() == 1 && inst.lastException()->payload[0].u.i32 == 123);
  }

  // --- The older exception instructions: try, catch, catch_all, rethrow, delegate ---
  {
    // clang-format off
    /* wasm-as --enable-exception-handling --enable-multivalue:
    (module
     (tag $i (param i32)) (tag $two (param i32 f64)) (tag $none)
     (func $thrower (param $w i32) (param $v i32)
      (if (i32.eq (local.get $w) (i32.const 1)) (then (throw $i (local.get $v))))
      (if (i32.eq (local.get $w) (i32.const 2)) (then (throw $two (local.get $v) (f64.const 0.5))))
      (if (i32.eq (local.get $w) (i32.const 3)) (then (throw $none))))
     ;; the catches in order, values and the value of the body
     (func (export "pick") (param $w i32) (param $v i32) (result i32)
      (try (result i32)
       (do (call $thrower (local.get $w) (local.get $v)) (i32.const 7))
       (catch $i i32.const 100 i32.add)
       (catch $two f64.const 400 f64.mul i32.trunc_f64_s i32.add)
       (catch_all (i32.const 300))))
     ;; rethrow out of a catch inside another try
     (func (export "again") (param $w i32) (param $v i32) (result i32)
      (try (result i32)
       (do (try $l (result i32)
         (do (call $thrower (local.get $w) (local.get $v)) (i32.const 1))
         (catch_all
          (try (do (throw $i (i32.const 9))) (catch $i drop))
          (rethrow $l))))
       (catch $i i32.const 1000 i32.add)
       (catch_all (i32.const 2000))))
     ;; delegate to the outer try, past the one between
     (func (export "past") (param $w i32) (param $v i32) (result i32)
      (try $outer (result i32)
       (do (try (result i32)
         (do (try (result i32)
           (do (call $thrower (local.get $w) (local.get $v)) (i32.const 1))
           (delegate $outer)))
         (catch_all (i32.const -1))))
       (catch_all (i32.const 50))))
     ;; delegate to the caller
     (func $out (param $w i32) (param $v i32)
      (try (do (try (do (call $thrower (local.get $w) (local.get $v))) (delegate 1))) (catch_all)))
     (func (export "caller") (param $w i32) (param $v i32) (result i32)
      (try (result i32) (do (call $out (local.get $w) (local.get $v)) (i32.const 1)) (catch $i) (catch_all (i32.const 60))))
     ;; branches and returns out of body and catch, many times: the list of handlers stays right
     (func (export "loop") (param $n i32) (result i32)
      (local $k i32) (local $s i32)
      (block $done
       (loop $l
        (br_if $done (i32.ge_s (local.get $k) (local.get $n)))
        (local.set $k (i32.add (local.get $k) (i32.const 1)))
        (try
         (do (br_if $l (i32.eqz (i32.and (local.get $k) (i32.const 3))))
             (call $thrower (i32.and (local.get $k) (i32.const 1)) (local.get $k)))
         (catch $i local.get $s i32.add local.set $s br $l))
        (local.set $s (i32.add (local.get $s) (i32.const 1)))
        (br $l)))
      (local.get $s))
     (func (export "uncaught") (param $v i32) (result i32)
      (try (result i32) (do (call $thrower (i32.const 1) (local.get $v)) (i32.const 1)) (catch $two drop)))
    )
    */
    static const uint8_t bytes[] = {
        0, 97, 115, 109, 1, 0, 0, 0, 1, 29, 6, 96, 2, 127, 127, 1, 127, 96, 2, 127, 127, 0, 96, 1,
        127, 1, 127, 96, 1, 127, 0, 96, 2, 127, 124, 0, 96, 0, 0, 3, 9, 8, 1, 0, 0, 0, 1, 0,
        2, 2, 13, 7, 3, 0, 3, 0, 4, 0, 5, 7, 50, 6, 4, 112, 105, 99, 107, 0, 1, 5, 97, 103,
        97, 105, 110, 0, 2, 4, 112, 97, 115, 116, 0, 3, 6, 99, 97, 108, 108, 101, 114, 0, 5, 4, 108, 111,
        111, 112, 0, 6, 8, 117, 110, 99, 97, 117, 103, 104, 116, 0, 7, 10, 167, 2, 8, 45, 0, 32, 0, 65,
        1, 70, 4, 64, 32, 1, 8, 0, 11, 32, 0, 65, 2, 70, 4, 64, 32, 1, 68, 0, 0, 0, 0, 0,
        0, 224, 63, 8, 1, 11, 32, 0, 65, 3, 70, 4, 64, 8, 2, 11, 11, 47, 2, 1, 127, 1, 124, 6,
        127, 32, 0, 32, 1, 16, 0, 65, 7, 7, 0, 65, 228, 0, 106, 7, 1, 33, 3, 34, 2, 32, 3, 68,
        0, 0, 0, 0, 0, 0, 121, 64, 162, 170, 106, 25, 65, 172, 2, 11, 11, 39, 0, 6, 127, 6, 127, 32,
        0, 32, 1, 16, 0, 65, 1, 25, 6, 64, 65, 9, 8, 0, 7, 0, 26, 11, 9, 0, 11, 7, 0, 65,
        232, 7, 106, 25, 65, 208, 15, 11, 11, 26, 0, 6, 127, 6, 127, 6, 127, 32, 0, 32, 1, 16, 0, 65,
        1, 24, 1, 25, 65, 127, 11, 25, 65, 50, 11, 11, 16, 0, 6, 64, 6, 64, 32, 0, 32, 1, 16, 0,
        24, 1, 25, 11, 11, 18, 0, 6, 127, 32, 0, 32, 1, 16, 4, 65, 1, 7, 0, 25, 65, 60, 11, 11,
        65, 1, 2, 127, 2, 64, 3, 64, 32, 1, 32, 0, 78, 13, 1, 32, 1, 65, 1, 106, 33, 1, 6, 64,
        32, 1, 65, 3, 113, 69, 13, 1, 32, 1, 65, 1, 113, 32, 1, 16, 0, 7, 0, 32, 2, 106, 33, 2,
        12, 1, 11, 32, 2, 65, 1, 106, 33, 2, 12, 0, 11, 0, 11, 32, 2, 11, 30, 2, 2, 127, 1, 124,
        6, 127, 65, 1, 32, 0, 16, 0, 65, 1, 7, 1, 33, 3, 34, 1, 33, 2, 32, 3, 26, 32, 2, 11,
        11,
    };
    // clang-format on
    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("legacy_eh_valid", parseModule(bytes, sizeof(bytes), *m, &err) && rivr_wasm::validateModule(*m, &err));
    Instance inst;
    if (!check("legacy_eh_inst", inst.instantiate(m, HostImports{}, &err, verifyIR)))
      std::fprintf(stderr, "  legacy eh: %s\n", err.c_str());
    struct Expected {
      const char* name;
      int32_t of[4];  // by what is thrown: nothing, $i, $two, $none
    };
    for (const Expected& e : {Expected{"pick", {7, 105, 205, 300}}, Expected{"again", {1, 1005, 2000, 2000}},
                              Expected{"past", {1, 50, 50, 50}}, Expected{"caller", {1, 5, 60, 60}}})
      for (int32_t w = 0; w < 4; w++) {
        std::vector<Val> res;
        const bool ok = inst.call(e.name, {Val::makeI32(w), Val::makeI32(5)}, res, &err) && res[0].u.i32 == e.of[w];
        if (!check((std::string("legacy_eh_") + e.name).c_str(), ok))
          std::fprintf(stderr, "  %s(%d): %d, not %d: %s\n", e.name, w, res.empty() ? -1 : res[0].u.i32, e.of[w], err.c_str());
      }
    std::vector<Val> res;
    check("legacy_eh_loop", inst.call("loop", {Val::makeI32(1000)}, res, &err) && res[0].u.i32 == 250250);
    check("legacy_eh_uncaught", !inst.call("uncaught", {Val::makeI32(3)}, res, &err) && inst.lastException() &&
                                    inst.lastException()->payload[0].u.i32 == 3);
    check("legacy_eh_depth", !hasHandler());
  }

  // --- Test 12: Relaxed SIMD (0xFD 256..275) & Strict validate() ---
  {
    WasmEnc mod;
    mod.header();
    WasmEnc types;
    types.u32(1);
    types.u8(0x60);
    types.u32(3);
    types.u8(0x7D);
    types.u8(0x7D);
    types.u8(0x7D);
    types.u32(1);
    types.u8(0x7D);
    mod.section(1, types);
    WasmEnc funcs;
    funcs.u32(1);
    funcs.u32(0);
    mod.section(3, funcs);
    WasmEnc exps;
    exps.u32(1);
    exps.str("madd");
    exps.u8(0);
    exps.u32(0);
    mod.section(7, exps);
    WasmEnc code;
    code.u32(1);
    // f32x4.extract_lane 0 (f32x4.relaxed_madd(splat(a), splat(b), splat(c)))
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x20);
      b.u32(0);
      b.u8(0xFD);
      b.u32(19);
      b.u8(0x20);
      b.u32(1);
      b.u8(0xFD);
      b.u32(19);
      b.u8(0x20);
      b.u32(2);
      b.u8(0xFD);
      b.u32(19);
      b.u8(0xFD);
      b.u32(261);  // f32x4.relaxed_madd
      b.u8(0xFD);
      b.u32(31);
      b.u8(0);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("validate_rsimd", validate(mod.b.data(), mod.b.size(), &err));
    check("parse_rsimd", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    if (!check("inst_rsimd", inst.instantiate(m, HostImports{}, &err, verifyIR)))
      std::fprintf(stderr, "  rsimd err: %s\n", err.c_str());
    std::vector<Val> res;
    check("rsimd_madd", inst.call("madd", {Val::makeF32(3.0f), Val::makeF32(4.0f), Val::makeF32(5.0f)}, res, &err) &&
                            res[0].u.f32 == 17.0f);

    // Strict validate() must reject out-of-range local.get 99
    WasmEnc bad;
    bad.header();
    WasmEnc bt;
    bt.u32(1);
    bt.u8(0x60);
    bt.u32(0);
    bt.u32(1);
    bt.u8(0x7F);
    bad.section(1, bt);
    WasmEnc bf;
    bf.u32(1);
    bf.u32(0);
    bad.section(3, bf);
    WasmEnc bc;
    bc.u32(1);
    WasmEnc bb;
    bb.u32(0);
    bb.u8(0x20);
    bb.u32(99);
    bb.u8(0x0B);
    bc.u32((uint32_t)bb.b.size());
    bc.b.insert(bc.b.end(), bb.b.begin(), bb.b.end());
    bad.section(10, bc);
    check("validate_bad_local", !validate(bad.b.data(), bad.b.size(), &err));
  }

  // --- Test 13: Little-endian linear memory, float/SIMD lanes & atomic RMW cross-byte carry ---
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
    types.u32(0);
    types.u32(1);
    types.u8(0x7E);  // 1: () -> i64
    types.u8(0x60);
    types.u32(0);
    types.u32(1);
    types.u8(0x7D);  // 2: () -> f32
    types.u8(0x60);
    types.u32(0);
    types.u32(1);
    types.u8(0x7C);  // 3: () -> f64
    mod.section(1, types);

    WasmEnc funcs;
    funcs.u32(7);
    funcs.u32(0);
    funcs.u32(1);
    funcs.u32(2);
    funcs.u32(3);
    funcs.u32(0);
    funcs.u32(0);
    funcs.u32(1);
    mod.section(3, funcs);

    WasmEnc mems;
    mems.u32(1);
    mems.u8(0);
    mems.u32(1);
    mod.section(5, mems);

    WasmEnc exps;
    exps.u32(7);
    exps.str("le_i32");
    exps.u8(0);
    exps.u32(0);
    exps.str("le_i64");
    exps.u8(0);
    exps.u32(1);
    exps.str("le_f32");
    exps.u8(0);
    exps.u32(2);
    exps.str("le_f64");
    exps.u8(0);
    exps.u32(3);
    exps.str("le_simd");
    exps.u8(0);
    exps.u32(4);
    exps.str("le_atomic");
    exps.u8(0);
    exps.u32(5);
    exps.str("le_atomic64");
    exps.u8(0);
    exps.u32(6);
    mod.section(7, exps);

    WasmEnc code;
    code.u32(7);
    // fn 0: i32.store(0, 0x12345678); return b0 | (b1<<8) | (b2<<16) | (b3<<24) via i32.load8_u + i32.load16_u
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(0);
      b.u8(0x41);
      b.i32(0x12345678);
      b.u8(0x36);
      b.u32(2);
      b.u32(0);  // i32.store(0, 0x12345678) -> bytes 78 56 34 12
      b.u8(0x41);
      b.i32(0);
      b.u8(0x2D);
      b.u32(0);
      b.u32(0);  // byte[0] = 0x78
      b.u8(0x41);
      b.i32(0);
      b.u8(0x2F);
      b.u32(1);
      b.u32(2);  // i32.load16_u(2) = 0x1234
      b.u8(0x41);
      b.i32(8);
      b.u8(0x74);  // << 8 -> 0x123400
      b.u8(0x72);  // | -> 0x123478
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 1: i64.store(8, 0x0102030405060708); return (i64.load(8) ^ (i64.load8_u(8) << 56))
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(8);
      b.u8(0x42);
      b.i64(0x0102030405060708LL);
      b.u8(0x37);
      b.u32(3);
      b.u32(0);
      b.u8(0x41);
      b.i32(8);
      b.u8(0x29);
      b.u32(3);
      b.u32(0);  // i64.load(8)
      b.u8(0x41);
      b.i32(8);
      b.u8(0x31);
      b.u32(0);
      b.u32(0);  // i64.load8_u(8) = 0x08
      b.u8(0x42);
      b.i64(56);
      b.u8(0x86);  // i64.shl
      b.u8(0x85);  // i64.xor -> 0x0902030405060708
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 2: f32.store(16, 1.5f) (0x3FC00000 LE: 00 00 C0 3F); load byte[3]==0x3F ? f32.load(16) : 0.0f
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(16);
      b.u8(0x43);
      uint8_t fb[4];
      writeLeF32(fb, 1.5f);
      for (int k = 0; k < 4; k++)
        b.u8(fb[k]);
      b.u8(0x38);
      b.u32(2);
      b.u32(0);
      b.u8(0x41);
      b.i32(16);
      b.u8(0x2A);
      b.u32(2);
      b.u32(0);  // f32.load(16)
      b.u8(0x43);
      b.u8(0);
      b.u8(0);
      b.u8(0);
      b.u8(0);  // 0.0f
      b.u8(0x41);
      b.i32(19);
      b.u8(0x2D);
      b.u32(0);
      b.u32(0);  // byte[19]
      b.u8(0x41);
      b.i32(0x3F);
      b.u8(0x46);  // == 0x3F
      b.u8(0x1B);  // select
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 3: f64.store(24, -2.5) (0xC004000000000000 LE: 00..00 04 C0); check byte[31]==0xC0 -> f64.load(24)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(24);
      b.u8(0x44);
      b.f64(-2.5);
      b.u8(0x39);
      b.u32(3);
      b.u32(0);
      b.u8(0x41);
      b.i32(24);
      b.u8(0x2B);
      b.u32(3);
      b.u32(0);
      b.u8(0x44);
      b.f64(0.0);
      b.u8(0x41);
      b.i32(31);
      b.u8(0x2D);
      b.u32(0);
      b.u32(0);
      b.u8(0x41);
      b.i32(0xC0);
      b.u8(0x46);
      b.u8(0x1B);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 4: v128.store(32, i32x4.splat(0x01020304)); check byte[32]==4 and i32x4.extract_lane(1) after replace_lane(1, 0x0A0B0C0D)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(32);
      b.u8(0x41);
      b.i32(0x01020304);
      b.u8(0xFD);
      b.u32(17);  // i32x4.splat
      b.u8(0x41);
      b.i32(0x0A0B0C0D);
      b.u8(0xFD);
      b.u32(28);
      b.u8(1);  // i32x4.replace_lane 1
      b.u8(0xFD);
      b.u32(11);
      b.u32(4);
      b.u32(0);  // v128.store(32)
      b.u8(0x41);
      b.i32(32);
      b.u8(0xFD);
      b.u32(0);
      b.u32(4);
      b.u32(0);  // v128.load(32)
      b.u8(0xFD);
      b.u32(27);
      b.u8(1);  // i32x4.extract_lane 1 == 0x0A0B0C0D
      b.u8(0x41);
      b.i32(32);
      b.u8(0x2D);
      b.u32(0);
      b.u32(0);    // byte[32] == 0x04
      b.u8(0x6A);  // + -> 0x0A0B0C11
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 5: i32.atomic.store(64, 0xFF); old = i32.atomic.rmw.add(64, 1); return old + i32.atomic.load(64) (0xFF + 0x100 = 511)
    {
      WasmEnc b;
      b.u32(0);
      b.u8(0x41);
      b.i32(64);
      b.u8(0x41);
      b.i32(0xFF);
      b.u8(0xFE);
      b.u32(0x17);
      b.u32(2);
      b.u32(0);
      b.u8(0x41);
      b.i32(64);
      b.u8(0x41);
      b.i32(1);
      b.u8(0xFE);
      b.u32(0x1E);
      b.u32(2);
      b.u32(0);
      b.u8(0x41);
      b.i32(64);
      b.u8(0xFE);
      b.u32(0x10);
      b.u32(2);
      b.u32(0);
      b.u8(0x6A);
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    // fn 6: 64-bit atomic store/rmw.add/xor/cmpxchg/load preserving upper 32 bits
    {
      WasmEnc b;
      b.u32(0);
      // i64.atomic.store(72, 0x01020304050607FF)
      b.u8(0x41);
      b.i32(72);
      b.u8(0x42);
      b.i64(0x01020304050607FFLL);
      b.u8(0xFE);
      b.u32(0x18);
      b.u32(3);
      b.u32(0);
      // old = i64.atomic.rmw.add(72, 1) -> 0x01020304050607FF, mem=0x0102030405060800
      b.u8(0x41);
      b.i32(72);
      b.u8(0x42);
      b.i64(1);
      b.u8(0xFE);
      b.u32(0x1F);
      b.u32(3);
      b.u32(0);
      // prev = i64.atomic.rmw.cmpxchg(72, 0x0102030405060800, 0x1122334455667788) -> 0x0102030405060800
      b.u8(0x41);
      b.i32(72);
      b.u8(0x42);
      b.i64(0x0102030405060800LL);
      b.u8(0x42);
      b.i64(0x1122334455667788LL);
      b.u8(0xFE);
      b.u32(0x49);
      b.u32(3);
      b.u32(0);
      b.u8(0x85);  // xor -> 0x0000000000000FFF
      // i64.atomic.load(72) -> 0x1122334455667788
      b.u8(0x41);
      b.i32(72);
      b.u8(0xFE);
      b.u32(0x11);
      b.u32(3);
      b.u32(0);
      b.u8(0x7C);  // add -> 0x1122334455668787
      b.u8(0x0B);
      code.u32((uint32_t)b.b.size());
      code.b.insert(code.b.end(), b.b.begin(), b.b.end());
    }
    mod.section(10, code);

    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_le", parseModule(mod.b.data(), mod.b.size(), *m, &err));
    Instance inst;
    if (!check("inst_le", inst.instantiate(m, HostImports{}, &err, verifyIR)))
      std::fprintf(stderr, "  le err: %s\n", err.c_str());
    std::vector<Val> res;
    check("le_i32", inst.call("le_i32", {}, res, &err) && res[0].u.i32 == 0x123478);
    check("le_i64", inst.call("le_i64", {}, res, &err) && res[0].u.i64 == 0x0902030405060708LL);
    check("le_f32", inst.call("le_f32", {}, res, &err) && res[0].u.f32 == 1.5f);
    check("le_f64", inst.call("le_f64", {}, res, &err) && res[0].u.f64 == -2.5);
    check("le_simd", inst.call("le_simd", {}, res, &err) && res[0].u.i32 == 0x0A0B0C11);
    check("le_atomic", inst.call("le_atomic", {}, res, &err) && res[0].u.i32 == 511);
    check("le_atomic64", inst.call("le_atomic64", {}, res, &err) && res[0].u.i64 == 0x1122334455668787LL);
  }

  // A host that is asked from time to time ends loops and calls without end
  {
    // wasm-as of: spin, loop without end; tail, return_call of itself; ping, of each other; fib; nest, count: short and
    // long loops that end
    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_poll", parseModule(kPoll, sizeof kPoll, *m, &err) && validateModule(*m, &err));
    int polls = 0, endAt = 0;
    HostImports hi;
    hi.poll = [&] { return ++polls == endAt; };
    Instance inst;
    if (!check("inst_poll", inst.instantiate(m, hi, &err, verifyIR)))
      std::fprintf(stderr, "  poll err: %s\n", err.c_str());
    std::vector<Val> res;
    check("poll_nest", inst.call("nest", {Val::makeI32(3)}, res, &err) && res[0].u.i32 == 1025625);
    check("poll_count", inst.call("count", {Val::makeI32(3000000)}, res, &err) && res[0].u.i32 == 1083974304);
    check("poll_fib", inst.call("fib", {Val::makeI32(20)}, res, &err) && res[0].u.i32 == 6765);
    auto ends = [&](const char* name, int32_t arg) {
      std::vector<Val> args;
      if (std::strcmp(name, "spin"))
        args.push_back(Val::makeI32(arg));
      polls = 0, endAt = 5;
      const bool isEnded = !inst.call(name, args, res, &err) && err.find("ended by the host") != std::string::npos;
      endAt = 0;
      return isEnded && polls == 5;
    };
    check("poll_ends_loop", ends("spin", 0));
    check("poll_ends_tail", ends("tail", 0));
    check("poll_ends_ping", ends("ping", 0));
    check("poll_ends_fib", ends("fib", 60));
    check("poll_ends_nest", ends("nest", 2000000000));  // no single run of a loop inside gets far
    check("poll_again", inst.call("fib", {Val::makeI32(20)}, res, &err) && res[0].u.i32 == 6765);
  }
  // Counted loops, for (i = a; i rel b; i += step), with the test at the end and at the start: the same rounds as here, and
  // those without end still stop
  {
    static const int32_t kSteps[] = {1, -1, 4, -4, 12};
    static const uint32_t kStarts[] = {0, 5, 0x7FFFFFF4u, 0xFFFFFFF0u},
                          kBounds[] = {0, 1, 64, 0x80000010u, 0xFFFFFFFFu};
    static const uint8_t kOps[] = {0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F};  // ne, lt_s, lt_u .. ge_u
    WasmEnc mod, types, funcs, exps, code;
    mod.header();
    types.u32(1);
    for (uint8_t b : {0x60, 2, 0x7F, 0x7F, 1, 0x7F})
      types.u8(b);
    mod.section(1, types);
    const uint32_t count = sizeof kOps * (sizeof kSteps / 4) * 2;
    funcs.u32(count), exps.u32(count), code.u32(count);
    uint32_t n = 0;
    for (uint8_t op : kOps)
      for (int32_t step : kSteps)
        for (const bool atStart : {false, true}) {
          funcs.u32(0);
          exps.str(("f" + std::to_string(n)).c_str()), exps.u8(0), exps.u32(n++);
          WasmEnc b;
          auto add = [&](std::initializer_list<int> bytes) {
            for (int x : bytes)
              b.u8((uint8_t)x);
          };
          add({1, 1, 0x7F, 0x02, 0x40, 0x03, 0x40});  // a local, block, loop
          if (atStart)
            add({0x20, 0, 0x20, 1, op, 0x45, 0x0D, 1});
          add({0x20, 2, 0x41, 3, 0x6C, 0x20, 0, 0x6A, 0x21, 2, 0x20, 0, 0x41});  // sum = sum * 3 + i
          b.i32(step);
          add({0x6A, 0x21, 0});
          if (atStart)
            add({0x0C, 0});
          else
            add({0x20, 0, 0x20, 1, op, 0x0D, 0});
          add({0x0B, 0x0B, 0x20, 2, 0x0B});
          code.u32((uint32_t)b.b.size());
          code.b.insert(code.b.end(), b.b.begin(), b.b.end());
        }
    mod.section(3, funcs), mod.section(7, exps), mod.section(10, code);
    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_counted", parseModule(mod.b.data(), mod.b.size(), *m, &err) && validateModule(*m, &err));
    bool isEnding = false;
    HostImports hi;
    hi.poll = [&] { return isEnding; };
    Instance inst;
    check("inst_counted", inst.instantiate(m, hi, &err, verifyIR));
    auto goesOn = [](uint8_t op, uint32_t a, uint32_t b) {
      if (op == 0x47)
        return a != b;
      if (!(op & 1))
        a ^= 0x80000000u, b ^= 0x80000000u;
      const int kind = (op - 0x48) / 2;
      return kind == 0 ? a < b : kind == 1 ? a > b : kind == 2 ? a <= b : a >= b;
    };
    uint32_t wrong = 0, ended = 0, done = 0;
    for (uint32_t k = 0; k < n; k++)
      for (uint32_t a : kStarts)
        for (uint32_t b : kBounds) {
          const uint8_t op = kOps[k / (sizeof kSteps / 4 * 2)];
          const int32_t step = kSteps[k / 2 % (sizeof kSteps / 4)];
          uint32_t i = a, sum = 0, rounds = 0;
          for (bool on = k % 2 ? goesOn(op, i, b) : true; on && rounds < 1000; rounds++) {
            sum = sum * 3 + i;
            i += (uint32_t)step;
            on = goesOn(op, i, b);
          }
          isEnding = rounds == 1000;  // the others have at least 2^26 rounds
          std::vector<Val> res;
          const bool ok = inst.call("f" + std::to_string(k), {Val::makeI32((int32_t)a), Val::makeI32((int32_t)b)}, res, &err);
          const bool isRight = isEnding ? !ok && err.find("ended by the host") != std::string::npos : ok && (uint32_t)res[0].u.i32 == sum;
          (isEnding ? ended : done)++;
          if (!isRight && !wrong++)
            std::fprintf(stderr, "  op %x step %d at start %u: from %u to %u\n", op, step, k % 2, a, b);
        }
    check("counted_rounds", !wrong && ended > 300 && done > 600);
  }

  // Functions called often are compiled again: with the same results, and no matter how the calls come
  {
    // run: a loop with calls through a table, of functions with many parameters or results, and of two that call each other
    auto m = std::make_shared<rivr_wasm::Module>();
    std::string err;
    check("parse_hot", parseModule(kHot, sizeof kHot, *m, &err) && validateModule(*m, &err));
    Instance inst;
    check("inst_hot", inst.instantiate(m, HostImports{}, &err, verifyIR));
    size_t compiled = 0;
    inst.compiled = [&](double) { compiled++; };
    std::vector<Val> res;
    check("hot_fib", inst.call("fib", {Val::makeI32(27)}, res, &err) && res[0].u.i32 == 196418 && compiled == 2);
    compiled = 0;
    check("hot_run", inst.call("run", {Val::makeI32(200000)}, res, &err) && res[0].u.f64 == 219902344649531230);
    if (!check("hot_again", compiled == 11))  // each twice, but odd, as even has a copy of it then
      std::fprintf(stderr, "  compiled %zu\n", compiled);
  }
  // Loops of a single call change to optimized code while they run, with the values of the locals
  {
    // nest: a loop in another, in the else part of an if, with locals of all types; inner: a long inner loop, two results;
    // values: a loop while there is another value on the stack, which is optimized at once; none: a short loop
    // caught: a handler in the loop, and a function that throws; held: a loop in the block of a handler, optimized at once
    for (const bool isPolled : {false, true}) {
      auto m = std::make_shared<rivr_wasm::Module>();
      std::string err;
      check("parse_loops", parseModule(kLoops, sizeof kLoops, *m, &err) && validateModule(*m, &err));
      HostImports hi;
      if (isPolled)
        hi.poll = [] { return false; };
      Instance inst;
      check("inst_loops", inst.instantiate(m, hi, &err, verifyIR));
      size_t compiled = 0;
      inst.compiled = [&](double) { compiled++; };
      std::vector<Val> res;
      auto isRight = [&](const char* name, size_t codes) {
        if (!check(name, compiled == codes))
          std::fprintf(stderr, "  compiled %zu, polled %d\n", compiled, (int)isPolled);
        compiled = 0;
      };
      check("loop_short", inst.call("nest", {Val::makeI32(3), Val::makeF64(1)}, res, &err) && res[0].u.f64 == -957765233);
      isRight("loop_short_codes", 1);
      check("loop_nest", inst.call("nest", {Val::makeI32(2000), Val::makeF64(1.25)}, res, &err) && res[0].u.f64 == 323316803.25);
      isRight("loop_nest_codes", 1);
      check("loop_inner", inst.call("inner", {Val::makeI32(900000)}, res, &err) && res[0].u.i32 == 2093588304 &&
                              res[1].u.i64 == 900000);
      isRight("loop_inner_codes", 2);
      check("loop_values", inst.call("values", {Val::makeI32(100000)}, res, &err) && res[0].u.i32 == 300011);
      isRight("loop_values_codes", 1);
      check("loop_none", inst.call("none", {Val::makeI32(10)}, res, &err));
      isRight("loop_none_codes", 1);
      check("loop_caught", inst.call("caught", {Val::makeI32(100000)}, res, &err) && res[0].u.i32 == 714349999);
      isRight("loop_caught_codes", 3);
      check("loop_held", inst.call("held", {Val::makeI32(100000)}, res, &err) && res[0].u.i32 == 800000);
      isRight("loop_held_codes", 1);
    }
  }
  testHelpers(check, verifyIR);
  return report();
}

static int runBench(const HostImports& imports) {
  using clk = std::chrono::steady_clock;
  auto msSince = [](clk::time_point t0) {
    return std::chrono::duration<double, std::milli>(clk::now() - t0).count();
  };

  WasmEnc mod;
  mod.header();
  WasmEnc types;
  types.u32(3);
  types.u8(0x60);
  types.u32(1);
  types.u8(0x7F);
  types.u32(1);
  types.u8(0x7F);  // 0: (i32)->i32
  types.u8(0x60);
  types.u32(2);
  types.u8(0x7E);
  types.u8(0x7E);
  types.u32(1);
  types.u8(0x7E);  // 1: (i64,i64)->i64
  types.u8(0x60);
  types.u32(1);
  types.u8(0x7F);
  types.u32(1);
  types.u8(0x7D);  // 2: (i32)->f32
  mod.section(1, types);

  WasmEnc funcs;
  funcs.u32(3);
  funcs.u32(0);
  funcs.u32(1);
  funcs.u32(2);
  mod.section(3, funcs);

  WasmEnc mems;
  mems.u32(1);
  mems.u8(0);
  mems.u32(8);  // 512 KiB
  mod.section(5, mems);

  WasmEnc exps;
  exps.u32(3);
  exps.str("fib");
  exps.u8(0);
  exps.u32(0);
  exps.str("sum_tail");
  exps.u8(0);
  exps.u32(1);
  exps.str("simd_dot");
  exps.u8(0);
  exps.u32(2);
  mod.section(7, exps);

  WasmEnc code;
  code.u32(3);
  // fn 0: fib(n)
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
  // fn 1: sum_tail(n, acc)
  {
    WasmEnc b;
    b.u32(0);
    b.u8(0x20);
    b.u32(0);
    b.u8(0x50);
    b.u8(0x04);
    b.u8(0x40);
    b.u8(0x20);
    b.u32(1);
    b.u8(0x0F);
    b.u8(0x0B);
    b.u8(0x20);
    b.u32(0);
    b.u8(0x42);
    b.i64(1);
    b.u8(0x7D);
    b.u8(0x20);
    b.u32(1);
    b.u8(0x20);
    b.u32(0);
    b.u8(0x7C);
    b.u8(0x12);
    b.u32(1);
    b.u8(0x0B);
    code.u32((uint32_t)b.b.size());
    code.b.insert(code.b.end(), b.b.begin(), b.b.end());
  }
  // fn 2: simd_dot(iters): dot product of 16384 f32x4 vectors (65536 floats) * iters
  {
    WasmEnc b;
    b.u32(2);
    b.u32(2);
    b.u8(0x7F);
    b.u32(1);
    b.u8(0x7B);  // local 1=iter, 2=off, 3=acc(v128)
    b.u8(0x02);
    b.u8(0x40);
    b.u8(0x03);
    b.u8(0x40);  // outer iter loop
    b.u8(0x20);
    b.u32(1);
    b.u8(0x20);
    b.u32(0);
    b.u8(0x4E);
    b.u8(0x0D);
    b.u32(1);
    b.u8(0x41);
    b.i32(0);
    b.u8(0x21);
    b.u32(2);  // off = 0
    b.u8(0x02);
    b.u8(0x40);
    b.u8(0x03);
    b.u8(0x40);  // inner loop: off < 262144 (65536 * 4)
    b.u8(0x20);
    b.u32(2);
    b.u8(0x41);
    b.i32(262144);
    b.u8(0x4E);
    b.u8(0x0D);
    b.u32(1);
    b.u8(0x20);
    b.u32(2);
    b.u8(0xFD);
    b.u32(0);
    b.u32(4);
    b.u32(0);  // v128.load(off)
    b.u8(0x20);
    b.u32(2);
    b.u8(0xFD);
    b.u32(0);
    b.u32(4);
    b.u32(262144);  // v128.load(off+262144)
    b.u8(0x20);
    b.u32(3);  // acc
    b.u8(0xFD);
    b.u32(261);  // f32x4.relaxed_madd
    b.u8(0x21);
    b.u32(3);
    b.u8(0x20);
    b.u32(2);
    b.u8(0x41);
    b.i32(16);
    b.u8(0x6A);
    b.u8(0x21);
    b.u32(2);
    b.u8(0x0C);
    b.u32(0);
    b.u8(0x0B);
    b.u8(0x0B);
    b.u8(0x20);
    b.u32(1);
    b.u8(0x41);
    b.i32(1);
    b.u8(0x6A);
    b.u8(0x21);
    b.u32(1);
    b.u8(0x0C);
    b.u32(0);
    b.u8(0x0B);
    b.u8(0x0B);
    b.u8(0x20);
    b.u32(3);
    b.u8(0xFD);
    b.u32(31);
    b.u8(0);
    b.u8(0x0B);
    code.u32((uint32_t)b.b.size());
    code.b.insert(code.b.end(), b.b.begin(), b.b.end());
  }
  mod.section(10, code);

  auto m = std::make_shared<rivr_wasm::Module>();
  std::string err;
  auto tc0 = clk::now();
  if (!parseModule(mod.b.data(), mod.b.size(), *m, &err))
    return 1;
  Instance inst;
  if (!inst.instantiate(m, imports, &err, false)) {
    std::fprintf(stderr, "bench instantiate error: %s\n", err.c_str());
    return 1;
  }
  double compMs = msSince(tc0);
  auto mem = inst.memory(0);
  for (int i = 0; i < 65536; i++) {
    writeLeF32(mem->data() + (size_t)i * 4, 1.0f);
    writeLeF32(mem->data() + (size_t)(65536 + i) * 4, 0.5f);
  }

  std::vector<Val> res;
  std::printf("rivr wasmjit (compile=%.2f ms)\n", compMs);
  auto t0 = clk::now();
  inst.call("fib", {Val::makeI32(35)}, res, &err);
  std::printf("  fib(35)                 %7.2f ms  res=%d\n", msSince(t0), res[0].u.i32);
  t0 = clk::now();
  inst.call("sum_tail", {Val::makeI64(50000000), Val::makeI64(0)}, res, &err);
  std::printf("  sum_tail(50M)           %7.2f ms  res=%lld\n", msSince(t0), (long long)res[0].u.i64);
  t0 = clk::now();
  inst.call("simd_dot", {Val::makeI32(200)}, res, &err);
  std::printf("  f32x4 dot(65536 x 200)  %7.2f ms  res=%.1f\n", msSince(t0), (double)res[0].u.f32);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  bool test = false, helpersOnly = false, bench = false, verifyIR = false, verbose = false;
  rivr_wasm::HostImports imports;
  rivr_wasm::SpecOptions spec;
  bool isSpec = false, bothTiers = true;
  std::vector<std::string> specFiles;
  const char* file = nullptr;
  const char* exportName = nullptr;
  std::vector<rivr_wasm::Val> args;
  for (int i = 1; i < argc; i++)
    if (std::strcmp(argv[i], "--test") == 0)
      test = true;
    else if (std::strcmp(argv[i], "--test-helpers") == 0)  // the part with compiler threads, for ThreadSanitizer
      test = helpersOnly = true;
    else if (std::strcmp(argv[i], "--bench") == 0)
      bench = true;
    else if (std::strcmp(argv[i], "--verify-ir") == 0)
      verifyIR = true;
    else if (std::strcmp(argv[i], "--poll") == 0)
      imports.poll = [] { return false; };
    else if (std::strcmp(argv[i], "--verbose") == 0)
      verbose = true;
    else if (std::strcmp(argv[i], "--spec") == 0)
      isSpec = true;
    else if (std::strncmp(argv[i], "--tier=", 7) == 0) {
      bothTiers = false;
      spec.tier = !std::strcmp(argv[i] + 7, "first") ? rivr_wasm::Tier::First : !std::strcmp(argv[i] + 7, "quick") ? rivr_wasm::Tier::Quick : !std::strcmp(argv[i] + 7, "optimized") ? rivr_wasm::Tier::Optimized : rivr_wasm::Tier::Both;
    } else if (std::strncmp(argv[i], "--jobs=", 7) == 0)
      spec.jobs = std::max(1, std::atoi(argv[i] + 7));
    else if (std::strncmp(argv[i], "--seconds=", 10) == 0)
      spec.seconds = std::atof(argv[i] + 10);
    else if (isSpec)
      specFiles.push_back(argv[i]);
    else if (!file)
      file = argv[i];
    else if (!exportName)
      exportName = argv[i];
    else
      args.push_back(rivr_wasm::Val::makeI32((int32_t)std::strtol(argv[i], nullptr, 0)));
  if (isSpec) {
    spec.verifyIR = verifyIR;
    spec.verbose = verbose;
    return rivr_wasm::runSpec(specFiles, spec, bothTiers);
  }
  if (test)
    return runTests(verifyIR, helpersOnly);
  if (bench)
    return runBench(imports);
  if (!file) {
    std::fprintf(stderr,
                 "usage: wasmjit [--test] [--test-helpers] [--bench] [--verify-ir] [--poll] [--verbose] "
                 "[--spec [--tier=quick|optimized|both] [--jobs=N] [--seconds=N] <file.wast or folder>...] "
                 "[file.wasm [export [i32-args...]]]\n");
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
  if (!rivr_wasm::parseModule(bytes.data(), bytes.size(), *mod, &err) || !rivr_wasm::validateModule(*mod, &err)) {
    std::fprintf(stderr, "parse error: %s\n", err.c_str());
    return 1;
  }
  rivr_wasm::Instance inst;
  if (!inst.instantiate(mod, imports, &err, verifyIR)) {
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
