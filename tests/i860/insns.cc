// Executed instructions of a static i860 program from MAME's per-address
// profile (I860_PROFILE, tests/bench/i860-time.sh): MAME counts the
// instructions it dispatches, not those it runs in delay slots. A slot
// runs with every br, call, calli, bri and bla, with bc.t and bnc.t when
// taken. A branch not taken goes to its fall address, so the taken count
// is the branch's count minus the flow into that address that comes from
// it: the address's count less what reaches it otherwise (the instruction
// before it, branches to it), solved by iteration over the branches. A
// dual-mode pair counts once, at its FP half: a branch as its core half
// runs as often, its slot is a pair.
//   insns PROGRAM PROFILE [-a]: instructions, of them in slots and nops;
//   -a: per address its executions (a slot's with it)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <vector>

namespace {

uint32_t get32(const std::vector<uint8_t>& b, size_t o) {
  return b[o] | b[o + 1] << 8 | b[o + 2] << 16 | (uint32_t)b[o + 3] << 24;
}
uint16_t get16(const std::vector<uint8_t>& b, size_t o) { return (uint16_t)(b[o] | b[o + 1] << 8); }

enum Kind { PLAIN,
            ALWAYS,
            TAKEN,
            COND };
// delayed with its slot always (br, call, calli, bri, bla), delayed with the
// slot when taken (bc.t, bnc.t), not delayed (bc, bnc, bte, btne)
struct Insn {
  Kind k;
  bool cond;
  int64_t tgt;
};

Insn decode(uint32_t w, uint32_t pc) {
  uint32_t op = w >> 26;
  int64_t l = (int32_t)(w << 6) >> 6, s = (int16_t)((w >> 5 & 0xf800) | (w & 0x7ff));
  int64_t lt = pc + 4 + l * 4, st = pc + 4 + s * 4;
  switch (op) {
  case 0x1a: return {ALWAYS, false, lt};  // br
  case 0x1b: return {ALWAYS, false, -1};  // call
  case 0x10: return {ALWAYS, false, -1};  // bri
  case 0x13:
    if ((w & 0x1f) == 2)
      return {ALWAYS, false, -1};
    break;                               // calli
  case 0x2d: return {ALWAYS, true, st};  // bla
  case 0x1d:
  case 0x1f: return {TAKEN, true, lt};
  case 0x1c:
  case 0x1e: return {COND, true, lt};
  case 0x14:
  case 0x15:
  case 0x16:
  case 0x17: return {COND, true, st};
  }
  return {PLAIN, false, -1};
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3 || argc > 4) {
    fprintf(stderr, "usage: insns PROGRAM PROFILE [-a]\n");
    return 2;
  }
  bool each = argc == 4;
  FILE* f = fopen(argv[1], "rb");
  if (!f) {
    fprintf(stderr, "insns: cannot open %s\n", argv[1]);
    return 1;
  }
  std::vector<uint8_t> elf;
  for (int c; (c = getc(f)) != EOF;)
    elf.push_back((uint8_t)c);
  fclose(f);
  if (elf.size() < 52 || get32(elf, 0) != 0x464c457f) {
    fprintf(stderr, "insns: no ELF\n");
    return 1;
  }
  uint32_t phoff = get32(elf, 28), phent = get16(elf, 42), phnum = get16(elf, 44), base = 0;
  std::vector<uint32_t> text;
  for (uint32_t k = 0; k < phnum; k++) {
    size_t p = phoff + (size_t)k * phent;
    // the executable PT_LOAD
    if (get32(elf, p) != 1 || !(get32(elf, p + 24) & 1))
      continue;
    uint32_t off = get32(elf, p + 4), va = get32(elf, p + 8), sz = get32(elf, p + 16);
    base = va;
    for (uint32_t o = 0; o + 4 <= sz; o += 4)
      text.push_back(get32(elf, off + o));
  }
  size_t n = text.size();
  std::vector<uint64_t> cnt(n + 3, 0);
  f = fopen(argv[2], "r");
  if (!f) {
    fprintf(stderr, "insns: cannot open %s\n", argv[2]);
    return 1;
  }
  char line[256];
  while (fgets(line, sizeof line, f)) {
    char* e;
    unsigned long a = strtoul(line, &e, 16);
    if (e == line || *e != ' ')
      continue;
    if (a >= base && a < base + 4 * n && !((a - base) & 3))
      cnt[(a - base) / 4] = strtoull(e, nullptr, 10);
  }
  fclose(f);
  std::vector<Insn> in(n);
  for (size_t i = 0; i < n; i++)
    in[i] = decode(text[i], base + 4 * (uint32_t)i);
  // the core half of a pair (FP escape or fnop before it at 8 bytes) runs with it
  std::vector<uint64_t> runs(cnt);
  for (size_t i = 1; i < n; i++) {
    uint32_t op = text[i - 1] >> 26;
    if (!cnt[i] && in[i].k != PLAIN && ((base + 4 * i) & 7) == 4 && (op == 0x12 || op == 0x2c))
      runs[i] = cnt[i - 1];
  }
  // flow into an address from elsewhere than its conditional predecessor:
  // the plain instruction before it, a slot's delayed branch (call returns
  // land after the slot), branches to it; taken counts of the conditional
  // branches start at their count and are refined from their fall address
  std::vector<int64_t> taken(n, 0), into(n + 3, 0);
  std::vector<int64_t> fall(n, -1);
  for (size_t i = 0; i < n; i++)
    if (in[i].cond) {
      taken[i] = (int64_t)cnt[i];
      fall[i] = (int64_t)i + (in[i].k == COND ? 1 : 2);
    }
  auto slotOf = [&](size_t j) { return j > 0 && in[j - 1].k != PLAIN && in[j - 1].k != COND; };
  for (int round = 0; round < 64; round++) {
    std::fill(into.begin(), into.end(), 0);
    for (size_t i = 0; i < n; i++) {
      const Insn& x = in[i];
      if (x.k == PLAIN && !slotOf(i))
        into[i + 1] += (int64_t)cnt[i];
      // a call returns after its slot
      if (x.k == ALWAYS && x.tgt < 0 && (text[i] >> 26) != 0x10)
        into[i + 2] += (int64_t)cnt[i];
      if (x.tgt >= base && x.tgt < base + 4 * (int64_t)n) {
        size_t t = (size_t)(x.tgt - base) / 4;
        into[t] += x.cond ? taken[i] : (int64_t)cnt[i];
      }
    }
    bool change = false;
    for (size_t i = 0; i < n; i++) {
      if (!in[i].cond)
        continue;
      size_t a = (size_t)fall[i];
      // the address's count less the other flows into it
      int64_t other = into[a] - (in[i].tgt == base + 4 * (int64_t)a ? taken[i] : 0);
      int64_t nt = (int64_t)cnt[a] - other;
      if (nt < 0)
        nt = 0;
      if (nt > (int64_t)cnt[i])
        nt = (int64_t)cnt[i];
      int64_t t = (int64_t)cnt[i] - nt;
      if (t != taken[i]) {
        taken[i] = t;
        change = true;
      }
    }
    if (!change)
      break;
  }
  uint64_t total = 0, slots = 0, nops = 0;
  for (size_t i = 0; i < n; i++) {
    total += cnt[i];
    if (text[i] == 0xa0000000)
      nops += cnt[i];
    uint64_t s = in[i].k == ALWAYS ? runs[i] : in[i].k == TAKEN ? (uint64_t)taken[i]
                                                                : 0;
    slots += s;
    if (i + 1 < n && text[i + 1] == 0xa0000000)
      nops += s;
    if (each && (cnt[i] || s))
      printf("%08x %llu\n", base + 4 * (uint32_t)i, (unsigned long long)(cnt[i] + s));
  }
  if (each)
    return 0;
  printf("%llu %llu %llu\n", (unsigned long long)(total + slots), (unsigned long long)slots, (unsigned long long)nops);
  return 0;
}
