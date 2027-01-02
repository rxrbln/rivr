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
/* wasm-as -all --disable-compact-imports
(module
  (type $p (sub (struct (field $x (mut i32)) (field $y (mut f64)))))
  (type $q (sub $p (struct (field $x (mut i32)) (field $y (mut f64)) (field $z (mut i64)) (field $b (mut i8)) (field $h (mut i16)))))
  (type $r (sub final $q (struct (field (mut i32)) (field (mut f64)) (field (mut i64)) (field (mut i8)) (field (mut i16)) (field (ref null $p)))))
  (type $s (sub $p (struct (field (mut i32)) (field (mut f64)) (field f32))))
  (type $v (struct (field i8) (field (mut v128))))
  (type $bytes (array (mut i8)))
  (type $chars (array (mut i16)))
  (type $ints (array (mut i32)))
  (type $longs (array (mut i64)))
  (type $vecs (array (mut v128)))
  (type $refs (array (mut (ref null eq))))
  (rec (type $node (struct (field (mut (ref null $node))) (field (mut i32)) (field (mut externref)))))
  (type $fn (func (param i32) (result i32)))
  (type $fns (array (ref null $fn)))
  (import "h" "see" (func $see (param anyref i64 (ref null $p) externref) (result eqref)))
  (global $ga (ref $p) (struct.new $p (i32.const 11) (f64.const 2.5)))
  (global $gb (ref $ints) (array.new_fixed $ints 3 (i32.const 5) (i32.const 6) (i32.const 7)))
  (global $gc (ref $ints) (array.new $ints (i32.const 9) (i32.const 4)))
  (global $gd (ref eq) (ref.i31 (i32.const -3)))
  (global $keep (export "keep") (mut anyref) (struct.new_default $q))
  (data $d "\01\02\03\ff\10\20\30\40\50\60")
  (elem $e (ref null eq) (item (ref.i31 (i32.const 1))) (item (array.new_default $bytes (i32.const 2))) (item (ref.null eq)) (item (struct.new $p (i32.const 77) (f64.const 1))))
  (elem $f (ref null $fn) (item (ref.func $inc)) (item (ref.null $fn)))
  (table $t 4 anyref)
  (func $inc (type $fn) (i32.add (local.get 0) (i32.const 1)))
  (func $make (export "make") (param $k i32) (result anyref)
    (if (i32.eqz (local.get $k)) (then (return (struct.new $p (i32.const 1) (f64.const 0.5)))))
    (if (i32.eq (local.get $k) (i32.const 1)) (then (return (struct.new $q (i32.const 2) (f64.const 1.5) (i64.const -5) (i32.const 200) (i32.const 40000)))))
    (if (i32.eq (local.get $k) (i32.const 2)) (then (return (struct.new $r (i32.const 3) (f64.const 2.5) (i64.const 6) (i32.const 127) (i32.const 32767) (global.get $ga)))))
    (if (i32.eq (local.get $k) (i32.const 3)) (then (return (struct.new $s (i32.const 4) (f64.const 3.5) (f32.const 9)))))
    (if (i32.eq (local.get $k) (i32.const 4)) (then (return (array.new_fixed $ints 2 (i32.const 3) (i32.const 4)))))
    (if (i32.eq (local.get $k) (i32.const 5)) (then (return (ref.i31 (i32.const 0x7fffffff)))))
    (if (i32.eq (local.get $k) (i32.const 6)) (then (return (array.new_data $chars $d (i32.const 2) (i32.const 4)))))
    (ref.null none))
  (func (export "tests") (param $o anyref) (result i32)
    (local $n i32)
    (if (ref.test (ref $p) (local.get $o)) (then (local.set $n (i32.or (local.get $n) (i32.const 1)))))
    (if (ref.test (ref $q) (local.get $o)) (then (local.set $n (i32.or (local.get $n) (i32.const 2)))))
    (if (ref.test (ref null $r) (local.get $o)) (then (local.set $n (i32.or (local.get $n) (i32.const 4)))))
    (if (ref.test (ref $s) (local.get $o)) (then (local.set $n (i32.or (local.get $n) (i32.const 8)))))
    (if (ref.test (ref struct) (local.get $o)) (then (local.set $n (i32.or (local.get $n) (i32.const 16)))))
    (if (ref.test (ref array) (local.get $o)) (then (local.set $n (i32.or (local.get $n) (i32.const 32)))))
    (if (ref.test (ref i31) (local.get $o)) (then (local.set $n (i32.or (local.get $n) (i32.const 64)))))
    (if (ref.test (ref null eq) (local.get $o)) (then (local.set $n (i32.or (local.get $n) (i32.const 128)))))
    (if (ref.test nullref (local.get $o)) (then (local.set $n (i32.or (local.get $n) (i32.const 256)))))
    (if (ref.test (ref $ints) (local.get $o)) (then (local.set $n (i32.or (local.get $n) (i32.const 512)))))
    (if (ref.test (ref any) (local.get $o)) (then (local.set $n (i32.or (local.get $n) (i32.const 1024)))))
    (local.get $n))
  (func (export "x") (param anyref) (result i32) (struct.get $p $x (ref.cast (ref null $p) (local.get 0))))
  (func (export "fields") (param $o anyref) (result f64)
    (local $q (ref null $q))
    (local.set $q (ref.cast (ref $q) (local.get $o)))
    (struct.set $q $x (local.get $q) (i32.add (struct.get $q $x (local.get $q)) (i32.const 100)))
    (struct.set $q $b (local.get $q) (i32.add (struct.get_u $q $b (local.get $q)) (i32.const 1)))
    (struct.set $q $z (local.get $q) (i64.add (struct.get $q $z (local.get $q)) (i64.const 1)))
    (f64.add (f64.add (f64.mul (struct.get $q $y (local.get $q)) (f64.const 1000000)) (f64.convert_i64_s (struct.get $q $z (local.get $q))))
      (f64.add (f64.convert_i32_s (i32.mul (struct.get_s $q $b (local.get $q)) (i32.const 1000)))
        (f64.convert_i32_s (i32.sub (struct.get_u $q $h (local.get $q)) (struct.get_s $q $h (local.get $q)))))))
  (func (export "branch") (param $o anyref) (result i32)
    (block $isq (result (ref $q))
      (block $notp (result anyref)
        (br_on_cast $isq (ref $p) (ref $q) (br_on_cast_fail $notp anyref (ref $p) (local.get $o)))
        (return (struct.get $p $x)))
      (return (i32.add (ref.test (ref null eq)) (i32.const -100))))
    (i32.add (struct.get $q $x) (i32.const 50)))
  (func (export "consts") (result i32)
    (i32.add (i32.add (struct.get $p $x (global.get $ga)) (array.get $ints (global.get $gb) (i32.const 2)))
      (i32.add (array.len (global.get $gc)) (i32.add (array.get $ints (global.get $gc) (i32.const 3)) (i31.get_s (ref.cast (ref i31) (global.get $gd)))))))
  (func (export "bytes") (param $n i32) (param $at i32) (result i32)
    (local $a (ref $bytes)) (local $b (ref $bytes)) (local $i i32) (local $sum i32)
    (local.set $a (array.new $bytes (i32.const 300) (local.get $n)))
    (local.set $b (array.new_data $bytes $d (i32.const 1) (i32.const 6)))
    (array.copy $bytes $bytes (local.get $a) (local.get $at) (local.get $b) (i32.const 1) (i32.const 4))
    (array.copy $bytes $bytes (local.get $a) (i32.const 1) (local.get $a) (i32.const 0) (i32.sub (local.get $n) (i32.const 1)))
    (array.fill $bytes (local.get $a) (i32.const 0) (i32.const 5) (i32.const 2))
    (array.init_data $bytes $d (local.get $a) (i32.const 2) (i32.const 7) (i32.const 3))
    (loop $l
      (if (i32.lt_u (local.get $i) (array.len (local.get $a)))
        (then (local.set $sum (i32.add (i32.mul (local.get $sum) (i32.const 3)) (array.get_s $bytes (local.get $a) (local.get $i))))
          (array.set $bytes (local.get $a) (local.get $i) (local.get $sum))
          (local.set $i (i32.add (local.get $i) (i32.const 1))) (br $l))))
    (i32.add (local.get $sum) (array.get_u $bytes (local.get $a) (i32.const 3))))
  (func (export "longs") (param $n i32) (result i64)
    (local $a (ref $longs)) (local.set $a (array.new $longs (i64.const 0x100000001) (local.get $n)))
    (array.set $longs (local.get $a) (i32.const 1) (i64.const -7))
    (i64.add (array.get $longs (local.get $a) (i32.const 1)) (array.get $longs (local.get $a) (i32.sub (local.get $n) (i32.const 1)))))
  (func (export "vecs") (param $n i32) (result i32)
    (local $a (ref $vecs)) (local $v (ref $v))
    (local.set $a (array.new $vecs (i32x4.splat (local.get $n)) (i32.const 5)))
    (array.set $vecs (local.get $a) (i32.const 2) (v128.const i32x4 1 2 3 4))
    (local.set $v (struct.new $v (i32.const 1) (i32x4.add (array.get $vecs (local.get $a) (i32.const 2)) (array.get $vecs (local.get $a) (i32.const 4)))))
    (i32.add (i32x4.extract_lane 3 (struct.get $v 1 (local.get $v)))
      (i32.mul (i32.const 100) (i32x4.extract_lane 1 (struct.get $v 1 (struct.new_default $v))))))
  (func (export "elems") (param $i i32) (result anyref)
    (local $a (ref $refs)) (local.set $a (array.new_elem $refs $e (i32.const 0) (i32.const 4)))
    (array.init_elem $refs $e (local.get $a) (i32.const 0) (i32.const 2) (i32.const 2))
    (array.get $refs (local.get $a) (local.get $i)))
  (func (export "call") (param $i i32) (result i32)
    (call_ref $fn (i32.const 41) (array.get $fns (array.new_elem $fns $f (i32.const 0) (i32.const 2)) (local.get $i))))
  (func (export "new") (param i32) (result i32) (array.len (array.new_default $longs (local.get 0))))
  (func (export "i31") (param i32) (result i32)
    (local $r (ref i31)) (local.set $r (ref.i31 (local.get 0)))
    (i32.sub (i31.get_u (local.get $r)) (i31.get_s (local.get $r))))
  (func (export "eq") (param eqref eqref) (result i32) (ref.eq (local.get 0) (local.get 1)))
  (func (export "echo") (param anyref) (result anyref) (local.get 0))
  (func (export "point") (param (ref null $p)) (result (ref null $p)) (local.get 0))
  (func (export "toextern") (param $k i32) (result externref) (extern.convert_any (call $make (local.get $k))))
  (func (export "fromextern") (param externref) (result i32) (ref.test (ref eq) (any.convert_extern (local.get 0))))
  (func (export "pair") (param $k i32) (result anyref i32 funcref externref) (call $make (local.get $k)) (local.get $k) (ref.func $inc) (extern.convert_any (call $make (i32.const 4))))
  (func (export "host") (param $k i32) (result i32)
    (ref.test (ref $q) (call $see (call $make (local.get $k)) (i64.const 7) (struct.new $q (i32.const 8) (f64.const 0) (i64.const 0) (i32.const 0) (i32.const 0)) (extern.convert_any (ref.i31 (i32.const 12))))))
  (func (export "tableset") (param $i i32) (param $v anyref) (table.set $t (local.get $i) (local.get $v)))
  (func (export "tableget") (param $i i32) (result anyref) (table.get $t (local.get $i)))
  (func $list (param $n i32) (param $v externref) (result (ref null $node))
    (local $l (ref null $node))
    (loop $m
      (if (local.get $n) (then
        (local.set $l (struct.new $node (local.get $l) (local.get $n) (local.get $v)))
        (local.set $n (i32.sub (local.get $n) (i32.const 1))) (br $m))))
    (local.get $l))
  ;; makes lists that are garbage at once while one of them is in use
  (func (export "garbage") (param $rounds i32) (param $v externref) (result i32)
    (local $l (ref null $node)) (local $a (ref $refs)) (local $sum i32)
    (local.set $l (call $list (i32.const 1000) (local.get $v)))
    (local.set $a (array.new_default $refs (i32.const 1000)))
    (array.set $refs (local.get $a) (i32.const 999) (call $list (i32.const 10) (ref.null extern)))
    (loop $r
      (if (local.get $rounds) (then
        (array.set $refs (local.get $a) (i32.rem_u (local.get $rounds) (i32.const 900)) (call $list (i32.const 1000) (local.get $v)))
        (drop (array.new_default $longs (i32.const 400)))
        (local.set $rounds (i32.sub (local.get $rounds) (i32.const 1))) (br $r))))
    (array.set $refs (local.get $a) (i32.const 0) (local.get $l))
    (loop $s
      (if (ref.is_null (local.get $l))
        (then)
        (else (local.set $sum (i32.add (local.get $sum) (struct.get $node 1 (local.get $l))))
          (local.set $l (struct.get $node 0 (local.get $l))) (br $s))))
    (i32.add (local.get $sum) (struct.get $node 1 (struct.get $node 0 (ref.cast (ref $node) (array.get $refs (local.get $a) (i32.const 999))))))))
*/
function wasmObjects() {
  const out = [], seen = [], log = (...v) => { out.push(...v.map(x => typeof x === 'object' && x && !Array.isArray(x) ? 'o' : typeof x === 'function' ? 'f' : String(x))); };
  const run = (f, ...v) => { try { return f(...v); } catch (e) { return e.constructor.name; } };
  const e = new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array([
    0, 97, 115, 109, 1, 0, 0, 0, 1, 188, 1, 30, 80, 0, 95, 2, 127, 1, 124, 1, 80, 1, 0, 95, 5, 127, 1, 124, 1, 126,
    1, 120, 1, 119, 1, 94, 120, 1, 95, 3, 99, 3, 1, 127, 1, 111, 1, 94, 109, 1, 96, 1, 127, 1, 127, 94, 127, 1, 94,
    126, 1, 94, 123, 1, 95, 2, 120, 0, 123, 1, 96, 1, 127, 1, 110, 96, 1, 110, 1, 127, 79, 1, 1, 95, 6, 127, 1,
    124, 1, 126, 1, 120, 1, 119, 1, 99, 0, 0, 80, 1, 0, 95, 3, 127, 1, 124, 1, 125, 0, 94, 99, 5, 0, 96, 4, 110,
    126, 99, 0, 111, 1, 109, 94, 119, 1, 96, 1, 110, 1, 124, 96, 0, 1, 127, 96, 2, 127, 127, 1, 127, 96, 1, 127, 1,
    126, 96, 2, 109, 109, 1, 127, 96, 1, 110, 1, 110, 96, 1, 99, 0, 1, 99, 0, 96, 1, 127, 1, 111, 96, 1, 111, 1,
    127, 96, 1, 127, 4, 110, 127, 112, 111, 96, 2, 127, 110, 0, 96, 2, 127, 111, 1, 99, 3, 96, 2, 127, 111, 1, 127,
    2, 9, 1, 1, 104, 3, 115, 101, 101, 0, 15, 3, 26, 25, 5, 10, 11, 11, 17, 11, 18, 19, 20, 5, 10, 5, 5, 5, 21, 22,
    23, 24, 25, 26, 5, 27, 10, 28, 29, 4, 4, 1, 110, 0, 4, 6, 58, 5, 100, 0, 0, 65, 11, 68, 0, 0, 0, 0, 0, 0, 4,
    64, 251, 0, 0, 11, 100, 6, 0, 65, 5, 65, 6, 65, 7, 251, 8, 6, 3, 11, 100, 6, 0, 65, 9, 65, 4, 251, 6, 6, 11,
    100, 109, 0, 65, 125, 251, 28, 11, 110, 1, 251, 1, 1, 11, 7, 194, 1, 24, 4, 107, 101, 101, 112, 3, 4, 4, 109,
    97, 107, 101, 0, 2, 5, 116, 101, 115, 116, 115, 0, 3, 1, 120, 0, 4, 6, 102, 105, 101, 108, 100, 115, 0, 5, 6,
    98, 114, 97, 110, 99, 104, 0, 6, 6, 99, 111, 110, 115, 116, 115, 0, 7, 5, 98, 121, 116, 101, 115, 0, 8, 5, 108,
    111, 110, 103, 115, 0, 9, 4, 118, 101, 99, 115, 0, 10, 5, 101, 108, 101, 109, 115, 0, 11, 4, 99, 97, 108, 108,
    0, 12, 3, 110, 101, 119, 0, 13, 3, 105, 51, 49, 0, 14, 2, 101, 113, 0, 15, 4, 101, 99, 104, 111, 0, 16, 5, 112,
    111, 105, 110, 116, 0, 17, 8, 116, 111, 101, 120, 116, 101, 114, 110, 0, 18, 10, 102, 114, 111, 109, 101, 120,
    116, 101, 114, 110, 0, 19, 4, 112, 97, 105, 114, 0, 20, 4, 104, 111, 115, 116, 0, 21, 8, 116, 97, 98, 108, 101,
    115, 101, 116, 0, 22, 8, 116, 97, 98, 108, 101, 103, 101, 116, 0, 23, 7, 103, 97, 114, 98, 97, 103, 101, 0, 25,
    9, 44, 2, 5, 109, 4, 65, 1, 251, 28, 11, 65, 2, 251, 7, 2, 11, 208, 113, 11, 65, 205, 0, 68, 0, 0, 0, 0, 0, 0,
    240, 63, 251, 0, 0, 11, 5, 99, 5, 2, 210, 1, 11, 208, 115, 11, 12, 1, 1, 10, 196, 9, 25, 7, 0, 32, 0, 65, 1,
    106, 11, 170, 1, 0, 32, 0, 69, 4, 64, 65, 1, 68, 0, 0, 0, 0, 0, 0, 224, 63, 251, 0, 0, 15, 11, 32, 0, 65, 1,
    70, 4, 64, 65, 2, 68, 0, 0, 0, 0, 0, 0, 248, 63, 66, 123, 65, 200, 1, 65, 192, 184, 2, 251, 0, 1, 15, 11, 32,
    0, 65, 2, 70, 4, 64, 65, 3, 68, 0, 0, 0, 0, 0, 0, 4, 64, 66, 6, 65, 255, 0, 65, 255, 255, 1, 35, 0, 251, 0, 12,
    15, 11, 32, 0, 65, 3, 70, 4, 64, 65, 4, 68, 0, 0, 0, 0, 0, 0, 12, 64, 67, 0, 0, 16, 65, 251, 0, 13, 15, 11, 32,
    0, 65, 4, 70, 4, 64, 65, 3, 65, 4, 251, 8, 6, 2, 15, 11, 32, 0, 65, 5, 70, 4, 64, 65, 255, 255, 255, 255, 7,
    251, 28, 15, 11, 32, 0, 65, 6, 70, 4, 64, 65, 2, 65, 4, 251, 9, 16, 0, 15, 11, 208, 113, 11, 176, 1, 1, 1, 127,
    32, 0, 251, 20, 0, 4, 64, 32, 1, 65, 1, 114, 33, 1, 11, 32, 0, 251, 20, 1, 4, 64, 32, 1, 65, 2, 114, 33, 1, 11,
    32, 0, 251, 21, 12, 4, 64, 32, 1, 65, 4, 114, 33, 1, 11, 32, 0, 251, 20, 13, 4, 64, 32, 1, 65, 8, 114, 33, 1,
    11, 32, 0, 251, 20, 107, 4, 64, 32, 1, 65, 16, 114, 33, 1, 11, 32, 0, 251, 20, 106, 4, 64, 32, 1, 65, 32, 114,
    33, 1, 11, 32, 0, 251, 20, 108, 4, 64, 32, 1, 65, 192, 0, 114, 33, 1, 11, 32, 0, 251, 21, 109, 4, 64, 32, 1,
    65, 128, 1, 114, 33, 1, 11, 32, 0, 251, 21, 113, 4, 64, 32, 1, 65, 128, 2, 114, 33, 1, 11, 32, 0, 251, 20, 6,
    4, 64, 32, 1, 65, 128, 4, 114, 33, 1, 11, 32, 0, 251, 20, 110, 4, 64, 32, 1, 65, 128, 8, 114, 33, 1, 11, 32, 1,
    11, 11, 0, 32, 0, 251, 23, 0, 251, 2, 0, 0, 11, 109, 1, 1, 99, 1, 32, 0, 251, 22, 1, 33, 1, 32, 1, 32, 1, 251,
    2, 1, 0, 65, 228, 0, 106, 251, 5, 1, 0, 32, 1, 32, 1, 251, 4, 1, 3, 65, 1, 106, 251, 5, 1, 3, 32, 1, 32, 1,
    251, 2, 1, 2, 66, 1, 124, 251, 5, 1, 2, 32, 1, 251, 2, 1, 1, 68, 0, 0, 0, 0, 128, 132, 46, 65, 162, 32, 1, 251,
    2, 1, 2, 185, 160, 32, 1, 251, 3, 1, 3, 65, 232, 7, 108, 183, 32, 1, 251, 4, 1, 4, 32, 1, 251, 3, 1, 4, 107,
    183, 160, 160, 11, 43, 0, 2, 100, 1, 2, 110, 32, 0, 251, 25, 1, 0, 110, 0, 251, 24, 0, 1, 0, 1, 251, 2, 0, 0,
    15, 11, 251, 21, 109, 65, 156, 127, 106, 15, 11, 251, 2, 1, 0, 65, 50, 106, 11, 37, 0, 35, 0, 251, 2, 0, 0, 35,
    1, 65, 2, 251, 11, 6, 106, 35, 2, 251, 15, 35, 2, 65, 3, 251, 11, 6, 35, 3, 251, 22, 108, 251, 29, 106, 106,
    106, 11, 137, 1, 2, 2, 100, 2, 2, 127, 65, 172, 2, 32, 0, 251, 6, 2, 33, 2, 65, 1, 65, 6, 251, 9, 2, 0, 33, 3,
    32, 2, 32, 1, 32, 3, 65, 1, 65, 4, 251, 17, 2, 2, 32, 2, 65, 1, 32, 2, 65, 0, 32, 0, 65, 1, 107, 251, 17, 2, 2,
    32, 2, 65, 0, 65, 5, 65, 2, 251, 16, 2, 32, 2, 65, 2, 65, 7, 65, 3, 251, 18, 2, 0, 3, 64, 32, 4, 32, 2, 251,
    15, 73, 4, 64, 32, 5, 65, 3, 108, 32, 2, 32, 4, 251, 12, 2, 106, 33, 5, 32, 2, 32, 4, 32, 5, 251, 14, 2, 32, 4,
    65, 1, 106, 33, 4, 12, 1, 11, 11, 32, 5, 32, 2, 65, 3, 251, 13, 2, 106, 11, 45, 1, 1, 100, 7, 66, 129, 128,
    128, 128, 16, 32, 0, 251, 6, 7, 33, 1, 32, 1, 65, 1, 66, 121, 251, 14, 7, 32, 1, 65, 1, 251, 11, 7, 32, 1, 32,
    0, 65, 1, 107, 251, 11, 7, 124, 11, 92, 2, 1, 100, 8, 1, 100, 9, 32, 0, 253, 17, 65, 5, 251, 6, 8, 33, 1, 32,
    1, 65, 2, 253, 12, 1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4, 0, 0, 0, 251, 14, 8, 65, 1, 32, 1, 65, 2, 251, 11, 8,
    32, 1, 65, 4, 251, 11, 8, 253, 174, 1, 251, 0, 9, 33, 2, 32, 2, 251, 2, 9, 1, 253, 27, 3, 65, 228, 0, 251, 1,
    9, 251, 2, 9, 1, 253, 27, 1, 108, 106, 11, 34, 1, 1, 100, 4, 65, 0, 65, 4, 251, 10, 4, 0, 33, 1, 32, 1, 65, 0,
    65, 2, 65, 2, 251, 19, 4, 0, 32, 1, 32, 0, 251, 11, 4, 11, 19, 0, 65, 41, 65, 0, 65, 2, 251, 10, 14, 1, 32, 0,
    251, 11, 14, 20, 5, 11, 9, 0, 32, 0, 251, 7, 7, 251, 15, 11, 20, 1, 1, 100, 108, 32, 0, 251, 28, 33, 1, 32, 1,
    251, 30, 32, 1, 251, 29, 107, 11, 7, 0, 32, 0, 32, 1, 211, 11, 4, 0, 32, 0, 11, 4, 0, 32, 0, 11, 8, 0, 32, 0,
    16, 2, 251, 27, 11, 9, 0, 32, 0, 251, 26, 251, 20, 109, 11, 16, 0, 32, 0, 16, 2, 32, 0, 210, 1, 65, 4, 16, 2,
    251, 27, 11, 39, 0, 32, 0, 16, 2, 66, 7, 65, 8, 68, 0, 0, 0, 0, 0, 0, 0, 0, 66, 0, 65, 0, 65, 0, 251, 0, 1, 65,
    12, 251, 28, 251, 27, 16, 0, 251, 20, 1, 11, 8, 0, 32, 0, 32, 1, 38, 0, 11, 6, 0, 32, 0, 37, 0, 11, 35, 1, 1,
    99, 3, 3, 64, 32, 0, 4, 64, 32, 2, 32, 0, 32, 1, 251, 0, 3, 33, 2, 32, 0, 65, 1, 107, 33, 0, 12, 1, 11, 11, 32,
    2, 11, 145, 1, 3, 1, 99, 3, 1, 100, 4, 1, 127, 65, 232, 7, 32, 1, 16, 24, 33, 2, 65, 232, 7, 251, 7, 4, 33, 3,
    32, 3, 65, 231, 7, 65, 10, 208, 114, 16, 24, 251, 14, 4, 3, 64, 32, 0, 4, 64, 32, 3, 32, 0, 65, 132, 7, 112,
    65, 232, 7, 32, 1, 16, 24, 251, 14, 4, 65, 144, 3, 251, 7, 7, 26, 32, 0, 65, 1, 107, 33, 0, 12, 1, 11, 11, 32,
    3, 65, 0, 32, 2, 251, 14, 4, 3, 64, 32, 2, 209, 4, 64, 5, 32, 4, 32, 2, 251, 2, 3, 1, 106, 33, 4, 32, 2, 251,
    2, 3, 0, 33, 2, 12, 1, 11, 11, 32, 4, 32, 3, 65, 231, 7, 251, 11, 4, 251, 22, 3, 251, 2, 3, 0, 251, 2, 3, 1,
    106, 11, 11, 13, 1, 1, 10, 1, 2, 3, 255, 16, 32, 48, 64, 80, 96])), { h: { see(a, b, c, d) { seen.push(a, b, c, d); return c; } } }).exports;
  const o = [0, 1, 2, 3, 4, 5, 6, 7].map(e.make);
  log(...o, ...o.map(e.tests), e.tests('s'), e.tests(5), e.tests(5.5), e.tests(-0), e.tests(2 ** 30), e.tests(-(2 ** 30)), '|');
  log(...o.map(v => run(e.x, v)), ...o.map(v => run(e.branch, v)), run(e.branch, 'x'), run(e.fields, o[1]), run(e.fields, o[2]), run(e.fields, o[0]), e.x(o[1]), '|');
  log(e.consts(), e.bytes(20, 3), run(e.bytes, 20, 17), run(e.bytes, 3, 0), e.longs(4), run(e.longs, 1), e.vecs(6), ...[0, 1, 2, 3].map(e.elems), run(e.elems, 4), run(e.elems, -1), e.tests(e.elems(1)), e.call(0), run(e.call, 1), '|');
  log(e.new(0), e.new(1000), e.new(100000), run(e.new, -1), e.i31(-1), e.i31(0x40000000), e.i31(5), e.eq(o[0], o[0]), e.eq(o[0], o[1]), e.eq(3, 3), e.eq(null, null), run(e.eq, 's', 's'), e.elems(1) === e.elems(1), '|');
  log(e.echo(o[0]) === o[0], e.echo('s'), e.echo(7), e.echo(1.5), e.echo(undefined), e.point(o[1]) === o[1], e.point(null), run(e.point, o[4]), run(e.point, 5), run(e.point, {}), '|');
  log(e.toextern(5), e.fromextern(e.toextern(1)), e.fromextern('s'), e.fromextern(3), e.fromextern(null), ...e.pair(1), ...e.pair(5), e.host(0), seen[1], seen[3], e.x(seen[0]), e.x(seen[2]), '|');
  log(typeof o[0], Object.getPrototypeOf(o[0]), Object.isExtensible(o[0]), o[0].a, run(() => { 'use strict'; o[0].a = 1; }), e.keep.value === e.keep.value, e.x(e.keep.value), e.tests(e.keep.value));
  e.keep.value = o[2], e.tableset(1, o[3]), e.tableset(2, 'text'), e.tableset(3, 9);
  log(e.keep.value === o[2], e.tableget(0), e.tableget(1) === o[3], e.tableget(2), e.tableget(3), '|');
  const marks = new WeakMap([[e.make(0), 1]]), kept = e.make(1), v = { deep: { name: 'kept' } };
  marks.set(kept, 2), e.tableset(0, e.make(1)), marks.set(e.tableget(0), 3);
  log(e.garbage(4000, v), marks.get(kept), marks.get(e.tableget(0)), v.deep.name, e.x(kept), e.x(o[2]), e.x(e.keep.value), e.x(e.tableget(1)), e.tableget(2), e.consts(), e.call(0));
  const got = out.join(' '), want = 'o o o o o -1 o null 1169 1171 1175 1177 1696 1216 1184 388 1024 1216 1024 1024 1024 1216 | 1 2 3 4 RuntimeError RuntimeError RuntimeError RuntimeError 1 52 53 4 -99 -99 -99 -99 -100 1510532 2372007 RuntimeError 102 | 28 -590799329 RuntimeError RuntimeError 4294967290 RuntimeError 10 null o null o RuntimeError RuntimeError 1169 42 RuntimeError | 0 1000 100000 RuntimeError -2147483648 -2147483648 0 1 0 1 1 TypeError true | true s 7 1.5 undefined true null TypeError TypeError TypeError | -1 1 0 1 0 o 1 f o -1 5 f o 1 7 12 1 8 | object null false undefined TypeError true 0 1171 true null true text 9 | 500502 2 3 kept 2 103 103 4 text 28 42';
  return got === want ? "OK" : `got  ${got}\nwant ${want}`;
}
/* wasm-as -all --disable-compact-imports
(module
  (type $chars (array (mut i16)))
  (import "wasm:js-string" "cast" (func $cast (param externref) (result (ref extern))))
  (import "wasm:js-string" "test" (func $test (param externref) (result i32)))
  (import "wasm:js-string" "length" (func $length (param externref) (result i32)))
  (import "wasm:js-string" "charCodeAt" (func $charCodeAt (param externref i32) (result i32)))
  (import "wasm:js-string" "codePointAt" (func $codePointAt (param externref i32) (result i32)))
  (import "wasm:js-string" "concat" (func $concat (param externref externref) (result (ref extern))))
  (import "wasm:js-string" "substring" (func $substring (param externref i32 i32) (result (ref extern))))
  (import "wasm:js-string" "equals" (func $equals (param externref externref) (result i32)))
  (import "wasm:js-string" "compare" (func $compare (param externref externref) (result i32)))
  (import "wasm:js-string" "fromCharCodeArray" (func $fromCharCodeArray (param (ref null $chars) i32 i32) (result (ref extern))))
  (import "wasm:js-string" "intoCharCodeArray" (func $intoCharCodeArray (param externref (ref null $chars) i32) (result i32)))
  (import "wasm:js-string" "fromCharCode" (func $fromCharCode (param i32) (result (ref extern))))
  (import "wasm:js-string" "fromCodePoint" (func $fromCodePoint (param i32) (result (ref extern))))
  (import "S" "" (global $empty externref))
  (import "S" "gr\c3\bc\c3\9fe \f0\9f\98\80" (global $hello (ref extern)))
  (import "S" "ab" (global $ab (ref extern)))
  (import "h" "n" (global $n i32))
  (export "cast" (func $cast)) (export "test" (func $test)) (export "length" (func $length)) (export "concat" (func $concat))
  (export "charCodeAt" (func $charCodeAt)) (export "substring" (func $substring)) (export "equals" (func $equals))
  (export "compare" (func $compare)) (export "fromCodePoint" (func $fromCodePoint)) (export "hello" (global $hello))
  (func (export "consts") (result externref) (call $concat (global.get $hello) (call $concat (global.get $empty) (global.get $ab))))
  (func (export "points") (param $s externref) (result i32)
    (local $i i32) (local $sum i32)
    (loop $l
      (if (i32.lt_u (local.get $i) (call $length (local.get $s))) (then
        (local.set $sum (i32.add (i32.mul (local.get $sum) (i32.const 31)) (call $codePointAt (local.get $s) (local.get $i))))
        (local.set $i (i32.add (local.get $i) (i32.const 1))) (br $l))))
    (local.get $sum))
  (func (export "reverse") (param $s externref) (param $from i32) (param $to i32) (result externref)
    (local $a (ref $chars)) (local $b (ref $chars)) (local $n i32) (local $i i32)
    (local.set $a (array.new_default $chars (i32.add (call $length (local.get $s)) (i32.const 1))))
    (local.set $n (call $intoCharCodeArray (local.get $s) (local.get $a) (i32.const 1)))
    (local.set $b (array.new_default $chars (local.get $n)))
    (loop $l
      (if (i32.lt_u (local.get $i) (local.get $n)) (then
        (array.set $chars (local.get $b) (local.get $i) (array.get_u $chars (local.get $a) (i32.sub (local.get $n) (local.get $i))))
        (local.set $i (i32.add (local.get $i) (i32.const 1))) (br $l))))
    (call $fromCharCodeArray (local.get $b) (local.get $from) (local.get $to)))
  (func (export "small") (param $s externref) (result i32) (call $intoCharCodeArray (local.get $s) (array.new_default $chars (i32.const 2)) (i32.const 1)))
  ;; many strings that are in use for one round only, next to one that stays
  (func (export "many") (param $rounds i32) (param $s externref) (result externref)
    (local $keep externref) (local $last externref)
    (local.set $keep (call $concat (local.get $s) (call $fromCharCode (i32.const 0x20ac))))
    (local.set $last (global.get $empty))
    (loop $l
      (if (local.get $rounds) (then
        (local.set $last (call $concat (call $substring (local.get $keep) (i32.const 1) (i32.const 4)) (call $fromCodePoint (i32.add (i32.const 0x100) (i32.and (local.get $rounds) (i32.const 0xff))))))
        (local.set $rounds (i32.sub (local.get $rounds) (i32.const 1))) (br $l))))
    (call $concat (local.get $keep) (local.get $last))))
*/
function wasmStrings() {
  const out = [], log = (...v) => { out.push(...v.map(String)); };
  const run = (f, ...v) => { try { return f(...v); } catch (e) { return e.constructor.name; } };
  const bytes = new Uint8Array([
    0, 97, 115, 109, 1, 0, 0, 0, 1, 82, 13, 94, 119, 1, 96, 1, 111, 1, 127, 96, 2, 111, 127, 1, 127, 96, 2, 111,
    111, 1, 127, 96, 1, 127, 1, 100, 111, 96, 1, 111, 1, 100, 111, 96, 2, 111, 111, 1, 100, 111, 96, 3, 111, 127,
    127, 1, 100, 111, 96, 3, 99, 0, 127, 127, 1, 100, 111, 96, 3, 111, 99, 0, 127, 1, 127, 96, 0, 1, 111, 96, 3,
    111, 127, 127, 1, 111, 96, 2, 127, 111, 1, 111, 2, 142, 3, 17, 1, 83, 0, 3, 111, 0, 1, 83, 12, 103, 114, 195,
    188, 195, 159, 101, 32, 240, 159, 152, 128, 3, 100, 111, 0, 1, 83, 2, 97, 98, 3, 100, 111, 0, 1, 104, 1, 110,
    3, 127, 0, 14, 119, 97, 115, 109, 58, 106, 115, 45, 115, 116, 114, 105, 110, 103, 4, 99, 97, 115, 116, 0, 5,
    14, 119, 97, 115, 109, 58, 106, 115, 45, 115, 116, 114, 105, 110, 103, 4, 116, 101, 115, 116, 0, 1, 14, 119,
    97, 115, 109, 58, 106, 115, 45, 115, 116, 114, 105, 110, 103, 6, 108, 101, 110, 103, 116, 104, 0, 1, 14, 119,
    97, 115, 109, 58, 106, 115, 45, 115, 116, 114, 105, 110, 103, 10, 99, 104, 97, 114, 67, 111, 100, 101, 65, 116,
    0, 2, 14, 119, 97, 115, 109, 58, 106, 115, 45, 115, 116, 114, 105, 110, 103, 11, 99, 111, 100, 101, 80, 111,
    105, 110, 116, 65, 116, 0, 2, 14, 119, 97, 115, 109, 58, 106, 115, 45, 115, 116, 114, 105, 110, 103, 6, 99,
    111, 110, 99, 97, 116, 0, 6, 14, 119, 97, 115, 109, 58, 106, 115, 45, 115, 116, 114, 105, 110, 103, 9, 115,
    117, 98, 115, 116, 114, 105, 110, 103, 0, 7, 14, 119, 97, 115, 109, 58, 106, 115, 45, 115, 116, 114, 105, 110,
    103, 6, 101, 113, 117, 97, 108, 115, 0, 3, 14, 119, 97, 115, 109, 58, 106, 115, 45, 115, 116, 114, 105, 110,
    103, 7, 99, 111, 109, 112, 97, 114, 101, 0, 3, 14, 119, 97, 115, 109, 58, 106, 115, 45, 115, 116, 114, 105,
    110, 103, 17, 102, 114, 111, 109, 67, 104, 97, 114, 67, 111, 100, 101, 65, 114, 114, 97, 121, 0, 8, 14, 119,
    97, 115, 109, 58, 106, 115, 45, 115, 116, 114, 105, 110, 103, 17, 105, 110, 116, 111, 67, 104, 97, 114, 67,
    111, 100, 101, 65, 114, 114, 97, 121, 0, 9, 14, 119, 97, 115, 109, 58, 106, 115, 45, 115, 116, 114, 105, 110,
    103, 12, 102, 114, 111, 109, 67, 104, 97, 114, 67, 111, 100, 101, 0, 4, 14, 119, 97, 115, 109, 58, 106, 115,
    45, 115, 116, 114, 105, 110, 103, 13, 102, 114, 111, 109, 67, 111, 100, 101, 80, 111, 105, 110, 116, 0, 4, 3,
    6, 5, 10, 1, 11, 1, 12, 7, 144, 1, 15, 6, 99, 111, 110, 115, 116, 115, 0, 13, 6, 112, 111, 105, 110, 116, 115,
    0, 14, 7, 114, 101, 118, 101, 114, 115, 101, 0, 15, 5, 115, 109, 97, 108, 108, 0, 16, 4, 109, 97, 110, 121, 0,
    17, 4, 99, 97, 115, 116, 0, 0, 4, 116, 101, 115, 116, 0, 1, 6, 108, 101, 110, 103, 116, 104, 0, 2, 6, 99, 111,
    110, 99, 97, 116, 0, 5, 10, 99, 104, 97, 114, 67, 111, 100, 101, 65, 116, 0, 3, 9, 115, 117, 98, 115, 116, 114,
    105, 110, 103, 0, 6, 6, 101, 113, 117, 97, 108, 115, 0, 7, 7, 99, 111, 109, 112, 97, 114, 101, 0, 8, 13, 102,
    114, 111, 109, 67, 111, 100, 101, 80, 111, 105, 110, 116, 0, 12, 5, 104, 101, 108, 108, 111, 3, 1, 10, 221, 1,
    5, 12, 0, 35, 1, 35, 0, 35, 2, 16, 5, 16, 5, 11, 42, 1, 2, 127, 3, 64, 32, 1, 32, 0, 16, 2, 73, 4, 64, 32, 2,
    65, 31, 108, 32, 0, 32, 1, 16, 4, 106, 33, 2, 32, 1, 65, 1, 106, 33, 1, 12, 1, 11, 11, 32, 2, 11, 81, 2, 2,
    100, 0, 2, 127, 32, 0, 16, 2, 65, 1, 106, 251, 7, 0, 33, 3, 32, 0, 32, 3, 65, 1, 16, 10, 33, 5, 32, 5, 251, 7,
    0, 33, 4, 3, 64, 32, 6, 32, 5, 73, 4, 64, 32, 4, 32, 6, 32, 3, 32, 5, 32, 6, 107, 251, 13, 0, 251, 14, 0, 32,
    6, 65, 1, 106, 33, 6, 12, 1, 11, 11, 32, 4, 32, 1, 32, 2, 16, 9, 11, 13, 0, 32, 0, 65, 2, 251, 7, 0, 65, 1, 16,
    10, 11, 67, 1, 2, 111, 32, 1, 65, 172, 193, 0, 16, 11, 16, 5, 33, 2, 35, 0, 33, 3, 3, 64, 32, 0, 4, 64, 32, 2,
    65, 1, 65, 4, 16, 6, 65, 128, 2, 32, 0, 65, 255, 1, 113, 106, 16, 12, 16, 5, 33, 3, 32, 0, 65, 1, 107, 33, 0,
    12, 1, 11, 11, 32, 2, 32, 3, 16, 5, 11]), options = { builtins: ['js-string', 'unknown'], importedStringConstants: 'S' };
  const module = new WebAssembly.Module(bytes, options), e = new WebAssembly.Instance(module, { h: { n: 1 } }).exports;
  log(WebAssembly.Module.imports(module).map(i => i.module + i.name), run(() => new WebAssembly.Instance(new WebAssembly.Module(bytes), { h: { n: 1 } })));
  log(WebAssembly.validate(bytes, options), WebAssembly.validate(bytes), WebAssembly.validate(bytes, { importedStringConstants: 'h' }), run(() => new WebAssembly.Module(bytes, { importedStringConstants: 'wasm:js-string' })), '|');
  const long = 'l\u00e4nge \u{1F600} '.repeat(40), ascii = 'plain text '.repeat(20), lone = 'x\ud800y\udc00';
  log(e.hello.value, e.consts(), e.test('a'), e.test(5), e.test(null), e.test({}), e.cast('q'), run(e.cast, 7), run(e.cast, null), '|');
  for (const s of ['', 'abc', '\u00fc\u{1F600}z', long, ascii, lone]) log(e.length(s), run(e.charCodeAt, s, 0), run(e.charCodeAt, s, 2), run(e.charCodeAt, s, 90), run(e.charCodeAt, s, -1), e.points(s));
  log('|', e.concat('a', ''), e.concat('', 'b'), e.concat(long, ascii) === long + ascii, run(e.concat, 'a', null), e.concat('\ud83d', '\ude00') === '\u{1F600}', e.length(e.concat('\ud83d', '\ude00')));
  for (const [a, b] of [[0, 2], [1, 1], [3, 1], [1, -1], [200, 300], [5, 5000]]) log(e.substring('abcd', a, b) + '/' + (e.substring(long, a, b) === (a > b >>> 0 ? '' : long.slice(a, b < 0 ? undefined : b))) + e.substring(ascii, a, b).length);
  log('|', e.equals('a', 'a'), e.equals('a', 'b'), e.equals(null, null), e.equals(null, ''), run(e.equals, 1, 'a'), e.equals(e.concat('pla', 'in'), 'plain'), e.compare('a', 'b'), e.compare('b', 'a'), e.compare('ab', 'ab'), e.compare('\uffff', '\u{1F600}'), run(e.compare, null, 'a'));
  log('|', e.reverse('abcdef', 0, 6), e.reverse('abcdef', 2, 4), run(e.reverse, 'abc', 2, 1), run(e.reverse, 'abc', 0, 4), e.reverse(e.reverse(long, 0, long.length), 0, long.length) === long, e.small('a'), run(e.small, 'ab'), e.fromCodePoint(0x1F600), run(e.fromCodePoint, 0x110000), '|');
  const kept = [...Array(50)].map((_, i) => e.concat('kept', String(i)));
  log(e.many(300000, 'start'), kept.join('') === [...Array(50)].map((_, i) => 'kept' + i).join(''), e.consts());
  const got = out.join(' '), want = 'hn TypeError true true false CompileError | grüße 😀 grüße 😀ab 1 0 0 0 q RuntimeError RuntimeError | 0 RuntimeError RuntimeError RuntimeError RuntimeError 0 3 97 99 RuntimeError RuntimeError 96354 4 252 56832 RuntimeError RuntimeError 132769278 360 108 110 108 RuntimeError -1690574336 220 112 97 97 RuntimeError 328165056 4 120 121 RuntimeError RuntimeError 56774447 | a b true RuntimeError true 2 ab/true2 /true0 /true0 bcd/true219 /true20 /true215 | 1 0 1 0 RuntimeError 1 -1 1 0 1 RuntimeError | fedcba dc RuntimeError RuntimeError true 1 RuntimeError 😀 RuntimeError | start€tarā true grüße 😀ab';
  return got === want ? "OK" : `got  ${got}\nwant ${want}`;
}
/* wasm-as -all --disable-compact-imports
(module
  (type $f (func (param i32) (result i32)))
  (import "h" "t" (table 4 funcref))
  (import "h" "m" (memory 1))
  (global $g (mut i32) (i32.const 100))
  (elem (i32.const 1) $add $twice)
  (data (i32.const 0) "ab")
  (data (i32.const 65535) "cd")
  (func $add (type $f) (global.set $g (i32.add (global.get $g) (local.get 0))) (global.get $g))
  (func $twice (type $f) (call $add (call $add (local.get 0)))))
(module
  (type $f (func (param i32) (result i32)))
  (import "h" "t" (table 4 funcref))
  (func (export "call") (param i32 i32) (result i32) (call_indirect (type $f) (local.get 0) (local.get 1))))
*/
function wasmFailed() {
  const out = [], run = (f, ...v) => { try { return f(...v); } catch (e) { return e.constructor.name; } };
  const t = new WebAssembly.Table({ element: 'anyfunc', initial: 4 }), m = new WebAssembly.Memory({ initial: 1 }), h = { t, m };
  const make = bytes => new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array(bytes)), { h });
  const b = make([
    0, 97, 115, 109, 1, 0, 0, 0, 1, 12, 2, 96, 2, 127, 127, 1, 127, 96, 1, 127, 1, 127, 2, 9, 1, 1, 104, 1, 116, 1,
    112, 0, 4, 3, 2, 1, 0, 7, 8, 1, 4, 99, 97, 108, 108, 0, 0, 10, 11, 1, 9, 0, 32, 0, 32, 1, 17, 1, 0, 11]).exports;
  for (let i = 0; i < 3; i++) out.push(run(make, [
    0, 97, 115, 109, 1, 0, 0, 0, 1, 6, 1, 96, 1, 127, 1, 127, 2, 16, 2, 1, 104, 1, 109, 2, 0, 1, 1, 104, 1, 116, 1,
    112, 0, 4, 3, 3, 2, 0, 0, 6, 7, 1, 127, 1, 65, 228, 0, 11, 9, 8, 1, 0, 65, 1, 11, 2, 0, 1, 12, 1, 2, 10, 22, 2,
    11, 0, 35, 0, 32, 0, 106, 36, 0, 35, 0, 11, 8, 0, 32, 0, 16, 0, 16, 0, 11, 11, 17, 2, 0, 65, 0, 11, 2, 97, 98,
    0, 65, 255, 255, 3, 11, 2, 99, 100]));
  const garbage = []; for (let i = 0; i < 200000; i++) garbage[i % 100] = { i, s: 'x' + i };
  for (let i = 0; i < 4; i++) out.push(run(b.call, 5, i));
  out.push(t.get(0), t.get(1)(1), t.get(2)(1), t.get(1) === t.get(1), new Uint8Array(m.buffer, 0, 2).join());
  t.set(0, t.get(2)), t.set(1, null), t.set(2, null);
  for (let i = 0; i < 200000; i++) garbage[i % 100] = { i, s: 'x' + i };
  out.push(run(b.call, 7, 0), run(b.call, 7, 1));
  const got = out.join(' '), want = 'RuntimeError RuntimeError RuntimeError RuntimeError 105 220 RuntimeError  221 444 true 97,98 902 RuntimeError';
  return got === want ? "OK" : `got  ${got}\nwant ${want}`;
}
// Every operation on vectors, each on many inputs, against node. What is no operation does not validate. Any NaN is as good
function wasmVectors() {
  const leb = n => { const r = []; do { let b = n & 127; n >>>= 7; if (n) b |= 128; r.push(b); } while (n); return r; };
  const sec = (id, b) => [id, ...leb(b.length), ...b];
  const ld = o => [65, ...leb(o).length > 1 ? sleb(o) : sleb(o), 0xfd, 0, 4, 0];
  function sleb(n) { const r = []; for (;;) { const b = n & 127; n >>= 7; if ((n === 0 && !(b & 64)) || (n === -1 && b & 64)) { r.push(b); return r; } r.push(b | 128); } }
  const forms = { vv: [[...ld(0), ...ld(16)], 0], v: [[...ld(0)], 0], vi: [[...ld(0), 65, ...sleb(32), 40, 2, 0], 0], vvv: [[...ld(0), ...ld(16), ...ld(48)], 0], v2i: [[...ld(0)], 1] };
  const mod = (sub, [args, toInt]) => {
    const op = [0xfd, ...leb(sub)], one = toInt ? [65, ...sleb(64), ...args, ...op, 54, 2, 0] : [65, ...sleb(64), ...args, ...op, 0xfd, 11, 4, 0];
    const body = [0, ...one, 11];
    return new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, ...sec(1, [1, 96, 0, 0]), ...sec(3, [1, 0]), ...sec(5, [1, 0, 1]), ...sec(7, [2, 1, 109, 2, 0, 1, 102, 0, 0]), ...sec(10, [1, ...leb(body.length), ...body])]);
  };
  let seed = 12345; const rnd = () => seed = (Math.imul(seed, 1103515245) + 12345) >>> 0;
  const inputs = [];
  for (const w of [0, 0xffffffff, 0x80000000, 0x7fffffff, 0x80008000, 0x7fff7fff, 0x80808080, 0x7f7f7f7f, 1, 0x3f800000, 0xbf800000, 0x7f800000, 0x40490fdb]) for (const x of [0, 0xffffffff, 0x80000000, 0x7fffffff, 0x80008000, 0x80808080, 0x01010101, 0x40000000, 0xff800000]) inputs.push([w, x, w ^ x, w, x, w, x, x, 5, 0, 0, 0, w, w, x, 0]);
  for (let i = 0; i < 400; i++) inputs.push(Array.from({ length: 16 }, () => rnd() >>> 0));
  for (let i = 0; i < 100; i++) { const f = new Float32Array(16).map(() => (rnd() % 2000 - 1000) / 8); inputs.push([...new Uint32Array(f.buffer)]); const d = new Float64Array(8).map(() => (rnd() % 2000000 - 1000000) / 64); inputs.push([...new Uint32Array(d.buffer)]); }
  const isF = s => (s >= 94 && s <= 95) || (s >= 224 && s <= 255) || s === 103 || s === 104 || s === 105 || s === 106 || s === 116 || s === 117 || s === 122 || s === 148 || (s >= 261 && s <= 272);
  const dbl = s => (s >= 236 && s <= 247) || [95, 116, 117, 122, 148, 254, 255, 263, 264, 271, 272].includes(s);
  const got = [];
  for (let sub = 12; sub < 256; sub++) for (const f in forms) {
    if ((sub >= 13 && sub < 14)) continue;
    const b = mod(sub, forms[f]); let e; if (!WebAssembly.validate(b)) continue;
    e = new WebAssembly.Instance(new WebAssembly.Module(b)).exports;
    const m = new Uint32Array(e.m.buffer); let h = 0, bad = 0;
    for (const round of [0, 1, 2]) { let g = 0;
      for (const x of inputs) { m.set(x, 0); m[16] = m[17] = m[18] = m[19] = 0; for (let k = 0; k < 8; k++) e.f();
        const f32 = new Float32Array(e.m.buffer, 64, 4), f64 = new Float64Array(e.m.buffer, 64, 2), nan = isF(sub) ? [...f32].map(v => v !== v | 0).concat([...f64].map(v => v !== v | 0)) : [];
        for (let i = 0; i < 4; i++) { let v = m[16 + i]; if (isF(sub) && (nan[i] || (dbl(sub) && nan[4 + (i >> 1)]))) v = 7; g = (Math.imul(g, 31) + v) | 0; } }
      if (round && g !== h) bad = 1; h = g; }
    got.push(sub + ' ' + f + ' ' + h + (bad ? ' changes' : ''));
  }
  const want = `14 vv 1264454399,35 vv -1913962536,36 vv 1886237928,37 vv 1434795741,38 vv 647460340,39 vv 451442187,
40 vv 1238777588,41 vv -479166795,42 vv -1266502196,43 vv -1462520349,44 vv -675184948,
45 vv -64685611,46 vv 36961003,47 vv 2054576252,48 vv 767570018,49 vv -2017615249,50 vv -730609015,
51 vv 1989890641,52 vv 702884407,53 vv -2082300860,54 vv -795294626,55 vv -1949808277,
56 vv 1922083669,57 vv -685808745,58 vv -1156613497,59 vv -1687074882,60 vv -1216270130,
61 vv 1659350274,62 vv 1188545522,63 vv 658084137,64 vv 1128888889,65 vv -849709973,66 vv 821985365,
67 vv -1020304904,68 vv -1984925048,69 vv -1870014877,70 vv 1460332275,71 vv 796094304,
72 vv -823818912,73 vv 2107479232,74 vv -1785043872,75 vv -1391393760,76 vv -988949568,
77 v 414472856,78 vv -723211659,79 vv 281014195,80 vv 1357102780,81 vv 2080314439,82 vvv 287831467,
83 v2i -1396909388,94 v 1014992392,95 v 1948747218,96 v 505785162,97 v 1039536344,98 v 1542995233,
99 v2i 1326392630,100 v2i -2128704443,101 vv -394543167,102 vv 331650815,103 v -951264000,
104 v -1060105362,105 v 1684645508,106 v -26243258,107 vi -1114097644,108 vi 750740298,
109 vi -264733486,110 vv 1929888305,111 vv 951171150,112 vv -78654146,113 vv -1542007009,
114 vv -1011660372,115 vv 670667595,116 v 682652105,117 v 1541557649,118 vv -1929017828,
119 vv -1112865059,120 vv -1732058347,121 vv 1746756180,122 v 1550000515,123 vv -1788489078,
124 v -1672720371,125 v -1449786867,126 v 128083935,127 v 127363039,128 v 1999077486,
129 v -1682807336,130 vv -1811554260,131 v2i 310078164,132 v2i 438889797,133 vv 662101083,
134 vv -2050261091,135 v 765527314,136 v 1358312377,137 v -1761030382,138 v -928987207,
139 vi 405931284,140 vi -778023226,141 vi -1267306810,142 vv -51812047,143 vv -283213368,
144 vv -200156713,145 vv 1964952351,146 vv 352761716,147 vv -886319774,148 v 320744764,
149 vv 80990805,150 vv 1531578344,151 vv 444122310,152 vv -897687223,153 vv 189768811,
155 vv -975599222,156 vv -1256385919,157 vv -1252730138,158 vv 620790401,159 vv -2065599770,
160 v -431216542,161 v 442197464,163 v2i -1980042031,164 v2i -216302305,167 v -1676752366,
168 v -2001820231,169 v -196228590,170 v 990422457,171 vi 504353044,172 vi -1166643548,
173 vi 1018168996,174 vv 633891121,177 vv -1518286049,181 vv 921227861,182 vv -1646268640,
183 vv -606961034,184 vv -2014807535,185 vv 1240852155,186 vv 461474419,188 vv -126102655,
189 vv 1115558886,190 vv -349777023,191 vv 193270758,192 v -1820152461,193 v -390374763,
195 v2i -1396909388,196 v2i 87228588,199 v -1476139146,200 v -1241889397,201 v 1348764265,
202 v 1953400673,203 vi -1241021131,204 vi -1805613860,205 vi -1316336146,206 vv 1191458560,
209 vv 45318012,213 vv -71975942,214 vv -1839628512,215 vv 1811903904,216 vv -928537152,
217 vv -1554526240,218 vv 1526801632,219 vv 900812544,220 vv -598993022,221 vv -1740229222,
222 vv 1318295555,223 vv -754437386,224 v -1090149589,225 v -1090149589,227 v 176715981,
228 vv -2013077203,229 vv 1315485047,230 vv 1257190592,231 vv 579620405,232 vv -1636869957,
233 vv 980048591,234 vv -2134816973,235 vv 482101575,236 v -1700789592,237 v -1700789592,
239 v 1040480886,240 vv -1307473145,241 vv -689679449,242 vv 1346141365,243 vv -1437166562,
244 vv -713953195,245 vv 508678006,246 vv -964260093,247 vv 258371108,248 v -604071944,
249 v -1973151871,250 v 1204164220,251 v 1746702787,252 v -780193751,253 v -408874231,
254 v 854390252,255 v 1586231736`.replace(/\n/g, '').split(',');
  const wrong = got.filter(x => !want.includes(x)).concat(want.filter(x => !got.includes(x)));
  return wrong.length ? wrong.slice(0, 9).join() : 'OK';
}
)JS";

