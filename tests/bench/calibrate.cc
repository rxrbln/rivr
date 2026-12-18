// rivr - check CPU model costs with dependent chains and independent streams
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/cpu.h"
#include <cinttypes>
#if defined(__linux__) && (defined(__aarch64__) || defined(__x86_64__) || \
                           (defined(__riscv) && __riscv_xlen == 64 && __riscv_flen >= 64 && defined(__riscv_mul)))
#define NATIVE_PROBES
#include <linux/perf_event.h>
#include <sched.h>
#include <sys/auxv.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace {
constexpr u32 iterations = 1 << 17, ops = 64, windows = 7, noisePercent = 5;
static_assert(windows % 2 == 1);

enum Isa {
  Base,
  SSSE3,
  AVX,
  AVX2,
  FMA,
  AVX512,
  SVE,
  RVV,
};
constexpr const char* names[] = {"base", "ssse3", "avx", "avx2", "fma", "avx512", "sve", "rvv"};
static_assert(countof(names) == RVV + 1);

struct Probe {
  const char* name;
  OpClass cls;
  u32 bytes;
  bool chain;
  void (*run)(u32);
  Isa isa = Base;
  Vec<u64> cycles{};
};

#ifdef NATIVE_PROBES
constexpr u32 streams = 8;
static_assert(ops % streams == 0);

uintptr_t* data;
#endif

