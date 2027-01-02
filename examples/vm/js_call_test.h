// Loops of async functions and generators, calls into WebAssembly, and its vectors in memory, with the answers of node
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

static const char kGenLoopTests[] =
R"JS(const t = async (n, f) => { let r; try { r = await f(); } catch (e) { r = 'ERR ' + e; } print(n + ': ' + JSON.stringify(r)); };
const N = 3000;
(async () => {
  await t('async', async () => { let n = 0; const f = () => n++ < N; while (f()) {} return n; });
  await t('locals', async () => { let s = 0, d = 0.5, x = 'x'; for (let i = 0; i < N; i++) { s += i; d += 0.25; if (i % 1000 === 0) x += i; } return [s, d, x]; });
  await t('nested', async () => { let s = 0; for (let i = 0; i < 60; i++) for (let j = 0; j < 60; j++) { if (j === 50) break; s += i * j; } return s; });
  await t('caught', async () => { let c = 0, last; for (let i = 0; i < N; i++) { try { if (i % 7 === 0) throw new Error('e' + i); } catch (e) { c++; last = e.message; } } return [c, last]; });
  await t('caught outside', async () => { let i = 0; try { for (;; i++) if (i === N) throw new RangeError('end'); } catch (e) { return [i, e.name]; } finally { i = -1; } });
  await t('finally', async () => { const l = []; const f = async () => { try { for (let i = 0; ; i++) if (i > N) return i; } finally { l.push('f'); } }; l.push(await f()); return l; });
  await t('uncaught', async () => { const f = async () => { for (let i = 0; ; i++) if (i > N) null.x; }; try { await f(); } catch (e) { return e.name; } });
  await t('for of', async () => { let s = 0, closed = 0; const it = { [Symbol.iterator]() { let n = 0; return { next: () => ({ value: n++, done: false }), return() { closed++; return {}; } }; } }; for (const v of it) { if (v > N) break; s += v; } for (const a of [1, 2, 3]) for (let i = 0; i < 1000; i++) s += a; return [s, closed]; });
  await t('throw in for of', async () => { let closed = 0, n = 0; const it = { [Symbol.iterator]: () => ({ next: () => ({ value: n++, done: false }), return() { closed++; return {}; } }) }; try { for (const v of it) if (v > N) throw 1; } catch (e) { return [e, closed]; } });
  await t('captured', async () => { const fs = []; for (let i = 0; i < N; i++) if (i % 600 === 0) fs.push(() => i); return fs.map(f => f()); });
  await t('await behind', async () => { let s = 0; for (let k = 0; k < 4; k++) { for (let i = 0; i < 1000; i++) s += i & k; s += await k; } return s; });
  await t('await in it', async () => { let s = 0; for (let i = 0; i < 1000; i++) s += i & 1 ? await i : i; return s; });
  await t('this, arguments', async () => { const o = { v: 2, async f(a) { let s = 0; for (let i = 0; i < N; i++) s += this.v + arguments[1] + a; return s + arguments.length; } }; return o.f(1, 2, 3); });
  await t('rest', async () => { const f = async (...r) => { let s = 0; for (let i = 0; i < N; i++) s += r[i % r.length]; return s; }; return [await f(1, 2), await f(3)]; });
  await t('generator', () => { function* g(n) { let s = 0; for (let i = 0; i < n; i++) s += i; const a = yield s; for (let i = 0; i < n; i++) s += a; try { yield s; } finally { for (let i = 0; i < n; i++) s++; yield s; } } const it = g(N); return [it.next(), it.next(2), it.return(9), it.next(), it.next()]; });
  await t('generator with arguments', () => { function* g() { let s = 0; for (let i = 0; i < N; i++) s += arguments[i % arguments.length]; yield s; return arguments.length; } return [...g(1, 2, 3), g(4).next().value]; });
  await t('generator throws', () => { function* g() { let i = 0; for (;;) { i++; if (i === N) yield i; if (i > 2 * N) throw new TypeError('t' + i); } } const it = g(); const r = [it.next()]; try { it.next(); } catch (e) { r.push(e.message); } r.push(it.next()); return r; });
  await t('asynchronous generator', async () => { async function* g() { for (let k = 0; k < 3; k++) { let s = 0; for (let i = 0; i < N; i++) s += i % (k + 2); yield s; } } const r = []; for await (const v of g()) r.push(v); return r; });
  await t('operands below', async () => { const f = async () => { let n = 0; return 1 + [5, ...function* () { for (let i = 0; i < N; i++) n += i; yield n; }()].length * n; }; return f(); });
  await t('switch and labels', async () => { let s = 0; a: for (let i = 0; i < 100; i++) { for (let j = 0; ; j++) { switch (j % 3) { case 0: s++; break; case 1: if (j > 40) continue a; break; default: if (i === 90) break a; s += 2; } } } return s; });
  await t('objects', async () => { let o = { n: 0 }, l = []; for (let i = 0; i < 20000; i++) { o = { n: o.n + 1, p: [i] }; if (i % 5000 === 0) l.push(o); } return [o.n, l.map(x => x.p[0])]; });
  await t('twice', async () => { const f = async n => { let a = 0, b = 0; for (let i = 0; i < n; i++) a++; for (let i = 0; i < n; i++) b += 2; while (b > 0) b--; return [a, b]; }; return [await f(300), await f(N), await f(10)]; });
  await t('with and eval', async () => { let s = 0; for (let i = 0; i < 600; i++) s += eval('i * 2'); return s; });
  await t('many', async () => { const f = async k => { let s = 0; for (let i = 0; i < 400; i++) s += i * k; await 0; for (let i = 0; i < 400; i++) s -= i; return s; }; return Promise.all([1, 2, 3, 4].map(f)); });
})();
)JS";
static const char kGenLoopAnswers[] =
R"JS(async: 3001
locals: [4498500,750.5,"x010002000"]
nested: 2168250
caught: [429,"e2996"]
caught outside: [3000,"RangeError"]
finally: ["f",3001]
uncaught: "TypeError"
for of: [4507500,1]
throw in for of: [1,1]
captured: [0,600,1200,1800,2400]
await behind: 3006
await in it: 499500
this, arguments: 15003
rest: [4500,9000]
generator: [{"value":4498500,"done":false},{"value":4504500,"done":false},{"value":4507500,"done":false},{"value":9,"done":true},{"done":true}]
generator with arguments: [6000,12000]
generator throws: [{"value":3000,"done":false},"t6001",{"done":true}]
asynchronous generator: [1500,3000,4500]
operands below: 8997001
switch and labels: 3871
objects: [20000,[0,5000,10000,15000]]
twice: [[300,0],[3000,0],[10,0]]
with and eval: 359400
many: [0,79800,159600,239400]
)JS";
#ifdef RIVR_JS_WASM
static const char kPlainCallTests[] =
R"JS(function wasmPlainCalls() {
  const leb = n => { const r = []; do { let b = n & 127; n >>>= 7; if (n) b |= 128; r.push(b); } while (n); return r; };
  const sec = (id, b) => [id, ...leb(b.length), ...b], I = 127, F = 124, S = 125, L = 126, got = [];
  const types = [[[I], [I]], [[I, F, S], [F]], [[S], [S]], [[], []], [[I, I], [I]], [[F], [F]], [[I, L], [L]], [[I, I, I, I, I, I, I, I, I], [I]], [[], [I]], [[I], []]];
  const fns = [ // type, body
    [0, [32, 0, 40, 2, 0]], [1, [32, 0, 183, 32, 1, 160, 32, 2, 187, 160]], [2, [32, 0, 67, 0, 0, 128, 63, 146]], [3, [0]],
    [4, [32, 0, 32, 1, 109]], [5, [32, 0, 16, 0]], [0, [32, 0, 16, 1, 65, 1, 106]], [6, [32, 1, 32, 0, 172, 124]],
    [7, [32, 0, 32, 8, 106]], [0, [32, 0, 69, 4, 64, 0, 11, 32, 0, 16, 1]], [8, [16, 12]], [0, [32, 0, 8, 0]],
    [0, [2, 64, 31, 64, 1, 2, 0, 32, 0, 16, 1, 26, 11, 32, 0, 15, 11, 65, 99]], [0, [32, 0, 64, 0]] ];
  const names = ['load', 'mix', 'f32', 'trap', 'div', 'callF', 'callI', 'i64', 'nine', 'deep', 'rec', 'thr', 'caught', 'grow'];
  const str = s => [s.length, ...[...s].map(c => c.charCodeAt())], body = c => { const b = [0, ...c, 11]; return [...leb(b.length), ...b]; };
  const mod = new WebAssembly.Module(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0,
    ...sec(1, [types.length, ...types.flatMap(([p, r]) => [96, p.length, ...p, r.length, ...r])]),
    ...sec(2, [2, ...str('m'), ...str('f'), 0, 5, ...str('m'), ...str('i'), 0, 0]), ...sec(3, [fns.length, ...fns.map(f => f[0])]), ...sec(5, [1, 1, 1, 3]), ...sec(13, [1, 0, 9]),
    ...sec(7, [fns.length + 1, ...str('m'), 2, 0, ...names.flatMap((n, i) => [...str(n), 0, i + 2])]), ...sec(10, [fns.length, ...fns.flatMap(f => body(f[1]))])]));
  return { mod, names, got, make: (f, i) => new WebAssembly.Instance(mod, { m: { f, i } }).exports };
}

