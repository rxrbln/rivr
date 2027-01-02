// rivr - what runs of WebAssembly on a thread, for hosts that leave its frames by a longjmp() of their own
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>

namespace rivr_wasm {

struct TrapFrame;
struct ExnFrame;

// Compiled code of a host links its own frames here
struct CallState {
  TrapFrame* trap = nullptr;
  ExnFrame* exn = nullptr;  // the innermost try block around the code that runs, of any instance
  uint64_t activation = 0;  // counts the outermost calls
};
inline thread_local CallState gCalls;

inline void saveFrames(void*& trap, void*& exn) {
  const CallState& c = gCalls;
  trap = c.trap;
  exn = c.exn;
}
inline void restoreFrames(void* trap, void* exn) {
  CallState& c = gCalls;
  c.trap = static_cast<TrapFrame*>(trap);
  c.exn = static_cast<ExnFrame*>(exn);
}

}  // namespace rivr_wasm
