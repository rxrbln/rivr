// rivr - bounded object file reads and regular archive traversal
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "comp/util.h"
namespace ld {
using Name = std::string_view;
struct Reader {
  Name path, bytes;
  bool archive = false;

  [[noreturn]] void error(const char* what) const {
    fatal("%.*s: %s", (int)path.size(), path.data(), what);
  }
  const u8* at(u64 off, u64 len) const {
    if (off > bytes.size() || len > bytes.size() - off)
      error("truncated linker input");
    return (const u8*)bytes.data() + off;
  }
  u32 decimal(Name field) const;
  void each(void* ctx, void (*visit)(const Reader&, void*)) const;
};
}  // namespace ld
