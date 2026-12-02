// rivr - qemu TCG plugin: an in-order issue model of executed IA-64 code.
// Instruction groups end at template stops and taken branches; a group
// issues when the registers it reads are ready (Itanium 2 latencies,
// measured on a 9140M where noted) and disperses two bundles a cycle. No
// cache misses, branch prediction or port conflicts: for comparing builds,
// not a clock. The decoder covers the instructions rivr emits; others only
// count their slots.
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <cstdint>
#include <cstdio>
#include <cinttypes>
#include <vector>
#include <unordered_map>
#include <string>
extern "C" {
#include <qemu-plugin.h>
}

extern "C" {
QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
}

namespace {

// registers: r0-r127, f0-f127 at 128, p0-p63 at 256, b0-b7 at 320
enum : unsigned { FR = 128,
                  PR = 256,
                  BR = 320,
                  NREG = 328 };

struct Slot {
  uint8_t ns = 0, nd = 0, lat = 1;
  uint16_t src[4], dst[2];
};
struct Bundle {
  uint64_t vaddr;
  uint8_t n, mid, end, nslot;
  Slot slot[3];
};

uint64_t f(uint64_t s, unsigned pos, unsigned bits) { return (s >> pos) & ((1ull << bits) - 1); }

void src(Slot& x, unsigned r) {
  if (r == 0 || r == FR || r == FR + 1 || r == PR)
    return;
  x.src[x.ns++] = (uint16_t)r;
}
void dst(Slot& x, unsigned r) {
  if (r == 0 || r == FR || r == FR + 1 || r == PR)
    return;
  x.dst[x.nd++] = (uint16_t)r;
}

// A-unit instructions (M or I slots)
bool aUnit(uint64_t s, unsigned op, Slot& x) {
  unsigned r1 = f(s, 6, 7), r2 = f(s, 13, 7), r3 = f(s, 20, 7);
  if (op == 8) {
    unsigned x2a = f(s, 34, 2), x4 = f(s, 29, 4);
    dst(x, r1);
    if (x2a == 2 || (x2a == 0 && (x4 == 9 || x4 == 0xb)))
      src(x, r3);
    else {
      src(x, r2);
      src(x, r3);
    }
    if (x2a == 1)
      x.lat = 4;  // padd, psub: multimedia
    return true;
  }
  if (op == 9) {
    dst(x, r1);
    src(x, f(s, 20, 2));
    return true;
  }
  if (op >= 0xc && op <= 0xe) {
    dst(x, PR + f(s, 6, 6));
    dst(x, PR + f(s, 27, 6));
    if (f(s, 34, 2) >= 2)
      src(x, r3);
    else {
      src(x, r2);
      src(x, r3);
    }
    return true;
  }
  return false;
}

void decode(uint64_t s, char u, bool xslot, Slot& x) {
  unsigned op = (unsigned)(s >> 37), qp = f(s, 0, 6);
  unsigned r1 = f(s, 6, 7), r2 = f(s, 13, 7), r3 = f(s, 20, 7);
  if (u != 'L')
    src(x, PR + qp);
  if (xslot) {
    if (op == 6)
      dst(x, r1);
    return;
  }
  if ((u == 'M' || u == 'I') && aUnit(s, op, x))
    return;
  if (u == 'M') {
    unsigned x6 = f(s, 30, 6);
    bool xb = f(s, 27, 1);
    if (op == 1 && f(s, 33, 3) == 6) {
      dst(x, r1);
      return;
    }  // alloc
    if (op == 4 || op == 5) {
      if (op == 4 && xb) {
        dst(x, r1);
        src(x, FR + r2);
        x.lat = 5;
        return;
      }  // getf
      src(x, r3);
      if (op == 5)
        dst(x, r3);
      else if (f(s, 36, 1)) {
        src(x, r2);
        dst(x, r3);
      }
      if (x6 >= 0x30)
        src(x, r2);
      else
        dst(x, r1);
      if (op == 4 && x6 >= 0x20 && x6 <= 0x2b)
        src(x, r1);  // ld.c: as ldf.c
      return;
    }
    if (op == 6 || op == 7) {
      if (op == 6 && xb) {
        dst(x, FR + r1);
        src(x, r2);
        x.lat = 6;
        return;
      }  // setf
      src(x, r3);
      if (op == 7)
        dst(x, r3);
      if (x6 >= 0x2c && x6 <= 0x2f)
        return;  // lfetch
      if (x6 >= 0x30)
        src(x, FR + r2);
      // float loads bypass L1D; a check load (ldf.c) hits the ALAT: it
      // waits for the advanced load's data and costs no load
      else if (x6 >= 0x20 && x6 <= 0x27) {
        src(x, FR + r1);
        dst(x, FR + r1);
      } else {
        dst(x, FR + r1);
        x.lat = 6;
      }
    }
    return;
  }
  if (u == 'I') {
    if (op == 0) {
      unsigned x3 = f(s, 33, 3), x6 = f(s, 27, 6);
      if (x3 == 7) {
        dst(x, BR + f(s, 6, 3));
        src(x, r2);
        return;
      }
      if (x3 == 3) {
        src(x, r2);
        return;
      }
      if (x3 != 0)
        return;
      if (x6 >= 0x10 && x6 <= 0x1b) {
        dst(x, r1);
        src(x, r3);
      } else if (x6 == 0x31) {
        dst(x, r1);
        src(x, BR + f(s, 13, 3));
      } else if (x6 == 0x33 || x6 == 0x32 || x6 == 0x30)
        dst(x, r1);
      else if (x6 == 0x2a)
        src(x, r2);
      return;
    }
    if (op == 4) {
      dst(x, r1);
      src(x, r2);
      src(x, r3);
      return;
    }  // dep
    if (op == 5) {
      unsigned x2 = f(s, 34, 2), xb = f(s, 33, 1);
      dst(x, r1);
      if (x2 == 3 && !xb) {
        src(x, r2);
        src(x, r3);
      }  // shrp
      else if (x2 == 3)
        src(x, r3);  // dep imm
      else if (xb)
        src(x, r2);  // dep.z
      else
        src(x, r3);  // extr
      return;
    }
    if (op == 7) {
      unsigned x2a = f(s, 34, 2), x2b = f(s, 28, 2), x2c = f(s, 30, 2);
      dst(x, r1);
      x.lat = 4;  // multimedia and variable shifts to integer consumers (measured)
      if (x2a == 3 && ((x2c == 2 && x2b == 2) || (x2c == 1 && x2b == 1)))
        src(x, r2);  // mux, pshl imm
      else if (x2a == 1 && x2c == 0)
        src(x, r3);  // pshr imm
      else {
        src(x, r2);
        src(x, r3);
      }
    }
    return;
  }
  if (u == 'F') {
    x.lat = 4;
    if (op >= 8 && op <= 0xd) {
      dst(x, FR + r1);
      src(x, FR + r2);
      src(x, FR + r3);
      src(x, FR + f(s, 27, 7));
      return;
    }
    if (op == 0xe) {
      dst(x, FR + r1);
      src(x, FR + r2);
      src(x, FR + r3);
      src(x, FR + f(s, 27, 7));
      return;
    }
    if (op == 4) {
      dst(x, PR + f(s, 6, 6));
      dst(x, PR + f(s, 27, 6));
      src(x, FR + r2);
      src(x, FR + r3);
      x.lat = 2;
      return;
    }
    if (op == 0 || op == 1) {
      dst(x, FR + r1);
      src(x, FR + r2);
      src(x, FR + r3);
      if (op == 0 && f(s, 33, 1))
        dst(x, PR + f(s, 27, 6));  // frcpa, frsqrta
    }
    return;
  }
  if (u == 'B') {
    if (op == 0)
      src(x, BR + f(s, 13, 3));
    else if (op == 1) {
      src(x, BR + f(s, 13, 3));
      dst(x, BR + f(s, 6, 3));
    } else if (op == 5)
      dst(x, BR + f(s, 6, 3));
  }
}

const char* units(unsigned t) {
  switch (t >> 1) {
  case 0:
  case 1: return "MII";
  case 2: return "MLX";
  case 4:
  case 5: return "MMI";
  case 6: return "MFI";
  case 7: return "MMF";
  case 8: return "MIB";
  case 9: return "MBB";
  case 11: return "BBB";
  case 12: return "MMB";
  case 14: return "MFB";
  default: return nullptr;
  }
}
bool nop(uint64_t s, char u) {
  unsigned op = (unsigned)(s >> 37), x3 = f(s, 33, 3), x6 = f(s, 27, 6);
  if (u == 'B')
    return op == 2 && x6 == 0;
  if (u == 'L')
    return true;
  return op == 0 && x3 == 0 && x6 == 1;
}

// the machine
uint64_t ready[NREG], now, stalls, nBundles, nSlots, expect;
std::vector<const Slot*> group;
unsigned groupBundles;
// profile=FILE: cycles per group's first bundle address
std::string profile;
std::unordered_map<uint64_t, uint64_t> prof;
uint64_t groupAt;

void closeGroup() {
  if (!groupBundles)
    return;
  uint64_t t = now;
  for (const Slot* x : group)
    for (unsigned k = 0; k < x->ns; k++)
      if (ready[x->src[k]] > t)
        t = ready[x->src[k]];
  stalls += t - now;
  for (const Slot* x : group)
    for (unsigned k = 0; k < x->nd; k++)
      ready[x->dst[k]] = t + x->lat;
  uint64_t c = t + (groupBundles + 1) / 2 - now;
  if (!profile.empty())
    prof[groupAt] += c;
  now += c;
  group.clear();
  groupBundles = 0;
}

void onExec(unsigned, void* p) {
  const Bundle* b = (const Bundle*)p;
  if (b->vaddr != expect)
    closeGroup();
  expect = b->vaddr + 16;
  nBundles++;
  nSlots += b->nslot;
  if (!groupBundles)
    groupAt = b->vaddr;
  groupBundles++;
  for (unsigned k = 0; k < b->n; k++) {
    if (k == b->mid) {
      closeGroup();
      groupBundles = 1;
      groupAt = b->vaddr;
    }
    group.push_back(&b->slot[k]);
  }
  if (b->end)
    closeGroup();
}

void onTrans(qemu_plugin_id_t, qemu_plugin_tb* tb) {
  size_t n = qemu_plugin_tb_n_insns(tb);
  for (size_t k = 0; k < n; k++) {
    qemu_plugin_insn* insn = qemu_plugin_tb_get_insn(tb, k);
    uint8_t d[16];
    if (qemu_plugin_insn_size(insn) != 16 || qemu_plugin_insn_data(insn, d, 16) != 16)
      continue;
    uint64_t lo = 0, hi = 0;
    for (int j = 0; j < 8; j++) {
      lo |= (uint64_t)d[j] << (8 * j);
      hi |= (uint64_t)d[8 + j] << (8 * j);
    }
    unsigned t = (unsigned)lo & 31;
    const char* u = units(t);
    Bundle* b = new Bundle();  // lives as long as qemu may run the block
    b->vaddr = qemu_plugin_insn_vaddr(insn);
    b->end = t & 1;
    // a stop inside: after slot 1 (MI;I) or slot 0 (M;MI)
    b->mid = (t >> 1) == 1 ? 2 : (t >> 1) == 5 ? 1
                                               : 3;
    b->n = 3;
    uint64_t s[3] = {f(lo, 5, 41), (lo >> 46 | hi << 18) & ((1ull << 41) - 1), hi >> 23};
    for (unsigned j = 0; j < 3; j++) {
      if (!u)
        continue;
      if (!nop(s[j], u[j]))
        b->nslot++;
      decode(s[j], u[j], u[j] == 'L' ? false : (u[1] == 'L' && j == 2), b->slot[j]);
    }
    if (u && u[1] == 'L')
      b->nslot++;  // movl
    qemu_plugin_register_vcpu_insn_exec_cb(insn, onExec, QEMU_PLUGIN_CB_NO_REGS, b);
  }
}

void onExit(qemu_plugin_id_t, void*) {
  closeGroup();
  char line[200];
  snprintf(line, sizeof line, "ia64cycles: cycles %" PRIu64 " stalls %" PRIu64 " bundles %" PRIu64 " slots %" PRIu64 " slots/cycle %.2f\n",
           now, stalls, nBundles, nSlots, now ? (double)nSlots / (double)now : 0.0);
  qemu_plugin_outs(line);
  if (profile.empty())
    return;
  if (FILE* f = fopen(profile.c_str(), "w")) {
    for (auto& e : prof)
      fprintf(f, "%016" PRIx64 " %" PRIu64 "\n", e.first, e.second);
    fclose(f);
  }
}

}  // namespace

extern "C" QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t*, int argc, char** argv) {
  for (int k = 0; k < argc; k++)
    if (std::string(argv[k]).rfind("profile=", 0) == 0)
      profile = argv[k] + 8;
  qemu_plugin_register_vcpu_tb_trans_cb(id, onTrans);
  qemu_plugin_register_atexit_cb(id, onExit, nullptr);
  return 0;
}
