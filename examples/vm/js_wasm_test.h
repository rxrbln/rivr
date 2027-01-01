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
/* wasm-as -all --disable-compact-imports
(module
  (type $pad (func (param f32)))
  (rec (type $node (struct (field (ref null $node)) (field (mut i32)))) (type $list (array (mut (ref null $node)))))
  (type $bin (func (param i32 i32) (result i32)))
  (type $base (sub (func (param i32) (result (ref null func)))))
  (type $derived (sub $base (func (param i32) (result (ref null $bin)))))
  (table $t (export "t") 8 funcref)
  (elem (i32.const 0) $add $sub $get $any $addone)
  (global $g (export "g") (ref $bin) (ref.func $sub))
  (global $m (export "m") (mut funcref) (ref.null func))
  (func $add (export "add") (type $bin) (i32.add (local.get 0) (local.get 1)))
  (func $sub (type $bin) (i32.sub (local.get 0) (local.get 1)))
  (func $addone (param i32) (result i32) (i32.add (local.get 0) (i32.const 1)))
  (func $get (type $derived) (if (result (ref null $bin)) (local.get 0) (then (ref.func $add)) (else (ref.null $bin))))
  (func $any (type $base) (ref.func $addone))
  (func (export "byref") (param i32 i32) (result i32)
    (call_ref $bin (local.get 0) (local.get 1) (global.get $g)))
  (func (export "ornull") (param i32) (result i32)
    (local $f (ref $bin))
    (block $null
      (local.set $f (br_on_null $null (call $get (local.get 0))))
      (return (call_ref $bin (i32.const 40) (i32.const 2) (local.get $f))))
    (i32.const -1))
  (func (export "nonnull") (param i32) (result i32)
    (call_ref $bin (i32.const 1) (i32.const 2)
      (block $have (result (ref $bin)) (br_on_non_null $have (call $get (local.get 0))) (return (i32.const -2)))))
  (func (export "as") (param i32) (result i32)
    (call_ref $bin (i32.const 7) (i32.const 8) (ref.as_non_null (call $get (local.get 0)))))
  (func (export "viabase") (param i32) (result i32)
    (ref.is_null (call_indirect $t (type $base) (i32.const 1) (local.get 0))))
  (func (export "viaderived") (param i32) (result i32)
    (ref.is_null (call_indirect $t (type $derived) (i32.const 0) (local.get 0))))
  (func (export "tail") (param i32) (result i32)
    (return_call_ref $bin (i32.const 50) (local.get 0) (global.get $g)))
  (func (export "echo") (param funcref) (result funcref) (local.get 0))
  (func (export "typed") (param (ref $bin)) (result i32) (call_ref $bin (i32.const 9) (i32.const 3) (local.get 0))))
(module
  (type $unary (func (param i32) (result i32)))
  (type $bin (func (param i32 i32) (result i32)))
  (import "a" "t" (table $t 8 funcref))
  (import "a" "g" (global $g (ref $bin)))
  (import "a" "m" (global $m (mut funcref)))
  (global $own (mut (ref null $bin)) (ref.null $bin))
  (elem declare func $mul)
  (func $mul (type $bin) (i32.mul (local.get 0) (local.get 1)))
  (func (export "byref") (param i32 i32) (result i32) (call_ref $bin (local.get 0) (local.get 1) (global.get $g)))
  (func (export "indirect") (param i32) (result i32) (call_indirect $t (type $bin) (i32.const 30) (i32.const 12) (local.get 0)))
  (func (export "unary") (param i32) (result i32) (call_indirect $t (type $unary) (i32.const 30) (local.get 0)))
  (func (export "put") (table.set $t (i32.const 6) (ref.func $mul)) (global.set $m (ref.func $mul)))
  (func (export "take") (param i32) (result funcref) (table.get $t (local.get 0)))
  (func (export "move") (table.set $t (i32.const 7) (table.get $t (i32.const 0)))))
*/
function wasmReferences() {
  const a = new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array([
    0, 97, 115, 109, 1, 0, 0, 0, 1, 39, 6, 96, 2, 127, 127, 1, 127, 96, 1, 127, 1, 127, 80, 0, 96, 1, 127, 1, 112,
    80, 1, 2, 96, 1, 127, 1, 99, 0, 96, 1, 112, 1, 112, 96, 1, 100, 0, 1, 127, 3, 15, 14, 0, 0, 1, 3, 2, 0, 1, 1,
    1, 1, 1, 1, 4, 5, 4, 4, 1, 112, 0, 8, 6, 12, 2, 100, 0, 0, 210, 1, 11, 112, 1, 208, 115, 11, 7, 96, 13, 1, 116,
    1, 0, 1, 103, 3, 0, 1, 109, 3, 1, 3, 97, 100, 100, 0, 0, 5, 98, 121, 114, 101, 102, 0, 5, 6, 111, 114, 110,
    117, 108, 108, 0, 6, 7, 110, 111, 110, 110, 117, 108, 108, 0, 7, 2, 97, 115, 0, 8, 7, 118, 105, 97, 98, 97,
    115, 101, 0, 9, 10, 118, 105, 97, 100, 101, 114, 105, 118, 101, 100, 0, 10, 4, 116, 97, 105, 108, 0, 11, 4,
    101, 99, 104, 111, 0, 12, 5, 116, 121, 112, 101, 100, 0, 13, 9, 11, 1, 0, 65, 0, 11, 5, 0, 1, 3, 4, 2, 10, 168,
    1, 14, 7, 0, 32, 0, 32, 1, 106, 11, 7, 0, 32, 0, 32, 1, 107, 11, 7, 0, 32, 0, 65, 1, 106, 11, 13, 0, 32, 0, 4,
    99, 0, 210, 0, 5, 208, 115, 11, 11, 4, 0, 210, 2, 11, 10, 0, 32, 0, 32, 1, 35, 0, 20, 0, 11, 27, 1, 1, 100, 0,
    2, 64, 32, 0, 16, 3, 213, 0, 33, 1, 65, 40, 65, 2, 32, 1, 20, 0, 15, 11, 65, 127, 11, 21, 0, 65, 1, 65, 2, 2,
    100, 0, 32, 0, 16, 3, 214, 0, 65, 126, 15, 11, 20, 0, 11, 13, 0, 65, 7, 65, 8, 32, 0, 16, 3, 212, 20, 0, 11,
    10, 0, 65, 1, 32, 0, 17, 2, 0, 209, 11, 10, 0, 65, 0, 32, 0, 17, 3, 0, 209, 11, 10, 0, 65, 50, 32, 0, 35, 0,
    21, 0, 11, 4, 0, 32, 0, 11, 10, 0, 65, 9, 65, 3, 32, 0, 20, 0, 11]))).exports;
  const b = new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array([
    0, 97, 115, 109, 1, 0, 0, 0, 1, 20, 4, 96, 2, 127, 127, 1, 127, 96, 1, 127, 1, 127, 96, 0, 0, 96, 1, 127, 1,
    112, 2, 24, 3, 1, 97, 1, 116, 1, 112, 0, 8, 1, 97, 1, 103, 3, 100, 0, 0, 1, 97, 1, 109, 3, 112, 1, 3, 8, 7, 0,
    0, 1, 1, 2, 3, 2, 6, 7, 1, 99, 0, 1, 208, 115, 11, 7, 48, 6, 5, 98, 121, 114, 101, 102, 0, 1, 8, 105, 110, 100,
    105, 114, 101, 99, 116, 0, 2, 5, 117, 110, 97, 114, 121, 0, 3, 3, 112, 117, 116, 0, 4, 4, 116, 97, 107, 101, 0,
    5, 4, 109, 111, 118, 101, 0, 6, 9, 5, 1, 3, 0, 1, 0, 10, 73, 7, 7, 0, 32, 0, 32, 1, 108, 11, 10, 0, 32, 0, 32,
    1, 35, 0, 20, 0, 11, 11, 0, 65, 30, 65, 12, 32, 0, 17, 0, 0, 11, 9, 0, 65, 30, 32, 0, 17, 1, 0, 11, 12, 0, 65,
    6, 210, 0, 38, 0, 210, 0, 36, 1, 11, 6, 0, 32, 0, 37, 0, 11, 10, 0, 65, 7, 65, 0, 37, 0, 38, 0, 11])), { a }).exports;
  const out = [];
  const run = (f, ...v) => { try { const r = f(...v); return typeof r === 'function' ? 'f' + r(20, 3) : String(r); } catch (e) { return e.constructor.name; } };
  out.push(run(a.byref, 9, 4), run(a.ornull, 0), run(a.ornull, 1), run(a.nonnull, 0), run(a.nonnull, 1), run(a.as, 0), run(a.as, 1), run(a.tail, 8));
  for (let i = 0; i < 6; i++) out.push(run(a.viabase, i) + '/' + run(a.viaderived, i));
  out.push(run(b.byref, 9, 4));
  for (let i = 0; i < 6; i++) out.push(run(b.indirect, i) + '/' + run(b.unary, i));
  b.put(), b.move();
  out.push(run(b.indirect, 6), run(b.indirect, 7), run(b.take, 6), run(b.take, 7), run(b.take, 5), a.m.value(6, 7), a.g.value(6, 7));
  out.push(a.echo(a.add) === a.add, a.echo(null), run(a.echo, () => 1), run(a.typed, a.add), run(a.typed, null), run(a.typed, a.byref), run(a.typed, a.tail));
  out.push(a.t.get(0) === a.add, a.t.get(6)(5, 5), b.take(6) === a.t.get(6));
  const got = out.join(' '), want = '5 -1 42 -2 3 RuntimeError 15 42 RuntimeError/RuntimeError RuntimeError/RuntimeError 0/1 0/RuntimeError RuntimeError/RuntimeError RuntimeError/RuntimeError 5 42/RuntimeError 18/RuntimeError RuntimeError/RuntimeError RuntimeError/RuntimeError RuntimeError/31 RuntimeError/RuntimeError 360 42 f60 f23 null 42 -1 true  TypeError 12 TypeError 6 TypeError true 25 true';
  return got === want ? "OK" : `got  ${got}\nwant ${want}`;
}
)JS";

static bool testWasmApi(bool verifyIr) {
  bool ok = true;
  for (const bool jit : {false, true}) {
    JSRuntime rt(false);
    rt.verifyIr = verifyIr;
    rt.jitEnabled = jit;
    rt.evalSource(kWasmApiTests, false);
    for (const char* name : {"wasmErrors", "wasmReferences"}) {
      const std::string got = rt.toString(rt.evalSource(std::string(name) + "()", true));
      if (got != "OK") {
        fprintf(stderr, "FAIL WebAssembly API (jit %d) %s: %s\n", (int)jit, name, got.c_str());
        ok = false;
      }
    }
  }
  return ok;
}
