# rivr

A minimal native compiler, SSA optimizing code generator, and lightweight C++/Rust-like systems programming language.

Copyright (C) 2026 René Rebe <rene@exactco.de>  
Licensed under the GNU General Public License, version 2 ([COPYING](COPYING)).

## Goal

- **90%+ of gcc/clang performance at <5% of their size** (size budget: ~5 MB for the whole toolchain; current stripped `-O2` binary with all targets built in is ~2.4 MB, or ~1.8 MB for a single backend via `BACKENDS=`, ~130 KLOC of dependency-free C++17).
- **Self-contained native codegen**: own encoders, linker, ELF, Mach-O 64-bit & PE writers (with ad-hoc SHA-256 code signing for macOS), DWARF debug info, and in-process JIT — no external assembler, linker, or LLVM dependency.
- **Broad CISC, RISC & SIMD coverage**: Linux, macOS, Windows, the `krnl` microkernel and freestanding targets, from x86-64 AVX-512 and AArch64 SVE2 down to 32-bit classic RISC/CISC, DSPs (Blackfin), and 8-bit AVR.

## Architecture

```
  high-level language (generics, classes/RAII, move semantics, overlays)
        |  desugaring overlays
        v
  core language (statically typed, small)
        |  direct SSA lowering (Braun et al.)
        v
  RISC-like SSA IR (target-independent optimizer + loop/SLP vectorizer)
        |  instruction selection, linear-scan regalloc, list scheduling
        v
  machine code buffer --> static/PIE/dynamic ELF / .o / .so (AOT) or executable memory (JIT)
```