// The limit of time ends WebAssembly as it ends scripts; no handler on the way sees that
/* wasm-as -all --disable-compact-imports
(module
  (import "m" "back" (func $back (param i32)))
  (tag $t)
  (func $spin (export "spin") (param i32) (result i32) (local $n i32)
    (loop $l (local.set $n (i32.add (local.get $n) (i32.const 1)))
      (br_if $l (i32.or (i32.lt_s (local.get 0) (i32.const 0)) (i32.lt_s (local.get $n) (local.get 0)))))
    (local.get $n))
  (func (export "held") (param i32) (result i32)
    (block $h (try_table (catch_all $h) (return (call $spin (local.get 0))))) (i32.const -7))
  (func (export "over") (param i32) (result i32)
    (block $h (try_table (catch_all $h) (call $back (local.get 0)) (return (i32.const 1)))) (i32.const -8))
  (func $deep (export "calls") (param i32) (result i32)
    (if (i32.eqz (local.get 0)) (then (return (i32.const 0))))
    (drop (call $deep (i32.sub (local.get 0) (i32.const 1)))) (return_call $deep (i32.sub (local.get 0) (i32.const 1)))))
*/
static const char kWasmEndTests[] = R"JS(
var seen = 0, held = {};
const e = new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array([
    0, 97, 115, 109, 1, 0, 0, 0, 1, 13, 3, 96, 1, 127, 1, 127, 96, 0, 0, 96, 1, 127, 0, 2, 10, 1, 1, 109, 4, 98,
    97, 99, 107, 0, 2, 3, 5, 4, 0, 0, 0, 0, 13, 3, 1, 0, 1, 7, 30, 4, 4, 115, 112, 105, 110, 0, 1, 4, 104, 101,
    108, 100, 0, 2, 4, 111, 118, 101, 114, 0, 3, 5, 99, 97, 108, 108, 115, 0, 4, 10, 100, 4, 29, 1, 1, 127, 3, 64,
    32, 1, 65, 1, 106, 33, 1, 32, 0, 65, 0, 72, 32, 1, 32, 0, 72, 114, 13, 0, 11, 32, 1, 11, 19, 0, 2, 64, 31, 64,
    1, 2, 0, 32, 0, 16, 1, 15, 11, 0, 11, 65, 121, 11, 21, 0, 2, 64, 31, 64, 1, 2, 0, 32, 0, 16, 0, 65, 1, 15, 11,
    0, 11, 65, 120, 11, 26, 0, 32, 0, 69, 4, 64, 65, 0, 15, 11, 32, 0, 65, 1, 107, 16, 4, 26, 32, 0, 65, 1, 107,
    18, 4, 11
  ])), {m: {back: n => held.spin(n)}}).exports;
