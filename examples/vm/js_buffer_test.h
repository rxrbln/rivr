// Views of buffers whose length changes, and arrays that hidden calls change, with the answers of node
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

static const char kBufferTests[] =
R"JS(// Views of buffers whose length changes. Prints one line for each case
const t = (n, f) => { let r; try { r = f(); } catch (e) { r = e.name; } print(n + ': ' + (typeof r === 'string' ? r : JSON.stringify(r))); };
const K = [Uint8Array, Int8Array, Uint8ClampedArray, Int16Array, Uint16Array, Int32Array, Uint32Array, Float32Array, Float64Array, BigInt64Array, BigUint64Array].concat(typeof Float16Array === 'undefined' ? [] : [Float16Array]);
const mk = (n = 16, max = 64) => new ArrayBuffer(n, { maxByteLength: max }), sh = (n = 16, max = 64) => new SharedArrayBuffer(n, { maxByteLength: max });
const st = v => v instanceof DataView ? (() => { const g = f => { try { return f(); } catch (e) { return e.name; } }; return [g(() => v.byteLength), g(() => v.byteOffset)]; })() : [v.length, v.byteLength, v.byteOffset, Object.keys(v).length, 0 in v, (v.length - 1) in v];
const fill = b => { const u = new Uint8Array(b); for (let i = 0; i < u.length; i++) u[i] = i + 1; return b; };
for (const C of K) {
  const z = C.BYTES_PER_ELEMENT, one = z === 8 && C !== Float64Array ? 7n : 7;
  t(C.name, () => { const b = mk(), a = new C(b), o = new C(b, 8), f = new C(b, 8, 8 / z), r = []; for (const n of [16, 24, 21, 12, 8, 4, 0, 16, 64]) { b.resize(n); r.push(st(a), st(o), st(f)); } return r; });
  t(C.name + ' writes', () => { const b = mk(), a = new C(b), f = new C(b, 8, 1); a[0] = one; f[0] = one; b.resize(8); a[1] = one; f[0] = one; b.resize(32); const z1 = [String(f[0]), String(a[1])]; a[a.length - 1] = one; f[0] = one; return [z1, [...new Uint8Array(b)].join()]; });
  t(C.name + ' shared', () => { const b = sh(), a = new C(b), f = new C(b, 8, 1), r = [st(a), st(f)]; b.grow(40); r.push(st(a), st(f)); a[a.length - 1] = one; return [r, String(a.at(-1))]; });
}
t('DataView', () => { const b = mk(), a = new DataView(b), o = new DataView(b, 8), f = new DataView(b, 8, 8), r = []; for (const n of [16, 24, 21, 12, 8, 4, 0, 16]) { b.resize(n); r.push(st(a), st(o), st(f)); for (const d of [a, o, f]) { let s = ''; for (const at of [0, 4, 7, 8, 12, 20]) { try { d.setInt32(at, 5); s += d.getInt32(at); } catch (e) { s += e.name[0]; } } r.push(s); } } return r; });
t('lengths', () => { const b = mk(15, 32); return [() => new Int16Array(b), () => new Int16Array(b, 1), () => new Int16Array(b, 2), () => new Int16Array(b, 2, 7), () => new Int32Array(b, 16), () => new Uint8Array(b, 15), () => new Uint8Array(b, 16), () => new Int16Array(new ArrayBuffer(15))].map(f => { try { const a = f(); return [a.length, a.byteLength]; } catch (e) { return e.name; } }); });
t('subarray', () => { const b = fill(mk()), a = new Uint8Array(b), s = a.subarray(4), e = a.subarray(4, 8), q = s.subarray(2), fx = new Uint8Array(b, 4, 8).subarray(2), r = []; for (const n of [16, 32, 10, 5, 2, 16]) { b.resize(n); r.push([s, e, q, fx].map(x => [x.length, x.byteOffset, x[0]])); } return r; });
t('subarray out of bounds', () => { const b = mk(), a = new Uint8Array(b, 8), f = new Uint8Array(b, 8, 4); b.resize(4); return [a.subarray(0).length, a.subarray(1).byteOffset, (() => { try { return f.subarray(0).length; } catch (e) { return e.name; } })()]; });
const oob = () => { const b = fill(mk()), f = new Uint8Array(b, 8, 8), a = new Uint8Array(b, 8); b.resize(4); return [f, a]; };
for (const [n, f] of Object.entries({ at: x => x.at(0), copyWithin: x => x.copyWithin(0, 1), entries: x => x.entries(), every: x => x.every(() => 1), fill: x => x.fill(1), filter: x => x.filter(() => 1), find: x => x.find(() => 1), findLast: x => x.findLast(() => 1), forEach: x => x.forEach(() => 1), includes: x => x.includes(undefined), indexOf: x => x.indexOf(1),
  join: x => x.join(), keys: x => x.keys(), lastIndexOf: x => x.lastIndexOf(1), map: x => x.map(y => y), reduce: x => x.reduce((a, c) => a + c, 0), reverse: x => x.reverse(), set: x => x.set([1]), setEmpty: x => x.set([]), slice: x => x.slice(), some: x => x.some(() => 1), sort: x => x.sort(), toLocaleString: x => x.toLocaleString(), toReversed: x => x.toReversed(), toSorted: x => x.toSorted(), values: x => x.values(), with: x => x.with(0, 1),
  spread: x => [...x], from: x => Uint8Array.from(x).length, copy: x => new Uint8Array(x).length, source: x => new Uint8Array(4).set(x), arrayFrom: x => Array.from(x).length, json: x => JSON.stringify(x), keys2: x => Object.keys(x).length, atomics: x => Atomics.load(x, 0), store: x => (x[0] = 5, x[0]), has: x => 0 in x, del: x => delete x[0], define: x => Reflect.defineProperty(x, 0, { value: 1 }), concat: x => [].concat(x).length, apply: x => Math.max.apply(null, x), forOf: x => { let n = 0; for (const y of x) n++; return n; }, clone: x => structuredClone(x).length, decode: x => new TextDecoder().decode(x), freeze: x => (Object.freeze(x), 'frozen'), isView: x => ArrayBuffer.isView(x) }))
  t('out of bounds ' + n, () => oob().map(x => { try { const r = f(x); return typeof r === 'object' ? 'object' : String(r); } catch (e) { return e.name; } }));
t('shrink in callbacks', () => { const r = []; for (const m of ['forEach', 'map', 'filter', 'every', 'some', 'find', 'findIndex', 'findLast', 'findLastIndex', 'reduce', 'reduceRight']) { const b = fill(mk(8, 16)), a = new Uint8Array(b), seen = []; let res; try { res = a[m]((...x) => { const v = m.startsWith('reduce') ? x[1] : x[0]; seen.push(v === undefined ? 'u' : v); if (seen.length === 2) b.resize(4); return m === 'every' ? 1 : m.startsWith('reduce') ? 1 : m === 'filter' ? v : 0; }, 0); } catch (e) { res = e.name; } r.push(m, seen.join(), String(res)); } return r; });
t('grow in callbacks', () => { const r = []; for (const m of ['forEach', 'map', 'every', 'reduce']) { const b = fill(mk(4, 16)), a = new Uint8Array(b); let n = 0; a[m](() => { if (!n++) b.resize(8); return 1; }, 0); r.push(n); } return r; });
t('iterators', () => { const r = []; for (const m of ['values', 'keys', 'entries']) for (const to of [8, 2, 1]) { const b = fill(mk(4, 16)), a = new Uint8Array(b); const s = []; for (const x of a[m]()) { s.push(x); if (s.length === 2) b.resize(to); } r.push(s.join()); } return r; });
t('iterator out of bounds', () => { const r = []; for (const on of [0, 1]) { const b = fill(mk(8, 16)), a = new Uint8Array(b, 4, on ? undefined : 4), s = []; try { for (const x of a) { s.push(x); if (s.length === 2) b.resize(2); } } catch (e) { s.push(e.name); } r.push(s.join()); } return r; });
t('iterator at its end', () => { const b = fill(mk(2, 16)), a = new Uint8Array(b), i = a.values(); i.next(); i.next(); const e = i.next(); b.resize(8); return [e, i.next()]; });
const evil = (b, n, v = 0) => ({ valueOf() { b.resize(n); return v; } });
t('conversions shrink', () => { const r = [], run = (n, f) => { const b = fill(mk(8, 16)), a = new Uint8Array(b); let x; try { x = f(a, b); x = typeof x === 'object' ? [...x].join() : String(x); } catch (e) { x = e.name; } r.push(n, x, [...new Uint8Array(b)].join()); };
  run('fill', (a, b) => a.fill(evil(b, 4, 9))); run('fill end', (a, b) => a.fill(9, 0, evil(b, 4, 8))); run('slice', (a, b) => a.slice(evil(b, 4))); run('slice2', (a, b) => a.slice(0, evil(b, 4, 8))); run('copyWithin', (a, b) => a.copyWithin(evil(b, 4), 2)); run('copyWithin grow', (a, b) => a.copyWithin(evil(b, 12), 2)); run('subarray', (a, b) => a.subarray(evil(b, 4))); run('subarray2', (a, b) => a.subarray(0, evil(b, 4, 8)));
  run('set', (a, b) => (a.set([1, evil(b, 4, 7), 3, 4, 5, 6]), a)); run('store', (a, b) => (a[6] = evil(b, 4, 7), a)); run('with', (a, b) => a.with(6, evil(b, 4, 7))); run('with grow', (a, b) => a.with(0, evil(b, 12, 7))); run('at', (a, b) => a.at(evil(b, 4, 6))); run('includes', (a, b) => a.includes(undefined, evil(b, 4))); run('indexOf', (a, b) => a.indexOf(6, evil(b, 4))); run('lastIndexOf', (a, b) => a.lastIndexOf(2, evil(b, 4, 7)));
  run('join', (a, b) => a.join({ toString() { b.resize(4); return '-'; } })); run('sort', (a, b) => a.sort((x, y) => { b.resize(4); return y - x; })); run('sort grow', (a, b) => a.sort((x, y) => { b.resize(12); return y - x; })); run('Atomics.store', (a, b) => Atomics.store(a, 6, evil(b, 4, 7))); run('Atomics.add', (a, b) => Atomics.add(a, 1, evil(b, 4, 7))); run('species', (a, b) => { class M extends Uint8Array { constructor(n) { super(n); b.resize(4); } } const m = new M(b); Object.defineProperty(a, 'constructor', { value: M }); return a.slice(); });  return r; });
