// rivr - check CPU model costs with dependent chains and independent streams
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/cpu.h"
#include <cinttypes>
#if defined(__linux__) && defined(__aarch64__)
#include <linux/perf_event.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace {
constexpr u32 iterations = 1 << 17, ops = 64;

struct Probe {
  const char* name;
  OpClass cls;
  u32 bytes;
  bool chain;
  void (*run)(u32);
  u64 cycles = 0;
};

#if defined(__linux__) && defined(__aarch64__)
constexpr u32 streams = 8;

struct alignas(16) Cell {
  uintptr_t addr;
};
alignas(64) Cell data[streams];

// The label distance checks the denominator against the actual instruction count.
#define BODY(body) [](u32 n) {                                                                             \
  __asm__ volatile("mov x0, #5\nmov x7, %[base]\nmov x8, #3\nmov x9, #5\n"                                 \
                   "fmov v0.2d, #1.0\nfmov v16.2d, #1.0\nfmov v17.2d, #2.0\nmovi v18.16b, #3\n"            \
                   ".balign 64\n1:\n" body                                                                 \
                   ".if (.-1b) != 4 * %c[count]\n.error \"incorrect probe length\"\n.endif\n"              \
                   "subs %w[n], %w[n], #1\nb.ne 1b\n"                                                      \
                   : [n] "+&r"(n)                                                                          \
                   : [base] "r"(data), [count] "i"(ops)                                                    \
                   : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9",                           \
                     "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v16", "v17", "v18", "memory", "cc"); \
}
#else
#define BODY(body) nullptr
#endif
#define CHAIN(op) true, BODY(".rept %c[count]\n" op "\n.endr\n")
#define R8(op) op op op op op op op op
#define STREAM(op) false, BODY(R8(".irp r,0,1,2,3,4,5,6,7\n" op "\n.endr\n"))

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
    {"add.4s", OC_VALU, 0, STREAM("add v\\r\\().4s, v18.4s, v18.4s")},
    {"mul.4s", OC_VMUL, 0, CHAIN("mul v0.4s, v0.4s, v18.4s")},
    {"mul.4s", OC_VMUL, 0, STREAM("mul v\\r\\().4s, v18.4s, v18.4s")},
    {"ldr.x", OC_LOAD, 8, CHAIN("ldr x7, [x7]")},
    {"ldr.x", OC_LOAD, 8, STREAM("ldr x\\r, [%[base], #(8*\\r)]")},
    {"ldr.q", OC_FLOAD, 16, STREAM("ldr q\\r, [%[base], #(16*\\r)]")},
    {"str.q", OC_STORE, 16, STREAM("str q16, [%[base], #(16*\\r)]")},
};

#if defined(__linux__) && defined(__aarch64__)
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
double bound(const CpuModel& model, const Probe& p) {
  const OpCost& c = model.of(p.cls);
  u32 width = p.cls == OC_STORE ? model.storeBytes : model.loadBytes;
  u32 extra = width && p.bytes ? (p.bytes - 1) / width : 0;
  u32 units = __builtin_popcount(c.units);
  double cycles = c.iss > 1 || c.alone ? c.iss : 1.0 / model.width;
  if (units && cycles * units < c.occ + extra)
    cycles = double(c.occ + extra) / units;
  u32 latency = c.lat + extra + (p.cls == OC_LOAD ? model.agi : c.early);
  if (p.chain && cycles < latency)
    cycles = latency;
  return cycles;
}

}  // namespace

int main(int argc, char** argv) {
  std::string_view mode = argc > 1 ? argv[1] : "";
  if (argc != 3 || (mode != "--model" && mode != "--run" && mode != "--check"))
    fatal("usage: calibrate --model|--check|--run CPU (arm64)");
  StrBuf why;
  const CpuModel* model = cpuModel(argv[2], "arm64", why);
  if (!model)
    fatal("%s", why.c_str());
  if (!model->cost || !model->width)
    fatal("%s has no scheduling costs", model->name);
  bool run = mode == "--run";
  int cpu = -1;
#if defined(__linux__) && defined(__aarch64__)
  if (run)
    cpu = pinnedCpu();
  for (Probe& p : arm64) {
    data[0].addr = (uintptr_t)data;
    if (mode == "--check")
      p.run(1);
    if (run)
      p.cycles = measure(p);
  }
  if (run && cpu != pinnedCpu())
    fatal("CPU affinity changed during calibration");
#else
  if (mode != "--model")
    fatal("probes require Linux AArch64, use --model for estimates");
#endif
  printf("# target=arm64 model=%s width=%u mode=%s", model->name, model->width, argv[1] + 2);
  if (run)
    printf(" cpu=%d iterations=%u ops_per_iteration=%u event=user_cycles", cpu, iterations, ops);
  printf("\nprobe\tkind\tmodel_cycles/op");
  puts(run ? "\tcycles\tmeasured_cycles/op\tdelta_cycles/op" : "");
  for (const Probe& p : arm64) {
    double predicted = bound(*model, p);
    printf("%s\t%s\t%.3f", p.name, p.chain ? "latency" : "throughput", predicted);
    if (run) {
      double measured = double(p.cycles) / iterations / ops;
      printf("\t%" PRIu64 "\t%.3f\t%+.3f", p.cycles, measured, measured - predicted);
    }
    putchar('\n');
  }
  if (fflush(stdout) || ferror(stdout))
    fatal("cannot write calibration report");
}