held = e;
function run(name, n) { try { return e[name](n); } catch (x) { seen++; throw x; } finally { if (n < 0) seen += 100; } }
const same = () => [run('spin', 9), run('held', 8), run('over', 7), run('calls', 6), seen].join();
)JS";

[[gnu::noinline]] static std::string errorOf(JSRuntime& rt, const char* source) {
  ErrFrame ef;
  rt.pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    rt.evalSource(source, false);
    rt.errTop = ef.prev;
    return "none";
  }
  rt.errTop = ef.prev;
  return rt.toString(rt.thrownVal);
}

// What the API makes belongs to the realm of the function that was called, the answers are those of Chromium. A and B are
// the global objects of two more realms
static const char* const kWasmRealmTests = R"JS(
var res = '', kept;
{
const uleb = n => { const r = []; do { const b = n & 127; n >>>= 7; r.push(n ? b | 128 : b); } while (n); return r; };
const vec = a => [...uleb(a.length), ...a.flat()], sec = (id, body) => [id, ...uleb(body.length), ...body], str = s => vec([...s].map(c => [c.charCodeAt(0)]));
const I = 0x7f, get = n => [0x20, n], types = [[0x60, 0, 0], [0x60, 0, 2, I, I], [0x60, 0, 1, 0x70], [0x60, 0, 1, I], [0x60, 1, I, 1, I]];
const fns = { trap: [0, [0x00]], two: [1, [0x41, 1, 0x41, 2]], getf: [2, [0xd2, 5]], hidden: [3, [0x41, 7]], growm: [3, [0x41, 1, 0x40, 0]], thrower: [0, [0x08, 0]], callcb: [3, [0x10, 0]], deep: [3, [0x10, 9]],
  viaTable: [3, [0x41, 1, 0x11, 3, 0]], loopTable: [4, [...get(0), 0x41, 1, 0x11, 4, 0]],
  loop: [4, [2, 64, 3, 64, ...get(0), 0x45, 0x0d, 1, ...get(1), ...get(0), 0x10, 1, 0x6a, 0x21, 1, ...get(0), 0x41, 1, 0x6b, 0x21, 0, 0x0c, 0, 0x0b, 0x0b, ...get(1)]] };
const names = Object.keys(fns), bytes = new Uint8Array([0, 0x61, 0x73, 0x6d, 1, 0, 0, 0, ...sec(1, vec(types)), ...sec(2, vec([[...str('e'), ...str('cb'), 0, 3], [...str('e'), ...str('each'), 0, 4]])), ...sec(3, vec(names.map(n => [fns[n][0]]))),
  ...sec(4, [1, 0x70, 0, 2]), ...sec(5, [1, 1, 1, 4]), ...sec(13, [1, 0, 0]), ...sec(6, [1, 0x70, 1, 0xd2, 5, 0x0b]),
  ...sec(7, vec([...names.filter(n => n !== 'hidden').map(n => [...str(n), 0, names.indexOf(n) + 2]), [...str('tab'), 1, 0], [...str('mem'), 2, 0], [...str('glob'), 3, 0], [...str('tag'), 4, 0]])),
  ...sec(9, [1, 0, 0x41, 0, 0x0b, 1, 5]), ...sec(10, vec(names.map(n => { const b = [...(n === 'loop' ? [1, 1, I] : [0]), ...fns[n][1], 0x0b]; return [...uleb(b.length), ...b]; }))), ...sec(0, [...str('own'), 1, 2, 3])]);
const P = Object.getPrototypeOf, W = WebAssembly, AW = A.WebAssembly, imp = (cb = () => 1, each = x => x) => ({ e: { cb, each } }), mk = (w, cb, each) => new w.WebAssembly.Instance(new w.WebAssembly.Module(bytes), imp(cb, each)).exports;
// The realm and the class that a value has its prototype from
const of = v => {
  for (const [n, w] of [['A', A], ['B', B], ['here', globalThis]]) {
    for (const k of ['Object', 'Array', 'Function', 'Promise', 'ArrayBuffer', 'SharedArrayBuffer', 'TypeError', 'RangeError', 'Error']) if (w[k] && w[k].prototype === P(v)) return n + '.' + k;
    for (const k of ['Module', 'Instance', 'Memory', 'Table', 'Global', 'Tag', 'Exception', 'CompileError', 'LinkError', 'RuntimeError']) if (w.WebAssembly[k].prototype === P(v)) return n + '.' + k;
  }
  return '? ' + String(P(v));
};
let bad = '';
const is = (name, got, want) => { if (got !== want) bad += `${name}: ${got}, not ${want}\n`; };
const T = (name, want, f) => { let r; try { r = of(f()); } catch (e) { r = 'throws ' + of(e); } is(name, r, want.includes('.') ? want : want[0] === '!' ? 'throws A.' + want.slice(1) : 'A.' + want); };
const getter = (w, k, n) => Object.getOwnPropertyDescriptor(w.WebAssembly[k].prototype, n).get, mod = new W.Module(bytes), x = mk(A), h = mk(globalThis);
const isOwn = w => w.eval('(x => { const a = [x], o = { x }; return Object.getPrototypeOf(a) === Array.prototype && Object.getPrototypeOf(o) === Object.prototype && a[0] === o.x ? 1 : 0; })');
function sync() {
  T('Module', 'Module', () => new AW.Module(bytes)); T('Instance', 'Instance', () => new AW.Instance(mod, imp()));
  for (const [k, c] of [['trap', 'Function'], ['tab', 'Table'], ['mem', 'Memory'], ['glob', 'Global'], ['tag', 'Tag']]) T('export ' + k, c, () => x[k]);
  is('exports', [P(x), Object.isFrozen(x), x.trap instanceof A.Function, x.trap instanceof Function].join(), ',true,true,false');
  T('first get() of here', 'here.Function', () => W.Table.prototype.get.call(mk(A).tab, 0)); T('first get() of A', 'Function', () => AW.Table.prototype.get.call(mk(globalThis).tab, 0));
  T('value of a global', 'here.Function', () => getter(globalThis, 'Global', 'value').call(mk(A).glob)); T('function as result', 'Function', () => mk(A).getf());
  T('results', 'Array', () => x.two()); T('trap', '!RuntimeError', () => x.trap()); T('exception', '!Exception', () => x.thrower()); T('recursion', '!RangeError', () => x.deep()); T('null in a table', '!RuntimeError', () => x.viaTable());
  T('buffer', 'ArrayBuffer', () => x.mem.buffer); T('buffer by here', 'ArrayBuffer', () => getter(globalThis, 'Memory', 'buffer').call(mk(A).mem)); T('grown by here', 'here.ArrayBuffer', () => { const m = mk(A).mem; m.buffer; W.Memory.prototype.grow.call(m, 1); return m.buffer; });
  T('grown by code', 'ArrayBuffer', () => { const e = mk(A); e.mem.buffer; e.growm(); return e.mem.buffer; }); T('first buffer after that', 'ArrayBuffer', () => { const e = mk(A); e.growm(); return getter(globalThis, 'Memory', 'buffer').call(e.mem); });
  T('result of an import', '!TypeError', () => mk(A, () => Symbol()).callcb()); T('same through a table', 'throws here.TypeError', () => { const e = mk(A); e.tab.set(1, mk(globalThis, () => Symbol()).callcb); return e.viaTable(); }); T('same of numbers', 'throws here.TypeError', () => { const e = mk(A); e.tab.set(1, mk(globalThis, undefined, () => Symbol()).loop); return e.loopTable(1); });
  T('import throws', 'throws here.TypeError', () => mk(A, () => { throw new TypeError; }).callcb()); T('import traps', 'throws here.RuntimeError', () => mk(A, () => h.trap()).callcb()); T('import of A traps', '!RuntimeError', () => mk(globalThis, () => x.trap()).callcb()); T('import of A throws', '!RangeError', () => mk(globalThis, A.Function('throw new RangeError')).callcb());
  T('bad module', '!CompileError', () => new AW.Module(new Uint8Array(8))); T('no bytes', '!TypeError', () => new AW.Module(1)); T('link error', '!LinkError', () => new AW.Instance(mod, { e: { cb: 1 } })); T('no imports', '!TypeError', () => new AW.Instance(mod));
  T('RuntimeError()', 'RuntimeError', () => AW.RuntimeError('x')); T('LinkError', 'LinkError', () => new AW.LinkError('x')); T('errors', 'Error', () => AW.CompileError.prototype); T('grow()', '!RangeError', () => x.mem.grow(100)); T('grow() of others', '!TypeError', () => AW.Memory.prototype.grow.call({}, 1)); T('get()', '!RangeError', () => x.tab.get(99));
  T('Memory', 'Memory', () => new AW.Memory({ initial: 1 })); T('Table', 'Table', () => new AW.Table({ element: 'anyfunc', initial: 1 })); T('Global', 'Global', () => new AW.Global({ value: 'i32' })); T('Tag', 'Tag', () => new AW.Tag({ parameters: [] })); T('Exception', 'Exception', () => new AW.Exception(new W.Tag({ parameters: [] }), [])); T('JSTag', 'Tag', () => AW.JSTag);
  if (globalThis.SharedArrayBuffer) T('shared', 'SharedArrayBuffer', () => new AW.Memory({ initial: 1, maximum: 2, shared: true }).buffer);
  for (const [k, c] of [['exports', 'Object'], ['imports', 'Object'], ['customSections', 'ArrayBuffer']]) { T(k, 'Array', () => AW.Module[k](mod, 'own')); T('item of ' + k, c, () => AW.Module[k](mod, 'own')[0]); }
  class Mine extends AW.Memory {} is('subclass', new Mine({ initial: 1 }) instanceof Mine && new Mine({ initial: 1 }).buffer instanceof A.ArrayBuffer, true);
  is('same functions', [x.tab.get(0) === x.tab.get(0), x.getf() === x.tab.get(0), x.glob.value === x.tab.get(0)].join(), 'true,true,true');
  is('keys', [AW, AW.Module, AW.Instance.prototype, AW.Memory.prototype, AW.Table.prototype, AW.Global.prototype, AW.Exception.prototype].map(o => Object.keys(o).filter(k => k !== 'promising' && k !== 'JSTag').sort()).join(' '), 'compile,compileStreaming,instantiate,instantiateStreaming,validate customSections,exports,imports exports buffer,grow,toFixedLengthBuffer,toResizableBuffer get,grow,length,set value,valueOf getArg,is');
  // Calls from and into compiled code, each function in its own realm
  for (const w of [A, B, globalThis]) for (const v of [A, B, globalThis]) {
    const own = isOwn(v), e = mk(w, () => own(1), own), d = mk(globalThis); d.tab.set(1, e.loop); d.tab.set(0, e.callcb);
    for (let i = 0; i < 3; i++) is('hot import', [e.loop(3000), d.loopTable(3000), isOwn(w)(1), isOwn(globalThis)(1)].join(), '3000,3000,1,1');
    const calls = v.eval('(f => { let n = 0; for (let i = 0; i < 3000; i++) n += f(1) + (Object.getPrototypeOf([i]) === Array.prototype); return n; })'); is('hot export', calls(e.loop), 6000);
  }
}
const later = async (name, f, want, parts) => {
  let p, r; T(name, 'Promise', () => p = f()); try { r = await p; } catch (e) { r = e; } T('result of ' + name, want, () => r);
  if (parts) { T('module of ' + name, 'Module', () => r.module); T('instance of ' + name, 'Instance', () => r.instance); T('function of ' + name, 'Function', () => r.instance.exports.trap); }
};
const resp = (b, w = globalThis) => w.Response ? new w.Response(b, { headers: { 'Content-Type': 'application/wasm' } }) : { arrayBuffer: async () => b.buffer };
async function async_() {
  const no = new Uint8Array(8);
  await later('compile()', () => AW.compile(bytes), 'Module'); await later('instantiate()', () => AW.instantiate(bytes, imp()), 'Object', true); await later('instantiate() of a module', () => AW.instantiate(mod, imp()), 'Instance');
  await later('compile() of no module', () => AW.compile(no), 'CompileError'); await later('compile() of nothing', () => AW.compile(), 'TypeError'); await later('instantiate() without imports', () => AW.instantiate(bytes, {}), 'TypeError');
  await later('compileStreaming()', () => AW.compileStreaming(Promise.resolve(resp(bytes, A))), 'Module'); await later('instantiateStreaming()', () => AW.instantiateStreaming(resp(bytes), imp()), 'Object', true); await later('compileStreaming() of nothing', () => AW.compileStreaming(1), 'TypeError'); await later('compileStreaming() of no module', () => AW.compileStreaming(resp(no)), 'CompileError');
  await A.eval('Promise').resolve().then(A.eval('(f => () => f())')(() => T('in a job', 'Array', () => x.two())));
}
(async () => { for (let i = 0; i < 2; i++) { sync(); await async_(); } })().then(() => { res = bad || 'OK'; }, e => { res = bad + e + e.stack; }); kept = mk(A).mem;
}
)JS";