t('set from a tracking one', () => { const b = fill(mk(8, 16)), a = new Uint8Array(b), d = new Uint16Array(8); b.resize(4); d.set(a); b.resize(12); return [[...d].join(), new Uint16Array(a).join(), (a.set(a.subarray(1, 5), 2), a.join())]; });
t('constructor of a shrunk one', () => { const b = mk(), f = new Uint8Array(b, 8, 4); b.resize(8); return [new Uint8Array(f).length]; });
t('define', () => { const b = mk(8, 16), a = new Uint8Array(b); b.resize(4); return [Reflect.defineProperty(a, 5, { value: 1, writable: true, enumerable: true, configurable: true }), Object.getOwnPropertyDescriptor(a, 5), Object.getOwnPropertyDescriptor(a, 3), Reflect.set(a, 5, 1), (() => { 'use strict'; a[5] = 1; return a[5] === undefined; })()]; });
t('transfer', () => { const b = mk(), a = new Uint8Array(b), c = b.transfer(20); return [st(a), c.resizable, c.maxByteLength, st(new Uint8Array(c)), (c.resize(30), st(new Uint8Array(c))), c.transferToFixedLength().resizable]; });
t('slice of a buffer', () => { const b = fill(mk()); b.resize(8); const s = b.slice(0, evil(b, 4, 8)); return [s.byteLength, s.resizable, [...new Uint8Array(s)].join()]; });
t('resize errors', () => { const b = mk(), r = []; for (const f of [() => b.resize(65), () => b.resize(-1), () => b.resize(), () => b.resize(1.7), () => new ArrayBuffer(4).resize(4), () => b.resize({ valueOf() { b.resize(32); return 8; } }), () => sh().grow(8), () => sh().grow(65), () => ArrayBuffer.prototype.resize.call(sh(), 1), () => b.resize(undefined), () => new ArrayBuffer(8, { maxByteLength: 4 }), () => new ArrayBuffer(8, { maxByteLength: undefined }).resizable, () => new ArrayBuffer(8, 9).resizable]) { try { const x = f(); r.push([b.byteLength, x]); } catch (e) { r.push(e.name); } } return r; });
t('structuredClone', () => { const b = fill(mk()), a = new Uint8Array(b, 4), f = new Uint8Array(b, 4, 4); const c = structuredClone({ a, f }); c.a.buffer.resize(32); return [c.a.length, c.f.length, c.a.buffer === c.f.buffer, a.length]; });
// Compiled code: the length changes between the rounds, by a call and by a conversion
const sum = a => { let s = 0; for (let i = 0; i < a.length; i++) s += a[i]; return s; }, put = (a, n, v) => { for (let i = 0; i < n; i++) a[i] = v; }, get = (a, i) => a[i], set = (a, i, v) => { a[i] = v; }, dget = (d, i) => d.getInt32(i), dset = (d, i, v) => d.setInt32(i, v), du = (d, i) => d.getUint32(i, true);
t('hot', () => { const b = mk(64, 4096), all = [new Uint8Array(b), new Uint8Array(b, 0, 32), new Uint8Array(b, 16)], r = []; for (let k = 0; k < 160; k++) { b.resize(64); for (const a of all) { put(a, a.length, 1); sum(a); } } for (const n of [64, 20, 8, 0, 64, 4096]) { b.resize(n); for (const a of all) { put(a, 64, 3); r.push(sum(a), a.length); } } r.push([...new Uint8Array(b)].reduce((x, y) => x + y)); return r; });
t('hot store behind the end', () => { const b = mk(32, 32), a = new Uint8Array(b); for (let i = 0; i < 20000; i++) set(a, i & 31, 1); b.resize(8); set(a, 12, 9); const g = get(a, 12); b.resize(32); return [g === undefined, a[12]]; });
t('hot shrink in the loop', () => { const run = (a, cut) => { let s = 0; for (let i = 0; i < 64; i++) { if (i === 10) cut(); a[i] = 5; s += a[i] === undefined ? 1000 : a[i]; } return s; }; const b = mk(64, 64), a = new Uint8Array(b); let r = 0; for (let k = 0; k < 3000; k++) { b.resize(64); r = run(a, () => 0); } const x = run(a, () => b.resize(16)); b.resize(64); return [r, x, a.join()]; });
)JS"
R"JS(t('hot grow in the loop', () => { const run = (a, more) => { let n = 0; for (let i = 0; i < a.length; i++) { if (i === 10) more(); n++; a[i] = 1; } return n; }; const b = mk(64, 128), a = new Uint8Array(b); for (let k = 0; k < 3000; k++) run(a, () => 0); return [run(a, () => b.resize(128)), a.length, a[127]]; });
t('hot grow of a shared one', () => { const run = (a, more) => { let n = 0; for (let i = 0; i < a.length; i++) { if (i === 10) more(); n++; a[i] = 1; } return n; }; const b = sh(64, 128), a = new Uint8Array(b); for (let k = 0; k < 3000; k++) run(a, () => 0); return [run(a, () => b.grow(128)), a.length, a[127]]; });
t('hot DataView', () => { const b = mk(64, 128), d = new DataView(b), f = new DataView(b, 8, 16); const r = []; for (let i = 0; i < 20000; i++) { dset(d, (i & 15) * 4, i); dget(d, 8); du(f, 4); dset(f, 4, 1); } for (const n of [16, 8, 0, 64, 128]) { b.resize(n); for (const v of [d, f]) for (const at of [0, 12, 60, 124]) { try { dset(v, at, 77); r.push(dget(v, at) + du(v, at)); } catch (e) { r.push(e.name[0]); } } } return r; });
t('hot DataView of a detached one', () => { const b = new ArrayBuffer(64), d = new DataView(b); for (let i = 0; i < 20000; i++) { dset(d, 4, i); dget(d, 4); } b.transfer(); const r = []; for (const f of [() => dget(d, 4), () => dset(d, 4, 1)]) try { r.push(f()); } catch (e) { r.push(e.name); } return r; });
t('hot DataView cut in the loop', () => { const run = (d, cut) => { let s = 0; for (let i = 0; i < 16; i++) { if (i === 4) cut(); s += d.getInt32(i * 4); } return s; }; const b = mk(64, 64), d = new DataView(b); let r = 0; for (let k = 0; k < 3000; k++) r = run(d, () => 0); try { return run(d, () => b.resize(8)); } catch (e) { return [r, e.name]; } });
t('hot methods', () => { const b = mk(32, 64), a = new Uint8Array(b), r = []; const f = (a) => [a.fill(1).length, a.slice(0, 40).length, a.subarray(4).length, a.indexOf(0), a.join('').length, [...a].length, a.at(-1)]; for (let i = 0; i < 2000; i++) f(a); for (const n of [64, 16, 4, 32]) { b.resize(n); r.push(f(a)); } return r; });
t('hot Atomics', () => { const b = mk(32, 64), a = new Int32Array(b), r = []; const f = (a, i) => Atomics.add(a, i, 1) + Atomics.load(a, i); for (let i = 0; i < 20000; i++) f(a, i & 7); b.resize(16); try { r.push(f(a, 6)); } catch (e) { r.push(e.name); } b.resize(64); r.push(f(a, 6), f(a, 15)); return r; });
t('hot copy', () => { const b = mk(32, 64), a = new Uint8Array(b), s = new Uint8Array(64).fill(3), cp = (d, s, n) => { for (let i = 0; i < n; i++) d[i] = s[i]; }; for (let i = 0; i < 2000; i++) cp(a, s, 32); b.resize(8); cp(a, s, 32); b.resize(32); return a.join(); });
t('hot for-of', () => { const b = mk(32, 64), a = new Uint8Array(b).fill(1), f = (a, cut) => { let n = 0; for (const x of a) { if (++n === 5) cut(); } return n; }; for (let i = 0; i < 2000; i++) f(a, () => 0); return [f(a, () => b.resize(64)), f(a, () => b.resize(6)), f(a, () => 0)]; });
t('hot float', () => { const b = mk(256, 256), a = new Float64Array(b); const ax = (a, k) => { for (let i = 0; i < a.length; i++) a[i] = a[i] * k + 1; let s = 0; for (let i = 0; i < a.length; i++) s += a[i]; return s; }; for (let i = 0; i < 3000; i++) ax(a, 0.5); const r = [ax(a, 0.5)]; b.resize(64); r.push(ax(a, 0.5)); b.resize(256); r.push(ax(a, 0.5), a[31]); return r; });
// More cases: code that other operators run, patterns, species, arrays kept in globals and captured variables
t('hot detach in the loop', () => { const run = (a, cut) => { let s = 0; for (let i = 0; i < 64; i++) { if (i === 10) cut(); a[i] = 5; s += a[i] === undefined ? 1000 : a[i]; } return s; }; let a = new Uint8Array(64), r = 0; for (let k = 0; k < 3000; k++) r = run(a, () => 0); const x = run(a, () => a.buffer.transfer()); return [r, x, a.length]; });
t('hot cut by valueOf', () => { const run = (a, o) => { let s = 0; for (let i = 0; i < 64; i++) { s += i + o; a[i] = 5; s += a[i] === undefined ? 1000 : a[i]; } return s; }; const b = mk(64, 64), a = new Uint8Array(b); let n = 0, cut = 1e9; const o = { valueOf() { if (++n > cut) b.resize(16); return 1; } }; for (let k = 0; k < 3000; k++) { b.resize(64); run(a, o); } n = 0; cut = 10; b.resize(64); return [run(a, o), a.length]; });
t('hot cut by a getter', () => { const run = (a, o) => { let s = 0; for (let i = 0; i < 64; i++) { s += o.v; a[i] = 5; s += a[i] === undefined ? 1000 : a[i]; } return s; }; const b = mk(64, 64), a = new Uint8Array(b); let n = 0, cut = 1e9; const o = { get v() { if (++n > cut) b.resize(16); return 1; } }; for (let k = 0; k < 3000; k++) { b.resize(64); run(a, o); } n = 0; cut = 10; b.resize(64); return [run(a, o), a.length]; });
t('hot cut by a stored value', () => { const run = (a, o) => { let s = 0; for (let i = 0; i < 64; i++) { a[i] = i & 1 ? o : 5; s += a[i] === undefined ? 1000 : a[i]; } return s; }; const b = mk(64, 64), a = new Uint8Array(b); let n = 0, cut = 1e9; const o = { valueOf() { if (++n > cut) b.resize(16); return 1; } }; for (let k = 0; k < 3000; k++) { b.resize(64); run(a, o); } n = 0; cut = 10; b.resize(64); return [run(a, o), a.length]; });
var gArr = new Int32Array(64), gCut = () => 0, gObj = { valueOf() { gCut(); return 1; } };
function gRun(o) { let s = 0; for (let i = 0; i < 64; i++) { if (i === 9) s += -o; gArr[i] = i; s += gArr[i] === undefined ? 1000 : gArr[i]; } return s; }
t('hot global detached by valueOf', () => { let r = 0; for (let k = 0; k < 3000; k++) r = gRun(gObj); gCut = () => { if (gArr.length) gArr.buffer.transfer(); }; return [r, gRun(gObj), gArr.length]; });
t('hot global replaced by valueOf', () => { gCut = () => 0; gArr = new Int32Array(64); let r = 0; for (let k = 0; k < 3000; k++) r = gRun(gObj); gCut = () => { gArr = new Int32Array(20); }; return [r, gRun(gObj), gArr.length]; });
t('hot captured detached by valueOf', () => { const a = new Float64Array(64), run = o => { let s = 0; for (let i = 0; i < 64; i++) { if (i === 9) s += -o; a[i] = i; s += a[i] === undefined ? 1000 : a[i]; } return s; }; let cut = () => 0; const o = { valueOf() { cut(); return 1; } }; let r = 0; for (let k = 0; k < 3000; k++) r = run(o); cut = () => { if (a.length) a.buffer.transfer(); }; return [r, run(o), a.length]; });
t('hot array cut by valueOf', () => { const run = (a, o) => { let s = 0; for (let i = 0; i < 64; i++) { s += i + o; s += a[i] === undefined ? 1000 : a[i]; } return s; }; let n = 0, cut = 1e9; const a = []; const o = { valueOf() { if (++n > cut) a.length = 16; return 1; } }; for (let k = 0; k < 3000; k++) { a.length = 0; for (let i = 0; i < 64; i++) a.push(i); run(a, o); } n = 0; cut = 10; return [run(a, o), a.length]; });
t('elements defined', () => { const r = []; for (const d of [{}, { value: 7 }, { configurable: false }, { enumerable: false }, { writable: false }, { get() {} }, { set: undefined }, { configurable: true, enumerable: true, writable: true, value: 300 }]) for (const k of [0, -0, '0', 4, '-0', '1.5', -1, 'x']) { const a = new Uint8Array(4); r.push(+Reflect.defineProperty(a, k, d) + ':' + a[0] + (k in a ? 'i' : '')); } return r.join(); });
t('elements defined, effects', () => { const l = [], a = new Uint8Array(4); Reflect.defineProperty(a, 0, { value: { valueOf() { l.push('v'); return 3; } }, writable: false }); for (const f of [() => Object.defineProperty(a, 0, { configurable: false }), () => Object.defineProperty(a, 9, {})]) try { f(); l.push('ok'); } catch (e) { l.push(e.name); } return [l, a[0]]; });
t('-0 is no index', () => { const u = new Uint8Array([7, 8]); u['-0'] = 1; return [u['-0'], u[-0], '-0' in u, Object.hasOwn(u, '-0'), Reflect.has(u, '-0'), Object.getOwnPropertyDescriptor(u, '-0'), Object.keys(u), delete u['-0']]; });
t('names that are no index', () => { const r = []; for (const o of [[7, 8], new Uint8Array([7, 8]), 'ab', new String('ab'), '\u00e9\u00e9']) for (const k of ['', '0', '00', '01', ' 1', '+1', '1 ', '-0', '1e0', '1', '2', '3', 'length', '4294967295', '4294967296', '18446744073709551617']) r.push(+Object.hasOwn(o, k)); return r.join(''); });
t('hot try', () => { const run = (a, cut) => { let s = 0; for (let i = 0; i < 64; i++) { try { if (i === 10) cut(); if (i === 20) throw 1; a[i] = 5; s += a[i] === undefined ? 1000 : a[i]; } catch { s += a.length * 100000; } } return s; }; const b = mk(64, 64), a = new Uint8Array(b); let r = 0; for (let k = 0; k < 3000; k++) { b.resize(64); r = run(a, () => 0); } return [r, run(a, () => b.resize(16))]; });
t('hot generator', () => { const gen = function* (a) { for (let i = 0; i < 32; i++) { a[i] = i; yield a[i]; } }; const b = mk(32, 32), a = new Uint8Array(b); for (let k = 0; k < 500; k++) for (const x of gen(a)); let n = 0; const out = []; for (const x of gen(a)) { if (++n === 5) b.resize(8); out.push(x); } return out; });
t('hot typed made here', () => { const run = (n, cut) => { const a = new Uint8Array(n); let s = 0; for (let i = 0; i < n; i++) { if (i === 10) cut(a); a[i] = 5; s += a[i] === undefined ? 1000 : a[i]; } return s; }; let r = 0; for (let k = 0; k < 3000; k++) r = run(64, () => 0); return [r, run(64, a => a.buffer.transfer())]; });
t('pattern with a default', () => { const b = mk(8, 8), a = new Uint8Array(b, 0, 4); const [x, y = 1] = a; const r = [x, y]; const e = []; try { const [p = 1, q = (b.resize(2), 3), z] = new Uint8Array(mk(0, 8)); r.push(p, q, z); } catch (e) { r.push(e.name); } const t2 = new Uint8Array(mk(1, 8)); try { const [p, q = (t2.buffer.resize(4), 3), ...z] = t2; r.push(p, q, z.length); } catch (e) { r.push(e.name); } return r; });
t('pattern out of bounds', () => { const b = mk(8, 8), a = new Uint8Array(b, 4, 4); const o = {}; try { [o.x, o[(b.resize(2), 'y')], o.z] = a; } catch (e) { return [e.name, Object.keys(o)]; } return Object.keys(o); });
t('pattern of a detached one', () => { const a = new Uint8Array(4), o = {}; try { [o.x, o[(a.buffer.transfer(), 'y')], o.z] = a; } catch (e) { return [e.name, Object.keys(o)]; } return Object.keys(o); });
t('species of a buffer', () => { class B extends ArrayBuffer { } const r = new B(8).slice(2); class C extends ArrayBuffer { static get [Symbol.species]() { return ArrayBuffer; } } const q = new C(8).slice(2); class D extends ArrayBuffer { constructor(n) { super(1); } } let e; try { const d = new D(8); d.slice(0, 1); e = d.byteLength; ArrayBuffer.prototype.slice.call(Object.assign(new ArrayBuffer(8), { constructor: D }), 0, 8); } catch (x) { e = x.name; } return [r instanceof B, r.byteLength, q instanceof C, e, ArrayBuffer[Symbol.species] === ArrayBuffer, SharedArrayBuffer[Symbol.species] === SharedArrayBuffer]; });
t('kinds of buffers', () => { const r = []; const g = (P, k) => Object.getOwnPropertyDescriptor(P, k).get; const A = ArrayBuffer.prototype, S = SharedArrayBuffer.prototype; for (const f of [() => g(A, 'byteLength').call(new SharedArrayBuffer(1)), () => g(S, 'byteLength').call(new ArrayBuffer(1)), () => A.slice.call(new SharedArrayBuffer(1)), () => S.slice.call(new ArrayBuffer(1)), () => g(A, 'maxByteLength').call(new SharedArrayBuffer(1))]) try { r.push(f()); } catch (e) { r.push(e.name); } return r; });
t('integrity', () => { const r = [], b = mk(8, 16), s = sh(8, 16); for (const m of [() => new Uint8Array(b), () => new Uint8Array(b, 0, 4), () => new Uint8Array(b, 0, 0), () => new Uint8Array(s), () => new Uint8Array(s, 0, 4), () => new Uint8Array(s, 0, 0), () => new Uint8Array(4), () => new Uint8Array(0), () => new DataView(b)]) for (const f of ['preventExtensions', 'seal', 'freeze']) { const a = m(); try { Object[f](a); r.push(Object.isExtensible(a), Object.isFrozen(a)); } catch (e) { r.push(e.name[0]); } } for (const a of [new Uint8Array(b), new Uint8Array(s), new Uint8Array(s, 0, 4)]) r.push(Reflect.preventExtensions(a)); return r; });
)JS"
R"JS(t('strings of one out of bounds', () => { const b = mk(8, 8), a = new Uint8Array(b, 4); b.resize(2); const r = []; for (const f of [() => String(a), () => a + '', () => JSON.stringify(a), () => Object.keys(a).length, () => a.toLocaleString(), () => Object.prototype.toString.call(a), () => 0 in a, () => Reflect.ownKeys(a).length, () => Object.getOwnPropertyDescriptor(a, 0), () => Reflect.set(a, 0, 1), () => Reflect.defineProperty(a, 0, { value: 1 }), () => delete a[0], () => a.length + a.byteLength + a.byteOffset]) try { r.push(String(f())); } catch (e) { r.push(e.name); } return r; });
t('Array methods on one out of bounds', () => { const b = mk(8, 8), a = new Uint8Array(b, 4); b.resize(2); const A = Array.prototype, r = []; for (const m of ['at', 'concat', 'copyWithin', 'entries', 'every', 'fill', 'filter', 'find', 'flat', 'forEach', 'includes', 'indexOf', 'join', 'keys', 'lastIndexOf', 'map', 'reduceRight', 'reverse', 'slice', 'some', 'sort', 'toReversed', 'values']) try { const v = A[m].call(a, (x) => x, 1); r.push(m + ' ' + (Array.isArray(v) ? v.length : typeof v)); } catch (e) { r.push(m + ' ' + e.name); } for (const f of [() => [...a], () => Array.from(a), () => new Uint8Array(a), () => new Set(a), () => Uint8Array.from(a), () => Math.max(...a), () => Array.from(A.values.call(a))]) try { r.push(f().length); } catch (e) { r.push(e.name); } return r; });
t('long loops of several', () => { const b = mk(800, 800), x = new Float64Array(b, 0, 50), y = new Float64Array(b, 400, 50), g = new Int32Array(100).fill(2); const f = (x, y, g, c) => { let s = 0; for (let i = 0; i < 50; i++) { x[i] = y[i] * 2 + g[i]; if (i === 25) c(); s += x[i] === undefined ? 1 : x[i]; } return s; }; y.fill(1); let r; for (let k = 0; k < 2000; k++) r = f(x, y, g, () => 0); return [r, f(x, y, g, () => b.resize(480)), x.length, y.length]; });
t('clones of shared buffers', () => { const s = new SharedArrayBuffer(8, { maxByteLength: 16 }), a = new Uint8Array(s, 2, 3), d = new DataView(s, 1), c = structuredClone(s), two = structuredClone(c), all = new Uint8Array(c), v = structuredClone({ a, d, s }), r = []; a[0] = 7; r.push(c instanceof SharedArrayBuffer, c !== s, all[2], c.growable, c.maxByteLength, v.a.buffer === v.s, v.d.buffer === v.s, v.a[0], v.a.length, v.d.byteLength); s.grow(12); r.push(c.byteLength, two.byteLength, all.length, v.d.byteLength); two.grow(16); r.push(s.byteLength, d.byteLength, c.byteLength, all.length); all[15] = 9; r.push(new Uint8Array(s)[15]); try { c.grow(8); } catch (e) { r.push(e.name); } const f = structuredClone(new SharedArrayBuffer(4)); r.push(f.growable, f.byteLength); try { structuredClone(s, { transfer: [s] }); } catch (e) { r.push(e.name); } return r; });
)JS";
// Atomics.store() behind the new end: V8 has a TypeError, RevalidateAtomicAccess of the standard a RangeError
static const char kBufferAnswers[] =
R"JS(Uint8Array: [[16,16,0,16,true,true],[8,8,8,8,true,true],[8,8,8,8,true,true],[24,24,0,24,true,true],[16,16,8,16,true,true],[8,8,8,8,true,true],[21,21,0,21,true,true],[13,13,8,13,true,true],[8,8,8,8,true,true],[12,12,0,12,true,true],[4,4,8,4,true,true],[0,0,0,0,false,false],[8,8,0,8,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[4,4,0,4,true,true],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[16,16,0,16,true,true],[8,8,8,8,true,true],[8,8,8,8,true,true],[64,64,0,64,true,true],[56,56,8,56,true,true],[8,8,8,8,true,true]]
Uint8Array writes: [["0","7"],"7,7,0,0,0,0,0,0,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7"]
Uint8Array shared: [[[16,16,0,16,true,true],[1,1,8,1,true,true],[40,40,0,40,true,true],[1,1,8,1,true,true]],"7"]
Int8Array: [[16,16,0,16,true,true],[8,8,8,8,true,true],[8,8,8,8,true,true],[24,24,0,24,true,true],[16,16,8,16,true,true],[8,8,8,8,true,true],[21,21,0,21,true,true],[13,13,8,13,true,true],[8,8,8,8,true,true],[12,12,0,12,true,true],[4,4,8,4,true,true],[0,0,0,0,false,false],[8,8,0,8,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[4,4,0,4,true,true],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[16,16,0,16,true,true],[8,8,8,8,true,true],[8,8,8,8,true,true],[64,64,0,64,true,true],[56,56,8,56,true,true],[8,8,8,8,true,true]]
Int8Array writes: [["0","7"],"7,7,0,0,0,0,0,0,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7"]
Int8Array shared: [[[16,16,0,16,true,true],[1,1,8,1,true,true],[40,40,0,40,true,true],[1,1,8,1,true,true]],"7"]
Uint8ClampedArray: [[16,16,0,16,true,true],[8,8,8,8,true,true],[8,8,8,8,true,true],[24,24,0,24,true,true],[16,16,8,16,true,true],[8,8,8,8,true,true],[21,21,0,21,true,true],[13,13,8,13,true,true],[8,8,8,8,true,true],[12,12,0,12,true,true],[4,4,8,4,true,true],[0,0,0,0,false,false],[8,8,0,8,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[4,4,0,4,true,true],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[16,16,0,16,true,true],[8,8,8,8,true,true],[8,8,8,8,true,true],[64,64,0,64,true,true],[56,56,8,56,true,true],[8,8,8,8,true,true]]
Uint8ClampedArray writes: [["0","7"],"7,7,0,0,0,0,0,0,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7"]
Uint8ClampedArray shared: [[[16,16,0,16,true,true],[1,1,8,1,true,true],[40,40,0,40,true,true],[1,1,8,1,true,true]],"7"]
Int16Array: [[8,16,0,8,true,true],[4,8,8,4,true,true],[4,8,8,4,true,true],[12,24,0,12,true,true],[8,16,8,8,true,true],[4,8,8,4,true,true],[10,20,0,10,true,true],[6,12,8,6,true,true],[4,8,8,4,true,true],[6,12,0,6,true,true],[2,4,8,2,true,true],[0,0,0,0,false,false],[4,8,0,4,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[2,4,0,2,true,true],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[8,16,0,8,true,true],[4,8,8,4,true,true],[4,8,8,4,true,true],[32,64,0,32,true,true],[28,56,8,28,true,true],[4,8,8,4,true,true]]
Int16Array writes: [["0","7"],"7,0,7,0,0,0,0,0,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,0"]
Int16Array shared: [[[8,16,0,8,true,true],[1,2,8,1,true,true],[20,40,0,20,true,true],[1,2,8,1,true,true]],"7"]
Uint16Array: [[8,16,0,8,true,true],[4,8,8,4,true,true],[4,8,8,4,true,true],[12,24,0,12,true,true],[8,16,8,8,true,true],[4,8,8,4,true,true],[10,20,0,10,true,true],[6,12,8,6,true,true],[4,8,8,4,true,true],[6,12,0,6,true,true],[2,4,8,2,true,true],[0,0,0,0,false,false],[4,8,0,4,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[2,4,0,2,true,true],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[8,16,0,8,true,true],[4,8,8,4,true,true],[4,8,8,4,true,true],[32,64,0,32,true,true],[28,56,8,28,true,true],[4,8,8,4,true,true]]
Uint16Array writes: [["0","7"],"7,0,7,0,0,0,0,0,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,0"]
Uint16Array shared: [[[8,16,0,8,true,true],[1,2,8,1,true,true],[20,40,0,20,true,true],[1,2,8,1,true,true]],"7"]
Int32Array: [[4,16,0,4,true,true],[2,8,8,2,true,true],[2,8,8,2,true,true],[6,24,0,6,true,true],[4,16,8,4,true,true],[2,8,8,2,true,true],[5,20,0,5,true,true],[3,12,8,3,true,true],[2,8,8,2,true,true],[3,12,0,3,true,true],[1,4,8,1,true,true],[0,0,0,0,false,false],[2,8,0,2,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[1,4,0,1,true,true],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[4,16,0,4,true,true],[2,8,8,2,true,true],[2,8,8,2,true,true],[16,64,0,16,true,true],[14,56,8,14,true,true],[2,8,8,2,true,true]]
Int32Array writes: [["0","7"],"7,0,0,0,7,0,0,0,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,0,0,0"]
Int32Array shared: [[[4,16,0,4,true,true],[1,4,8,1,true,true],[10,40,0,10,true,true],[1,4,8,1,true,true]],"7"]
Uint32Array: [[4,16,0,4,true,true],[2,8,8,2,true,true],[2,8,8,2,true,true],[6,24,0,6,true,true],[4,16,8,4,true,true],[2,8,8,2,true,true],[5,20,0,5,true,true],[3,12,8,3,true,true],[2,8,8,2,true,true],[3,12,0,3,true,true],[1,4,8,1,true,true],[0,0,0,0,false,false],[2,8,0,2,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[1,4,0,1,true,true],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[4,16,0,4,true,true],[2,8,8,2,true,true],[2,8,8,2,true,true],[16,64,0,16,true,true],[14,56,8,14,true,true],[2,8,8,2,true,true]]
Uint32Array writes: [["0","7"],"7,0,0,0,7,0,0,0,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,0,0,0"]
Uint32Array shared: [[[4,16,0,4,true,true],[1,4,8,1,true,true],[10,40,0,10,true,true],[1,4,8,1,true,true]],"7"]
Float32Array: [[4,16,0,4,true,true],[2,8,8,2,true,true],[2,8,8,2,true,true],[6,24,0,6,true,true],[4,16,8,4,true,true],[2,8,8,2,true,true],[5,20,0,5,true,true],[3,12,8,3,true,true],[2,8,8,2,true,true],[3,12,0,3,true,true],[1,4,8,1,true,true],[0,0,0,0,false,false],[2,8,0,2,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[1,4,0,1,true,true],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[4,16,0,4,true,true],[2,8,8,2,true,true],[2,8,8,2,true,true],[16,64,0,16,true,true],[14,56,8,14,true,true],[2,8,8,2,true,true]]
Float32Array writes: [["0","7"],"0,0,224,64,0,0,224,64,0,0,224,64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,224,64"]
Float32Array shared: [[[4,16,0,4,true,true],[1,4,8,1,true,true],[10,40,0,10,true,true],[1,4,8,1,true,true]],"7"]
Float64Array: [[2,16,0,2,true,true],[1,8,8,1,true,true],[1,8,8,1,true,true],[3,24,0,3,true,true],[2,16,8,2,true,true],[1,8,8,1,true,true],[2,16,0,2,true,true],[1,8,8,1,true,true],[1,8,8,1,true,true],[1,8,0,1,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[1,8,0,1,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[2,16,0,2,true,true],[1,8,8,1,true,true],[1,8,8,1,true,true],[8,64,0,8,true,true],[7,56,8,7,true,true],[1,8,8,1,true,true]]
Float64Array writes: [["0","0"],"0,0,0,0,0,0,28,64,0,0,0,0,0,0,28,64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,28,64"]
Float64Array shared: [[[2,16,0,2,true,true],[1,8,8,1,true,true],[5,40,0,5,true,true],[1,8,8,1,true,true]],"7"]
BigInt64Array: [[2,16,0,2,true,true],[1,8,8,1,true,true],[1,8,8,1,true,true],[3,24,0,3,true,true],[2,16,8,2,true,true],[1,8,8,1,true,true],[2,16,0,2,true,true],[1,8,8,1,true,true],[1,8,8,1,true,true],[1,8,0,1,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[1,8,0,1,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[2,16,0,2,true,true],[1,8,8,1,true,true],[1,8,8,1,true,true],[8,64,0,8,true,true],[7,56,8,7,true,true],[1,8,8,1,true,true]]
BigInt64Array writes: [["0","0"],"7,0,0,0,0,0,0,0,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,0,0,0,0,0,0,0"]
BigInt64Array shared: [[[2,16,0,2,true,true],[1,8,8,1,true,true],[5,40,0,5,true,true],[1,8,8,1,true,true]],"7"]
BigUint64Array: [[2,16,0,2,true,true],[1,8,8,1,true,true],[1,8,8,1,true,true],[3,24,0,3,true,true],[2,16,8,2,true,true],[1,8,8,1,true,true],[2,16,0,2,true,true],[1,8,8,1,true,true],[1,8,8,1,true,true],[1,8,0,1,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[1,8,0,1,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[2,16,0,2,true,true],[1,8,8,1,true,true],[1,8,8,1,true,true],[8,64,0,8,true,true],[7,56,8,7,true,true],[1,8,8,1,true,true]]
BigUint64Array writes: [["0","0"],"7,0,0,0,0,0,0,0,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,0,0,0,0,0,0,0"]
BigUint64Array shared: [[[2,16,0,2,true,true],[1,8,8,1,true,true],[5,40,0,5,true,true],[1,8,8,1,true,true]],"7"]
Float16Array: [[8,16,0,8,true,true],[4,8,8,4,true,true],[4,8,8,4,true,true],[12,24,0,12,true,true],[8,16,8,8,true,true],[4,8,8,4,true,true],[10,20,0,10,true,true],[6,12,8,6,true,true],[4,8,8,4,true,true],[6,12,0,6,true,true],[2,4,8,2,true,true],[0,0,0,0,false,false],[4,8,0,4,true,true],[0,0,8,0,false,false],[0,0,0,0,false,false],[2,4,0,2,true,true],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[0,0,0,0,false,false],[8,16,0,8,true,true],[4,8,8,4,true,true],[4,8,8,4,true,true],[32,64,0,32,true,true],[28,56,8,28,true,true],[4,8,8,4,true,true]]
Float16Array writes: [["0","7"],"0,71,0,71,0,0,0,0,0,71,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,71"]
Float16Array shared: [[[8,16,0,8,true,true],[1,2,8,1,true,true],[20,40,0,20,true,true],[1,2,8,1,true,true]],"7"]
DataView: [[16,0],[8,8],[8,8],"55555R","55RRRR","55RRRR",[24,0],[16,8],[8,8],"555555","55555R","55RRRR",[21,0],[13,8],[8,8],"55555R","5555RR","55RRRR",[12,0],[4,8],["TypeError","TypeError"],"5555RR","5RRRRR","TTTTTT",[8,0],[0,8],["TypeError","TypeError"],"55RRRR","RRRRRR","TTTTTT",[4,0],["TypeError","TypeError"],["TypeError","TypeError"],"5RRRRR","TTTTTT","TTTTTT",[0,0],["TypeError","TypeError"],["TypeError","TypeError"],"RRRRRR","TTTTTT","TTTTTT",[16,0],[8,8],[8,8],"55555R","55RRRR","55RRRR"]
lengths: [[7,14],"RangeError",[6,12],"RangeError","RangeError",[0,0],"RangeError","RangeError"]
subarray: [[[12,4,5],[4,4,5],[10,6,7],[6,6,7]],[[28,4,5],[4,4,5],[26,6,7],[6,6,7]],[[6,4,5],[4,4,5],[4,6,7],[0,0,null]],[[1,4,5],[0,0,null],[0,0,null],[0,0,null]],[[0,0,null],[0,0,null],[0,0,null],[0,0,null]],[[12,4,0],[4,4,0],[10,6,0],[6,6,0]]]
subarray out of bounds: RangeError
out of bounds at: ["TypeError","TypeError"]
out of bounds copyWithin: ["TypeError","TypeError"]
out of bounds entries: ["TypeError","TypeError"]
out of bounds every: ["TypeError","TypeError"]
out of bounds fill: ["TypeError","TypeError"]
out of bounds filter: ["TypeError","TypeError"]
out of bounds find: ["TypeError","TypeError"]
out of bounds findLast: ["TypeError","TypeError"]
out of bounds forEach: ["TypeError","TypeError"]
out of bounds includes: ["TypeError","TypeError"]
out of bounds indexOf: ["TypeError","TypeError"]
out of bounds join: ["TypeError","TypeError"]
out of bounds keys: ["TypeError","TypeError"]
out of bounds lastIndexOf: ["TypeError","TypeError"]
out of bounds map: ["TypeError","TypeError"]
out of bounds reduce: ["TypeError","TypeError"]
out of bounds reverse: ["TypeError","TypeError"]
out of bounds set: ["TypeError","TypeError"]
out of bounds setEmpty: ["TypeError","TypeError"]
out of bounds slice: ["TypeError","TypeError"]
out of bounds some: ["TypeError","TypeError"]
out of bounds sort: ["TypeError","TypeError"]
out of bounds toLocaleString: ["TypeError","TypeError"]
out of bounds toReversed: ["TypeError","TypeError"]
out of bounds toSorted: ["TypeError","TypeError"]
out of bounds values: ["TypeError","TypeError"]
out of bounds with: ["TypeError","TypeError"]
out of bounds spread: ["TypeError","TypeError"]
out of bounds from: ["TypeError","TypeError"]
out of bounds copy: ["TypeError","TypeError"]
out of bounds source: ["TypeError","TypeError"]
)JS"
R"JS(out of bounds arrayFrom: ["TypeError","TypeError"]
out of bounds json: ["{}","{}"]
out of bounds keys2: ["0","0"]
out of bounds atomics: ["TypeError","TypeError"]
out of bounds store: ["undefined","undefined"]
out of bounds has: ["false","false"]
out of bounds del: ["true","true"]
out of bounds define: ["false","false"]
out of bounds concat: ["1","1"]
out of bounds apply: ["-Infinity","-Infinity"]
out of bounds forOf: ["TypeError","TypeError"]
out of bounds clone: ["DataCloneError","DataCloneError"]
out of bounds decode: ["",""]
out of bounds freeze: ["TypeError","TypeError"]
out of bounds isView: ["true","true"]
shrink in callbacks: ["forEach","1,2,3,4,u,u,u,u","undefined","map","1,2,3,4,u,u,u,u","0,0,0,0,0,0,0,0","filter","1,2,3,4,u,u,u,u","1,2,3,4","every","1,2,3,4,u,u,u,u","true","some","1,2,3,4,u,u,u,u","false","find","1,2,3,4,u,u,u,u","undefined","findIndex","1,2,3,4,u,u,u,u","-1","findLast","8,7,u,u,4,3,2,1","undefined","findLastIndex","8,7,u,u,4,3,2,1","-1","reduce","1,2,3,4,u,u,u,u","1","reduceRight","8,7,u,u,4,3,2,1","1"]
grow in callbacks: [4,4,4,4]
iterators: ["1,2,3,4,0,0,0,0","1,2","1,2","0,1,2,3,4,5,6,7","0,1","0,1","0,1,1,2,2,3,3,4,4,0,5,0,6,0,7,0","0,1,1,2","0,1,1,2"]
iterator out of bounds: ["5,6,TypeError","5,6,TypeError"]
iterator at its end: [{"done":true},{"done":true}]
conversions shrink: ["fill","9,9,9,9","9,9,9,9","fill end","9,9,9,9","9,9,9,9","slice","1,2,3,4,0,0,0,0","1,2,3,4","slice2","1,2,3,4,0,0,0,0","1,2,3,4","copyWithin","3,4,3,4","3,4,3,4","copyWithin grow","3,4,5,6,7,8,7,8,0,0,0,0","3,4,5,6,7,8,7,8,0,0,0,0","subarray","1,2,3,4","1,2,3,4","subarray2","RangeError","1,2,3,4","set","1,7,3,4","1,7,3,4","store","1,2,3,4","1,2,3,4","with","RangeError","1,2,3,4","with grow","7,2,3,4,5,6,7,8","1,2,3,4,5,6,7,8,0,0,0,0","at","undefined","1,2,3,4","includes","true","1,2,3,4","indexOf","-1","1,2,3,4","lastIndexOf","1","1,2,3,4","join","1-2-3-4----","1,2,3,4","sort","8,7,6,5","8,7,6,5","sort grow","8,7,6,5,4,3,2,1,0,0,0,0","8,7,6,5,4,3,2,1,0,0,0,0","Atomics.store","RangeError","1,2,3,4","Atomics.add","2","1,9,3,4","species","1,2,3,4","1,2,3,4"]
set from a tracking one: ["1,2,3,4,0,0,0,0","1,2,3,4,0,0,0,0,0,0,0,0","1,2,2,3,4,0,0,0,0,0,0,0"]
constructor of a shrunk one: TypeError
define: [false,null,{"value":0,"writable":true,"enumerable":true,"configurable":true},true,true]
transfer: [[0,0,0,0,false,false],true,64,[20,20,0,20,true,true],[30,30,0,30,true,true],false]
slice of a buffer: [8,false,"1,2,3,4,0,0,0,0"]
resize errors: ["RangeError","RangeError",[0,null],[1,null],"TypeError",[8,null],"RangeError","RangeError","TypeError",[0,null],"RangeError",[0,false],[0,false]]
structuredClone: [28,4,true,12]
hot: [192,64,96,32,144,48,60,20,0,0,12,4,24,8,0,0,0,0,0,0,0,0,0,0,192,64,96,32,144,48,192,4096,96,32,192,4080,240]
hot store behind the end: [true,0]
hot shrink in the loop: [320,48080,"5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0"]
hot grow in the loop: [128,128,1]
hot grow of a shared one: [128,128,1]
hot DataView: [1291845709,1291845709,"R","R","T","T","T","T",1291845709,"R","R","R","T","T","T","T","R","R","R","R","T","T","T","T",1291845709,1291845709,1291845709,"R",1291845709,1291845709,"R","R",1291845709,1291845709,1291845709,1291845709,1291845709,1291845709,"R","R"]
hot DataView of a detached one: ["TypeError","TypeError"]
hot DataView cut in the loop: [0,"RangeError"]
hot methods: [[64,40,60,-1,64,64,1],[16,16,12,-1,16,16,1],[4,4,0,-1,4,4,1],[32,32,28,-1,32,32,1]]
hot Atomics: ["RangeError",1,1]
hot copy: 3,3,3,3,3,3,3,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
hot for-of: [64,6,6]
hot float: [64,16,40,1]
hot detach in the loop: [320,54050,0]
hot cut by valueOf: [50160,16]
hot cut by a getter: [48144,16]
hot cut by a stored value: [43065,16]
hot global detached by valueOf: [2015,55035,0]
hot global replaced by valueOf: [2015,44189,20]
hot captured detached by valueOf: [2015,55035,0]
hot array cut by valueOf: [50200,16]
elements defined: 1:0i,1:0i,1:0i,0:0,0:0,0:0,0:0,1:0i,1:7i,1:7i,1:7i,0:0,0:0,0:0,0:0,1:0i,0:0i,0:0i,0:0i,0:0,0:0,0:0,0:0,1:0i,0:0i,0:0i,0:0i,0:0,0:0,0:0,0:0,1:0i,0:0i,0:0i,0:0i,0:0,0:0,0:0,0:0,1:0i,0:0i,0:0i,0:0i,0:0,0:0,0:0,0:0,1:0i,0:0i,0:0i,0:0i,0:0,0:0,0:0,0:0,1:0i,1:44i,1:44i,1:44i,0:0,0:0,0:0,0:0,1:0i
elements defined, effects: [["TypeError","TypeError"],0]
-0 is no index: [null,7,false,false,false,null,["0","1"],true]
names that are no index: 01000000010010000100000001000000010000000100100001000000010010000100000001001000
hot try: [6400315,1647080]
hot generator: [0,1,2,3,4,5,6,7,null,null,null,null,null,null,null,null,null,null,null,null,null,null,null,null,null,null,null,null,null,null,null,null]
hot typed made here: [320,54050]
pattern with a default: [0,0,1,3,null,0,3,0]
pattern out of bounds: ["TypeError",["x"]]
pattern of a detached one: ["TypeError",["x"]]
species of a buffer: [true,6,false,"TypeError",true,true]
kinds of buffers: ["TypeError","TypeError","TypeError","TypeError","TypeError"]
integrity: ["T","T","T","T","T","T","T","T","T","T","T","T",false,false,"T","T",false,true,false,true,false,true,false,false,"T","T",false,true,false,true,false,true,false,true,false,true,false,true,false,false,true]
strings of one out of bounds: ["TypeError","TypeError","{}","0","TypeError","[object Uint8Array]","false","0","undefined","true","false","true","0"]
Array methods on one out of bounds: ["at undefined","concat 3","copyWithin object","entries object","every boolean","fill object","filter 0","find undefined","flat 0","forEach undefined","includes boolean","indexOf number","join string","keys object","lastIndexOf number","map 0","reduceRight number","reverse object","slice 0","some boolean","sort object","toReversed 0","values object","TypeError","TypeError","TypeError","TypeError","TypeError","TypeError","TypeError"]
long loops of several: [200,null,50,0]
clones of shared buffers: [true,true,7,true,16,true,true,7,3,7,12,12,12,11,16,15,16,16,9,"RangeError",false,4,"DataCloneError"]
)JS";
static const char kArrayTests[] =
R"JS(// Plain arrays that hidden calls change while compiled code works on them, without a BigInt in the runtime
const t = (n, f) => { let r; try { r = f(); } catch (e) { r = e.name; } print(n + ': ' + (typeof r === 'string' ? r : JSON.stringify(r))); };
t('a getter of an array runs once', () => { let gets = 0, cur; const ints = Array.from({ length: 32 }, (_, i) => i), reals = ints.map(i => i + 0.5), o = { get arr() { gets++; return cur; } }; const f = new Function('return o => { const a = o.arr; let s = 0; for (let i = 0; i < 32; i++) s = (s + a[i]) | 0; return s; }')(); const r = []; for (let k = 0; k < 9000; k++) { cur = k % 1000 === 999 ? reals : ints; gets = 0; const s = f(o); if (gets !== 1 || s !== 496) r.push(k, gets, s); } return r; });
t('a getter before a loop runs once', () => { let gets = 0; const f = new Function('return (a, o) => { const n = o.n; let s = 0; for (let i = 0; i < n; i++) s = (s + a[i]) | 0; return s; }')(); const ints = Array.from({ length: 32 }, (_, i) => i), plain = { n: 32 }, other = { get n() { gets++; return 40; } }, r = []; for (let k = 0; k < 9000; k++) { gets = 0; const late = k % 1000 === 999, s = f(ints, late ? other : plain); if (gets !== +late || s !== (late ? 0 : 496)) r.push(k, gets, s); } return r; });
t('integers until late', () => { const r = []; for (const use of ['s += o.p;', 's += (o in ob) ? 1 : 0;', 's += +o;']) for (const [n0, f] of [['real', a => { a[40] = 0.5; }], ['cut', a => { a.length = 20; }], ['text', a => { a[40] = 'x'; }], ['proto', a => { Object.setPrototypeOf(a, { __proto__: Array.prototype, 70: 5 }); }]]) { let n = 0, cut = 1e9, a; const tick = () => { if (++n === cut) f(a); return 1; }, ob = { 1: 1 }, o = { get p() { return tick(); }, valueOf: tick, toString: () => '' + tick() }; const run = new Function('ob', 'return (a, o) => { let s = 0; for (let i = 0; i < 72; i++) { ' + use + ' s += a[i] === undefined ? 1000 : a[i]; } return s; }')(ob); const got = new Set(); for (let k = 0; k < 4000; k++) { n = 0; cut = k > 3900 ? 10 : 1e9; a = Array.from({ length: 64 }, (_, i) => i); got.add(run(a, o)); } r.push(n0 + [...got].map(x => String(x).slice(0, 40)).join('/')); } return r; });
{
  const uses = { add: 's += i + o;', plus: 's += +o;', neg: 's -= -o;', less: 'if (o > 0) s += i;', text: "s += ('' + o).length;", max: 's += Math.max(o, 1);', key: 's += ob[o];', call: 's += g(o);', getter: 's += o.p;', setter: 'ob.q = o;', each: 'for (const z of it) s += z;', equal: 's += o == 1 ? 1 : 0;', has: 's += (o in ob) ? 1 : 0;', is: 's += o instanceof F ? 1 : 2;', del: 'delete ob[o];' };
  const does = { cut: a => { a.length = 16; }, empty: a => { a.length = 0; }, grow: a => { for (let i = 0; i < 300; i++) a.push(i); }, text: a => { a[40] = 'x'; }, real: a => { a[40] = 0.5; }, object: a => { a[40] = { valueOf: () => 3 }; }, hole: a => { delete a[40]; }, sparse: a => { a[1e6] = 1; }, big: a => { a[40] = 2 ** 40; }, shift: a => { a.shift(); }, frozen: a => { Object.freeze(a); } };
  const body = { read: 's += a[i] === undefined ? 1000 : +a[i];', write: 'a[i] = i; s += a.length;', both: 'a[i] += 1; s += a[i] === undefined ? 1000 : +a[i];', update: 'a[i] = a[i] + o; s += a.length;', last: 's += a[i]; a[i] = s & 7;', real: 'a[i] = i + 0.5; s += +a[i];' };
  const makes = { ints: i => i, reals: i => i + 0.25, texts: i => '' + i, objects: i => ({ valueOf: () => i }) };
  for (const u in uses) t('array changed in ' + u, () => { const out = []; for (const d in does) for (const b in body) for (const m in makes) {
    if ((u.length + d.length + b.length + m.length) % 3 && u !== 'add' && u !== 'key') continue;
    let n = 0, cut = 1e9, a; const tick = () => { if (++n === cut) does[d](a); return 1; };
    const F = function () {}; Object.defineProperty(F, Symbol.hasInstance, { value: () => { tick(); return true; } });
    const o = { valueOf: tick, toString: () => '' + tick(), get p() { return tick(); } }, ob = { 1: 1, __proto__: { set q(x) { tick(); } } }, it = { [Symbol.iterator]: () => { let z = 0; return { next: () => ({ done: z++ > 0, value: tick() }) }; } };
    const run = new Function('g', 'ob', 'F', 'it', 'return (a, o) => { let s = 0; for (let i = 0; i < 64; i++) { ' + uses[u] + body[b] + ' } return s; }')(x => +x, ob, F, it);
    let bad = 0; const want = []; for (let k = 0; k < 400; k++) { n = 0; const c = k % 8 === 7; cut = c ? 10 : 1e9; a = Array.from({ length: 64 }, (_, i) => makes[m](i)); let r; try { r = run(a, o); } catch (e) { r = e.name; } r += '/' + a.length; if (want[+c] === undefined) want[+c] = r; else if (want[+c] !== r) bad++; }
    out.push(want[1] + (bad ? ' BAD ' + bad : '')); } let h = 0; for (const c of out.join()) h = (h * 31 + c.charCodeAt(0)) | 0; return [out.length, h, out.filter(x => x.includes('BAD')).length, ...out.slice(0, 4)]; });
}
)JS";
static const char kArrayAnswers[] =
R"JS(a getter of an array runs once: []
a getter before a loop runs once: []
integers until late: ["real10088/10048.5","cut10088/52262","text10088/821x141142143144145146147148149150151152","proto10088/9093","real10088/10048.5","cut10088/52262","text10088/821x141142143144145146147148149150151152","proto10088/9093","real10088/10048.5","cut10088/52262","text10088/821x141142143144145146147148149150151152","proto10088/9093"]
array changed in add: [264,-1760190102,0,"50200/16","50204/16","50200/16","50200/16"]
array changed in plus: [86,-2071167112,0,"48184/16","48184/16","NaN/64","NaN/64"]
array changed in neg: [98,-219552370,0,"48188/16","48184/16","2696/64","2696/64"]
array changed in less: [86,-608956800,0,"50136/16","50136/16","NaN/64","NaN/64"]
array changed in text: [86,-2071167112,0,"48184/16","48184/16","NaN/64","NaN/64"]
array changed in max: [98,-456607097,0,"48188/16","48184/16","2696/64","2696/64"]
array changed in key: [264,-2103724960,0,"48184/16","48188/16","48184/16","48184/16"]
array changed in call: [86,-2071167112,0,"48184/16","48184/16","NaN/64","NaN/64"]
array changed in getter: [98,-456607097,0,"48188/16","48184/16","2696/64","2696/64"]
array changed in setter: [98,-458093085,0,"48124/16","48120/16","2632/64","2632/64"]
array changed in each: [86,782632980,0,"48184/16","48184/16","NaN/64","NaN/64"]
array changed in equal: [80,-948291257,0,"2696/64","2696/64","2456/64","2456/64"]
array changed in has: [98,-456607097,0,"48188/16","48184/16","2696/64","2696/64"]
array changed in is: [80,-948291257,0,"2696/64","2696/64","2456/64","2456/64"]
array changed in del: [98,-458093085,0,"48124/16","48120/16","2632/64","2632/64"]
)JS";
#ifdef RIVR_JS_WASM
static const char kMemoryBufferTests[] =
R"JS(// Memories of WebAssembly with buffers that follow them. Prints the same with node and jsjit
const T = (name, f) => { let r; try { r = f(); } catch (e) { r = e.constructor.name; } print(name + ': ' + (Array.isArray(r) ? r.map(String).join() : r)); };
const P = 65536, M = d => new WebAssembly.Memory(d);
const info = b => [b.byteLength / P, b.constructor === ArrayBuffer ? [b.resizable, b.detached] : b.growable, b.maxByteLength / P];
T('fixed grow', () => { const m = M({ initial: 1, maximum: 3 }), b = m.buffer; m.grow(1); return [m.buffer === b, info(b), info(m.buffer)]; });
T('fixed grow 0', () => { const m = M({ initial: 1, maximum: 3 }), b = m.buffer; m.grow(0); return [m.buffer === b, info(b), info(m.buffer)]; });
T('shared grow', () => { const m = M({ initial: 1, maximum: 3, shared: true }), b = m.buffer, t = new Uint8Array(b); m.grow(1); return [m.buffer === b, info(b), info(m.buffer), t.length / P, Object.isFrozen(b), Object.isFrozen(m.buffer)]; });
T('shared grow 0', () => { const m = M({ initial: 1, maximum: 3, shared: true }), b = m.buffer; m.grow(0); return [m.buffer === b, info(b), info(m.buffer)]; });
T('to resizable', () => { const m = M({ initial: 1, maximum: 3 }), b = m.buffer, r = m.toResizableBuffer(); return [r === b, r === m.buffer, m.toResizableBuffer() === r, info(b), info(r), Object.isFrozen(r), Object.isExtensible(r)]; });
T('no maximum', () => { const m = M({ initial: 1 }), r = m.toResizableBuffer(); return info(r); });
T('empty', () => { const m = M({ initial: 0, maximum: 0 }), r = m.toResizableBuffer(); return [info(r), m.toFixedLengthBuffer() === r]; });
T('resizable grow', () => { const m = M({ initial: 1, maximum: 3 }), r = m.toResizableBuffer(), t = new Uint8Array(r), f = new Uint8Array(r, 8, 8), d = new DataView(r); t[5] = 7; m.grow(1); t[P + 1] = 9; return [m.buffer === r, info(r), t.length / P, f.length, d.byteLength / P, t[5], t[P + 1], new Uint8Array(m.buffer)[P + 1]]; });
T('resize grows', () => { const m = M({ initial: 1, maximum: 3 }), r = m.toResizableBuffer(), t = new Uint32Array(r); r.resize(2 * P); const at = t.length / P; return [info(r), at, m.grow(1), info(r), t.length / P]; });
for (const n of [0, P - 1, P, P + 1, 3 * P, 4 * P, -1]) T('resize ' + n, () => { const m = M({ initial: 1, maximum: 3 }), r = m.toResizableBuffer(); const v = r.resize(n); return [v, info(r), m.grow(0)]; });
T('to fixed', () => { const m = M({ initial: 1, maximum: 3 }), r = m.toResizableBuffer(), t = new Uint8Array(r), f = m.toFixedLengthBuffer(); return [f === r, f === m.buffer, m.toFixedLengthBuffer() === f, info(r), info(f), t.length]; });
T('resizable transfer', () => M({ initial: 1, maximum: 3 }).toResizableBuffer().transfer());
T('resizable structuredClone', () => { const r = M({ initial: 1, maximum: 3 }).toResizableBuffer(); return info(structuredClone(r)); });
T('resizable transfer list', () => { const r = M({ initial: 1, maximum: 3 }).toResizableBuffer(); return structuredClone(r, { transfer: [r] }); });
T('shared to growable', () => { const m = M({ initial: 1, maximum: 3, shared: true }), b = m.buffer, r = m.toResizableBuffer(), t = new Uint8Array(r); m.grow(1); return [r === b, m.buffer === r, info(b), info(r), t.length / P, Object.isFrozen(r)]; });
T('growable grow', () => { const m = M({ initial: 1, maximum: 3, shared: true }), r = m.toResizableBuffer(), t = new Uint8Array(r); r.grow(2 * P); return [info(r), t.length / P, m.grow(0)]; });
for (const n of [0, P, P + 1, 4 * P]) T('growable grow ' + n, () => { const m = M({ initial: 1, maximum: 3, shared: true }), r = m.toResizableBuffer(); r.grow(n); return info(r); });
T('growable to fixed', () => { const m = M({ initial: 1, maximum: 3, shared: true }), r = m.toResizableBuffer(), f = m.toFixedLengthBuffer(); m.grow(1); return [f === r, info(r), info(f), info(m.buffer)]; });
// memory.grow in the module, called in the middle of a loop over a view
T('grow in module', () => {
  const m = M({ initial: 1, maximum: 3 });
  const bytes = [0, 97, 115, 109, 1, 0, 0, 0, 1, 6, 1, 96, 1, 127, 1, 127, 2, 9, 1, 1, 109, 1, 109, 2, 1, 1, 3, 3, 2, 1, 0, 7, 5, 1, 1, 103, 0, 0, 10, 8, 1, 6, 0, 32, 0, 64, 0, 11];
  const g = new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array(bytes)), { m: { m } }).exports.g;
  const r = m.toResizableBuffer(), t = new Uint8Array(r);
  const lens = new Set;
  const walk = (t, g) => { let s = 0; for (let i = 0; i < 300; i++) { if (i == 150) g(1); t[P + i] = 1; s += t.length; } return s / P; };
  const s = walk(t, g);
  return [s, t[P + 149], t[P + 150], g(5), info(r)];
});
T('grow 0 in module', () => [false, true].map(shared => {
  const bytes = [0, 97, 115, 109, 1, 0, 0, 0, 1, 6, 1, 96, 1, 127, 1, 127, 2, 9, 1, 1, 109, 1, 109, 2, shared ? 3 : 1, 1, 3, 3, 2, 1, 0, 7, 5, 1, 1, 103, 0, 0, 10, 8, 1, 6, 0, 32, 0, 64, 0, 11];
  const m = M({ initial: 1, maximum: 3, shared }), b = m.buffer, g = new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array(bytes)), { m: { m } }).exports.g;
  return [g(0), m.buffer === b, b.byteLength / P, m.buffer.byteLength / P];
}));
T('empty grow 0', () => { const m = M({ initial: 0, maximum: 1 }), b = m.buffer, n = m.grow(0); return [n, m.buffer === b, m.grow(1), m.buffer.byteLength / P]; });
T('receiver', () => WebAssembly.Memory.prototype.toResizableBuffer.call({}));
T('names', () => [WebAssembly.Memory.prototype.toResizableBuffer.length, WebAssembly.Memory.prototype.toFixedLengthBuffer.name]);
)JS";
static const char kMemoryBufferAnswers[] =
R"JS(fixed grow: false,0,false,true,0,2,false,false,2
fixed grow 0: false,0,false,true,0,1,false,false,1
shared grow: false,1,false,1,2,false,2,1,true,true
shared grow 0: false,1,false,1,1,false,1
to resizable: false,true,true,0,false,true,0,1,true,false,3,false,true
no maximum: TypeError
empty: 0,true,false,0,false
resizable grow: true,2,true,false,3,2,8,2,7,9,9
resize grows: 2,true,false,3,0.5,2,3,true,false,3,0.75
resize 0: RangeError
resize 65535: RangeError
resize 65536: undefined,1,true,false,3,1
resize 65537: RangeError
resize 196608: undefined,3,true,false,3,3
resize 262144: RangeError
resize -1: RangeError
to fixed: false,true,true,0,true,true,0,1,false,false,1,0
resizable transfer: TypeError
resizable structuredClone: 1,true,false,3
resizable transfer list: DOMException
shared to growable: false,true,1,false,1,2,true,3,2,true
growable grow: 2,true,3,2,2
growable grow 0: RangeError
growable grow 65536: 1,true,3
growable grow 65537: RangeError
growable grow 262144: RangeError
growable to fixed: false,2,true,3,1,false,1,2,false,2
grow in module: 450,0,1,-1,2,true,false,3
grow 0 in module: 1,false,0,1,1,false,1,1
empty grow 0: 0,false,0,1
receiver: TypeError
names: 0,toFixedLengthBuffer
)JS";
#endif

// Runs cases that print a line each. mode 0: interpreter, 1: compiler, 2: compiler without other threads
static bool hasAnswers(const char* what, const char* tests, const char* answers, int mode, bool verifyIr) {
  JSRuntime rt(false);
  rt.verifyIr = verifyIr;
  rt.jitEnabled = mode != 0;
  if (mode == 2)
    rt.asyncJit.enabled = false;
  std::string got;
  if (!runCaught(rt, [&] {
        rt.evalSource(std::string("var out = ''; var print = s => { out += s + '\\n'; };") + tests, false);
        rt.runEventLoop();
        got = rt.toString(*rt.globalSlotAddr(rt.internGlobal("out")));
      }))
    got += rt.toString(rt.thrownVal);
  bool ok = true;
  const auto line = [](std::string_view& text) {
    const std::string_view l = text.substr(0, text.find('\n'));
    text.remove_prefix(std::min(l.size() + 1, text.size()));
    return l;
  };
  for (std::string_view a = got, b = answers; !a.empty() || !b.empty();)
    if (const std::string_view x = line(a), y = line(b); x != y) {
      fprintf(stderr, "FAIL %s (mode %d)\n  got  %.*s\n  want %.*s\n", what, mode, (int)std::min<size_t>(x.size(), 600), x.data(),
              (int)std::min<size_t>(y.size(), 600), y.data());
      ok = false;
    }
  return ok;
}

static bool testBuffers(bool verifyIr) {
  bool ok = true;
#ifdef RIVR_JS_WASM
  {  // another thread makes a shared memory longer
    JSRuntime rt(false);
    rt.evalSource("var m = new WebAssembly.Memory({ initial: 1, maximum: 3, shared: true }), b = m.toResizableBuffer(), t = new Uint8Array(b);", false);
    const auto mem = asNativeVal<JSWasmMemory, NK_WASM_MEMORY>(*rt.globalSlotAddr(rt.internGlobal("m")))->mem;
    std::thread([&] { mem->grow(1); }).join();
    const std::string got = rt.toString(rt.evalSource("[t[65536], t.length, b.byteLength, m.buffer === b]", true));
    if (got != "0,131072,131072,true") {
      fprintf(stderr, "FAIL buffer of a memory that another thread made longer: %s\n", got.c_str());
      ok = false;
    }
  }
#endif
  for (int mode = 0; mode < 3; mode++) {
    ok &= hasAnswers("buffers", kBufferTests, kBufferAnswers, mode, verifyIr);
    if (mode != 0)
      ok &= hasAnswers("arrays", kArrayTests, kArrayAnswers, mode, verifyIr);
#ifdef RIVR_JS_WASM
    ok &= hasAnswers("buffers of memories", kMemoryBufferTests, kMemoryBufferAnswers, mode, verifyIr);
#endif
  }
  return ok;
}
