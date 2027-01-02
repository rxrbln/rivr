// rivr - First compiler of WebAssembly: one pass from the instructions of a function to machine code
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "wasm.h"
#include <cstdint>
#include <vector>

namespace rivr_wasm {

struct BaseInput {
  const Module& mod;
  uint32_t func = 0, imported = 0;  // its index, and how many functions are imported
  const std::vector<uint32_t>& funcTypes;
  const std::vector<ValType>&globals, &tables;
  int32_t* callsLeft = nullptr;  // as in CompiledModule, of this function
  void** hotFn = nullptr;
  int32_t quickRuns = 0;  // what *callsLeft begins with
  const void* const* truncFns = nullptr;  // conversions of floats: the trapping ones and the saturating ones, as 0xFC 0 to 7
  bool guardMem0 = false, isPolled = false;
};

struct BaseCode {
  struct Call {  // a relative address of 32 bits behind the opcode
    uint32_t at;
    uint32_t func;
  };
  struct HostCall {
    uint32_t at;
    const void* fn;
  };
  std::vector<uint8_t> bytes;
  std::vector<Call> calls;
  std::vector<HostCall> hostCalls;
};

// The code has the calling convention of the other compilers. False: the function has something that is left to these
bool baseCompile(const BaseInput& in, BaseCode& out);

// Code that notes a function in the context and goes to what ctx->codeFns has for it
void baseStub(uint32_t func, std::vector<uint8_t>& out);
// ... which is this until there is code: it asks for the function and goes on there with the same arguments
void baseFirstCall(BaseCode& out);
// The EntryFn of a type
void baseEntry(const FuncType& type, BaseCode& out);
// The code of an imported function: calls ctx->fastHosts (isDirect: always, canBeFast: if there is one), the function of
// another instance, or the host
void baseImport(const FuncType& type, uint32_t func, bool isDirect, bool canBeFast, BaseCode& out);
bool hasBaseCompiler();

}  // namespace rivr_wasm
