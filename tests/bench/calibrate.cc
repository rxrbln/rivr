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
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace {
constexpr u32 iterations = 1 << 17, ops = 64, windows = 7, noisePercent = 5;
static_assert(windows % 2 == 1);

struct Probe {
  const char* name;
  OpClass cls;
  u32 bytes;
  bool chain;
  void (*run)(u32);
  Vec<u64> cycles{};
};

#ifdef NATIVE_PROBES
constexpr u32 streams = 8;
static_assert(ops % streams == 0);

struct alignas(16) Cell {
  uintptr_t addr;
};
alignas(64) Cell data[streams];
#endif

#if defined(NATIVE_PROBES) && defined(__aarch64__)
// The label distance checks the denominator against the actual instruction count.
#define BODY(body) [](u32 n) {                                                                             \
  __asm__ volatile("mov x0, #5\nmov x7, %[base]\nmov x8, #3\nmov x9, #5\n"                                 \
                   "fmov v0.2d, #1.0\nfmov v16.2d, #1.0\nfmov v17.2d, #2.0\nmovi v18.16b, #3\n"            \
                   ".balign 64\n1:\n" body                                                                 \
                   ".if (.-1b) != 4 * %c[count]\n.error \"incorrect probe length\"\n.endif\n"              \
                   "subs %w[n], %w[n], #1\nb.ne 1b\n"                                                      \
                   : [n] "+&r"(n)                                                                          \
                   : [base] "r"(data), [count] "i"(ops), [groups] "i"(ops / streams)                       \
                   : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9",                           \
                     "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v16", "v17", "v18", "memory", "cc"); \
}
#else
#define BODY(body) nullptr
#endif
#define CHAIN(op) true, BODY(".rept %c[count]\n" op "\n.endr\n")
#define GROUP(regs, op) false, BODY(".rept %c[groups]\n.irp r," regs "\n" op "\n.endr\n.endr\n")
#define STREAM(op) GROUP("0,1,2,3,4,5,6,7", op)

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
};
#undef BODY

// SSE2 is sufficient even for the vector probes. Two-operand instructions
// use eight separate accumulators to break the chain between adjacent ops.
#if defined(NATIVE_PROBES) && defined(__x86_64__)
#define BODY(body) [](u32 n) {                                                                                              \
  __asm__ volatile("movabs $0x3ff0000000000000, %%rax\nmovq %%rax, %%xmm0\npcmpeqw %%xmm1, %%xmm1\n"                        \
                   "movq $3, %%rcx\nmovq %[base], %%rax\n"                                                                  \
                   ".irp r,8,9,10,11,12,13,14,15\nmovq $5, %%r\\r\nmovdqa %%xmm0, %%xmm\\r\n.endr\n"                        \
                   ".balign 64\n1:\n" body "subl $1, %[n]\njnz 1b\n"                                                        \
                   : [n] "+&r"(n)                                                                                           \
                   : [base] "r"(data), [count] "i"(ops), [groups] "i"(ops / streams)                                        \
                   : "rax", "rcx", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15",                                    \
                     "xmm0", "xmm1", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15", "memory", "cc"); \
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
};
#undef BODY

// RV64GC scalar instructions only. Keep the loop body uncompressed.
#if defined(NATIVE_PROBES) && defined(__riscv)
#define BODY(body) [](u32 n) {                                                                        \
  __asm__ volatile(".option push\n"                                                                   \
                   "li t0, 1\nli t1, 3\nli t2, 5\nmv a0, %[base]\n"                                   \
                   "fcvt.d.w ft0, t0\nfcvt.d.w ft1, t1\nfcvt.d.w fa0, t0\n"                           \
                   ".balign 64\n.option norvc\n1:\n" body                                             \
                   ".if (.-1b) != 4 * %c[count]\n.error \"incorrect probe length\"\n.endif\n"         \
                   "addi %[n], %[n], -1\nbnez %[n], 1b\n.option pop\n"                                \
                   : [n] "+&r"(n)                                                                     \
                   : [base] "r"(data), [count] "i"(ops), [groups] "i"(ops / streams)                  \
                   : "t0", "t1", "t2", "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7",                \
                     "ft0", "ft1", "fa0", "fa1", "fa2", "fa3", "fa4", "fa5", "fa6", "fa7", "memory"); \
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

#ifdef NATIVE_PROBES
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
  int cpu = -1;
#ifdef NATIVE_PROBES
  if (run)
    cpu = pinnedCpu();
  if (mode != "--model")
    for (Probe& p : suite) {
      data[0].addr = (uintptr_t)data;
      if (!run) {
        p.run(1);
        continue;
      }
      p.cycles.reserve(windows);
      p.run(iterations);
      for (u32 i = 0; i < windows; i++)
        p.cycles.push(measure(p));
    }
  if (run && cpu != pinnedCpu())
    fatal("CPU affinity changed during calibration");
#endif
  printf("# target=%s model=%s width=%u mode=%s", target, model->name, model->width, argv[1] + 2);
  if (run)
    printf(" cpu=%d iterations=%u ops_per_iteration=%u event=user_cycles warmups=1 windows=%u statistic=median noise_pct=%u",
           cpu, iterations, ops, windows, noisePercent);
  printf("\nprobe\tkind\tmodel_cycles/op");
  puts(run ? "\tcycles\tmeasured_cycles/op\tdelta_cycles/op\tmin_cycles/op\tmax_cycles/op\tspread_pct\tstatus\twindow_cycles"
           : "");
  for (const Probe& p : suite) {
    double predicted = bound(*model, p.cls, p.bytes, p.chain);
    printf("%s\t%s\t%.3f", p.name, p.chain ? "latency" : "throughput", predicted);
    if (run)
      report(p.cycles, predicted);
    putchar('\n');
  }
  if (fflush(stdout) || ferror(stdout))
    fatal("cannot write calibration report");
}
