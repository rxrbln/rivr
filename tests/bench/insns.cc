// rivr - qemu TCG plugin: executed guest instructions, in total and per
// function (profile=FILE: the address, executed instructions and length of
// each executed translation block, which tests/bench/qemu-insns.sh maps to
// symbols). For comparing builds of one target under qemu, not a clock.
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <cstdint>
#include <cstdio>
#include <cinttypes>
#include <string>
#include <vector>
#include <map>
#include <utility>
extern "C" {
#include <qemu-plugin.h>
}

extern "C" {
QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
}

namespace {

// per translation block: its address, instruction count and executions
struct Block {
  uint64_t vaddr;
  uint64_t n;
  uint64_t execs;
};
std::vector<Block*> blocks;
std::map<std::pair<uint64_t, uint64_t>, Block*> byAddr;  // by address and length
std::string profile;

// plugin API 7 (qemu 11.1) dropped the plugin id from the callbacks
#if QEMU_PLUGIN_VERSION >= 7
void tbTrans(qemu_plugin_tb* tb, void*) {
#else
void tbTrans(qemu_plugin_id_t, qemu_plugin_tb* tb) {
#endif
  uint64_t va = qemu_plugin_tb_vaddr(tb);
  size_t n = qemu_plugin_tb_n_insns(tb);
  Block*& b = byAddr[std::make_pair(va, (uint64_t)n)];
  if (!b) {
    b = new Block{va, n, 0};
    blocks.push_back(b);
  }
  qemu_plugin_register_vcpu_tb_exec_cb(tb, [](unsigned, void* p) { ((Block*)p)->execs++; }, QEMU_PLUGIN_CB_NO_REGS, b);
}

#if QEMU_PLUGIN_VERSION >= 7
void atExit(void*) {
#else
void atExit(qemu_plugin_id_t, void*) {
#endif
  uint64_t total = 0;
  for (Block* b : blocks)
    total += b->n * b->execs;
  char line[64];
  snprintf(line, sizeof line, "insns: %" PRIu64 "\n", total);
  qemu_plugin_outs(line);
  if (profile.empty())
    return;
  FILE* f = fopen(profile.c_str(), "w");
  if (!f)
    return;
  for (Block* b : blocks)
    if (b->execs)
      fprintf(f, "%016" PRIx64 " %" PRIu64 " %" PRIu64 "\n", b->vaddr, b->n * b->execs, b->n);
  fclose(f);
}

}  // namespace

extern "C" QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t*, int argc, char** argv) {
  for (int k = 0; k < argc; k++) {
    std::string a = argv[k];
    if (a.rfind("profile=", 0) == 0)
      profile = a.substr(8);
  }
#if QEMU_PLUGIN_VERSION >= 7
  qemu_plugin_register_vcpu_tb_trans_cb(id, tbTrans, nullptr);
#else
  qemu_plugin_register_vcpu_tb_trans_cb(id, tbTrans);
#endif
  qemu_plugin_register_atexit_cb(id, atExit, nullptr);
  return 0;
}