- **Front end (`front/`)**: C-like declarations, Rust-like precedence, `if`/`switch` expressions, RAII (`defer`, destructors, destructive `move` + local escape checking), single inheritance & virtual dispatch, monomorphized generics & variadics, operands evaluated left to right (an assignment's place before its value, but the calls of `a = b = f()` and `a, b = f()` before the places), inline `asm` (raw bytes/words with register constraints & clobbers), clang-style diagnostics (including `-Wnull-dereference`, `-Warray-bounds`, `-Wuse-after-free`, `-Wdangling`, `-Wsizeof-pointer`, `-Wself-assign`, `-Wduplicated-branches`, `-Wattributes`, for C `-Wincompatible-pointer-types`, `-Wdiscarded-qualifiers`, `-Wexcess-initializers`, `-Wpointer-integer-compare`, `-Wcompare-distinct-pointer-types`, `-Wreturn-mismatch`), and a built-in formatter (`rivr --format`).
- **C front end (`front/c/`)**: C11 sources (`rivr file.c`, `-c` objects for the system's linker, mixed with `.rv` files, whose `pub` functions C may call) through their own streaming preprocessor (table-driven O(1) lexer, raw-byte inactive `#if` skipping, and multiple-include guard optimization) and parser into the same typed syntax tree and everything after it. Own `<stddef.h>`, `<stdint.h>`, `<stdarg.h>`, `<limits.h>`, `<float.h>`, `<stdbool.h>`, `<stdalign.h>`, `<stdckdint.h>`, `<stdatomic.h>` (`lib/c/`), `-I` directories searched first, then `lib/c/` and, for the host only, `/usr/include/<multiarch>` (when detected by the build compiler) and `/usr/include`; `-D NAME[=V]`, `-U NAME`, `-include FILE`, `-std=`, `-x c` / `-` (stdin), `-fno-inline`, `-fno-tree-vectorize`, `-fno-tree-slp-vectorize`; `-std=c23` (`bool`, `nullptr`, `static_assert`, `typeof_unqual`, `auto` with the initializer's type, `constexpr` objects, `[[attributes]]`, `unreachable()`); `_BitInt(N)` up to 64 bits (in C, not `_Atomic`); `#embed` and `__has_embed` (in every C and C++ level; `limit`, `prefix`, `suffix`, `if_empty`; files are searched like headers); GNU statement expressions, case ranges, imaginary constants (`1.0i`), old-style (K&R) function definitions up to C17, `typeof`, `__auto_type`, `__label__`, labels as values (`&&label`, `goto *p`: one jump table per function), `#pragma pack`, `__attribute__((constructor/destructor/packed/aligned/section/always_inline/gnu_inline/may_alias/cleanup))` (`.init_array`/`.fini_array`; attributes that change semantics and are not implemented are errors, unknown ones a `-Wattributes` warning) and GCC's builtins for overflow checks, bit counts, floating-point classes, comparisons and rounding, object sizes and the C library's functions (`front/c/builtins.cc`). A function with only inline definitions (C11 6.7.4p7) gets a private copy in each file. Calls and definitions of functions with `...` and `<stdarg.h>` (`va_start`, `va_arg`, also of structs and unions, `va_copy`, `va_end`) work on x86-64, i386, AArch64, RISC-V 64 and 32, PowerPC 64 (both byte orders) and 32, 32-bit Arm, MIPS o32 and n64, SPARC V8 and V9, Alpha and m68k (System V / AAPCS64 ABIs, ABI-compatible with libc and sufficient to build and run Lua 5.5.1, SQLite 3.54.1, PCRE2 10.50, GNU Binutils 2.47, Zstandard 1.6.0, GNU Awk 5.4.2, curl 8.24.0 and GNU Bash 5.3); `_Generic` selection, wide string literals (`L"..."`/`u"..."`/`U"..."`), `_Atomic` objects, `__atomic_*`/`__sync_*` builtins and `<stdatomic.h>` (1–8 bytes on every hosted backend, native or lock-helper; errors on AVR, i860 and Blackfin; loads, stores and fences cost what their memory order needs, read-modify-write operations are always sequentially consistent), `_Thread_local` / `__thread` TLS (on all Linux targets but i860, hppa64 and avr32, on macOS including PowerPC, and on Windows, in objects, shared libraries, DLLs and the JIT), `__int128` on every target (with division, floating-point conversions, `switch` and constants), sections, weak variables and constructor priorities in ELF, COFF, Mach-O and Hunk objects, C99 variable-length arrays (also as parameters) / `__builtin_alloca` (on x86-64, i386, AArch64, RISC-V 64 and PowerPC), GNU extended inline assembly (checked x86 SSE–AVX2/AES/SHA/BMI, AArch64 integer/FP/vector/crypto, and RISC-V instructions and barriers, vectors as operands, local labels and jumps, `.byte`/`.long` data on every target, plus raw whole-bundle inline assembly on IA-64; operands in the registers that local `register T x __asm__("reg")` variables name; `asm goto` on x86, AArch64 and RISC-V, also with outputs; functions defined by `asm` at file scope, without references to other symbols or sections), and `long double` struct/union layout and alignment are supported. GNU C's vectors (`__attribute__((vector_size(N)))` of integers, `float` and `double`; `front/c/vec.cc`) are an overlay: a structure of an array of lanes, a whole expression of them one loop over the lanes that the vectorizer turns into vector code, with the operators on lanes and scalars, `v[i]`, casts between vectors of one size, `__builtin_shuffle`, `__builtin_shufflevector` and `__builtin_convertvector`. Vectors by value (also in structures and `...`) pass in the platforms' ABIs on x86-64, i386, AArch64, RISC-V, 32-bit ARM, 64-bit PowerPC and Windows (elsewhere only in `static` functions). Own Intel intrinsic headers (`mmintrin.h`, `xmmintrin.h` to `immintrin.h`) cover MMX, SSE through AVX2, SSE4.2 string ops, FMA, F16C, BMI, AES, SHA, PCLMULQDQ and AVX-512 (F, CD, BW, DQ, VL, VNNI). Remaining limitations include `__float128`, integer `_Complex` results on MIPS (`char` and `short`, n64 all), `weak` definitions/variables in some edge cases and `alias` attributes. Dynamic executables can link against system shared libraries with `-pie` / `-lNAME` / `--dynamic-linker`, or build `-c` objects for the system's linker.
- **C++ front end (`front/c/`)**: C++98/03/11/14/17/20/23 (`.cc`/`.cpp`/`.cxx`/`.C` or `-x c++`, `-std=c++98`..`c++23`, both own minimal headers in `lib/c/` and GCC 16 `libstdc++` + header-only `{fmt}`): `bool`/`true`/`false`/`nullptr`/`static_assert`, references (`T&`, `const T&`, `T&&` rvalue/forwarding references), namespaces (`::`, `using`, `extern "C"`), function & operator overloading with ADL (candidates ranked by conversion sequences, partial ordering of templates, addresses of overloaded functions), default arguments and Itanium C++ ABI name mangling (`_Z...`, including `[abi:cxx11]` tags and non-trivial by-value struct passing; expressions in template signatures are encoded as `u<length><text>`, so such templates do not link with other compilers' instances), classes/structs with two-pass inline & out-of-line methods, constructors/initializer lists, delegating and inheriting constructors, aggregates with base classes, function-try-blocks, in-class default member initializers, constant initialization of static objects (their initializers run at compile time on the IR, `comp/evalinit.cc`; what other files or changing objects decide stays dynamic), `thread_local` objects with constructors and destructors (each thread's own at its first use, through the Itanium ABI's `_ZTW`/`_ZTH` functions; `__cxa_thread_atexit` from the C++ library), `= default`/`= delete`, defaulted comparisons (`<=>` and the operators it gives), RAII destructors (`defer`), single, multiple and virtual inheritance with the class layout of the Itanium C++ ABI (virtual table groups at the key function, thunks, covariant results, VTTs), `virtual` / pure virtual methods and virtual destructors, pointers to members, `new`/`delete`/`new[]`/`delete[]`/placement `new`, `operator new`/`delete` of classes, C++ casts, `auto`/`decltype`/`decltype(auto)`/structured bindings, range-based `for`, lambdas (including generic lambdas, `[*this]` and pack captures), `constexpr`/`consteval`/`if constexpr` (constant expressions are lowered to IR and evaluated there, `comp/evalinit.cc`, so they may use whatever the language has; a `constexpr` object of any literal type is read-only data; reading an uninitialized variable in one is not diagnosed), access control of members and base classes, also in failed substitutions and type traits (friends by their names; not of pointers to members and class templates), `enum class`, `using` aliases, `if`/`switch` init-statements, raw string literals, `inline namespace` / nested namespaces, `wchar_t`, `noexcept`/`throw()` / ref-qualifiers, the `noexcept` operator, C++17 `noexcept` function types, evaluation order and fold expressions, pack expansions, C++20 concepts & `requires` clauses, zero-cost table-driven Itanium C++ ABI exceptions (`.eh_frame` + `.gcc_except_table` LSDA, `std::terminate` where one leaves a `noexcept` function; cleanups and frame tables for those that only pass through in every object and in programs with the C++ runtime, `-fno-exceptions` omits them; `x86-64`, `x32` and `i386`, an error elsewhere) and minimal RTTI (`typeid`, `dynamic_cast`, `_ZTS`/`_ZTI`), template-template parameters, GCC type-trait intrinsics, `__has_builtin`/`__has_attribute`, the headers of Boost, Eigen and `{fmt}` that need no coroutines (not supported) or intrinsic headers, GNU C++'s vectors (as in C, and `!`, `&&`, `||` and `?:` by lanes), and function/class/variadic templates (argument deduction, that of class templates from their constructors, guides and members, defaults, `>>` nested templates, out-of-line methods, full & partial specialization, SFINAE, two-phase name lookup, `STB_WEAK` linkage with ELF COMDAT section groups (`SHT_GROUP` / `SHF_GROUP` / `SHN_XINDEX`), Mach-O `N_WEAK_DEF`, COFF COMDAT, and dead weak-inline elimination), lowered into the same core AST — sufficient for `rivr` to compile all 85 of its own C++17 source files into a self-hosted stage-2 compiler passing 100% of the `x86-64` test suite, and to compile, link, and run `btop-1.4.8` (all 12 Linux C++23 translation units at `-O2` against GCC 16.1.0 `libstdc++` and header-only `{fmt}`).
  Class template member bodies defer instantiation until end-of-TU so forward-declared types may complete later, `return` supports implicit moves through converting constructors (with `< C++23` lvalue fallback), nested conditional expressions preserve value category during temporary elision, `auto (*p)[N]` deduces nested array pointers, C++20 parenthesized aggregate initialization works in constructors and placement `new`, and constant evaluation supports `__builtin_memcmp`.
- **Optimizer (`comp/`)**: SSA value numbering, constant/algebraic folding, TBAA (`-fstrict-aliasing`, including read-only `TC_RO`), C's signed sums and products as word indices without extensions (overflow is undefined; `-fwrapv` defines it), SROA, load/store forwarding (also of several narrower stores joined, plus existing-Phi load availability across joins), Load PRE, dead store elimination, hoisting of what both sides of a branch compute and store where that removes the branch or a side, inlining (size limits by call-site frequency; C's `inline` as a hint with a larger budget, also where it takes a local structure used in a loop out of memory, `always_inline` always; with cold-callsite suppression, cold-guard block cost discounting, interprocedural cold-exit deoptimization promotion and post-side-effect deopt chaining via `Block::isDeopt`/`IRFunc::callDeopts`, bounded 1-level tree-recursion self-inlining, cold-block outlining into `cold` helpers, and bounded relative growth for large callers), `Eq`/`Ne` select-arm algebraic folding, known-bits (tristate) abstract domain and bitwise-subset unsigned bounds folding, guarded unsigned `SExt→ZExt` narrowing, late signed/unsigned `narrowLoads` folding & exact IEEE-754 `IToF` rules, `(y + large64Base) + disp32` reassociation preservation for 64-bit addressing modes, countdown `LeS`/`LeU` exit-on-true LFTR & loop-invariant writable-pointer store sinking (`Opt::sinkLoopStores`), bounded specialization across nested calls for integer and boolean constants that control branches (from `-O2`, where a clone pays for its size by how often its sites run and what it decides, including branches on constants forwarded one level into inline functions), unused parameter elimination for generated functions, bottom-up `isConst`/`isPure` inference for private functions, propagation of conditional values through comparisons and shifts, branch-to-select conversion by a cost model (the selects' operations, the sides' speculated work and the latency added to a loop-carried dependence against the expected mispredictions; with profiles their measured rate) that accounts for dependent selects, argument promotion, loop rotation/unswitching/LICM/IV reduction/LFTR/unrolling (including short loops with early exits, trip counts chosen by a join, unswitching invariant comparisons in mixed conditions, eliminating redundant extensions of guarded counters, guarded unit-step countdowns and multi-accumulator reduction splitting; short known trip counts unroll where vector code does not pay), inline small-constant `memcpy`/`memset`/`memmove`/`memcmp` lowering before SROA/inlining, wide load/store and byte-swap recognition (over both `|` and disjoint `+` trees, byte swaps of registers by the origin of each byte), rotates by constant and variable counts, shifts by the word width less a count as shifts by its negation, switches and computed gotos on a constant table's value as one jump table over its index, conditions on one value joined as sets (values and branches) and bit or zero tests as one mask, narrow arguments and results without extensions where the ABI leaves their upper bits undefined (x86-64, AArch64), size optimization (`-Os`, `-Oz`), binary SSA IR serialization/loading (`--emit-ir`, `.rvir` input for AOT and `--jit`), static and profile-guided Pettis–Hansen/C³ call-graph function ordering, profile-guided optimization (`-fprofile-generate[=FILE]` / `-fprofile-use[=FILE]` for branch probabilities, hot `switch`-case peeling, speculative indirect-call devirtualization, and cold outlining), generic target-feature expansion & 64-bit legalization, and a loop (integer, sum, minimum and maximum reductions) + early-exit + 2/4-wide SLP vectorizer.
  Variadic functions allocate a register save area only when they use `va_start`.
  Stack slot coloring keeps this area separate from local variables.
- **Code generator (`codegen/`)**: shared instruction selection driver, linear-scan register allocator with splitting (including across multiple rare cold calls)/coalescing/spill-slot coloring/rematerialization/interval coalescing & binary-search galloping/monotone call-site walking, spill code cleanup across blocks (`codegen/spill.cc`: a partition of the slots and registers that hold the same value, dead loads and stores removed by liveness), machine LICM/CSE, merging of equal block tails (cross-jumping), shrink-wrapping (frames saved and restored in several places, only on the paths that need them, never within a loop; x86, AArch64, RV64, PowerPC, MIPS, Alpha), callee-saved registers of a rarely run part saved there instead of with the frame (stores into the frame behind the entry's pushes on x86; RISC-V, PowerPC, MIPS, Alpha), x86-64 `push`/`pop` prologues and SysV 128-byte red zone, AArch64 saves that move `sp` themselves, sibling tail calls (including `CALL_TAIL` guaranteed tail-call hints and indirect pointers on x86, AArch64, ARMv7, RV64 and PowerPC), x86-64, AArch64 (`arm64`), RISC-V 64 (`rv64`), and PowerPC 64 (`ppc64`/`ppc64be`) high-bit NaN-box tag-compare folding (`shr` + 32-bit `cmp`, `ubfm`/`sbfm` + `cmp`/`cmn`, `srli`/`srai` + `xori`/`slti`/`sltiu`/branch, `srdi`/`sradi` + `cmplwi`/`cmpdi`), multi-user masked tag-compare folding (including cross-block `F_TAGM` high-tag shift fusion), finite `IToF`/dominated-float NaN-box guard folding, exact modular `Op::Const` aliasing & DSE, pruned IDF SSA promotion (Cytron/CHK), deopt-aware `MBlock::isDeopt` cold frequency clamping, deopt-only spill weighting and tail block placement, function-wide base-constant anchor sharing (`ISel::initConstAnchors`), signed 8/16-bit memory-operand compare folding, generalized multi-compare & SSE float-compare `F_COND` branch fusion (`u32Mask` `TESTMI`, spill-safe `SETCC`) & cross-block `narrow32`/`fuse32`, O(N) counting/radix-sort linear scan with `minActiveEv`/`candMask`, compact 16-byte `ActiveEnt`, deferred `rematDefs`, `MFunc::hasDbg` & `Target` capability flags, and flat CSR / `thread_local` scratch, frequency-weighted `callSplit` copy hints and post-scan copy recoloring, thread-local pooled register allocator scratch and O(1) `frameSave` / deduplicated `replaceAllUses` / O(N) user compaction, and register-only 4-lane `Op::VPack` (`vpunpcklqdq` + `vinsertf128`/`vinsertf32x4`), per-function FP contraction (`IRFunc::contract`), target-independent `Op::Safepoint` GC/deopt stackmaps (`JitImage::lookupSafepoint()`), bottom-up interprocedural register-preservation propagation across local direct calls, zero-copy loop-invariant header exit-guard hoisting and exact ascending IV folding (`comp/opt_loop.cc`, `comp/opt.cc`), CPU-model list scheduler, delay-slot filler, ELF/DWARF/unwinder emitter (including relocatable `.eh_frame`/`.gcc_except_table` across x86-64, i386, AArch64, RV64 and PPC64), and lock-free parallel JIT (with gdb JIT debug registration, shared near-text `JitCodeCache` with free-list chunk reclamation, out-of-lock PLT emission, pre-hashed `JitSymTable`, lock-free `JitDualMapTable` branch patching, and lock-free `StrTab::intern` reads (page-isolating bundles on single-mapped W^X fallbacks while retaining 64-byte alignment on dual-mapped caches) with direct x86-64 `rel32` host and cross-bundle calls, single-pass `baselineRegalloc` for `CompileOptions::baseline`, slimmed `jitFast` passes, and runtime `JitImage::patchGot()` / `patchCall()` / `patchCallSym()` / `jitPatchRel32()` patching). `make librivr` builds a frontend-free static library (`librivr.a`, ~1.6 MB stripped for a single backend) exposing `compileIR()` (with fast `CompileOptions::jitFast`, Maglev-style single-pass SSA `CompileOptions::tierFast`, and single-pass `CompileOptions::baseline` tiers, plus pruned IDF SSA promotion & Braun et al. immediate trivial-phi elimination) and a lock-free thread-safe, non-fatal `jitCompileIR()` with host-symbol binding (`JitSym`) and `JitImage::lookup()` for embedding native SIMD JIT compilation directly from SSA IR (`make examples-vm` / `make test-vm` build and verify Lua 5.1-ish JIT, ES6+ JavaScript JIT with fast ASCII-first lexing & lazy function pre-parsing/on-demand delazification, Tier-1.5 `tierFast` SSA fast-start (up to 3,600 blocks) and staged huge-function OSR, zero-table aligned-slab sticky-bit generational minor GC with 256-byte in-header `cardBytes` + per-chunk mark & atomic per-slot `dirtyBits` bitmaps (self-healing `hasDirty`, zero-touch sweeping, SWAR `vmPopcnt64`) + BFS-seeded parallel marking + forward-order sentinel / round-robin interleaved concurrent background sweeping, zero-copy lazy `STR_ROPE`/`ConsString` ropes inside the 48-byte `JSString` header, inline SSA `STR_BUF_TAIL`, CFG-owned in-place `STR_BUF_OWNED` & short flat (`<= 23` B) string append, 256-entry direct-mapped `U16FastEnt` Latin-1 cache & inline 1–2 byte UTF-8 `charCodeAt(0)` probed in SSA IR (`str.length`, `charCodeAt`, `charAt`, `EK_STR`), const-folded enum & 1-char ASCII `Op::Switch` jump tables & zero-GC `js_str_indexof`, JIT compilation for `try`/`catch`/`finally` functions (`js_jit_try_entry`), `RET_NEVER` noreturn throw/overflow blocks, Tier-1 `useHomes` in-place rooting & dead-local killing on deopt edges, packed `ARR_I32` dense integer arrays, generic dense `JSVal[]` append & dense array-element shape monomorphism (`ARR_OBJ_MONO`/`ARR_OBJ_POLY`), (with inline append, `slowCallEpoch` outer-loop LICM, branchless inline `new Array(len)` init, and backwards int32 fill-loop & forward TypedArray copy-loop `H_TA_COPY_FWD` fast paths), `taEpoch`-guarded constant TypedArray pinning & speculative in-bounds `VK_INT`/bounds checks with shared bailout epilogues, ES6 arrow fast-path closure allocation, polymorphic higher-order closure elision, multi-level derived constructor unwrapping, pure leaf-loop & default-param pure-method inlining, empty/const-return method bitmask collapse, polymorphic `Op::Switch` inline devirtualization, forward-CFG 2-shape (`KnownObjShape`/`slotsPtr`) propagation & field-burst lazy deopt (up to 2,048 bc / 64 locals, 10-param `fixedArity`) with per-site `IC_NO_DEOPT` backoff, per-proto async epochs/`icGen` tracking and direct-mapped prototype root-shape caching, partial escape analysis with CFG edge-sunk materialization and nested inline constructors, shape-level `SHAPE_FAST_SET` guard elision, scoped compilation-time watchpoints (per-property prototype, `Array.prototype`, `watchNoTypedArray`, shape numeric-slot up to 512 slots via `nonNumExt`, monomorphic boolean-slot `nonBoolMask`, shape proto, constant-object, global-fold/TDZ/deletion, shared-cell `sharedUpvals` & single-closure dependencies) with selective `invalidateProtos()`, time-replenishing Tier-3 / IC-recompile token budgets & O(dirty) `minorDirtyProtos` / compacted `rootProtos` GC scanning, safe `js_jit_try_entry` `try/catch/finally` JIT with `findCallableBatch`, `canFlipPropIcMega` false-megamorphic prevention, `mergedSingleGrpGet` & `IC_LEN_TA` TypedArray length specialization, exact CFG `stackUvCell` reachability, `B_INSTANCEOF` `locKnownSid` shape refinement, `STR_LIT_ATOM` bitwise-eq-first strict equality, `FlatMap`/slab-backed fast IR lowering, inline 16K `MegaGet`/`MegaSet` megamorphic `PK_TRANS` transition caching (with `protoChainNoRO`/`protoChainNoAcc` and inline extended-slot growth), hybrid `EK_OBJ_OR_DICT` + `EK_DICT` (`Object.create(null)` & numeric-key `numPropIds`) + `exoticProtos` MRU + `EK_OBJ_STR` `PK_PROTO`, JIT-inlined 64-bit packed-key `MegaGet`/`MegaSet` probes & O(1) `globalThis` lookup, packed `jitFastKey` megamorphic indirect-call dispatch, direct non-ASCII `charCodeAt`/`charAt`, empty-base `CallSuper` elision, activation-local non-escaping closure trees (`CL_STACK`/`UV_STACK`) & delegating HO specialization (`CL_STACK_HO`) with backward local liveness & deferred `GcFrame` inline alloc, interprocedural cold-exit deopt promotion (`directRet`), zero-byte const-field object-shape monomorphism (`Shape::slotObjShape`, `monoObjWrites` inheritance, `H_MARK_OBJ_POLY`, `retObjShapeForMethod` reachability BFS) & natural-loop reverse-BFS `locKnownSid`/`locKnownNumMask` dataflow, fused `H_SINCOS` & `plainToPrimEpoch` shape cache, `Symbol.hasInstance` (`customHasInstDeps`) & `shapeImpliesProtoWatched` `instanceof` watchpoints, ES6 class EA across `CheckTdz`, branchless `"prefix"+int` `shortStrCache` probe & `instanceof Function` fast path, feedback-driven `T2→T3` hotness promotion (`js_promote_tier3`) & batched `AllocUpval` bursts & loose boolean equality fast paths, unboxed inlineable `intArrLoop` (`js_u_*`) helpers & `js_arr_copy_i32` reverse-copy loops, dominated multi-block coalesced TypedArray bounds checks & startup-initialized numeric global folding (`globalMutCount`), EA primitive prototype defaults & cold lazy factory materialization, direct `Op::CallInd` function-table calls & async call-site patch reconciliation (`reconcileJitPatchSites`), speculative i32/number globals, coalesced straight-line TypedArray bounds checks, `SmallObjSlotsPool` / expanded `SmallArrDataPool` pooled slots with concurrent-sweep prefetch, 2-part/partial-eval/forwarding derived constructors, fused property-argument polymorphic method dispatch, `Ctor.superConstructor.call` constant folding & branchless `select`, prototype-scoped shape-slot TBAA, striped `shapeNumEpoch`, Closure-Compiler/Prototype.js/1-part static forwarding constructors, and integrated `WebAssembly.*` JS API (including direct unboxed JS→Wasm calls, direct Wasm-ABI leaf compilation for pure numeric JS callbacks and universal direct Wasm-ABI thunks with `gGrowEpoch` guards, `Tag`/`Exception`, and Memory64), multi-class Java `.class` VM, and modular WebAssembly 2.0/3.0 + native 128-bit/Relaxed SIMD (including `VPerm` swizzle/shuffle, `VSplat`, `VInsertLane`, `VAccW`, `UAddSat`, `VUnpack`, `UAvg`, `MulHRS`, `FRound`, `RODATA` constant pool, and zero-overhead reversed-byte register representation on big-endian hosts with 16-byte `VPerm` such as `ppc64be` AltiVec/VSX) + closed-table devirtualization + inline Threads/Atomics (including big-endian `Op::Bswap` bitwise/cmpxchg and inline CAS loops for `add`/`sub`) + EH + tail-call + multi-memory/Memory64 SSA JIT (`examples/vm/wasm/`, `make libwasmjit`, portable across 64/32-bit and little/big-endian hosts via `Op::Bswap` and canonical LE `V128`) in `examples/vm/` sharing a heat-prioritized 1–4 worker `VmAsyncJit` pool, infant-mortality adaptive GC thresholds, `VmSmallU32Map`, 8-way PICs with cross-prototype dispatch merging, Clinger decimal parsing, full big-endian fast-path parity (endian-neutral `shortStrCache`/`shortSubCache`, SWAR `JSON.parse`, 64-bit fused object init, LE+BE 4-byte word-load fusion, and inline BE `String.equals`/`string.byte`), and exact negative-dividend `fmod`/inline `Math.pow` helpers across `vm_jit.h`/`vm_hash.h`/`vm_slab.h`, plus `vm_vrtl_jit.h` (`VmCompileCache` + `jitCompileFunc` single-function Tier-1/`tierFast` fast path, IA-32 EL-style hot/cold `VmCodeArenas`, lock-free `SIGSEGV` `VmTrapRegistry` for zero-branch `Op::LoadTrap`/`Op::StoreTrap` implicit null checks, `Op::PatchJmp` live CHA invalidation with CMS fault-counted fallback, and `CC_JIT` internal helpers), plus cross-pollinated VM optimizations (Lua sticky-bit generational card-marked `TableSlabPool`, shape-slot TBAA, inline `MegaSet`, weak cache sweeping, and local table escape analysis; JVM loop-header OSR, in-JIT tier-up counters, cross-method async inlining, 2–4 target runtime PICs, per-thread TLABs, and weak `shortSubCache` sweeping; JS multi-pool `runBumpCoalesce`, polymorphic receiver-shape loop unswitching, and zero-tombstone `StrLitTable`), plus `vm_safepoint.h`/`vm_watchpoint.h`/`vm_diskcache.h` (precise `Op::Safepoint` stackmap CFI unwinding & hybrid GC scanning in JVM and Lua, zero-branch `Op::LoadTrap` `VmWatchEpoch` guard pages with Wasm SIGSEGV chaining across JS/Lua/JVM, and opt-in FX!32-style persistent relocatable `Obj`+profile `.opt`/`.prf` disk caching via `RIVR_JIT_CACHE_DIR`), plus `vm_cacheir.h` (immutable Mini-CacheIR snapshots with off-thread worker lowering in `VmAsyncJit`, lazy out-of-line shared megamorphic handler stubs in Lua/JS, deopt-to-baseline preservation with caller-cascade hysteresis, 2-way polymorphic trial inlining, and post-inlining cold-branch/bailout PEA allocation sinking), and unified cross-VM infrastructure & portability across `vm_slab.h`/`vm_hash.h`/`vm_jit.h` (shared `VmPatchIndex`, `VmShortStrCache`, `VmFlatMap`, `VmStrInternTable`, `vmInternCallSig`, safepoint-aware `vmPeelSelfCalls`/`vmPeelHotLoop`, `vmScanCStack`, `vmWithStack` stack-isolated JIT compilation, and RISC-V/ARM32/SPARC `vmClearRegisters`); `make bench-lua`, `make bench-js`, and `make bench-jvm` benchmark them against system Lua/LuaJIT, QuickJS/Node, and OpenJDK).
- **Standard library & tools (`lib/`, `tests/tools/`)**: freestanding Linux syscall runtime, memory/collections, `fmt`/`printf`, `regex` (lazy DFAs with a Pike VM for groups; POSIX, Perl and UTF-8 syntax), `deflate`, `crypto`/`tls` (with X.509 certificate, RSA/ECDSA signature, hostname/SAN, and CA chain verification), `net`/`http2`, `uring`, IEEE `math`, and 133 Unix utilities (`sh`, `awk`, `sed`, `grep`, `vi`, `tmux`, `rurl`, `ssh`, `sshd`, `sftp-server`, `tar`, `gzip`, `make`, `fdisk`, …).
  On a terminal, `ls` fits columns to the window width. Use `-1` for one
  entry per line, the default for pipes and redirected output.
  In interactive `sh`, Ctrl-R searches this session's history. Type a substring,
  press Ctrl-R again for an older match, or Ctrl-G to restore the draft.
  Tab and Shift-Tab cycle through completions in opposite directions.
  The SSH-2 server signs the exchange hash with an ephemeral ECDSA P-256
  host key. OpenSSH and rivr clients can run commands or start a shell
  with or without a PTY. On Linux, `sshd` runs `/bin/sh` with the client's
  `TERM` for PTY sessions. On krnl, it spawns the native `sh` boot module
  for commands and interactive PTYs, and `/ext2/bin/sh` for piped shells.
  On kernels with controlling terminal support, PTY sessions use their own
  slave for `/dev/tty` and piped sessions detach from the server terminal.
  Both systems handle terminal window changes. Each `tmux` pane runs with
  its own controlling terminal. On krnl the default pane shell is `/boot/sh`.
  With krnl named PTYs and kForkSession, `tmux new -s work` starts a
  persistent session. Ctrl-b d detaches, `tmux ls` lists your sessions and
  `tmux attach -t work` resumes on another terminal. Use `new -d` to start
  detached and `kill-session -t work` to end the session and its jobs.
  Ctrl-b [ opens the active pane's 2,000-line scrollback. Use arrows or
  Page Up and Page Down to browse, g/G to jump to either end and q to resume.
  `sshd` starts `sftp-server` (SFTP version 3) as the user for `sftp` and for
  the `scp` of OpenSSH 9 and later; `--sftp-server` names another command.
  `scp --help` lists the server modes for receiving (`-t`) and sending
  (`-f`) files and the directory target flag (`-d`).
  `rsync` speaks protocols 30 and 31 with other rsyncs: over a remote shell
  (`-e`, `ssh` by default), as the server such a shell starts, and as the client
  of an rsync daemon; with deltas, `-z` (zlib), `--delete` and filters.

The `fround` and `prefetch` builtins take constant integer modes. Semantic
analysis folds the mode before lowering, so `2.0 as i32` selects the same
rounding as `2` (ceiling).
Scalar floating-point `FMin` and `FMax` carry a mode: ordered comparison
(x86-64, i386 with SSE2, AArch64, PowerPC VSX, SPARC V9/V8+, Alpha, MIPS IV/r1+,
IA-64), IEEE 754-2008 `minNum`/`maxNum` (`fmin`/`fmax`,
`__builtin_fmin`/`__builtin_fmax`, native on AArch64 and RISC-V F/D/Zfh, also
used for safe-constant clamps), and IEEE 754-2019 `minimum`/`maximum`
(`fminimum`/`fmaximum`, `__builtin_fminimum`/`__builtin_fmaximum`, native on
AArch64, RISC-V Zfa and PowerPC VSX ISA 3.0); unsupported modes expand
generically.
A written `prefetch` (`__builtin_prefetch` in C) stays on every target whose
baseline has the instruction. `--cpu +prefetch` adds those `-O3` makes for loops.
The software implementations of square root and fused multiply-add
share the same bit-cast helpers.

Loops over pointers (`while (p < e)`, `p != e`), with several counters,
`i <= n`, `i != n`, counters going down (`while (n--)`) and `do` loops
become loops of one counter for the vectorizer (`comp/linear.cc`), narrow
indices with a run-time check that they do not wrap. A bound `<=` that may be
the largest 32-bit value on a 32-bit target, where the loop would not end,
stays scalar. A counter or sum that the
loop keeps in memory lives in a register in a vectorized copy of the loop, which
runs where nothing overlaps it; a value the loop only loads (`a[i] ^= s->k`) is
loaded once there. Byte swaps are lane operations, and values
computed before a widening are computed in the narrow lanes.
The vectorizer handles unswitched counted loops, private vector accumulators
across loop branches, adjacent array-row disjointness, descending unit-stride
accesses (mixed with ascending ones on fixed width units only), integers of up to 32 signed bits to float
lanes (SSE2 too), and clamped float-to-integer lane conversions. Sums of
products of signed halfwords or bytes add pairs of them in words (`pmaddwd`,
`vmsumshm`).
For unsigned byte and halfword inputs, the widened expression
`(a + b + 1) >> 1` can use a single rounded average on SSE2, NEON or
AltiVec. In alpha blending, NEON can combine a right shift and add.
SSE2 can replace both shifts and the add with `pmulhuw` when the sum fits.
The vectorizer checks constant weights for two- and four-byte groups.
Four-byte pixel groups can stay packed for a dot product with constant
weights on AltiVec (`vmsumubm`), AArch64 NEON (`--cpu +dotprod`, `udot`)
and x86-64 (`--cpu +avx512vnni`, `vpdpbusd`). The x86 path can bias
pixels to use unsigned weights above 127 and restore the offset in the sum.
AVX-512BW combines the low halves of two vectors of 32-bit sums with
`vpermt2w`. On AVX2, neighboring byte dot products can share one pack and
store when the input and output ranges are disjoint.
When deferring all stores in an unrolled vector loop would exceed the register
budget, it can defer smaller batches so adjacent narrowing stores still pair.
When several stores combine into one vector, each narrowing step keeps
the proven signed or unsigned range of its inputs. On x86 this allows
a direct pack when saturation cannot change the result. Other values
keep the shifts needed for truncation.
For independent fixed-width integer loops with one output, the cleanup loop
can end with a full vector overlapping the preceding results. Short inputs
and overlapping input and output ranges keep their scalar remainder.
For loops with runtime overlap checks and a constant signed start, the
entry guard can also check that a full vector fits. When the unrolled
loop covers the whole range and its counter is unused afterwards, it
skips the cleanup loop and its additional overlap checks.
Scalable vector loops advance a counter used after the loop by the
number of active lanes, including in the final partial vector.
The vectorizer also lowers unsigned absolute differences and widened byte-sum
or SAD accumulations across x86 (`psadbw`), AArch64 NEON/SVE (`uabd`,
`uadalp`, `uabal`, `udot`), ARMv7 NEON (`vpadal.u8`, `vabal.u8`), PowerPC
AltiVec (`vabsdu*`, realigned loads, search loops, VMX `f32`
compares/min/max/conversions/FMA/estimates, and in-order `e5500`/`e6500`
models), SPARC VIS (`pdist`), Alpha MVI (`perr`), IA-64 (`psad1`), and
Blackfin (`SAA` chains and misaligned rows), along with fixed-width and
scalable (SVE/RVV) integer min/max reductions, float early-exit searches,
lane rounding, `f32`-in-`f64` widening, and 16-bit high-half multiplies for
constant division.
Scalar runtime unrolling can reuse the same temporaries for consecutive
copies and fills with constant-offset addresses, even when unrelated values
are live across the loop. For a single store of a floating-point expression,
the unroller can also count its single-use inputs against the floating-point
register budget separately when the start is constant and the full unroll
factor fits. Guarded strided loops can test the span before
rounding it to a whole number of unrolled groups.
Indexed addressing can fold a shared base and index into field accesses
across branches even when another path needs the computed pointer.
On x86, different conditional moves can share the same register comparison.
On x86-64, a 32-bit operation can supply a zero-extended result even when
other users also read the low bits.
ARMv7 uses `rbit` for bit reversal and combines it with `clz` to count
trailing zeros. Power ISA 3.0 uses `cnttzw` and `cnttzd`. On ARM and i386,
one unsigned multiply supplies both halves of a 32×32-bit product.
On x86-64 with AVX-512, `vcvtusi2ss` and `vcvtusi2sd` convert an unsigned
64-bit integer from a register or memory directly to a float.
After branch relaxation, the emitter can move inner loop alignment padding
to an earlier gap that execution skips, keeping the previous loop's fetch
span intact. Without a gap, it can move whole alignment units to the outer
loop entry. On x86-64, inner loops with more than
12 instructions are shifted so no 64-byte op-cache window exceeds that limit.
On x86-64, linear scan prefers bases that can encode scaled accesses
with no displacement byte when the offset is zero.
SLP discounts shared loads when costing a vector copy. When scalar uses
are conditional, it can extract words from the vector on the paths that
need them.
On x86, an unsigned comparison against the midpoint of the word range
can test the sign flag directly.
On AVX-512, packed floating-point arithmetic uses 128 or 256 bits when
all consumers need only those low lanes. Folded loads keep their exact
width.
When packed floating-point arithmetic fits in 128 bits, the allocator
prefers the low registers so unmasked operations can use shorter VEX
encodings.
Byte scans can merge the input vectors before testing their sign bits,
avoiding separate comparison masks on x86. Once earlier vectors have
passed, the sign bits of their OR with the next vector identify its
first failing byte. Reusing these partial results saves two register
copies on SSE2 and lets AVX2 and AVX-512 fold loads into OR operations.
Bounded scans with one unconditional load can start with a vector when
the bounds and page checks pass. SSE2 and AVX2 can reuse the sign mask
from the branch to locate the first failing byte.
On AVX-512, the single-vector loop that leads into a scan's aligned
4×64-byte loop loads 32 bytes (`VecUnit::entry`) and tests that many
lanes: byte signs by `vpmovmskb` as on AVX2, compares by a narrower
`kortest`. Short runs avoid the latency of moving a k register's mask and
loads split across cache lines (utf8 `valid` on mixed text: 835M to 748M
cycles on Zen 5, AVX2 701M).
When a non-first-faulting early-exit scan has a single lane exit and no
loop value other than its index escapes, `VFirst` branches directly to
that exit block with SSA repair instead of re-entering the scalar header.
At `-O2` and above, a bounded switch index can address a dense table
directly. Unused high entries select the default without a separate
range check. The extra entries share one control-flow edge.
At every level a switch's compares start from what is known of its value:
a state joined around a loop from a few constants needs no range check.
Scalar passes also combine byte accesses in straight-line `inline` helpers
before costing, lower single-bit products to masks, fold conditional bit
toggles into a shifted XOR even when another path skips the store,
discard masks overwritten by later bitwise operations, fold complementary
and overlapping masked unions (`(x & c1) | (x & c2)`, disjoint `Add`/`Xor`),
propagate exact branch conditions into phi
operands, bound guarded unit-step induction variables (through casts and
signed limit offsets), fold power-of-two and bounded remainder-zero tests,
carry shifted/masked load expressions across read-only loops, sink stores
to local fields even when a word read spans two adjacent halves, keep
both halves in one register when a copy shifts the word by one field,
keep local buffers private across noncapturing private calls,
and lower 32-bit targets' 64-bit (and soft 32-bit) division via Möller–Granlund
reciprocal multiplication.
Machine LICM tracks call-preserved register pressure separately from peak
loop pressure (with one register of callee-saved headroom) and prioritizes
blocks executed every iteration ahead of conditional blocks, letting
loop-invariant addresses hoist cleanly out of loops with calls.
Signed division and remainder by ±2 use the dividend's sign bit directly
for rounding toward zero. The optimizer folds comparisons on phi values
when every incoming edge proves the same result. At `-O2` and `-O3`, a
loop can inline a larger helper with loops of its own when the call is
its only use and the body fits the inlining budget.
A callee's size limit follows its call site's frequency (40 in a loop's body,
27 in straight-line code, 16 behind rare branches; SQLite's text -9.6%). A leaf
is copied up to twice the limit in a loop, and elsewhere by the part of the
time spent in caller and callee that its call sequence takes (all of it at 1/8).
The inliner also revisits leaf calls when inlining a wrapper exposes a
constant argument, including through a signed or unsigned extension.
The same growth limits apply.
A private function can forward a pointer to another private function
without making it escape if every receiving parameter is known to keep
the pointer local. The call can still read and write through the pointer.
At `-O2` and above, loop-only integer setup can move past the entry guard
into the preheader. A left shift can cancel a smaller right shift, signed
or unsigned. If the discarded bits are not known zero, the optimizer masks
them when the reduced scale folds into an add. A shared address can stay
in one register across branches when its scale needs a separate shift.
After eliminating redundant loads, jump threading can bypass repeated
tests. It keeps phi values from different blocks distinct even when they
have identical inputs, since different edges can select those inputs.
Static branch prediction follows an unconditional jump to a shared call.
A call reached on both paths gives neither path a preference.
Duplicating a short return on the only path with a call lets the other
paths avoid saving and restoring registers.
At `-O2` and above on System V x86-64, linear scan can keep values in
caller-saved integer registers that all callees leave intact. The compiler
tracks writes in previously compiled private functions. Indirect calls,
inline assembly and unknown callees retain the full ABI clobber set.
Under register pressure, linear scan compares saving a value around calls with
spilling or evicting other live values and reuses stack slots for saves around
separate calls.
When a caller-saved register is otherwise free, linear scan also compares
the geometric means of total and per-instruction costs before evicting
a long-lived value to avoid a save around a call.
Opening a callee-saved register competes with its alternatives by their
loads and stores (the value in memory, a register of cheaper values, a
store around one rare call), frequencies outside the entry block counted
twice as estimates. What a register's saves cost comes from the target
(`Target::saveInsns`: AArch64 saves pairs) and from where they run: each
register's regions where registers are saved apart, else the frame's regions
(PowerPC, i386: a short path outside them takes no saved register).
After the scan finishes, a post-scan copy-recoloring pass recolors
intervals to free copy-partner registers (propagating later-allocated
callee-saved colors back to earlier intervals) when doing so strictly
increases coalesced copy weight without adding spills or register saves.
Before the scan, from `-O1`, vregs related by copies whose live ranges do not
intersect are merged, the most frequent copies first (Chaitin's coalescing):
a loop's phis and the values copied into them are one value with one weight,
one register or one slot, and their copies are gone. Values copied from and to
different physical registers stay apart, as do constants that are loaded again
at their uses. After the scan a value left in memory takes the register where
its accesses outweigh those of the values it puts out (a second chance by
total cost); a value that needs a register in any case puts out what costs
least in memory or is stored around its call.

With `--verify-ir`, an SSA failure names the last completed optimizer group.
The checkpoints cover scalar simplification (`opt-scalar`), loop transformations
including vectorization (`opt-loops`), control flow (`opt-control`), memory
optimization (`opt-memory`) and successful straight-line vectorization
(`opt-slp`). They run in both the normal per-function pipeline and the batch
pipeline used by `--dump-ir`. The final `opt` check still runs after cleanup.

## Targets

Use the compiler to see which targets, CPUs and extensions it accepts.
The default target is the host (`rivr --host-target`), or `rv64` if unknown.

```sh
build/rivr --list-targets
build/rivr --target arm64 --list-cpus
build/rivr --target arm64 --cpu cortex-a53 --list-features
```

Each line has tab-separated fields. `--list-targets` gives the target name,
the backend to use with `make BACKENDS=...` and its status (`built` or
`not-built`). `--list-cpus` gives each model and any extensions it adds
as a comma-separated list. `--list-features` gives usable option and
argument pairs. The `--cpu +EXT` rows list available ISA extensions.
The `--no-feature NAME` rows show active features that can be disabled
to test generic code, taking the selected CPU and options into account.

`__builtin_trap` is the target's trapping instruction (SIGILL or SIGTRAP on
Linux), an endless loop on AVR, Blackfin, i860 and BPF.

On x86-64 and x32 ELF, C `long double` uses x87 extended precision in 16 bytes.
Arguments use aligned stack slots and results return in ST(0). Literal
evaluation requires a bootstrap host with the x87 long double format.
Complex returns and conversion to `_Float16` remain unsupported.

On `x32` pointers are narrower than registers (`ObjTarget::ptr32`, by
default a pointer fills a register). In registers their values stay
zero-extended, as the psABI passes them; an access counts its address modulo
2^32, by the address-size prefix (`67`) where the address is not known to be
in range. The system calls are the kernel's x32 ones (`CONFIG_X86_X32_ABI`),
objects link with `ld -m elf32_x86_64`.

| `--target` | Architecture & Extensions | Output |
|------------|---------------------------|--------|
| `x86-64` / `x86-64-krnl` | AMD64 + SSE2; optional AVX, AVX2, AVX-VNNI, AVX-512 (+FP16, VPOPCNTDQ, BITALG, VNNI, VPCLMULQDQ), FMA4, F16C, BMI1/2 (`mulx`), LZCNT, MOVBE, ERMS/FSRM (`rep movs*`/`stos*`), MMX, 3DNow! | ELF64, `.o`, `.so`, JIT |
| `x32` | The x86-64 psABI's ILP32 model: 64-bit registers with 32-bit pointers, `long` and `isize`; extensions as `x86-64` | ELF32 (`EM_X86_64`), `.o`, `.so` |
| `x86-64-macos` | Intel macOS AMD64 + SSE2; optional AVX, AVX2, AVX-VNNI, AVX-512 (+FP16, VPOPCNTDQ, BITALG, VNNI, VPCLMULQDQ), FMA4, F16C, BMI1/2, LZCNT, MOVBE, ERMS/FSRM (Darwin/XNU ABI & syscalls, dylib imports by name, `LC_DYLD_INFO_ONLY` PIE, `-g` `__DWARF`) | Mach-O 64, `.o`, `.dylib`, JIT |
| `x86-64-windows` | Windows AMD64 + SSE2; optional AVX, AVX2, AVX-VNNI, AVX-512 (+FP16, VPOPCNTDQ, BITALG, VNNI, VPCLMULQDQ), FMA4, F16C, BMI1/2, LZCNT, MOVBE, ERMS/FSRM (system calls by name import DLL functions, `kernel32.dll` runtime, `-g` DWARF) | PE32+ `.exe`, `.dll`, COFF `.obj`, JIT |
| `i386` / `i386-krnl` | 32-bit x86 (i486 + x87 stackifier); optional cmov, BMI1/2 (`mulx`), MOVBE, ERMS/FSRM, MMX, 3DNow!, SSE/SSE2/SSE3/SSSE3/SSE4.1/SSE4.2 | ELF32, `.o`, `.so`, JIT |
| `i386-dos` | 32-bit x86 under a DPMI 0.9 host (MZ stub + ELF32 flat 4 GiB segments, `int 21h`/`31h` runtime) | MZ+ELF32 `.exe`, JIT |
| `i386-windows` | 32-bit Windows x86 (i486 + x87 stackifier); optional cmov, MMX, 3DNow!, SSE/SSE2/SSE3/SSSE3/SSE4.1/SSE4.2 (`--os-version 4.0` for Windows 95/98/Me, `5.1` for XP; system calls by name import DLL functions, `kernel32.dll` runtime, `-g` DWARF) | PE32 `.exe`, `.dll`, COFF `.obj`, JIT |
| `arm64` / `arm64-krnl` | AArch64 + NEON (vector bitops); optional FP16, FHM, dotprod, I8MM, SHA3 (`eor3`/`bcax`/`xar`/`rax1`), PMULL, CSSC, MOPS (`cpyfp`/`setp`), SVE (`revb`, bitops), SVE2 (`pmullb`/`t`, 3-input bitwise) | ELF64, `.o`, `.so`, JIT |
| `arm64-macos` | Apple Silicon AArch64 + NEON; optional FP16, FHM, dotprod, I8MM, SHA3, PMULL, CSSC, MOPS (Darwin/XNU ABI & syscalls, dylib imports by name, ad-hoc SHA-256 signing, `-g` `__DWARF`) | Mach-O 64, `.o`, `.dylib`, `MAP_JIT` |
| `arm` | ARMv7-A (A32) + VFPv3-D16 (`gnueabihf`); optional idiv, VFPv4 (FMA and native f16 ↔ f32 conversions), FP-ARMv8 rounding (`fpv8`), NEON (`vld2..4`/`vst2..4`, bitops), ARMv8-A `crc`/`pmull`, ARMv8.2-A `dotprod`, `i8mm`, and `fp16` | ELF32, `.o`, `.so`, JIT |
| `rv64` / `rv64-krnl` | RISC-V 64 (RV64GC, narrow logic lanes in doublewords); optional Zba/Zbb (`orc.b`)/Zbc/Zbkb/Zbs, Zcb, Zicond, Zfa, Zfh, Zacas, Zabha, V, Zvbb (`vwsll`), Zvbc, Zvfh | ELF64, `.o`, `.so`, JIT |
| `rv32` / `rv32-krnl` | RISC-V 32 (RV32GC, ILP32D); `--cpu -EXT` removes M, A, F (with D), D or C (ILP32F and ILP32 with soft floats, down to RV32I); optional Zba/Zbb/Zbc/Zbkb/Zbs, Zcb, Zicond, Zfa (`fmvh.x.d`/`fmvp.d.x`), Zfh, Zacas, Zabha, V (no 64-bit integer lanes), Zvbb, Zvfh | ELF32, `.o` with architecture attributes, `.so` |
| `ppc64` / `ppc64be` / `ppc64-krnl` | PowerPC 64 LE/BE (POWER4 baseline); optional AltiVec (`vperm` reverse/zip), POWER8 VSX (`vpmsum` scalar/vector `clmul`, bitops), POWER9/10 ISA 3.0/3.1 (`isa3`, `isa31`, FP16 conversions, `xxeval`, prefixed `paddi`/`pld`/`pstd`/`xxspltiw`) | ELF64 (ELFv2), `.o`, `.so`, JIT |
| `ppc` / `ppc-krnl` | 32-bit PowerPC BE (G3/G4 FPU); optional AltiVec | ELF32, `.o`, `.so`, JIT |
| `ppc-macos` | Mac OS X 10.4 / 10.5 on 32-bit PowerPC (Darwin/XNU syscalls, dylib imports by name, `-g` `__DWARF`) | Mach-O 32, JIT |
| `mips` / `mipsel` / `mips-krnl` / `mipsel-krnl` | MIPS II o32 BE/LE + FPU; optional MIPS32 / MIPS32r2, MSA (128-bit SIMD) | ELF32, `.o`, `.so`, JIT |
| `mips64` / `mips64el` / `mips64-krnl` | MIPS IV n64 BE/LE (R5000) + FPU; optional MIPS64r2, MSA (128-bit SIMD) | ELF64, `.o`, `.so`, JIT |
| `sparc` / `sparc64` / `sparc64-krnl` | SPARC V7/V8/V8+ (32-bit) & V9 + VIS 1/2/3/4, FMAF, CBcond (64-bit) | ELF32/64, `.o`, `.so` |
| `alpha` | DEC Alpha EV56 (BWX); optional EV6 FIX/CIX/MVI | ELF64, `.o`, `.so` |
| `hppa` / `hppa64` | PA-RISC 1.1 (32-bit, +FMA, MAX-1/2, long-call stubs) & PA 2.0 (64-bit, MAX-2 halfword SIMD) | ELF32/64, `.o`, `.so` |
| `ia64` | Itanium 2 (explicit bundles, `br.ctop`/`br.wtop` software pipelining, predicated execution, multimedia & FP SIMD) | ELF64, `.o`, `.so` |
| `m68k` | Motorola 68020 + 68881/68882 FPU (`--cpu -020` for 68000, `+040`, `+060`, `-fpu` for software FP) | ELF32, `.o`, `.so` |
| `m68k-amigaos` | AmigaOS 2.04+ on 680x0 (`--os-version 1.3` for AmigaOS 1.3; Exec/DOS runtime, `--cpu -020`/`-fpu`) | Amiga Hunk executable, JIT |
| `sh4` | SuperH SH-4 + FPU (`fipr` single-quad inner products, `dmuls.l`, `swap.w`, optional `prefetch`) | ELF32, `.o`, `.so` |
| `i860` | Intel i860XR (pipelined FP, dual-instruction mode, 2-lane FP SIMD) | ELF32, `.o` |
| `bfin` / `bfin-krnl` | Analog Devices Blackfin (ADSP-BF5xx, `LSETUP`, 2×16-bit DSP SIMD, soft-float) | ELF32, `.o` |
| `avr` | 8-bit AVR (ATmega2560, 16-bit words, Harvard `dataVA`, freestanding PoC) | ELF32, `.o` |
| `avr32` | Atmel AVR32 (AP7000 / AVR32A, 16/32-bit big-endian Linux ABI, soft-float) | ELF32, `.o` |
| `bpf` / `bpfel` / `bpfeb` | eBPF LE (`bpf` aliases `bpfel`) or BE, optional `v4`, `kernel` | ELF64, `.o` |

Backends that supply runtime helpers declare which generic operations
they replace alongside the helper source. The compiler adds the remaining
software fallbacks from `comp/prelude.cc`.

### krnl targets

For C++ objects, use `rivr --target x86-64-krnl -ffreestanding -std=c++20 -c file.cc`
with the target's include directories; in freestanding mode `lib/c/limits.h`
supplies numeric limits without searching for a second system header.

On `i386-krnl`, the entry stub skips the return address and task argument that
krnl places below the aligned process stack. This gives `main` the loader's
`argc` and `argv` and preserves stack alignment for calls.

The krnl runtime uses synchronous shared-memory completions for binary I/O,
the console control endpoint for terminal modes and the clock devices for
real and monotonic time. It requires krnl support for `kSqeFlagWaitReply`,
exclusive creation, creation modes, no-follow stat and packed `kSpawnArgv`
arguments. Child processes inherit the kernel environment.

On krnl with foreground terminal control, interactive `sh` directs Ctrl-C
to the external command it is waiting for. Older kernels still run the
command and wait for it without changing the terminal's foreground PID.

On krnl, `statx` uses permission bits supplied by the filesystem through
`kStatMode`, so shell PATH searches respect NFS execute bits. On kernels
without this extension the existing boot and ext2 lookups still apply.

On krnl, `statfs` uses `kStatMount` to follow symbolic links and reads
the target filesystem's binary `.fsinfo` record. The shared `df`
reports the root filesystem by default. Use `df .` for the current
directory or `df -i FILE` for inode usage on the filesystem holding FILE.
The installed name on krnl is `df-rivr`.

On krnl, `statx` requests modification times through the optional
`kStatMtime` output. Older kernels retain the ext2 lookup and return zero
for files without timestamp metadata.

Files keep their position in the kernel (`kFilePosition`), so processes that
share an open file read and write it one after the other.
The shell saves descriptors across temporary redirections with `F_DUPFD`,
which uses krnl's `kDupLowest` operation.

On krnl, exec and spawn accept executable scripts with a `#!` line. The
interpreter receives one optional argument, the script path and the
original arguments after argv[0]. At most four scripts may be nested.
When the disk is mounted at `/ext2`, shell sessions bind the installed
`bin`, `usr` and `lib/rivr` directories at their conventional paths if
absent. This lets scripts use `/bin/sh` and `/usr/bin/env sh`, and lets
the native compiler find both the standard library and its krnl overlay.

The shell and standalone `printf` share a formatter. Signal handlers
mark traps pending. The shell evaluates them after commands, and an
interrupted `wait` returns 128 plus the signal number. Subshells reset
caught actions and retain ignored signals.

`cp -a`, `tar -x` and `cpio -i` restore numeric ownership as root before
setting modes. Copies and tar extraction restore modification times.
For cpio extraction use `-m` to restore them. Archive directories receive
their final attributes after their contents. Symlinks use no-follow
operations where supported. On krnl, links keep their creation metadata
because the filesystem interface lacks those operations.

The krnl overlay reads the running kernel's name, release, revision,
architecture and hostname through `kUname`. UID 0 can set a hostname
of 1–64 bytes without whitespace or control characters. It lasts until
reboot. A timed TCP connect uses nonblocking control I/O and waits for
the data descriptor to become writable. `nc -w` accepts fractional seconds.

The krnl overlay uses `kFtruncate` for file resizing.
`uptime` reads `/proc/uptime` and `/proc/loadavg`. The process helpers for
`time`, `timeout` and `watch` use native spawn and wait operations. With
`kWaitCpuTicks`, `time` reports combined CPU time in 10 ms increments.
`less` and `more` read keys from the terminal on standard input. With piped
input, they use the shell's read/write terminal on standard output.

IPv4 UDP uses krnl's `/net/udp/datagram` service. The overlay supports
binding, sender addresses, timed polling, nonblocking receive and limited
broadcast. Payloads are limited to 1,472 bytes. `ntpdate -q SERVER` queries
without setting the clock. Clock updates use whole seconds on krnl.

In raw mode, the krnl console obtains the terminal dimensions from an ANSI
cursor position report. `vi` clears the display on entry and uses 24 rows
and 80 columns if the terminal does not answer.

The shell supports `set -C` (noclobber) to protect regular files from
`>` redirection. Use `>|` to override it. `cat -u` writes each block as it
arrives, `sort -C` checks order silently and `xargs -E` stops at a logical
end-of-input marker after quote removal.

`xargs` splits command lines at krnl's byte and argument limits. On krnl,
`install` rejects ownership and timestamp options before copying because
the filesystem services cannot apply them.

The krnl overlay supplies smaller stack scratch space and DEFLATE buffers
to fit the guest stack and heap mapping limits. Linux retains its original
sizes for them.

## I/O Buffers

`std.iobuf` sizes the read and write buffers of `std.bufio` and the tools
for every target: 64 KiB on 64-bit and 16 KiB on 32-bit targets, on the
heap. A short read followed by more data (a pipe, terminal or socket)
halves the read size of that stream, down to 4 KiB, so slow streams touch
less memory and cache. Halving instead of taking the last count needs
several short reads, since a fast pipe also returns some. The short read
before the end of a file keeps the size. The size does not grow again;
`IoSize.reset` starts over for another stream.

## Unix tools

The Unix utilities in `tests/tools/` share the ELF32 and ELF64 reader in
`std.elf` (both byte orders, views borrow the input buffer). `std.ids`
resolves names and numbers from passwd and group files. Its `IdNames`
table owns names for repeated lookups and formats unknown IDs numerically.
`top`, `ps` and `pgrep` use the same `std.proc` process snapshots, including
the target-specific accounting of resident memory.

Build the host utilities in `$(BUILD)/tools/` with `make -j4 tools`.
The build honours each source's `// flags:` and `OPT` (default `-O2`).
For a nested build such as `BUILD=objs/check`, make the standard library
available beside the build directory with `mkdir -p objs && ln -s ../lib objs/lib`
if the link is missing.

`make install-tools` installs all utilities into `BINDIR` (default
`$(PREFIX)/bin`, with `PREFIX=/usr/local`). These include common commands
such as `sh`, `make` and `rm`. Stage them in a separate tree to try them
without replacing installed commands.

```sh
make install-tools DESTDIR="$PWD/tmp/stage" PREFIX=/usr
tmp/stage/usr/bin/ls -l
```

`make test-tools-self` runs the same drivers and recorded comparisons as
`make test-tools`. It puts selected rivr helpers first on the drivers' PATH,
excluding the command under test. The shell, comparison programs, reference
implementations and missing helpers still come from the host.

`make tools-matrix` writes `$(BUILD)/tools.md` with host and krnl build
results and option names. Set `KRNL_TARGET` to change the default
`x86-64-krnl`. The report lists individual krnl build failures and the first
diagnostic for each. Any krnl failure gives a nonzero exit status after the
report is written. A host build failure or failed krnl compiler probe
stops generation. A successful build alone does not establish runtime
support. Options come from the source's `Opt` tables. Keep the summaries
in `tests/tools/options.awk` up to date for hand-written parsers.

### krnl guest checks

Every new command in `tests/tools/*.rv` must build on both the host and
krnl. Keep command-line parsing shared and put target-specific operations
in the library overlays. Add a functional check to a `tests/tools/krnl-*.sh`
suite and list the commands it exercises on its `# checks:` line. A suite
runs with `sh` on a snapshot, exits nonzero on failure and prints `ok` on
success. Use temporary files below `TMPDIR` and find tools through `PATH`.

In a krnl checkout with this revision of rivr, run
`make ARCH=x86_64 test-rivr-tools`. It boots both disk-root and tmpfs-root
guests and writes `build/x86_64/rivr-tools.md`. The report distinguishes
compilation, image names and guest results for each layout. The runner
starts the same local HTTP and DNS fixtures as the host tests.

### System utilities

- `env [-i] [-u NAME] [NAME=VALUE ...] [COMMAND ...]` edits an environment,
  then prints it or searches its PATH and replaces the process. `-0` separates
  printed entries with NUL. `which -a NAME` lists executable PATH matches.
  With PATH unset, both commands search `/bin:/ext2/bin:/fs/bin` on krnl.
- `id [-ugG] [-nr] [USER]` reads the current credentials and supplementary
  groups from Linux procfs or the krnl ring. On krnl, `id` and `getent` use
  the passwd and group files in `/etc`, falling back to `/ext2/etc` when
  `/etc/passwd` is absent. Numeric user and group IDs are available
  even on images with no account files.
- `lsof [-p PID] [FILE ...]` matches both literal descriptor names
  and resolved file paths. Linux reads `/proc/PID/fd` links. On krnl, `/proc/PID/fdinfo`
  reports paths recorded at open time, even after a rename or unlink.
- `mkfifo -m 640 pipe` sets octal permissions. `od -An -tx1 -v FILE`
  dumps bytes. Use `-j` and `-N` for byte ranges, `-c` for characters, or
  `-t` with x, o or u and a native word size of 1, 2, 4 or 8 bytes.
- `nproc` counts CPUs in the current affinity mask. `--all` reads the
  possible CPU list from Linux sysfs or enumerates krnl's `/dev/cpu`.
  `taskset -pc PID` displays a CPU list.
  `taskset -c 2,4-6 COMMAND ...` runs a command with that affinity.
  Without `-c` the mask is hexadecimal.
- `stty` reads and changes size, echo, canonical mode, signal handling and
  newline translation. `script -qec 'COMMAND' FILE` records terminal output
  and returns the command status. Without `-c` it starts an interactive shell.
  On krnl it uses the boot shell and drains the PTY after the child exits.

Run `sh tests/tools/krnl-system.sh` as root in a disposable two-CPU krnl
guest with these rivr tools first on PATH. It exercises affinity, command
lookup, credentials, loopback ping and session recording. With account files
installed, the test expects root to have user and group ID zero.

### Network utilities

- `ip link`, `ip addr`, `ip route` and `ip neigh` display links, IPv4
  addresses, the main IPv4 routing table and the ARP cache. Use `dev NAME`
  to filter. `ifconfig [NAME]`, `route -n` and `arp -n` share these readers.
- These four tools use `std.netinfo`. Linux configuration uses interface
  ioctls and routing netlink. On krnl they read `/dev/net/interfaces`,
  `/dev/net/route` and `/dev/net/arp`, and write individual commands to
  `/dev/net/NAME/ctl` or `/dev/net/ctl`. To test in a disposable krnl
  QEMU guest with the four rivr binaries first on PATH and a virtual
  `eth0` at MTU 1500, run `sh tests/tools/krnl-netinfo.sh` in the guest.
  The test changes the guest's addresses, routes and MTU.
- `ip link set dev NAME up`, `down` or `mtu SIZE` changes link settings.
  `ip addr add PREFIX dev NAME` and `ip route add PREFIX via GATEWAY dev NAME`
  accept IPv4 CIDR prefixes. Use `del` to remove an entry. `route` accepts
  the same route operations and `gw` for `via`. These operations require
  network administration rights. The test driver exercises them only inside
  a private network namespace when unprivileged namespaces are available.
- `ss -lntu` shows numeric listening TCP and unconnected UDP endpoints,
  including IPv6. On krnl it reads `/dev/net/sockets`. The Linux
  `/proc/net` readers use the kernel byte order from the BTF header when
  available, otherwise the program's byte order.
- `ping -c 3 HOST` uses a Linux IPv4 ICMP datagram socket. The caller's
  group must be allowed by `ping_group_range`. On krnl, `ping [-6] [HOST]`
  sends one query by default through `/dev/net/ping` or `/dev/net/ping6`.
  Omitting HOST selects the gateway. `-c` counts net-srv queries, each
  of which can retry internally. `-W SEC` bounds each query and `-q`
  prints only the summary.
- `getent` reads local passwd, group and hosts files and can resolve IPv4
  hostnames through DNS.
- `wget [-q] [-c] [-O FILE] URL` shares the transfer engine with `rurl`,
  follows redirects and writes one URL to its basename or `index.html`.
  Use `-O -` for standard output.

These commands implement the documented subsets. Linux interfaces such as
procfs, sysfs, ICMP and CPU affinity vary by target. On krnl, `mkfifo` needs
the FIFO file control and pipe support in the kernel and filesystem
server (tmpfs or ext2). Other node types remain unsupported by `mknod`.

To test these interfaces, build `tests/tools/lib/krnl_io.rv` with the
guest target (e.g. `--target x86-64-krnl -Os`) and install it as
`krnl_io` alongside the tools. Run `sh tests/tools/krnl-io.sh` in a
disposable guest with loopback port 32109 free. Set `TMPDIR` to a
writable directory on each filesystem in turn.

### Running the remaining system tools on krnl

- `losetup` controls krnl's `loop-srv` through `/dev/loop.ctl`.
  As root, use `losetup -f` to find a free name,
  `losetup -r /dev/loop0 image` to attach an image read-only and
  `losetup -d /dev/loop0` to detach it after closing the device.
  `-o` sets a byte offset. The file size must fit the 32-bit krnl
  file metadata interface.
- `webling` uses nonblocking TCP through `kFileStatus`. A nonblocking
  listener returns `EAGAIN` when no connection is queued, so the same
  event loop can continue serving open connections.

- `mount --bind SOURCE TARGET` and `umount TARGET` use krnl's
  `kBindMount` operation. Start the matching rivr shell as root with
  `kCapBind`. The shell and its descendants share these mounts until
  unmounted or the last process in the namespace exits. Run `mount`
  to see the active bindings. Other login sessions keep their own view.
  A bind of `/` also routes paths below `/proc` and `/dev` through the alias.
- `mount -t ext2 /dev/loop0 DIR` and `umount DIR` use init's volume
  service. The mount point must exist. Use `-r` for read-only access.
  For a regular image use `mount -o loop -t ext2 image DIR` or
  `mount -r image DIR`. Init releases its loop device on unmount.
  `lsblk` and `blkid` discover loop partitions through `.parts` listings.
  `findmnt` reports mounts.
  `fsck.ext2 [-n|-y] DEVICE` checks classic ext2. The default and `-n` are
  read-only. On an offline image or unmounted device, `-y` follows direct
  and up to three levels of indirect pointers to rebuild block allocation
  and sector counts. It restores referenced inode bits, free counts, directory
  counts, entry types, `.`, `..` and link counts. It reconnects allocated
  orphans under `/lost+found/#<inode>`, preserving disconnected subtrees.
  It cannot infer missing data pointers or recover intentionally deleted files.
  Shared blocks, directory cycles, conflicting names or insufficient recovery
  space prevent writes. Indexed directories and external attribute blocks are
  unsupported. It validates all groups before writing, flushes and rescans.
  Back up first and keep other writers away. Rollback is best effort and
  cannot cover power loss. On krnl, regular image repair locks the file
  and checks its filesystem and inode against `/dev/loop.ids`. This covers
  renames and hard links. A missing or incompatible listing stops repair.
  Exit codes are 0 (consistent), 1 (repaired), 4 (uncorrected), 8 (unsupported
  format or operational error) and 16 (usage).
- `groups` shares account resolution with `id`. `tty` uses the descriptor
  table and `renice` sets a process priority. `logger` writes to
  `/dev/klog`. `vmstat` and `iostat` report memory and aggregate block
  cache snapshots. `flock [-snx] FILE COMMAND...` uses process record
  locks on tmpfs and ext2. The parent holds the lock until the command exits.
- `nice` reads and changes the calling task's scheduler priority. The
  kernel checks permission to decrease the nice value.
- `host` and `nslookup` use the same DNS packet reader as Linux. They
  query an IPv4 nameserver over UDP, by default the one advertised in
  `/dev/net/ip`. An explicit server and port override that choice.
- `swapon FILE` reads a version 1 swap header with 4096-byte pages as
  written by `mkswap`. Use `swapon -s` to read `/proc/swaps`. The krnl
  swap interface supports one active area and has no priority or discard
  options. The command rejects those options.
- `chroot`, `switch_root` and `pivot_root` require krnl's `kRoot` operation.
  The new root applies to the calling process and its descendants. It
  leaves existing descriptors open and the parent shell unchanged.
  `switch_root` executes the requested init there. To use the old tree
  from the new one, run `pivot_root NEW_ROOT PUT_OLD -- COMMAND [ARG...]`
  with an existing directory under NEW_ROOT as PUT_OLD. krnl follows
  symbolic links in both arguments before checking that relationship.
  Without a command the process exits immediately and its private pivot ends.

Run `sh tests/tools/krnl-legacy.sh SERVER PORT` as root in a disposable
guest with no active swap. Supply the guest-visible IPv4 address and
port of the DNS fixture in `tests/tools/lib/dns-server.c`. Install the shared
rivr versions of all seven commands for this test.

## Building and Testing

Use `BUILD=objs/check` to build and run the suites with `objs/check/rivr`.
Changing `CXX`, `CXXFLAGS`, `LDFLAGS` or `BACKENDS` in one build tree
rebuilds the affected outputs. `make test-build` checks these incremental
builds and custom compiler selection. It also checks that `make clean`
removes `build/` and preserves worktree files and saved inputs in `tmp/`.

Requires only a C++17 compiler (`g++` or `clang++`) and `make`:

```sh
make                                         # build build/rivr
make clean                                   # remove build/ and preserve worktrees and saved tests in tmp/
TARGETS="x86-64 ppc" make test               # run compiler & runtime test suites
make test                                    # run all targets (natively or under qemu)
make test-all                                # full sweep across -O0, -O1, -O2, -O3
make test-tools                              # test the Unix tool ports against recorded and local results
make test-posix                              # shared POSIX.1-2024 utility cases
make test-host                               # same code from a g++ and a clang++ build of rivr
make bench                                   # SHA-256, Dhrystone, and kernel suites vs gcc
```

`build/rivr --version` prints the compiler's Git commit hash and commit date
(`YYYY-MM-DD`). Builds without Git metadata print `rivr unknown`.

`make test-host` checks that the compiler writes the same code whatever C++
compiler built it. It builds a second compiler with `HOST_CXX` (`clang++`
beside a `g++` build and the reverse) in `objs/host`, compiles the suite's
programs (`tests/*.rv`, `tests/opt`, `tests/c`, `tests/cxx`) with both at
`OPT` (default `-O2`) for `TARGETS` (default `x86-64 ppc`) and compares the
images; `tests/hostdiff.sh` compares any two builds (`RIVR`, `RIVR2`), a
cross-built one under qemu as well. C++ leaves the order of a call's
arguments open (g++ evaluates the last first on x86-64, clang++ the first),
so no call creates two instructions or registers in its arguments: the
instruction selectors' `v` and `reg` return a register that is assigned
where the `put` helper takes it (`LazyReg`, `VReg` in `codegen/isel.h`),
the IR builders' operands are statements of their own. Constant folding
gives a NaN result the bits of x86's SSE unit on every host, and the
compiler is built with `-ffp-contract=off`. `tests/argorder.sh` searches the
sources for such calls (a tool on clang's libraries, `tests/argorder.cc`,
built by the script; not part of `make test`). A compiler built for i386
with x87 arithmetic still decides differently in some programs.

`make test-posix` builds the host utilities and runs `tests/posix/cases.sh`.
Cases cover shell expansion, redirection and pipeline status, `printf`
conversions, `xargs` parsing and child status, text filters, sorting,
file copies and dangling symbolic links. The `printf` utility applies
`%b` precision to the bytes after escape expansion, including embedded
NUL bytes, and pads the resulting field to the requested width.
`uniq -c` follows GNU uniq and right-aligns the count in a field at least
seven characters wide, followed by one space and the original line.
The two POSIX checks for unpadded counts record this as `XFAIL`.
The host runner also keeps a pipe open to check that `cat -u` writes
promptly and `xargs -E` stops at the logical end of input.
On krnl, `cases.sh` runs with the utility directory, shell path and
scratch directory as arguments. Each case checks stdout byte for byte,
diagnostic presence and exit status. `XFAIL` records a known deviation.
A different failure or an unexpected pass (`XPASS`) fails the run. Remove
the known result when the fix passes on both targets.

The optimizer checks in `tests/opt/` require successful compilation and
matching test functions in each requested listing, even for negative
assertions. Use `// ir-standalone` for a self-contained fixture such as
the baseline BPF atomic test to omit the runtime from the IR and assembly
checks. `tests/fuzz/run.sh` requires every requested seed to complete
and every input to run successfully. Run `make test-runners` to
exercise these failure paths in a temporary directory.

Reduced fuzz cases run with `make test`, and `tests/fuzz/` provides a
differential random program generator (`rvgen`), delta reducer (`rvreduce`),
and compile-time scaling harness (`scale.sh`). The PA-RISC regression in
`tests/opt/fuzz_hppa.rv` checks that delay-slot filling preserves the
carry across both halves of a 64-bit addition.
The RISC-V test in `tests/opt/fuzz_rvv.rv` checks that vector register
groups leave room for both inputs and the accumulator copy when the
compiler fuses a multiply and an add.

`make test-codegen` checks the allocated assembly and per-function budgets
in `tests/codegen/` at `-O2`. Both `make test` and `make test-all` include
these checks and execute the programs through the usual target runners.

```
// codegen: arm64 cortex-a53 rotate extr ops<=3 bytes<=8 frame<=0
// codegen: x86-64 - rotate roli|rori !call
```

Each line names the target, CPU or extensions (`-` for the baseline), and
function. Mnemonics match whole operations in that function's `-S` listing.
Use `|` for alternatives, `!` to forbid an operation and `key<=N` for an
upper bound on a numeric `--opt-stats` field. Missing or ambiguous functions
and missing metrics fail. Run a single file with
`tests/codegen/run.sh tests/codegen/word.rv` or select architectures with
`CODEGEN_TARGETS="arm64 ppc" make test-codegen`.

`make bench` calibrates each implementation of each kernel separately. A short
pilot estimates how much work fits in 100 ms. The driver then times that
amount of work three times. Quick and default use the fastest sample
(`best ms`). Thorough uses the median elapsed time (`median ms`). Numeric
targets of 500 ms or more use the median and smaller targets use the best
time. All modes report `spread %` as the range of elapsed times divided by
the median. The pilot and correctness checks are excluded.

```sh
BENCH_MS=quick make bench                    # best of three, 50 ms per sample
PIN=2 make bench                             # best of three, 100 ms on CPU 2
BENCH_MS=thorough make bench                 # median of three, 500 ms per sample
BENCH_MS=250 BENCH_RUNS=5 make bench         # custom duration and sample count
BENCH_MS=0 BENCH_RUNS=1 make bench           # original workloads, one sample
```

The target applies to one sample, so a single core spends roughly 0.3 s per
case at the defaults, plus calibration, setup and checks. Workloads use whole
iterations. A single 64 MiB SHA-256 hash can take longer than the target.
`RUNS` fixes the Dhrystone iteration count when set. Richards reports the
time normalized to one million idle task runs. The same settings work with
`REMOTE=user@host`. The separate `make bench-deflate` has its own timing.

On Windows, `msvc.bat` builds `build\rivr.exe` with Microsoft's compiler
(from a Visual Studio "x64 Native Tools" prompt, or the x86 one for a
32-bit rivr): a cross compiler for every target, with `--jit` for
`x86-64-windows` (the 32-bit one: `i386-windows`). `comp/msvc/` holds
what the sources need there: GCC's builtins and `__int128` (`gnu.h`,
included by `util.h`) and the few POSIX calls (`unistd.h`, `sys/mman.h`).
The test scripts need a POSIX shell.

`--verify-mir` checks register operands, stack slots, symbol references,
debug locations and control flow after instruction selection and again
after allocation and target fixups. Failures identify the target, stage,
function, block and instruction. An analysis kept with the function
(`Analyses`, `codegen/cfg.h`) is computed again at each use and compared.
Use `--dump-mir` to inspect the input
to register allocation.

ELF objects support `__attribute__((weak))` on C and C++ functions: an absent
one has a null address, and another object's strong definition replaces a weak
one, so the compiler assumes nothing about its body (`Func::replaceable`; among
files compiled together a strong definition is chosen at once). Weak variables
are not supported yet.

`__int128` (C and C++, 64-bit targets) is a structure of two words in the front
end (`front/c/wide.cc`), passed as the ABIs pass such a structure (checked
against GCC on x86-64 and AArch64); division and conversions from and to
floating point are not supported yet, so `__SIZEOF_INT128__` is not defined.

Outside Windows C and C++ define `__GNUC__` 7.5.0, the last level before
glibc's `<tgmath.h>` wants `__builtin_tgmath` (and
`__OPTIMIZE__`, `__OPTIMIZE_SIZE__` or `__NO_INLINE__` by the level): the
level at which headers and programs use `always_inline`, computed `goto`,
statement expressions, the overflow and byte swap builtins instead of their
portable fallbacks. `_Float128` and `__float128` (also `f128` and `q`
literals) are IEEE binary128: `long double` where that is the target's;
elsewhere (x86's x87 format, a 64-bit `long double`) a type that
declarations, pointers and `sizeof` may name, as glibc's headers do, and
values may not ("_Float128 is not supported yet"). Intel's intrinsic headers
(`mmintrin.h`, `xmmintrin.h` to `immintrin.h`: MMX, SSE to AVX2, SSE4.2
strings, FMA, F16C, BMI, AES, SHA, PCLMULQDQ and AVX-512) and vectors
(`vector_size`) by value in all functions (on x86-64, i386, AArch64, RISC-V,
32-bit ARM, 64-bit PowerPC and Windows) are supported. zstd 1.6.0 on a Snapdragon
X Elite (`-O2` of both, ARMv8.0) with its forced inlining: `-3` 0.87 to 0.78 s
(GCC 16.1: 0.76), `-12` 1.76 to 1.49 s (1.53), decompression 0.53 to 0.50 s
(0.40); its code grows from 541 to 943 KB (GCC: 717).

The driver accepts
`-fPIC`, `-fpic`, `-fPIE` and `-fpie` as aliases for `--pic`. `-fno-pie` (or
`-fno-pic`) makes objects for executables at a fixed address below 2 GiB, the
default of a GCC not configured for PIE: x86-64 `switch` jumps through a table
of absolute addresses in one instruction instead of four (rivr's own
executables at such an address always do; Lua -1.7%, PCRE2 -2.6% cycles).
Compare with such a GCC using this option.
Against GCC at equal levels SQLite takes 1.5% fewer cycles on a Pentium Gold
8505's P-core, 1.3% fewer on its E-core and the same on a Snapdragon X1E;
bzip2, Lua, PCRE2 and Zstandard are between 12% fewer and 3.2% more
(`PERF.md`).

At `-O2` and `-O3`, hot loop back edges can fall through into their own copy
of a jump table dispatch. The copies share the table. For dispatches longer
than eight machine instructions, the compiler requires a loop header, limits
the dispatch to 32 instructions and allows eight instructions per estimated
jump saved per function entry. These longer copies together can add at most
a quarter of the original function's machine instruction count.

Common invocations:

```sh
build/rivr -O2 prog.rv -o prog               # static ELF executable for host
build/rivr --target arm64 -O2 prog.rv -o p   # cross-compile to another target
build/rivr --cpu +avx2 -O2 prog.rv -o prog   # select CPU model or ISA extension (+EXT / -EXT)
build/rivr --jit -O2 prog.rv                 # compile and execute in-process
build/rivr -c -O2 lib.rv -o lib.o            # relocatable object for system linker
build/rivr --pic -c lib.c -o lib.o         # x86-64 ELF object with interposable exports
build/rivr -shared -O2 lib.rv -o libx.so     # shared library
build/rivr -g -O2 prog.rv -o prog            # DWARF debug info (-g never changes generated code)
build/rivr --format -i prog.rv               # format source per STYLE.md
build/rivr --emit-ir -o prog.rvir prog.rv    # save binary SSA IR (usable as AOT or --jit input)
build/rivr --verify-mir -O2 prog.rv          # check machine IR before and after register allocation
build/rivr --dump-ir -S -O2 prog.rv          # inspect SSA IR and allocated assembly
build/rivr --verify-ir -O2 prog.rv           # check SSA invariants between passes without changing optimization
tests/bench/branchcorpus.sh tmp/corpus && g++ -O2 -std=c++17 tests/bench/branchfit.cc -o tmp/branchfit && tmp/branchfit tmp/corpus/*.bh  # fit the static branch heuristics' rates to profiles
```

`--opt-stats` writes one line per generated function to stderr, for example
`build/rivr -O2 -c --target arm64 --opt-stats tests/sched/half53.rv -o k.o`.
Each line starts with `opt-stats NAME` followed by integer `key=value` fields.
`id` identifies the function within the module. `ir_in` and `ir_opt` count live
SSA instructions before and after per-function optimization. `ir_out` counts them
after expansion, including `vectors` vector-valued results. `spills` and `reloads`
count standalone spill stores and loads left by the allocator. `folded` counts
other spill-slot accesses, including read-modify-write operands once. `ops`
counts the operations shown by `-S`, including pseudos and excluding debug
markers and jump table data. `branches` counts direct jumps to blocks. `frame`
and `bytes` give the stack frame and the emitted function size in bytes.
The lines `opt-pass NAME calls=N changed=N` at the end count each optimizer
pass's runs over a function and those that changed it; `--no-pass NAME,NAME`
leaves passes out, to measure what they are worth.
Run `make test-opt-stats` to check that reporting preserves the object and dumps.

For in-order Arm cores, select the CPU to schedule independent loads and
arithmetic around pipeline delays. On 64-bit Linux, use
`--target arm64 --cpu cortex-a53` for the Pine A64+ or Raspberry Pi 3
(baseline Armv8-A with NEON), or `--cpu cortex-a55` for the Orange Pi 3B
(FP16 and CRC). On 32-bit Linux, `--target arm --cpu cortex-a7` and
`--target arm --cpu cortex-a53` enable integer division, VFPv4 and NEON.
The A7 model covers the original Raspberry Pi 2 and Orange Pi PC.
For the original Raspberry Pi, `--target arm --cpu armv6` selects ARM11
with VFPv2 and uses literal loads for addresses and large constants. The
default `arm` target retains its ARMv7-A and VFPv3 instruction set.

### CPU model calibration

`make calibrate` builds a standalone tool linked to rivr's scheduler costs.
`--model TARGET CPU` prints predicted cycles per operation on any host.
`--list-cpus TARGET` lists the scheduler models with cost tables for that
target. `make test-calibrate` checks every listed model and runs the native
probes on supported Linux hosts without counters. A synthetic model checks
the cost calculation at compile time, independently of CPU tuning.

```sh
build/calibrate --list-cpus x86-64
build/calibrate --model x86-64 x86-64-v3
build/calibrate --model arm64 cortex-a53
build/calibrate --model rv64 generic
```

All modes require a target (`arm64`, `x86-64` or `rv64`). For
`--model`, `--check` and `--run`, supply the CPU model after it.
All three targets cover integer and floating-point arithmetic, dependent
loads and memory throughput. Vector probes include packed integer and
floating-point operations, fused multiply-add, shuffles, widening,
reductions and memory transfers, as supported by each instruction set.

- x86-64 starts at SSE2 and adds SSSE3, AVX, AVX2, FMA and AVX-512
  probes according to the model. Width suffixes are in bits. The v2, v3
  and v4 models share the same cost table.
- arm64 uses NEON and adds SVE for models with SVE or SVE2.
- rv64 starts at RV64GC. Models with standard V add RVV probes using
  32-bit elements and LMUL 1. The C906 uses a different vector ISA.

`--model` uses the model extensions alone. `--check` and `--run` skip
groups unavailable on the host and print a warning for each. The report
header lists enabled `groups` and, for SVE and RVV, the actual vector
length in `vl_bytes`. Costs are per instruction, independent of the
number of lanes. Scalable transfers use the backend's unspecified byte
count. Where an instruction has no direct backend entry, the estimate
uses the corresponding operation class (for example, vector ALU for
RVV gather).

On Linux, build for the target being measured. `--check` runs each probe
for one iteration without counters, including under QEMU. For a hardware
measurement, choose the model of the pinned core and run once. This example
uses a Cortex-A55 board.

```sh
build/calibrate --check arm64 cortex-a55
taskset -c 2 build/calibrate --run arm64 cortex-a55 > a55.tsv
```

Each probe runs one untimed warm-up followed by seven separately counted
windows of 8,388,608 operations each. Linux perf events count user CPU
cycles. Missing or multiplexed counters fail the run.

The tab-separated report uses the median window for `cycles`,
`measured_cycles/op` and the difference from the model. It includes the
minimum and maximum cycles per operation and the raw window counts in
execution order. A spread of more than 5% of the median between the
fastest and slowest windows flags the probe as `noisy`. Check these rows
before using the measurements for tuning. No windows are discarded.

Dependent chains test latency. Independent streams test reciprocal
throughput. The model bounds account for issue width, execution units,
occupancy and transfer width. The `fcvt.sd.ds` chain reports the mean per
conversion in a double to single to double round trip. Loop control and
setup contribute to the measurements. Investigate differences before
adjusting scheduler costs.

## Performance Snapshot

Host x86-64 (`Ryzen 9 9950X3D`, `rivr -O2` vs `gcc 16.1`):

- **SHA-256**: 673.1 MB/s (1.46× `cc -O2`)
- **Dhrystone**: 178,127 DMIPS (2.63× `gcc -O2`)
- **Adler-32** (`avx512`): `bytes` 43.1 GB/s (8.16× `gcc -O3`, 7.64× `zlib`), `sums` 61.5 GB/s (1.95× `gcc -O3`)
- **LINPACK** (`avx2` / `avx512`): 21.2–33.9 GFLOPS (1.16–1.50× `gcc -O3 -march=native`)
- **SciMark 2.0** (`avx512`): 9,344 MFLOPS composite (1.21× `gcc -O3 -march=native`; `FFT` 7,195, `LU` 23,100 = 1.23×)
- **CoreMark workloads / Richards**: 70,514 iter/s (1.20×) / 18.0–18.7 ms (1.19–1.24× faster than `gcc -O3 -march=native`)
- **Image (`avx512`) / NN16 (`avx2`/`avx512`) / UTF-8 (`avx512`)**: `thresh` 84.1 / `blur` 25.3 / `sobel` 21.4 Gpx/s (1.15–1.24×) / 1.03–43.1× across all 5 kernels (`relu` 125.1 G/s) / up to 265 GB/s (`count` 13.2×, `valid-m` 875 MB/s = 1.73× `gcc -O3 -march=native`)
- **Compile time & RSS**: `tests/tools/sh.rv` compiles in ~30 ms at `-O0` and ~300 ms at `-O2` (~29 MiB RSS); `tests/tools/rurl.rv` in ~40 ms at `-O0` and ~310 ms at `-O2` (~30 MiB RSS).

HP rx2660 (`Itanium 2 9140M`, `ia64`, `rivr -O2` vs `gcc 16.1`):

- **SHA-256 / Dhrystone / CoreMark**: 72.9 MB/s (1.23× `gcc -O2`) / 15,320 DMIPS (2.51×) / 7,592 iter/s (1.53× `-O2`, 1.56× `-O3`)
- **Adler-32 / UTF-8**: `bytes` 1,316 MB/s (2.50× `gcc`, 1.16× `zlib`); UTF-8 `lead` 3,904 / `latin1` 2,283 MB/s (1.56× / 1.48× `gcc -O3`)
- **LINPACK / SciMark 2.0**: 1,043–1,165 MFLOPS (**4.11–5.37×** `gcc -O3`); SciMark composite 506 MFLOPS (**2.16×** `gcc -O3`: `LU` 1,131 = 5.09×, `FFT` 282 = 2.07×, `SOR` 708 = 1.48×)

SpacemiT K3 (`spacemit,x100`, `rv64 --cpu rva23 --cpu +zfh+zvfh`, `rivr -O2` vs `gcc 16.1`):

- **SHA-256 / Dhrystone**: 2.11× / 5.06× `gcc -O2`
- **Adler-32** (RVV): `bytes` 3,496 MB/s (4.72× `gcc -O3`, 2.90× `zlib`), `sums` 1,008 MB/s (1.70× `gcc -O3`)
- **LINPACK / SciMark / CoreMark / Richards**: 4/4 LINPACK wins, SciMark composite 1.65× `gcc -O3` (1.12× `-O2`; `FFT` 676 vs 641 `-O3` / 634 `-O2`), CoreMark 1.67× `-O3` (1.20× `-O2`), Richards 1.32× faster than `-O3` (1.17× `-O2`)
- **Image / UTF-8 / NN16**: 8/8 image wins, 6/6 UTF-8 wins, 5/5 NN16 wins

SiFive P550 (EIC7700X, `rv64 --cpu p550`, `rivr -O2` vs `gcc 14.2`):

- **SHA-256 / Dhrystone / CoreMark**: 1.47× / 2.4× `gcc -O2` / 15,505 iter/s (1.24× `gcc -O3 -march=native`)
- **UTF-8 / Adler-32**: `lead` 8.8 GB/s (1.84× `gcc -O3`, on doublewords without V), `valid-m` 212 MB/s (1.04×), `sums` 924 MB/s (1.72×)
- **SciMark / LINPACK / NN16**: composite 1.13× / 1.02–1.10× / 1.5–3.4× `gcc -O3`; image 0.98× (`ycbcr`) to 1.47×, Richards 0.97× `gcc -O2` (1.00× without `--cpu`)

T-Head C906 (Allwinner D1, `rv64 --cpu c906`, vs `gcc 13.1 -mcpu=thead-c906`, which has no XTheadVector: scalar code):

- **Scalar, equal level**: SHA-256 1.57×, CoreMark 1.49×, sparse 1.19×, Monte Carlo 1.44×, SOR 1.04×, Richards 1.12× `gcc -O2` (1.00× `-O3`), small globals relative to `gp`
- **UTF-8 / Adler-32 (RVV 0.7.1)**: `ascii` 2,048 MB/s (12.6×), `lead` 1,180 MB/s (1.26× `-O3`), `valid-m` 84 MB/s (1.24×); `bytes` 848 MB/s (4.5×), `sums` 786 MB/s (7.9×)
- **Image / NN16 (RVV 0.7.1)**: 2.1× (`ycbcr`) to 8.6× (`thresh`), `rgba-y` 4.7×; half precision in lanes: `matmul` 487 MFLOPS, `gelu` 49 and `softmax` 45 Melem/s (5.4× and 7.5× rivr without vectors)

See [HISTORY.md](HISTORY.md) for detailed per-target benchmarks across x86-64, i386, AArch64, RISC-V, PowerPC, IA-64, Alpha, SPARC, PA-RISC, MIPS, m68k, SH-4, i860, and Blackfin.

## Repository Layout

- `front/` — lexer, parser, semantic analysis, generics/RAII, SSA lowering, formatter; `front/c/` the C front end
- `comp/` — SSA IR, optimizer passes, loop/SLP vectorizer, ABI, expansion, legalization, CLI driver
- `codegen/` — target-independent ISel, regalloc, LICM, scheduler, delay slots, ELF/DWARF/JIT, and per-ISA backends
- `lib/arch/` — `import arch.foo` selects `arch/<target>/foo.rv` with `arch/foo.rv` as the portable fallback.
  Local modules and explicit `-I` directories take precedence. The compiler benchmarks use
  `-I lib` to keep SHA-256 on the portable implementation for comparison with C.
  The crypto library selects instructions at runtime and falls back to portable code:
  - Linux RV64 uses `riscv_hwprobe` for scalar AES (Zkne), GHASH (Zbc/Zbkc), SHA-2 (Zknh),
    vector AES (Zvkned), GHASH (Zvkg/Zvbc), SHA-2 (Zvknha/Zvknhb), ChaCha20 (Zvbb)
    and Poly1305 (V). RV64 krnl reads the same instruction capabilities from its vDSO.
    It uses vector paths only when the kernel reports vector context switching and
    the required extensions. Older kernels retain scalar or portable dispatch.
  - On x86-64, AES-NI, PCLMULQDQ and SHA-NI accelerate AES, GHASH and SHA-1/256.
    Linux checks AVX state before using VAES and VPCLMULQDQ. ChaCha20 uses SSE2.
  - On arm64, the crypto extensions accelerate AES, GHASH (PMULL), SHA-1, SHA-256
    and SHA-512. ChaCha20 uses NEON. Linux arm64 and POWER read `/proc/self/auxv`.
  - On Linux POWER8 and later, both byte orders support vector AES, polynomial
    multiplication and SHA-2 sigma instructions when the kernel advertises vector crypto.
  - krnl x86-64 and arm64 read the common AES, polynomial multiply and SHA features from
    the read-only vDSO page. AES key expansion uses the portable implementation.
  - The portable AES (bitsliced) and GHASH are constant-time: no secret table index or branch.
- `lib/` — standard library (`std.*`), per-target Linux syscall layers (`sys/`) and C headers (`c/`)
- `tests/` — compiler/runtime/IR/scheduler/error test suites, benchmark harnesses (`tests/bench/`), and 133 Unix tool ports (`tests/tools/`)

## Further Reading

- [HISTORY.md](HISTORY.md) — full chronological design notes, language specification, and per-hardware benchmark logs
- [STYLE.md](STYLE.md) — rivr and C++ code style guide
- [AGENTS.md](AGENTS.md) — settled architecture and engineering conventions