#if defined(NATIVE_PROBES) && defined(__aarch64__)
// The label distance checks the denominator against the actual instruction count.
#define BODY(body) [](u32 n) {                                                                                                \
  __asm__ volatile("mov x0, #5\nmov x7, %[base]\nmov x8, #3\nmov x9, #5\n"                                                    \
                   "fmov v0.2d, #1.0\nfmov v16.2d, #1.0\nfmov v17.2d, #2.0\nmovi v18.16b, #3\n" SETUP ".balign 64\n1:\n" body \
                   ".if (.-1b) != 4 * %c[count]\n.error \"incorrect probe length\"\n.endif\n"                                 \
                   "subs %w[n], %w[n], #1\nb.ne 1b\n"                                                                         \
                   : [n] "+&r"(n)                                                                                             \
                   : [base] "r"(data), [count] "i"(ops), [groups] "i"(ops / streams)                                          \
                   : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9",                                              \
                     "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v16", "v17", "v18", "p0", "memory", "cc");              \
}
#else
#define BODY(body) nullptr
#endif
#define SETUP ""
#define CHAIN(op) true, BODY(".rept %c[count]\n" op "\n.endr\n")
#define GROUP(regs, op) false, BODY(".rept %c[groups]\n.irp r," regs "\n" op "\n.endr\n.endr\n")
#define STREAM(op) GROUP("0,1,2,3,4,5,6,7", op)

#define PAIR(name, cls, isa, chain, stream) \
  {name, cls, 0, CHAIN(chain), isa}, { name, cls, 0, stream, isa }
#define VSTREAM(op) GROUP("0.4s,1.4s,2.4s,3.4s,4.4s,5.4s,6.4s,7.4s", op)

// Operation classes as in ARM::schedInfo. The multiply chain stays finite.
Probe arm64[] = {
    {"add", OC_ALU, 0, CHAIN("add x0, x0, x8")},
    {"add", OC_ALU, 0, STREAM("add x\\r, x8, x9")},
    {"mul.w", OC_MUL, 0, CHAIN("mul w0, w0, w8")},
    {"mul.w", OC_MUL, 0, STREAM("mul w\\r, w8, w9")},
    {"mul.x", OC_MUL64, 0, CHAIN("mul x0, x0, x8")},
    {"mul.x", OC_MUL64, 0, STREAM("mul x\\r, x8, x9")},
    {"fadd.d", OC_FADD, 0, CHAIN("fadd d0, d0, d16")},
    {"fadd.d", OC_FADD, 0, STREAM("fadd d\\r, d16, d17")},
    {"fmul.d", OC_FMUL, 0, CHAIN("fmul d0, d0, d16")},
    {"fmul.d", OC_FMUL, 0, STREAM("fmul d\\r, d16, d17")},
    {"fmadd.acc", OC_FMUL, 0, CHAIN("fmadd d0, d16, d17, d0")},
    {"fmadd.d", OC_FMUL, 0, STREAM("fmadd d\\r, d16, d17, d16")},
    {"fcvt.sd.ds", OC_FADD, 0, true, BODY(".rept %c[count]/2\nfcvt s0, d0\nfcvt d0, s0\n.endr\n")},
    {"fcvt.sd", OC_FADD, 0, STREAM("fcvt s\\r, d16")},
    {"add.4s", OC_VALU, 0, CHAIN("add v0.4s, v0.4s, v18.4s")},
    {"add.4s", OC_VALU, 0, VSTREAM("add v\\r, v18.4s, v18.4s")},
    {"mul.4s", OC_VMUL, 0, CHAIN("mul v0.4s, v0.4s, v18.4s")},
    {"mul.4s", OC_VMUL, 0, VSTREAM("mul v\\r, v18.4s, v18.4s")},
    {"ldr.x", OC_LOAD, 8, CHAIN("ldr x7, [x7]")},
    {"ldr.x", OC_LOAD, 8, STREAM("ldr x\\r, [%[base], #(8*\\r)]")},
    {"ldr.q", OC_FLOAD, 16, STREAM("ldr q\\r, [%[base], #(16*\\r)]")},
    {"str.q", OC_STORE, 16, STREAM("str q16, [%[base], #(16*\\r)]")},
    PAIR("zip1.4s", OC_VALU, Base, "zip1 v0.4s, v0.4s, v18.4s", VSTREAM("zip1 v\\r, v18.4s, v18.4s")),
    PAIR("uaddl.4h", OC_VALU, Base, "uaddl v0.4s, v0.4h, v18.4h", VSTREAM("uaddl v\\r, v18.4h, v18.4h")),
    PAIR("umull.4h", OC_VMUL, Base, "umull v0.4s, v0.4h, v18.4h", VSTREAM("umull v\\r, v18.4h, v18.4h")),
    PAIR("addv.4s", OC_VALU, Base, "addv s0, v0.4s", STREAM("addv s\\r, v18.4s")),
    PAIR("uaddlv.8h", OC_VALU, Base, "uaddlv s0, v0.8h", STREAM("uaddlv s\\r, v18.8h")),
#undef SETUP
#define SETUP "fmov v16.4s, #1.0\nfmov v17.4s, #2.0\nmovi v18.16b, #0\n" \
              ".irp r,0.4s,1.4s,2.4s,3.4s,4.4s,5.4s,6.4s,7.4s\nfmov v\\r, #1.0\n.endr\n"
    PAIR("fadd.4s", OC_VFP, Base, "fadd v0.4s, v0.4s, v16.4s", VSTREAM("fadd v\\r, v16.4s, v17.4s")),
    PAIR("fmul.4s", OC_VFP, Base, "fmul v0.4s, v0.4s, v16.4s", VSTREAM("fmul v\\r, v16.4s, v17.4s")),
    PAIR("fmla.4s", OC_VFP, Base, "fmla v0.4s, v16.4s, v17.4s", VSTREAM("fmla v\\r, v16.4s, v17.4s")),
    PAIR("faddp.4s", OC_VFP, Base, "faddp v0.4s, v0.4s, v18.4s", VSTREAM("faddp v\\r, v16.4s, v17.4s")),
#undef SETUP
#define SETUP ".arch_extension sve\nptrue p0.s\nfmov z16.s, #1.0\nfmov z17.s, #2.0\nmov z18.s, #3\n" \
              ".irp r,0.s,1.s,2.s,3.s,4.s,5.s,6.s,7.s\nfmov z\\r, #1.0\n.endr\n"
#define ZSTREAM(op) GROUP("0.s,1.s,2.s,3.s,4.s,5.s,6.s,7.s", op)
    PAIR("sve.add", OC_VALU, SVE, "add z0.s, z0.s, z16.s", ZSTREAM("add z\\r, z16.s, z17.s")),
    PAIR("sve.mul", OC_VMUL, SVE, "mul z0.s, p0/m, z0.s, z18.s", ZSTREAM("mul z\\r, p0/m, z\\r, z18.s")),
    PAIR("sve.fadd", OC_VFP, SVE, "fadd z0.s, z0.s, z16.s", ZSTREAM("fadd z\\r, z16.s, z17.s")),
    PAIR("sve.fmul", OC_VFP, SVE, "fmul z0.s, z0.s, z16.s", ZSTREAM("fmul z\\r, z16.s, z17.s")),
    PAIR("sve.fmla", OC_VFP, SVE, "fmla z0.s, p0/m, z16.s, z17.s", ZSTREAM("fmla z\\r, p0/m, z16.s, z17.s")),
    PAIR("sve.faddv", OC_VFP, SVE, "faddv s0, p0, z0.s", STREAM("faddv s\\r, p0, z16.s")),
    PAIR("sve.zip1", OC_VALU, SVE, "zip1 z0.s, z0.s, z16.s", ZSTREAM("zip1 z\\r, z16.s, z17.s")),
    {"sve.ldr", OC_FLOAD, 0, STREAM("ldr z\\r, [%[base], #\\r, mul vl]"), SVE},
    {"sve.str", OC_STORE, 0, STREAM("str z16, [%[base], #\\r, mul vl]"), SVE},
};
#undef BODY

#undef SETUP
#define SETUP ""
#define FINISH ""
// Two-operand instructions use eight accumulators to break dependencies.
#if defined(NATIVE_PROBES) && defined(__x86_64__)
#define BODY(body) [](u32 n) {                                                                                                                                      \
  __asm__ volatile("movabs $0x3ff0000000000000, %%rax\nmovq %%rax, %%xmm0\npcmpeqw %%xmm1, %%xmm1\n"                                                                \
                   "movq $3, %%rcx\nmovq %[base], %%rax\n"                                                                                                          \
                   ".irp r,8,9,10,11,12,13,14,15\nmovq $5, %%r\\r\nmovdqa %%xmm0, %%xmm\\r\n.endr\n" SETUP ".balign 64\n1:\n" body "subl $1, %[n]\njnz 1b\n" FINISH \
                   : [n] "+&r"(n)                                                                                                                                   \
                   : [base] "r"(data), [count] "i"(ops), [groups] "i"(ops / streams)                                                                                \
                   : "rax", "rcx", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15",                                                                            \
                     "xmm0", "xmm1", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15", "memory", "cc");                                         \
}
#else
#define BODY(body) nullptr
#endif
#define XSTREAM(op) GROUP("8,9,10,11,12,13,14,15", op)