static bool testWasmRealms(bool verifyIr) {
  bool ok = true;
  for (int mode = 0; mode < 4; mode++) {
    JSRuntime rt(false);
    rt.verifyIr = verifyIr;
    rt.jitEnabled = mode & 1;
    if (mode & 2) {  // the host compiles in the background
      rt.wasmAsyncMinBytes = 0;
      rt.hostScheduleAsync = [](std::function<void()> job, void*) { job(); };
    }
    std::string got;
    for (const char* name : {"A", "B"}) {
      const JSVal g = rt.evalSource(std::string("var ") + name + " = {}; " + name, true);
      if (!rt.newRealm(g, g, asPtr<JSObject>(g)))
        got += "no realm;";
    }
    const bool ran = runCaught(rt, [&] {
      rt.evalSource(kWasmRealmTests, false);
      do
        rt.runEventLoop();
      while (rt.hasReadyWasmAsync());
      got += rt.toString(*rt.globalSlotAddr(rt.internGlobal("res")));
      // What is made in a realm keeps it, and nothing else of the API
      const auto live = [&] {
        rt.collectGC();
        rt.collectGC();
        return std::count_if(rt.realms.begin(), rt.realms.end(), [](const auto& r) { return r != nullptr; });
      };
      rt.evalSource("A.WebAssembly.compile(new Uint8Array(8)).catch(() => 0); A = B = sync = async_ = null", false);
      do
        rt.runEventLoop();
      while (rt.hasReadyWasmAsync());
      if (live() != 2 || rt.evalSource("kept.buffer.byteLength === 65536 && !(kept.buffer instanceof ArrayBuffer) && kept.buffer.constructor.name === 'ArrayBuffer'", true) != JS_TRUE)
        got += "; the realm of a memory is gone";
      rt.evalSource("kept = null", false);
      if (const auto n = live(); n != 1)
        got += "; " + std::to_string(n - 1) + " realms are left";
    });
    if (!ran)
      got += rt.toString(rt.thrownVal);
    if (got != "OK" || rt.curRealm) {
      fprintf(stderr, "FAIL realms of WebAssembly (mode %d): %s\n", mode, got.c_str());
      ok = false;
    }
  }
  return ok;
}