{
  const { mod, names, make } = wasmPlainCalls();
  let onI = x => x, onF = x => x;
  const e = make(x => onF(x), x => onI(x)), say = (n, ...r) => print(n + ': ' + JSON.stringify(r)), m = new Int32Array(e.m.buffer);
  for (let i = 0; i < m.length; i++) m[i] = i * 3;
  const why = f => { try { const r = f(); return typeof r === 'bigint' ? r + 'n' : Object.is(r, -0) ? '-0' : r === undefined ? 'undefined' : r !== r ? 'NaN' : r; } catch (x) { return x instanceof WebAssembly.RuntimeError ? 'RuntimeError' : x instanceof WebAssembly.Exception ? 'Exception' : x && x.name || x; } };
  const hot = (f, n = 3000) => { let r; for (let i = 0; i < n; i++) r = f(i); return r; };
  const load = e.load, div = e.div, mix = e.mix;
  say('hot', hot(i => load((i & 1023) * 4)), hot(i => mix(i, 0.5, 0.1)), hot(i => e.f32(0.1)), hot(i => why(() => e.trap())), hot(i => div(i * 7, 3)));
  const odd = [0, -0, 1.9, -1.9, 2 ** 31, 2 ** 32 + 5, -(2 ** 31) - 1, 1e300, NaN, Infinity, '12', null, undefined, true, [4], {}, 7n, Symbol.iterator, { valueOf() { return 8; } }, { valueOf() { throw new Error('v'); } }];
  say('conversions', odd.map(v => why(() => div(v, 1))), odd.map(v => why(() => e.f32(v))), odd.map(v => why(() => e.callF(v))));
  say('count', why(() => load()), why(() => mix(1)), why(() => mix(1, 2, 3, 4)), why(() => e.nine(1, 2, 3, 4, 5, 6, 7, 8, 9)), why(() => e.i64(1, 2n)), why(() => e.i64(1, 2)));
  say('traps', why(() => load(65533)), why(() => load(65532)), why(() => load(-1)), why(() => div(1, 0)), why(() => div(-(2 ** 31), -1)), hot(i => why(() => load(i % 7 ? 8 : 1e6))), hot(i => { let n = 0; try { n = load(i & 1 ? 70000 : 4); } catch (x) { n = -1; } finally { n += 100; } return n; }, 3001));
  const own = { a: 1 }; onI = x => { if (x === 5) throw own; if (x > 100) return e.callI(x - 1); return x; };
  say('imports', e.callI(3), why(() => e.callI(5)), (() => { try { e.callI(5); } catch (x) { return x === own; } })(), why(() => e.callI(150)), e.caught(5), e.caught(6), why(() => e.deep(0)), why(() => e.deep(5)), e.deep(9));
  onI = x => { try { load(1e6); } catch (x) { return 77; } }; say('trap inside', e.callI(1), e.caught(1), load(8));
  onI = x => { const a = []; for (let i = 0; i < 300; i++) a.push({ i, s: 'x' + i }); return a.length + a[9].i; };
  say('objects', hot(i => { const keep = { i }; return e.callI(i) + keep.i; }));
  say('throws', why(() => e.thr(4)), hot(i => why(() => e.thr(i))), (() => { try { e.thr(4); } catch (x) { return x instanceof WebAssembly.Exception; } })());
  say('recursion', why(() => e.rec()), (onI = () => e.callI(1), why(() => e.callI(1))), load(8));
  say('grow', hot(i => i === 1500 ? e.grow(1) : load(4), 1501), e.m.buffer.byteLength, load(70000), why(() => load(200000)), hot(i => load(i * 4 % 131072)));
  say('this, call and apply', load.call(null, 4), load.apply({}, [8]), Reflect.apply(load, null, [12]), [4, 8].map(load), new Proxy(load, {})(16), why(() => new load(4)));
  const many = Array.from({ length: 6 }, () => make(x => x + 1, x => x + 2)); say('many', hot(i => many[i % 6].callI(i)), hot(i => [load, div, e.f32, e.callF][i & 3](4, 2)));
}
)JS";
static const char kPlainCallAnswers[] =
R"JS(hot: [2853,2999.60000000149,1.100000023841858,"RuntimeError",6997]
conversions: [[0,0,1,-1,-2147483648,5,2147483647,0,0,0,12,0,0,1,4,0,"TypeError","TypeError",8,"Error"],[1,1,2.9000000953674316,-0.8999999761581421,2147483648,4294967296,-2147483648,null,"NaN",null,13,1,"NaN",2,5,"NaN","TypeError","TypeError",9,"Error"],[0,"-0",1.9,-1.9,2147483648,4294967301,-2147483649,1e+300,"NaN",null,12,0,"NaN",1,4,"NaN","TypeError","TypeError",8,"Error"]]
count: [0,"NaN",6,10,"3n","TypeError"]
traps: ["RuntimeError",49149,"RuntimeError","RuntimeError","RuntimeError",6,103]
imports: [4,{"a":1},true,151,-29,6,"RuntimeError",{"a":1},9]
trap inside: [78,1,6]
objects: [3309]
throws: ["Exception","Exception",true]
recursion: ["RangeError","RangeError",6]
grow: [1,131072,0,"RuntimeError",8997]
this, call and apply: [3,6,9,[3,6],12,"TypeError"]
many: [3002,4]
)JS";
static const char kVectorMemoryTests[] =
R"JS(function wasmVectorMemory() {
  const leb = n => { const r = []; do { let b = n & 127; n >>>= 7; if (n) b |= 128; r.push(b); } while (n); return r; };
  const sleb = n => { const r = []; for (;;) { const b = n & 127; n >>= 7; if ((n === 0 && !(b & 64)) || (n === -1 && b & 64)) return r.push(b), r; r.push(b | 128); } };
  const sec = (id, b) => [id, ...leb(b.length), ...b], vec = (s, ...b) => [0xfd, ...leb(s), ...b], at = [32, 0], load = [...at, ...vec(0, 0, 0)];
  const make = code => { const body = [0, ...code, 11];
    return new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, ...sec(1, [1, 96, 1, 127, 0]), ...sec(3, [1, 0]), ...sec(5, [1, 0, 1]), ...sec(7, [2, 1, 109, 2, 0, 1, 102, 0, 0]), ...sec(10, [1, ...leb(body.length), ...body])]))).exports; };
  const store = code => [65, ...sleb(200), ...code, ...vec(11, 0, 0)], got = [];
  const ask = (name, code, ends) => { const e = make(code), m = new Uint8Array(e.m.buffer); let h = 0, bad = '';
    for (let round = 0; round < 3; round++) { let g = 0;
      for (let k = 0; k < 40; k++) { for (let i = 0; i < 64; i++) m[i] = Math.imul(i * 37 + k * 101 + 5, 2654435761) >>> 24; for (let i = 200; i < 216; i++) m[i] = 0;
        for (let i = 0; i < 40; i++) e.f(k); for (let i = 0; i < 64; i++) g = (Math.imul(g, 31) + m[i]) | 0; for (let i = 200; i < 216; i++) g = (Math.imul(g, 31) + m[i]) | 0; }
      if (round && g !== h) bad = ' changes'; h = g; }
    if (ends) { let last = ''; for (const a of [65536 - ends - 1, 65536 - ends, 65536 - ends + 1, -1]) { try { e.f(a); last += 'y'; } catch (x) { last += x instanceof WebAssembly.RuntimeError ? 'n' : x; } } bad += ' ' + last; }
    got.push(name + ' ' + h + bad); };
  const size = [0, 8, 8, 8, 8, 8, 8, 1, 2, 4, 8];
  for (let s = 1; s <= 10; s++) ask('load ' + s, store([...at, ...vec(s, 0, 1)]), size[s] + 1);
  for (const [s, n] of [[92, 4], [93, 8]]) ask('load ' + s, store([...at, ...vec(s, 0, 0)]), n);
  for (let w = 0; w < 4; w++) for (let l = 0; l < 16 >> w; l++) {
    ask('load lane ' + w + ' ' + l, store([...at, 65, 0, ...vec(0, 0, 0), ...vec(84 + w, 0, 3, l)]), 3 + (1 << w));
    ask('store lane ' + w + ' ' + l, [...at, 65, 0, ...vec(0, 0, 0), ...vec(88 + w, 0, 3, l)], 3 + (1 << w));
  }
  for (const [s, n, st] of [[21, 16, 54], [22, 16, 54], [24, 8, 54], [25, 8, 54], [27, 4, 54], [29, 2, 55], [31, 4, 56], [33, 2, 57]]) for (let l = 0; l < n; l++) ask('lane of ' + s + ' ' + l, [65, ...sleb(200), ...load, ...vec(s, l), st, 0, 0]);
  for (const [s, n, ld] of [[23, 16, 40], [26, 8, 40], [28, 4, 40], [30, 2, 41], [32, 4, 42], [34, 2, 43]]) for (let l = 0; l < n; l++) ask('lane to ' + s + ' ' + l, store([...load, ...at, ld, 0, 9, ...vec(s, l)]));
  for (const s of [107, 139, 171, 203]) for (let d = 0; d < 3; d++) for (const c of [-1, 0, 1, 4, 7, 8, 9, 15, 16, 31, 33, 63, 64]) ask('shift ' + (s + d) + ' ' + c, store([...load, 65, ...sleb(c), ...vec(s + d)]));
  return got;
}
print(wasmVectorMemory().join('\n'));
)JS";
static const char kVectorMemoryAnswers[] =
R"JS(load 1 1988379161 yynn
load 2 -1031267786 yynn
load 3 -1158212040 yynn
load 4 -82399208 yynn
load 5 1642526104 yynn
load 6 -2069971048 yynn
load 7 1535256021 yynn
load 8 -1729639595 yynn
load 9 1903292765 yynn
load 10 536920411 yynn
load 92 1450462455 yynn
load 93 35961208 yynn
load lane 0 0 226208915 yynn
store lane 0 0 1655669678 yynn
load lane 0 1 -914226543 yynn
store lane 0 1 -1837389394 yynn
load lane 0 2 1665170836 yynn
store lane 0 2 81582093 yynn
load lane 0 3 -1561649681 yynn
store lane 0 3 195327694 yynn
load lane 0 4 1197515702 yynn
store lane 0 4 682473965 yynn
load lane 0 5 403087181 yynn
store lane 0 5 1685908206 yynn
load lane 0 6 727806424 yynn
store lane 0 6 -1661389619 yynn
load lane 0 7 -1961460308 yynn
store lane 0 7 1968183757 yynn
load lane 0 8 1945894361 yynn
store lane 0 8 956610446 yynn
load lane 0 9 -1401110389 yynn
store lane 0 9 -727966322 yynn
load lane 0 10 616291674 yynn
store lane 0 10 105808557 yynn
load lane 0 11 -536459159 yynn
store lane 0 11 -445279570 yynn
load lane 0 12 -1075951876 yynn
store lane 0 12 491994253 yynn
load lane 0 13 2028983879 yynn
store lane 0 13 1414999758 yynn
load lane 0 14 -950900547 yynn
store lane 0 14 479048654 yynn
load lane 0 15 -1800352474 yynn
store lane 0 15 1050327789 yynn
load lane 1 0 2048848988 yynn
store lane 1 0 2086239253 yynn
load lane 1 1 153404731 yynn
store lane 1 1 -1386221070 yynn
load lane 1 2 132608315 yynn
store lane 1 2 614924816 yynn
load lane 1 3 729170492 yynn
store lane 1 3 -383044303 yynn
load lane 1 4 473191836 yynn
store lane 1 4 851916561 yynn
load lane 1 5 113385851 yynn
store lane 1 5 1052813328 yynn
load lane 1 6 937532795 yynn
store lane 1 6 1610334416 yynn
load lane 1 7 -129934693 yynn
store lane 1 7 1723656978 yynn
load lane 2 0 -487590052 yynn
store lane 2 0 -820697233 yynn
load lane 2 1 -1364383556 yynn
store lane 2 1 234196231 yynn
load lane 2 2 -1624185892 yynn
store lane 2 2 -1042274239 yynn
load lane 2 3 -328197029 yynn
store lane 2 3 -647207038 yynn
load lane 3 0 1393669787 yynn
store lane 3 0 -1479870698 yynn
load lane 3 1 -1624284230 yynn
store lane 3 1 -804867494 yynn
lane of 21 0 647980910
lane of 21 1 -1599311589
lane of 21 2 -496324660
lane of 21 3 -927526981
lane of 21 4 2110690249
lane of 21 5 1747755386
lane of 21 6 429819208
lane of 21 7 -898582312
lane of 21 8 -1071857465
lane of 21 9 -1672013708
lane of 21 10 71762725
lane of 21 11 -801988332
lane of 21 12 -1795078525
lane of 21 13 1122557651
lane of 21 14 1741966435
lane of 21 15 -1884403213
lane of 22 0 1474384801
lane of 22 1 217312943
lane of 22 2 1892665855
lane of 22 3 1828152143
lane of 22 4 1683227485
lane of 22 5 -1890730579
lane of 22 6 -1094318372
lane of 22 7 1608400651
lane of 22 8 1472452699
lane of 22 9 1047692137
lane of 22 10 465198777
lane of 22 11 790362121
lane of 22 12 -1586689001
lane of 22 13 -878655897
lane of 22 14 -1851901802
lane of 22 15 -109348667
lane of 24 0 -837804281
lane of 24 1 -1309193019
lane of 24 2 -1198139355
lane of 24 3 10319494
lane of 24 4 1982750631
lane of 24 5 951901541
lane of 24 6 -924587835
lane of 24 7 572899174
lane of 25 0 1941315975
lane of 25 1 -636481723
lane of 25 2 -134600059
lane of 25 3 -1690892058
lane of 25 4 -1913155001
lane of 25 5 1643352069
lane of 25 6 507456325
lane of 25 7 -10034778
lane of 27 0 1450462455
lane of 27 1 -85769258
lane of 27 2 -654152073
lane of 27 3 1022840150
lane of 29 0 35961208
lane of 29 1 424125560
lane of 31 0 1450462455
lane of 31 1 -85769258
lane of 31 2 -654152073
lane of 31 3 1022840150
lane of 33 0 35961208
lane of 33 1 424125560
lane to 23 0 287498467
lane to 23 1 1156619553
lane to 23 2 -578306811
lane to 23 3 1124472641
lane to 23 4 850007847
lane to 23 5 -1153481249
lane to 23 6 -1840915608
lane to 23 7 -617842051
lane to 23 8 -1205122519
lane to 23 9 714191131
lane to 23 10 -274796085
lane to 23 11 65044923
lane to 23 12 -1860037779
lane to 23 13 526842073
lane to 23 14 1454577966
lane to 23 15 -610061577
lane to 26 0 1126778777
lane to 26 1 1570933211
lane to 26 2 96992923
lane to 26 3 564519802
lane to 26 4 -611289895
lane to 26 5 1878907163
lane to 26 6 914185691
lane to 26 7 1045137850
lane to 28 0 -1643266981
lane to 28 1 1532108284
lane to 28 2 -1109042469
lane to 28 3 -1448917636
lane to 30 0 1612162235
lane to 30 1 1247238587
lane to 32 0 -1643266981
lane to 32 1 1532108284
lane to 32 2 -1109042469
lane to 32 3 -1448917636
lane to 34 0 1612162235
lane to 34 1 1247238587
shift 107 -1 -454361131
shift 107 0 714191131
shift 107 1 -473890463
shift 107 4 -1061716939
shift 107 7 -454361131
shift 107 8 714191131
shift 107 9 -473890463
shift 107 15 -454361131
shift 107 16 714191131
shift 107 31 -454361131
shift 107 33 -473890463
shift 107 63 -454361131
shift 107 64 714191131
shift 108 -1 -1549849228
shift 108 0 714191131
shift 108 1 935546104
shift 108 4 1407372637
shift 108 7 -1549849228
shift 108 8 714191131
shift 108 9 935546104
shift 108 15 -1549849228
shift 108 16 714191131
shift 108 31 -1549849228
shift 108 33 935546104
shift 108 63 -1549849228
shift 108 64 714191131
shift 109 -1 2079470390
shift 109 0 714191131
shift 109 1 1445567608
shift 109 4 1826792045
shift 109 7 2079470390
shift 109 8 714191131
shift 109 9 1445567608
shift 109 15 2079470390
shift 109 16 714191131
shift 109 31 2079470390
shift 109 33 1445567608
shift 109 63 2079470390
shift 109 64 714191131
shift 139 -1 979454933
shift 139 0 714191131
shift 139 1 1755713854
shift 139 4 -1444818827
shift 139 7 -1588500944
shift 139 8 -1105972957
shift 139 9 -387349135
shift 139 15 979454933
shift 139 16 714191131
shift 139 31 979454933
shift 139 33 1755713854
shift 139 63 979454933
shift 139 64 714191131
shift 140 -1 -1235629035
shift 140 0 714191131
shift 140 1 -1321066632
shift 140 4 -2119190195
shift 140 7 481026898
shift 140 8 1661319139
shift 140 9 2058953561
shift 140 15 -1235629035
shift 140 16 714191131
shift 140 31 -1235629035
shift 140 33 -1321066632
shift 140 63 -1235629035
shift 140 64 714191131
shift 141 -1 -1192121353
shift 141 0 714191131
shift 141 1 -1373745032
shift 141 4 -607349459
shift 141 7 -2106534770
shift 141 8 314859905
shift 141 9 -920536073
shift 141 15 -1192121353
shift 141 16 714191131
shift 141 31 -1192121353
shift 141 33 -1373745032
shift 141 63 -1192121353
shift 141 64 714191131
shift 171 -1 -495475243
shift 171 0 714191131
shift 171 1 -1097858962
shift 171 4 -1244290945
shift 171 7 782048514
shift 171 8 -154466053
shift 171 9 -103938046
shift 171 15 392071351
shift 171 16 223960345
shift 171 31 -495475243
shift 171 33 -1097858962
shift 171 63 -495475243
shift 171 64 714191131
shift 172 -1 -528630699
shift 172 0 714191131
shift 172 1 1552964984
shift 172 4 1686206701
shift 172 7 -763852346
shift 172 8 -2061120995
shift 172 9 -683598280
shift 172 15 703196311
shift 172 16 872940183
shift 172 31 -528630699
shift 172 33 1552964984
shift 172 63 -528630699
shift 172 64 714191131
shift 173 -1 -1359457209
shift 173 0 714191131
shift 173 1 57144952
shift 173 4 -1655326771
shift 173 7 -1114874526
shift 173 8 562515179
shift 173 9 -1480710138
shift 173 15 1035079497
shift 173 16 -1070048169
shift 173 31 -1359457209
shift 173 33 57144952
shift 173 63 -1359457209
shift 173 64 714191131
shift 203 -1 -672329003
shift 203 0 714191131
shift 203 1 -472244827
shift 203 4 -1378589021
shift 203 7 1069464140
shift 203 8 -1022566487
shift 203 9 -1035967552
shift 203 15 -1636181209
shift 203 16 520289465
shift 203 31 440815351
shift 203 33 -1015167262
shift 203 63 -672329003
shift 203 64 714191131
shift 204 -1 598596949
shift 204 0 714191131
shift 204 1 -1286202376
shift 204 4 572014557
shift 204 7 -500977404
shift 204 8 1457626428
shift 204 9 1216352777
shift 204 15 1923489942
shift 204 16 -1581980201
shift 204 31 1492871768
shift 204 33 -1783236842
shift 204 63 598596949
shift 204 64 714191131
shift 205 -1 -236727024
shift 205 0 714191131
shift 205 1 1458735480
shift 205 4 350063917
shift 205 7 -1093789106
shift 205 8 1758674785
shift 205 9 711128750
shift 205 15 1027244721
shift 205 16 -538367369
shift 205 31 238286419
shift 205 33 -758544938
shift 205 63 -236727024
shift 205 64 714191131
)JS";
#endif

static bool testCalls(bool verifyIr) {
  bool ok = true;
  for (int mode = 0; mode < 3; mode++) {
    ok &= hasAnswers("loops of generators", kGenLoopTests, kGenLoopAnswers, mode, verifyIr);
#ifdef RIVR_JS_WASM
    ok &= hasAnswers("calls into WebAssembly", kPlainCallTests, kPlainCallAnswers, mode, verifyIr);
    ok &= hasAnswers("vectors in memory", kVectorMemoryTests, kVectorMemoryAnswers, mode, verifyIr);
#endif
  }
  return ok;
}
