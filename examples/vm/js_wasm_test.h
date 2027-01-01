// rivr - tests of the JavaScript WebAssembly API
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

// Each function returns "OK" or what was wrong. The modules are made with wasm-as from the text above them.
static const char kWasmApiTests[] = R"JS(
/* wasm-as --enable-exception-handling --enable-reference-types --enable-mutable-globals
(module
 (import "e" "f" (func $f (param i32) (result i32)))
 (import "e" "g" (func $g (param i32 i32 i32) (result i32)))
 (import "e" "tag" (tag $t (param i32)))
 (import "e" "js" (tag $js (param externref)))
 (tag $own)
 (global $last (export "last") (mut externref) (ref.null extern))
 (func (export "run") (param $x i32) (result i32)
  (try (result i32) (do (call $f (local.get $x)))
   (catch $t i32.const 100 i32.add) (catch $js global.set $last i32.const 200) (catch_all (i32.const 300))))
 (func (export "run3") (param $x i32) (result i32)
  (try (result i32) (do (call $g (local.get $x) (i32.const 0) (i32.const 0)))
   (catch $t i32.const 100 i32.add) (catch_all (i32.const 300))))
 (func (export "through") (param $x i32) (result i32)
  (try (result i32) (do (call $f (local.get $x))) (catch $own (i32.const 1))))
 (func (export "again") (param $x i32) (result i32)
  (try $l (result i32) (do (call $f (local.get $x))) (catch_all (rethrow $l))))
 (func (export "throws") (param $x externref) (throw $js (local.get $x)))
 (func (export "boom") (unreachable)))
*/
function wasmErrors() {
  const bytes = new Uint8Array([
    0,97,115,109,1,0,0,0,1,24,5,96,1,127,1,127,96,1,111,0,96,0,0,96,1,127,0,96,3,127,127,127,
    1,127,2,30,4,1,101,1,102,0,0,1,101,1,103,0,4,1,101,3,116,97,103,4,0,3,1,101,2,106,115,4,
    0,1,3,7,6,0,0,0,0,1,2,13,3,1,0,2,6,6,1,111,1,208,111,11,7,55,7,4,108,97,115,116,
    3,0,3,114,117,110,0,2,4,114,117,110,51,0,3,7,116,104,114,111,117,103,104,0,4,5,97,103,97,105,110,0,
    5,6,116,104,114,111,119,115,0,6,4,98,111,111,109,0,7,10,90,6,26,0,6,127,32,0,16,0,7,0,65,228,
    0,106,7,1,36,0,65,200,1,25,65,172,2,11,11,23,0,6,127,32,0,65,0,65,0,16,1,7,0,65,228,0,
    106,25,65,172,2,11,11,13,0,6,127,32,0,16,0,7,2,65,1,11,11,12,0,6,127,32,0,16,0,25,9,0,
    11,11,6,0,32,0,8,1,11,3,0,0,11]);
  const bad = [], tag = new WebAssembly.Tag({ parameters: ["i32"] });
  const is = (name, got, want) => { if (!Object.is(got, want)) bad.push(`${name}: ${String(got)}, not ${String(want)}`); };
  const thrown = f => { try { f(); } catch (e) { return e; } return "nothing"; };
  let e, what;
  const f = x => { if (x) throw what; return 7; };
  const make = f => new WebAssembly.Instance(new WebAssembly.Module(bytes), { e: { f, g: (x, a, b) => f(x), tag, js: WebAssembly.JSTag } }).exports;
  e = make(f);
  const other = make(f);
  for (let i = 0; i < 300; i++) {
    what = new WebAssembly.Exception(tag, [i]);
    is("value", e.run(0), 7);
    is("tag", e.run(1), 100 + i);
    is("tag, three arguments", e.run3(1), 100 + i);
    is("passes", thrown(() => e.through(1)), what);
    is("rethrown", thrown(() => e.again(1)), what);
    what = { i };
    is("object", e.run(1), 200);
    is("object caught", e.last.value, what);
    is("object, three arguments", e.run3(1), 300);
    is("object passes", thrown(() => e.through(1)), what);
    is("object rethrown", thrown(() => e.again(1)), what);
    is("thrown by code", thrown(() => e.throws(what)), what);
  }
  const inner = make(() => other.boom());
  is("trap", thrown(() => inner.run(1)) instanceof WebAssembly.RuntimeError, true);
  is("trap after an exception", thrown(() => e.boom()) instanceof WebAssembly.RuntimeError, true);
  is("JSTag", thrown(() => new WebAssembly.Exception(WebAssembly.JSTag, [1])) instanceof TypeError, true);
  const nested = make(x => other.run(x));
  what = 5;
  is("nested", nested.run(1), 200);
  is("nested passes", nested.run(0), 7);
  return bad.length ? bad.slice(0, 5).join("; ") : "OK";
}
)JS";

static bool testWasmApi(bool verifyIr) {
  bool ok = true;
  for (const bool jit : {false, true}) {
    JSRuntime rt(false);
    rt.verifyIr = verifyIr;
    rt.jitEnabled = jit;
    rt.evalSource(kWasmApiTests, false);
    for (const char* name : {"wasmErrors"}) {
      const std::string got = rt.toString(rt.evalSource(std::string(name) + "()", true));
      if (got != "OK") {
        fprintf(stderr, "FAIL WebAssembly API (jit %d) %s: %s\n", (int)jit, name, got.c_str());
        ok = false;
      }
    }
  }
  return ok;
}