static bool testWasmApi(bool verifyIr) {
  bool ok = true;
  for (const bool jit : {false, true}) {
    JSRuntime rt(false);
    rt.verifyIr = verifyIr;
    rt.jitEnabled = jit;
    rt.evalSource(kWasmApiTests, false);
    for (const char* name : {"wasmErrors", "wasmReferences", "wasmObjects", "wasmStrings", "wasmFailed", "wasmVectors"}) {
      const std::string got = rt.toString(rt.evalSource(std::string(name) + "()", true));
      if (got != "OK") {
        fprintf(stderr, "FAIL WebAssembly API (jit %d) %s: %s\n", (int)jit, name, got.c_str());
        ok = false;
      }
    }
  }
  for (const bool jit : {false, true}) {
    JSRuntime rt(false);
    rt.verifyIr = verifyIr;
    rt.jitEnabled = jit;
    rt.execDeadlineMs = vmNowMs() + 1e7;
    rt.evalSource(kWasmEndTests, false);
    for (const char* run : {"run('spin', -1)", "run('held', -1)", "run('over', -1)", "run('calls', 60)"}) {
      rt.execDeadlineMs = vmNowMs() + 60.0;
      const std::string error = errorOf(rt, run);
      const bool timedOut = rt.execTimedOut;
      rt.execDeadlineMs = vmNowMs() + 1e7;
      rt.execTimedOut = false;
      const std::string got = rt.toString(rt.evalSource("same()", true));
      if (!timedOut || error != "RangeError: Script execution timed out" || got != "9,8,1,0,0") {
        fprintf(stderr, "FAIL limit of time in WebAssembly (jit %d) %s: %d, %s, %s\n", (int)jit, run, (int)timedOut,
                error.c_str(), got.c_str());
        ok = false;
      }
    }
  }
  return ok && testWasmRealms(verifyIr);
}