Probe x86[] = {
    {"addq", OC_ALU, 0, CHAIN("addq %%rcx, %%r8")},
    {"addq", OC_ALU, 0, XSTREAM("addq %%rcx, %%r\\r")},
    {"imull", OC_MUL, 0, CHAIN("imull %%ecx, %%r8d")},
    {"imull", OC_MUL, 0, GROUP("8d,9d,10d,11d,12d,13d,14d,15d", "imull %%ecx, %%r\\r")},
    {"imulq", OC_MUL64, 0, CHAIN("imulq %%rcx, %%r8")},
    {"imulq", OC_MUL64, 0, XSTREAM("imulq %%rcx, %%r\\r")},
    {"addsd", OC_FADD, 0, CHAIN("addsd %%xmm0, %%xmm8")},
    {"addsd", OC_FADD, 0, XSTREAM("addsd %%xmm0, %%xmm\\r")},
    {"mulsd", OC_FMUL, 0, CHAIN("mulsd %%xmm0, %%xmm8")},
    {"mulsd", OC_FMUL, 0, XSTREAM("mulsd %%xmm0, %%xmm\\r")},
    {"paddd", OC_VALU, 0, CHAIN("paddd %%xmm1, %%xmm8")},
    {"paddd", OC_VALU, 0, XSTREAM("paddd %%xmm1, %%xmm\\r")},
    {"pmullw", OC_VMUL, 0, CHAIN("pmullw %%xmm1, %%xmm8")},
    {"pmullw", OC_VMUL, 0, XSTREAM("pmullw %%xmm1, %%xmm\\r")},
    {"movq.load", OC_LOAD, 8, CHAIN("movq (%%rax), %%rax")},
    {"movq.load", OC_LOAD, 8, XSTREAM("movq 8*(\\r-8)(%[base]), %%r\\r")},
    {"movdqa.load", OC_FLOAD, 16, XSTREAM("movdqa 16*(\\r-8)(%[base]), %%xmm\\r")},
    {"movdqa.store", OC_STORE, 16, XSTREAM("movdqa %%xmm0, 16*(\\r-8)(%[base])")},
    PAIR("pshufd", OC_VALU, Base, "pshufd $27, %%xmm8, %%xmm8", XSTREAM("pshufd $27, %%xmm1, %%xmm\\r")),
    PAIR("phaddw", OC_VALU, SSSE3, "phaddw %%xmm1, %%xmm8", XSTREAM("phaddw %%xmm1, %%xmm\\r")),
#undef SETUP
#define ONES "mov $0x3f800000, %%eax\nmovd %%eax, %%xmm0\nshufps $0, %%xmm0, %%xmm0\n"
#define INIT(reg) ".irp r,8,9,10,11,12,13,14,15\nvmovaps %%" reg "0, %%" reg "\\r\n.endr\n"
#define SETUP ONES ".irp r,8,9,10,11,12,13,14,15\nmovaps %%xmm0, %%xmm\\r\n.endr\n"
    PAIR("addps", OC_VFP, Base, "addps %%xmm0, %%xmm8", XSTREAM("addps %%xmm0, %%xmm\\r")),
    PAIR("mulps", OC_VFP, Base, "mulps %%xmm0, %%xmm8", XSTREAM("mulps %%xmm0, %%xmm\\r")),
#undef SETUP
#undef FINISH
#define FINISH "vzeroupper\n"
#define SETUP ONES "vinsertf128 $1, %%xmm0, %%ymm0, %%ymm0\nvinsertf128 $1, %%xmm1, %%ymm1, %%ymm1\n" INIT("ymm")
#define WIDE(reg, suffix, bytes, fp, integer, fma)                                                                                                 \
  PAIR("vaddps" suffix, OC_VFP, fp, "vaddps " reg "0, " reg "8, " reg "8", XSTREAM("vaddps " reg "0, " reg "0, " reg "\\r")),                      \
      PAIR("vmulps" suffix, OC_VFP, fp, "vmulps " reg "0, " reg "8, " reg "8", XSTREAM("vmulps " reg "0, " reg "0, " reg "\\r")),                  \
      PAIR("vfmadd231ps" suffix, OC_FMUL, fma, "vfmadd231ps " reg "0, " reg "0, " reg "8", XSTREAM("vfmadd231ps " reg "0, " reg "0, " reg "\\r")), \
      PAIR("vpaddd" suffix, OC_VALU, integer, "vpaddd " reg "1, " reg "8, " reg "8", XSTREAM("vpaddd " reg "1, " reg "0, " reg "\\r")),            \
      PAIR("vpmulld" suffix, OC_VMUL, integer, "vpmulld " reg "1, " reg "8, " reg "8", XSTREAM("vpmulld " reg "1, " reg "0, " reg "\\r")),         \
      PAIR("vpermq" suffix, OC_VALU, integer, "vpermq $27, " reg "8, " reg "8", XSTREAM("vpermq $27, " reg "0, " reg "\\r")),                      \
      {"vmovaps.load" suffix, OC_FLOAD, bytes, XSTREAM("vmovaps " #bytes "*(\\r-8)(%[base]), " reg "\\r"), fp},                                    \
  { "vmovaps.store" suffix, OC_STORE, bytes, XSTREAM("vmovaps " reg "0, " #bytes "*(\\r-8)(%[base])"), fp }
    WIDE("%%ymm", ".256", 32, AVX, AVX2, FMA),
    PAIR("vpmovzxwd.256", OC_VALU, AVX2, "vpmovzxwd %%xmm8, %%ymm8", XSTREAM("vpmovzxwd %%xmm0, %%ymm\\r")),
#undef SETUP
#define SETUP ONES "vbroadcastss %%xmm0, %%zmm0\nvbroadcastss %%xmm1, %%zmm1\n" INIT("zmm")
    WIDE("%%zmm", ".512", 64, AVX512, AVX512, AVX512),
    PAIR("vpmovzxwd.512", OC_VALU, AVX512, "vpmovzxwd %%ymm8, %%zmm8", XSTREAM("vpmovzxwd %%ymm0, %%zmm\\r")),
};
#undef BODY

#undef SETUP
#define SETUP ""
// RV64GC and optional V. Keep the loop body uncompressed.
#if defined(NATIVE_PROBES) && defined(__riscv)
#define BODY(body) [](u32 n) {                                                                                           \
  __asm__ volatile(".option push\n"                                                                                      \
                   "li t0, 1\nli t1, 3\nli t2, 5\nmv a0, %[base]\n"                                                      \
                   "fcvt.d.w ft0, t0\nfcvt.d.w ft1, t1\nfcvt.d.w fa0, t0\n" SETUP ".balign 64\n.option norvc\n1:\n" body \
                   ".if (.-1b) != 4 * %c[count]\n.error \"incorrect probe length\"\n.endif\n"                            \
                   "addi %[n], %[n], -1\nbnez %[n], 1b\n.option pop\n"                                                   \
                   : [n] "+&r"(n)                                                                                        \
                   : [base] "r"(data), [count] "i"(ops), [groups] "i"(ops / streams)                                     \
                   : "t0", "t1", "t2", "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7",                                   \
                     "ft0", "ft1", "fa0", "fa1", "fa2", "fa3", "fa4", "fa5", "fa6", "fa7",                               \
                     "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v8", "v9", "v10", "v11", "v12",                    \
                     "v13", "v14", "v15", "v16", "v17", "v18", "v19", "memory");                                         \
}
#else
#define BODY(body) nullptr
#endif

Probe rv64[] = {
    {"add", OC_ALU, 0, CHAIN("add t0, t0, t1")},
    {"add", OC_ALU, 0, STREAM("add a\\r, t1, t2")},
    {"mulw", OC_MUL, 0, CHAIN("mulw t0, t0, t1")},
    {"mulw", OC_MUL, 0, STREAM("mulw a\\r, t1, t2")},
    {"mul", OC_MUL64, 0, CHAIN("mul t0, t0, t1")},
    {"mul", OC_MUL64, 0, STREAM("mul a\\r, t1, t2")},
    {"fadd.d", OC_FADD, 0, CHAIN("fadd.d fa0, fa0, ft0")},
    {"fadd.d", OC_FADD, 0, STREAM("fadd.d fa\\r, ft0, ft1")},
    {"fmul.d", OC_FMUL, 0, CHAIN("fmul.d fa0, fa0, ft0")},
    {"fmul.d", OC_FMUL, 0, STREAM("fmul.d fa\\r, ft0, ft1")},
    {"fmadd.acc", OC_FMUL, 0, CHAIN("fmadd.d fa0, ft0, ft1, fa0")},
    {"fmadd.d", OC_FMUL, 0, STREAM("fmadd.d fa\\r, ft0, ft1, ft0")},
    {"fcvt.sd.ds", OC_FADD, 0, true, BODY(".rept %c[count]/2\nfcvt.s.d fa0, fa0\nfcvt.d.s fa0, fa0\n.endr\n")},
    {"fcvt.s.d", OC_FADD, 0, STREAM("fcvt.s.d fa\\r, ft0")},
    {"ld", OC_LOAD, 8, CHAIN("ld a0, 0(a0)")},
    {"ld", OC_LOAD, 8, STREAM("ld a\\r, (8*\\r)(%[base])")},
    {"fld", OC_LOAD, 8, STREAM("fld fa\\r, (8*\\r)(%[base])")},
    {"sd", OC_STORE, 8, STREAM("sd t1, (8*\\r)(%[base])")},
#undef SETUP
#define SETUP ".option arch, +v\nvsetvli t0, zero, e32, m1, ta, ma\nslli t0, t0, 2\n"        \
              ".irp r,1,2,3,4,5,6,7\nadd a\\r, a0, t0\nmv a0, a\\r\n.endr\nmv a0, %[base]\n" \
              "fcvt.s.w ft0, t1\nli t1, 1\nfcvt.s.w ft1, t1\n"                               \
              ".irp r,0,1,2,3,4,5,6,7,16\nvfmv.v.f v\\r, ft1\n.endr\nvfmv.v.f v17, ft0\nvid.v v18\nvmv.v.i v19, 3\n"
    PAIR("vadd.vv", OC_VALU, RVV, "vadd.vv v0, v0, v16", STREAM("vadd.vv v\\r, v16, v17")),
    PAIR("vmul.vv", OC_VMUL, RVV, "vmul.vv v0, v0, v19", STREAM("vmul.vv v\\r, v16, v19")),
    PAIR("vfadd.vv", OC_VFP, RVV, "vfadd.vv v0, v0, v16", STREAM("vfadd.vv v\\r, v16, v17")),
    PAIR("vfmul.vv", OC_VFP, RVV, "vfmul.vv v0, v0, v16", STREAM("vfmul.vv v\\r, v16, v17")),
    PAIR("vfmacc.vv", OC_VFP, RVV, "vfmacc.vv v0, v16, v17", STREAM("vfmacc.vv v\\r, v16, v17")),
    PAIR("vredsum.vs", OC_VMUL, RVV, "vredsum.vs v0, v16, v0", STREAM("vredsum.vs v\\r, v16, v17")),
    PAIR("vfredusum.vs", OC_VMUL, RVV, "vfredusum.vs v0, v16, v0", STREAM("vfredusum.vs v\\r, v16, v17")),
    {"vrgather.vv", OC_VALU, 0, STREAM("vrgather.vv v\\r, v16, v18"), RVV},
    {"vwmulu.vv", OC_VMUL, 0, GROUP("0,2,4,6,8,10,12,14", "vwmulu.vv v\\r, v16, v17"), RVV},
    {"vle32.v", OC_FLOAD, 0, STREAM("vle32.v v\\r, (a\\r)"), RVV},
    {"vse32.v", OC_VALU, 0, STREAM("vse32.v v16, (a\\r)"), RVV},
};
#undef BODY

constexpr char targetNames[] = "arm64, x86-64 or rv64";

Slice<Probe> probes(std::string_view target) {
  if (target == "arm64")
    return {arm64, countof(arm64)};
  if (target == "x86-64")
    return {x86, countof(x86)};
  if (target == "rv64")
    return {rv64, countof(rv64)};
  fatal("unsupported calibration target '%.*s' (use %s)", (int)target.size(), target.data(), targetNames);
}

u32 modelGroups(const CpuModel& model) {
  u32 groups = 1 << Base;
  std::string_view exts = model.exts;
  while (!exts.empty()) {
    auto comma = exts.find(',');
    auto ext = exts.substr(0, comma);
    for (u32 i = 1; i < countof(names); ++i)
      if (ext == names[i])
        groups |= 1 << i;
    if (ext == "sse4.1" || ext == "sse4.2")
      groups |= 1 << SSSE3;
    if (ext == "sve2")
      groups |= 1 << SVE;
    if (ext == "v")
      groups |= 1 << RVV;
    if (comma == exts.npos)
      break;
    exts.remove_prefix(comma + 1);
  }
  // Match the extension bundles in X86::enableExt.
  if (groups & (1 << AVX512))
    groups |= 1 << AVX2;
  if (groups & (1 << AVX2))
    groups |= (1 << AVX) | (1 << FMA);
  if (groups & (1 << AVX))
    groups |= 1 << SSSE3;
  return groups;
}

#ifdef NATIVE_PROBES
u32 available(u32 requested, u32& vl) {
  u32 groups = 1 << Base;
#if defined(__x86_64__)
  (void)vl;
  if (__builtin_cpu_supports("ssse3"))
    groups |= 1 << SSSE3;
  if (__builtin_cpu_supports("avx"))
    groups |= 1 << AVX;
  if (__builtin_cpu_supports("avx2"))
    groups |= 1 << AVX2;
  if (__builtin_cpu_supports("fma") && (groups & (1 << AVX)))
    groups |= 1 << FMA;
  if (__builtin_cpu_supports("avx512f"))
    groups |= 1 << AVX512;
#elif defined(__aarch64__)
  if ((requested & (1 << SVE)) && (getauxval(AT_HWCAP) & HWCAP_SVE)) {
    int len = prctl(PR_SVE_GET_VL);
    if (len > 0) {
      vl = len & PR_SVE_VL_LEN_MASK;
      groups |= 1 << SVE;
    }
  }
#elif defined(__riscv)
  bool enabled = getauxval(AT_HWCAP) & (1UL << ('V' - 'A'));
#ifdef PR_RISCV_V_GET_CONTROL
  int state = prctl(PR_RISCV_V_GET_CONTROL);
  if (state >= 0 && (state & PR_RISCV_V_VSTATE_CTRL_CUR_MASK) == PR_RISCV_V_VSTATE_CTRL_OFF)
    enabled = false;
#endif
  if (enabled && (requested & (1 << RVV))) {
    __asm__ volatile(".option push\n.option arch, +v\ncsrr %0, vlenb\n.option pop" : "=r"(vl));
    groups |= 1 << RVV;
  }
#endif
  for (u32 i = 0; i < countof(names); ++i)
    if ((requested & ~groups) & (1 << i))
      fprintf(stderr, "skipping %s probes: unavailable on this host\n", names[i]);
  return requested & groups;
}

int pinnedCpu() {
  cpu_set_t mask;
  if (sched_getaffinity(0, sizeof mask, &mask))
    fatal("sched_getaffinity failed: %m");
  int cpu = sched_getcpu();
  if (CPU_COUNT(&mask) != 1 || cpu < 0 || !CPU_ISSET(cpu, &mask))
    fatal("pin calibration to one CPU with taskset -c N");
  return cpu;
}

u64 measure(const Probe& p) {
  perf_event_attr attr{};
  attr.size = sizeof attr;
  attr.type = PERF_TYPE_HARDWARE;
  attr.config = PERF_COUNT_HW_CPU_CYCLES;
  attr.disabled = attr.pinned = attr.exclude_kernel = attr.exclude_hv = 1;
  attr.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
  int fd = (int)syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0);
  if (fd < 0)
    fatal("cannot access user CPU cycles: %m");
  if (ioctl(fd, PERF_EVENT_IOC_ENABLE, 0))
    fatal("cannot enable cycle counter: %m");
  p.run(iterations);
  if (ioctl(fd, PERF_EVENT_IOC_DISABLE, 0))
    fatal("cannot disable cycle counter: %m");
  struct {
    u64 cycles, enabled, running;
  } v;
  if (read(fd, &v, sizeof v) != sizeof v || !v.cycles || !v.running || v.running != v.enabled)
    fatal("%s: missing, invalid or multiplexed cycle count", p.name);
  close(fd);
  return v.cycles;
}
#endif

// Independent operations are limited by issue width, issue stalls and unit
// occupancy. A dependent chain also waits for its input (see codegen/sched.cc).
constexpr double bound(const CpuModel& model, OpClass cls, u32 bytes, bool chain) {
  const OpCost& c = model.of(cls);
  u32 width = cls == OC_STORE ? model.storeBytes : model.loadBytes;
  u32 extra = width && bytes ? (bytes - 1) / width : 0;
  u32 units = __builtin_popcount(c.units);
  double cycles = c.iss > 1 || c.alone ? c.iss : 1.0 / model.width;
  if (units && cycles * units < c.occ + extra)
    cycles = double(c.occ + extra) / units;
  u32 latency = c.lat + extra + (cls == OC_LOAD ? model.agi : c.early);
  if (chain && cycles < latency)
    cycles = latency;
  return cycles;
}

// Keep the arithmetic checks independent of tuning changes to real CPUs.
static_assert([] {
  OpCost cost[OC_COUNT]{};
  cost[OC_ALU] = {1, 1, 1, 15};
  cost[OC_MUL64] = {5, 3, 1, 3, false, 1};
  cost[OC_FADD] = {3, 1, 1, 3, true};
  cost[OC_FMUL] = {4, 1, 2, 3};
  cost[OC_LOAD] = {3, 1, 1, 1};
  cost[OC_STORE] = {1, 1, 1, 1};
  CpuModel m{};
  m.cost = cost;
  m.width = 2;
  m.agi = 1;
  m.loadBytes = 8;
  m.storeBytes = 16;
  return bound(m, OC_ALU, 0, false) == 0.5 && bound(m, OC_MUL64, 0, false) == 1.5 &&
         bound(m, OC_MUL64, 0, true) == 6 && bound(m, OC_LOAD, 8, true) == 4 &&
         bound(m, OC_LOAD, 16, false) == 2 && bound(m, OC_STORE, 16, false) == 1 &&
         bound(m, OC_FADD, 0, false) == 1 && bound(m, OC_FMUL, 0, false) == 2;
}());

void report(const Vec<u64>& cycles, double predicted) {
  Vec<u64> sorted;
  sorted.reserve(cycles.n);
  for (u64 c : cycles)
    sorted.push(c);
  msort(sorted, [](u64 a, u64 b) { return a < b; });
  u64 lo = sorted[0], median = sorted[sorted.n / 2], hi = sorted.back();
  constexpr double count = double(iterations) * ops;
  double spread = 100.0 * (hi - lo) / median;
  printf("\t%" PRIu64 "\t%.3f\t%+.3f\t%.3f\t%.3f\t%.3f\t%s\t", median, median / count, median / count - predicted,
         lo / count, hi / count, spread, spread > noisePercent ? "noisy" : "ok");
  for (u32 i = 0; i < cycles.n; i++)
    printf("%s%" PRIu64, i ? "," : "", cycles[i]);
}

}  // namespace

int main(int argc, char** argv) {
  std::string_view mode = argc > 1 ? argv[1] : "";
  if (mode == "--list-cpus" && argc == 3) {
    probes(argv[2]);
    for (const CpuModel* m : cpuModels(argv[2]))
      if (m->cost)
        puts(m->name);
    if (fflush(stdout) || ferror(stdout))
      fatal("cannot write calibration CPU list");
    return 0;
  }
  if (argc != 4 || (mode != "--model" && mode != "--run" && mode != "--check"))
    fatal("usage: calibrate --model|--check|--run TARGET CPU\n"
          "       calibrate --list-cpus TARGET\n"
          "TARGET must be %s.",
          targetNames);
  const char* target = argv[2];
  Slice<Probe> suite = probes(target);
  StrBuf why;
  const CpuModel* model = cpuModel(argv[3], target, why);
  if (!model)
    fatal("%s", why.c_str());
  if (!model->cost || !model->width)
    fatal("%s has no scheduling costs", model->name);
  bool run = mode == "--run";
  if (mode != "--model" && !suite[0].run)
    fatal("%s probes require a native Linux build, use --model for estimates", target);
  u32 groups = modelGroups(*model), vl = 0;
  int cpu = -1;
#ifdef NATIVE_PROBES
  if (run)
    cpu = pinnedCpu();
  if (mode != "--model") {
    groups = available(groups, vl);
    // Eight non-overlapping transfers, aligned even for AVX-512.
    constexpr u32 align = 64;
    Vec<uintptr_t> storage;
    storage.resize((streams * (vl > align ? vl : align) + align - 1) / sizeof(uintptr_t));
    data = (uintptr_t*)(((uintptr_t)storage.p + align - 1) & ~uintptr_t(align - 1));
    for (Probe& p : suite) {
      if (!(groups & (1 << p.isa)))
        continue;
      *data = (uintptr_t)data;
      if (!run) {
        p.run(1);
        continue;
      }
      p.cycles.reserve(windows);
      p.run(iterations);
      for (u32 i = 0; i < windows; i++)
        p.cycles.push(measure(p));
    }
  }
  if (run && cpu != pinnedCpu())
    fatal("CPU affinity changed during calibration");
#endif
  printf("# target=%s model=%s width=%u mode=%s", target, model->name, model->width, argv[1] + 2);
  printf(" groups=%s", names[Base]);
  for (u32 i = 1; i < countof(names); ++i)
    if (groups & (1 << i))
      printf(",%s", names[i]);
  if (vl)
    printf(" vl_bytes=%u", vl);
  if (run)
    printf(" cpu=%d iterations=%u ops_per_iteration=%u event=user_cycles warmups=1 windows=%u statistic=median noise_pct=%u",
           cpu, iterations, ops, windows, noisePercent);
  printf("\nprobe\tkind\tmodel_cycles/op");
  puts(run ? "\tcycles\tmeasured_cycles/op\tdelta_cycles/op\tmin_cycles/op\tmax_cycles/op\tspread_pct\tstatus\twindow_cycles"
           : "");
  for (const Probe& p : suite) {
    if (!(groups & (1 << p.isa)))
      continue;
    double predicted = bound(*model, p.cls, p.bytes, p.chain);
    printf("%s\t%s\t%.3f", p.name, p.chain ? "latency" : "throughput", predicted);
    if (run)
      report(p.cycles, predicted);
    putchar('\n');
  }
  if (fflush(stdout) || ferror(stdout))
    fatal("cannot write calibration report");
}
