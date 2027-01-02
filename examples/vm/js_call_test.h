// Loops of async functions and generators, calls into WebAssembly, its imports and its vectors in memory, with the answers of node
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
static const char kLinkTests[] =
R"JS({
  const leb = n => { const r = []; do { let b = n & 127; n >>>= 7; if (n) b |= 128; r.push(b); } while (n); return r; };
  const sec = (id, b) => [id, ...leb(b.length), ...b], str = s => [...leb(s.length), ...[...s].map(c => c.charCodeAt())], I = 127, F = 124;
  const list = (id, a) => a && a.length ? sec(id, [...leb(a.length), ...a.flat(9)]) : [], body = c => { const b = [0, ...c, 11]; return [...leb(b.length), ...b]; };
  const bytes = m => new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, ...list(1, m.types), ...list(2, m.imports), ...list(3, m.funcs), ...list(4, m.tables), ...list(5, m.mems), ...list(6, m.globals),
    ...list(7, m.exports), ...(m.start === undefined ? [] : sec(8, [m.start])), ...list(9, m.elems), ...list(10, (m.code || []).map(body)), ...list(11, m.datas)]);
  const fn = (p, r) => [96, p.length, ...p, r.length, ...r], types = [fn([I], [I]), fn([F], [F]), fn([], [])], imp = (m, n, ...k) => [...str(m), ...str(n), ...k], ex = (n, k, i) => [...str(n), k, i];
  const say = (name, f) => { let r; try { r = f(); } catch (e) { r = e.name; } print(name + ': ' + r); };
  const make = (m, i) => new WebAssembly.Instance(new WebAssembly.Module(bytes(m)), i).exports, valid = m => WebAssembly.validate(bytes(m));

  // ref.func needs the function in an export, a global, an element segment or the start of a table
  const refs = { types, funcs: [0, 2], code: [[32, 0], [210, 0, 26]] };
  say('ref.func, undeclared', () => valid(refs));
  say('ref.func, exported', () => valid({ ...refs, exports: [ex('f', 0, 0)] }));
  say('ref.func, other export', () => valid({ ...refs, exports: [ex('f', 0, 1)] }));
  say('ref.func, global', () => valid({ ...refs, globals: [[112, 0, 210, 0, 11]] }));
  say('ref.func, declared', () => valid({ ...refs, elems: [[3, 0, 1, 0]] }));
  say('ref.func, passive', () => valid({ ...refs, elems: [[1, 0, 1, 0]] }));
  say('ref.func, expressions', () => valid({ ...refs, elems: [[5, 112, 1, 210, 0, 11]] }));
  say('ref.func, table', () => valid({ ...refs, tables: [[64, 0, 112, 0, 1, 210, 0, 11]] }));
  say('ref.func, start', () => valid({ types, funcs: [2], code: [[210, 0, 26]], start: 0 }));

  // The same name for imports of different types, and names whose parts give the same text
  const twice = { types, imports: [imp('m', 'f', 0, 0), imp('m', 'f', 0, 1)], funcs: [0, 1], code: [[32, 0, 16, 0], [32, 0, 16, 1]], exports: [ex('i', 0, 2), ex('f', 0, 3)] };
  say('one name, two types', () => { const e = make(twice, { m: { f: x => x / 2 } }); return [e.i(7), e.f(7)]; });
  const dots = { types, imports: [imp('a.b', 'c', 0, 0), imp('a', 'b.c', 0, 0), imp('a', 'b.c', 3, I, 0), imp('a.b', 'c', 3, I, 0)], funcs: [0, 0], code: [[32, 0, 16, 0], [32, 0, 16, 1]], exports: [ex('x', 0, 2), ex('y', 0, 3), ex('g', 3, 0), ex('h', 3, 1)] };
  say('names with points', () => make(dots, { 'a.b': { c: x => x + 1 }, a: { 'b.c': x => x + 2 } }));
  let asked = 0;
  const two = { types, imports: [imp('a.b', 'c', 0, 0), imp('a', 'b.c', 0, 0)], funcs: [0, 0], code: [[32, 0, 16, 0], [32, 0, 16, 1]], exports: [ex('x', 0, 2), ex('y', 0, 3)] };
  say('functions with points', () => { const e = make(two, { 'a.b': { c: x => x + 1 }, a: { 'b.c': x => x + 2 } }); return [e.x(1), e.y(1)]; });
  say('each import is read once', () => { const e = make(twice, { m: { get f() { const n = ++asked; return x => x * n; } } }); return [e.i(5), e.f(5), asked]; });

  // Functions of WebAssembly have to have the type that the import says
  const from = make({ types, funcs: [0, 1, 2], code: [[32, 0], [32, 0], []], exports: [ex('i', 0, 0), ex('f', 0, 1), ex('n', 0, 2)] });
  const want = t => ({ types, imports: [imp('m', 'f', 0, t)], funcs: [t], code: [t === 2 ? [16, 0] : [32, 0, 16, 0]], exports: [ex('g', 0, 1), ex('again', 0, 0)] });
  for (const k of ['i', 'f', 'n']) for (const t of [0, 1, 2]) say('import ' + k + ' as ' + t, () => { const e = make(want(t), { m: { f: from[k] } }); return [e.g(3), e.again === from[k]]; });
  say('import of an import', () => { const e = make(want(0), { m: { f: x => x + 1 } }); return make(want(0), { m: { f: e.again } }).g(3); });
  say('import of an import, other type', () => { const e = make(want(0), { m: { f: x => x + 1 } }); return make(want(1), { m: { f: e.again } }).g(3); });
  say('bound', () => make(want(1), { m: { f: from.i.bind(null) } }).g(3.5));
  for (const v of [undefined, 1, {}, 'start', null]) say('no function: ' + String(v), () => make(want(0), { m: { f: v } }));
  say('no module', () => make(want(0), {})); say('no imports', () => make(want(0)));

  // What stops the instantiation, with names that have words of the messages in them
  const table = [112, 0, 2], mem = [0, 1];
  say('elements', () => make({ types, funcs: [0], code: [[32, 0]], tables: [table], elems: [[0, 65, 1, 11, 2, 0, 0]] }));
  say('data', () => make({ mems: [mem], datas: [[0, 65, ...[255, 255, 3], 11, 2, 1, 2]] }));
  say('data behind', () => make({ mems: [mem], datas: [[0, 65, 127, 11, 1, 2]] }));
  say('start', () => make({ types, funcs: [2], code: [[0]], start: 0 }));
  say('start throws', () => make({ types, imports: [imp('m', 'f', 0, 2)], start: 0 }, { m: { f() { throw new RangeError('trap'); } } }));
  for (const n of ['trap', 'start', 'overflow indirect', 'x'])
    say('memory ' + n, () => make({ imports: [imp('m', n, 2, 0, 3)] }, { m: { [n]: new WebAssembly.Memory({ initial: 1 }) } }));
  say('table', () => make({ imports: [imp('unreachable', 'start', 1, 112, 0, 3)] }, { unreachable: { start: new WebAssembly.Table({ initial: 1, element: 'anyfunc' }) } }));
  say('global', () => make({ imports: [imp('trap', 'start', 3, I, 1)] }, { trap: { start: 1 } }));
  say('table of 20 million', () => make({ tables: [[112, 0, ...leb(20000000)]] }));
  say('table of 10 million', () => make({ tables: [[112, 0, ...leb(10000000)]], exports: [ex('t', 1, 0)] }).t.length);
  say('table with a large maximum', () => make({ tables: [[112, 1, 1, ...leb(4294967295)]], exports: [ex('t', 1, 0)] }).t.length);
  // What was written before the instantiation stopped stays
  const t = new WebAssembly.Table({ initial: 3, element: 'anyfunc' }), m = new WebAssembly.Memory({ initial: 1 });
  say('stopped late', () => make({ types, imports: [imp('m', 't', 1, 112, 0, 1), imp('m', 'm', 2, 0, 1)], funcs: [0], code: [[32, 0, 65, 9, 106]], elems: [[0, 65, 1, 11, 1, 0]], datas: [[0, 65, 4, 11, 1, 77], [0, 65, 127, 11, 1, 2]] }, { m: { t, m } }));
  say('and stays', () => [t.get(1)(1), t.get(0), new Uint8Array(m.buffer)[4]]);
}
// Instances that share a memory and a table see at once what another of them makes longer
{
  const leb = n => { const r = []; do { let b = n & 127; n >>>= 7; if (n) b |= 128; r.push(b); } while (n); return r; };
  const sec = (id, b) => [id, ...leb(b.length), ...b], str = s => [...leb(s.length), ...[...s].map(c => c.charCodeAt())], I = 127;
  const list = (id, a) => sec(id, [...leb(a.length), ...a.flat(9)]), body = c => { const b = [0, ...c, 11]; return [...leb(b.length), ...b]; };
  const say = (name, f) => { let r; try { r = f(); } catch (e) { r = e.name; } print(name + ': ' + r); };
  const share = (memMax, flags) => {
    const fns = {
      memSize: [0, [63, 0]], tabSize: [0, [252, 16, 0]], growMem: [1, [32, 0, 64, 0]], growTab: [1, [208, 112, 32, 0, 252, 15, 0]], setSelf: [1, [32, 0, 210, 0, 38, 0, 65, 7]],
      load: [1, [32, 0, 40, 2, 0]], loadA: [1, [32, 0, 254, 16, 2, 0]], store: [2, [32, 0, 32, 1, 54, 2, 0, 32, 0]], call: [2, [32, 1, 32, 0, 17, 1, 0]],
      // calls entry a with b, and then asks its own sizes and the last place
      callThenSizes: [2, [32, 1, 32, 0, 17, 1, 0, 26, 63, 0, 65, 232, 7, 108, 252, 16, 0, 106]], callThenLast: [2, [32, 1, 32, 0, 17, 1, 0, 26, 63, 0, 65, 16, 116, 65, 4, 107, 254, 16, 2, 0]],
      callThenIndirect: [2, [32, 1, 32, 0, 17, 1, 0, 26, 65, 9, 252, 16, 0, 65, 1, 107, 17, 1, 0]] };
    const names = Object.keys(fns), mod = new WebAssembly.Module(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, ...list(1, [[96, 0, 1, I], [96, 1, I, 1, I], [96, 2, I, I, 1, I]]),
      ...list(2, [[...str('m'), ...str('m'), 2, flags, 1, ...leb(memMax)], [...str('m'), ...str('t'), 1, 112, 0, 2], [...str('m'), ...str('js'), 0, 1]]), ...list(3, names.map(n => fns[n][0])),
      ...list(7, names.map((n, i) => [...str(n), 0, i + 1])), ...list(9, [[3, 0, 1, 0]]), ...list(10, names.map(n => body(fns[n][1])))]));
    const m = new WebAssembly.Memory({ initial: 1, maximum: memMax, shared: flags === 3 }), t = new WebAssembly.Table({ initial: 2, element: 'anyfunc' });
    const js = { f: x => x }, one = () => new WebAssembly.Instance(mod, { m: { m, t, js: x => js.f(x) } }).exports;
    return { m, t, js, a: one(), b: one() };
  };
  for (const [kind, max, flags] of [['', 100, 1], ['shared, ', 100, 3]]) {
    const { m, t, js, a, b } = share(max, flags), both = () => [a.memSize(), b.memSize(), a.tabSize(), b.tabSize()];
    say(kind + 'grown by a', () => [a.growMem(1), a.growTab(3), both()]);
    say(kind + 'grown by the page', () => [m.grow(1), t.grow(5), both()]);
    t.set(0, b.growMem); t.set(1, b.growTab);
    say(kind + 'b grows while a runs', () => [a.callThenSizes(0, 2), a.callThenSizes(1, 5000), both()]);
    a.setSelf(0);
    js.f = x => { b.growMem(2); b.store(b.memSize() * 65536 - 4, x); return x; };
    say(kind + 'the last place', () => [a.callThenLast(0, 77), b.callThenLast(0, 78), both()]);
    js.f = x => { t.grow(20000); t.set(t.length - 1, b.growTab); return x; };
    say(kind + 'a new entry', () => [a.callThenIndirect(0, 1), b.callThenIndirect(0, 1), both()]);
    t.set(2, b.growTab); js.f = x => { t.set(2, b.load); t.set(t.length - 1, a.growMem); return x; };
    say(kind + 'entries of b', () => [a.callThenSizes(2, 50000), a.callThenIndirect(0, 1), both()]);
    js.f = x => { b.growMem(1); m.grow(1); b.growTab(10000); t.grow(10000); return x; };
    say(kind + 'grown in a function of the page', () => { a.setSelf(4); return [a.callThenSizes(4, 1), a.callThenLast(4, 1), both()]; });
  }
}
// Limits of tables
{
  const say = (name, f) => { let r; try { r = f(); } catch (e) { r = e.name; } print(name + ': ' + r); };
  say('a new table over the limit', () => new WebAssembly.Table({ initial: 10000001, element: 'anyfunc' }).length);
  say('grown to the limit', () => { const t = new WebAssembly.Table({ initial: 1, element: 'externref' }); return [t.grow(9999998), t.grow(1), t.length]; });
  say('grown over it', () => new WebAssembly.Table({ initial: 1, element: 'externref' }).grow(10000000));
  say('grown over its maximum', () => new WebAssembly.Table({ initial: 1, maximum: 2, element: 'externref' }).grow(2));
}
// Calls of functions of another instance: all types, traps, exceptions, tail calls and recursion
{
  const leb = n => { const r = []; do { let b = n & 127; n >>>= 7; if (n) b |= 128; r.push(b); } while (n); return r; };
  const sec = (id, b) => [id, ...leb(b.length), ...b], str = s => [...leb(s.length), ...[...s].map(c => c.charCodeAt())], I = 127, L = 126, S = 125, F = 124, V = 123;
  const list = (id, a) => a.length ? sec(id, [...leb(a.length), ...a.flat(9)]) : [], body = c => { const b = [0, ...c, 11]; return [...leb(b.length), ...b]; };
  const types = [[[I], [I]], [[I], [I, L, F]], [[V], [V]], [[L, S], [L]], [[], []], [[V, I], [V, I, V]], [[I, I, I, I, I, I, I, I, I], [I]]].map(([p, r]) => [96, p.length, ...p, r.length, ...r]);
  const make = (imports, fns, i) => new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, ...list(1, types), ...list(2, [...imports.map(([n, t]) => [...str('m'), ...str(n), 0, t]), [...str('m'), ...str('t'), 1, 112, 0, 1]]),
    ...list(3, Object.values(fns).map(f => f[0])), ...list(7, Object.keys(fns).map((n, k) => [...str(n), 0, k + imports.length])), ...list(10, Object.values(fns).map(f => body(f[1])))])), { m: i }).exports;
)JS"
R"JS(  const say = (name, f) => { let r; try { r = f(); } catch (e) { r = e instanceof Error ? e.name : 'thrown ' + e; } print(name + ': ' + (Array.isArray(r) ? r.map(x => typeof x === 'bigint' ? x + 'n' : Object.is(x, -0) ? '-0' : x) : r)); };
  const hot = f => { let r; for (let i = 0; i < 3000; i++) r = f(); return r; }, t = new WebAssembly.Table({ initial: 4, element: 'anyfunc' }), js = { f: x => x + 1 };
  const b = make([['js', 0]], { inc: [0, [32, 0, 16, 0]], many: [1, [32, 0, 32, 0, 172, 66, 127, 126, 32, 0, 183, 68, 0, 0, 0, 0, 0, 0, 224, 63, 162]], vec: [2, [32, 0, 32, 0, 253, 174, 1]], long: [3, [32, 0, 32, 1, 187, 176, 124]], trap: [0, [0]],
    swap: [5, [32, 0, 32, 0, 253, 174, 1, 32, 1, 65, 1, 106, 32, 0]], nine: [6, [32, 0, 32, 8, 65, 10, 108, 106]], viaTable: [0, [32, 0, 65, 1, 107, 65, 0, 17, 0, 0]], tailTable: [0, [32, 0, 65, 1, 107, 65, 0, 19, 0, 0]] }, { t, js: x => js.f(x) });
  const a = make(['inc', 'many', 'vec', 'long', 'trap', 'swap', 'nine', 'viaTable', 'tailTable'].map((n, i) => [n, [0, 1, 2, 3, 0, 5, 6, 0, 0][i]]), {
    inc2: [0, [32, 0, 16, 0, 16, 0]], many2: [1, [32, 0, 16, 1]], sum: [0, [32, 0, 16, 1, 176, 124, 167, 106]], vec2: [0, [32, 0, 253, 17, 16, 2, 253, 27, 3]], long2: [3, [32, 0, 32, 1, 16, 3]], trap2: [0, [32, 0, 16, 4]],
    swap2: [0, [32, 0, 253, 17, 32, 0, 16, 5, 253, 27, 2, 106, 65, 1, 108, 33, 0, 253, 27, 1, 32, 0, 106]], nine2: [0, [32, 0, 65, 2, 65, 3, 65, 4, 65, 5, 65, 6, 65, 7, 65, 8, 65, 9, 16, 6]],
    safe: [0, [6, I, 32, 0, 16, 0, 25, 65, 99, 11]], safeTrap: [0, [6, I, 32, 0, 16, 4, 25, 65, 99, 11]],
    down: [0, [32, 0, 69, 4, I, 65, 7, 5, 32, 0, 16, 7, 65, 1, 106, 11]], tail: [0, [32, 0, 69, 4, I, 65, 7, 5, 32, 0, 18, 8, 11]] }, { ...b, t });
  say('two calls', () => hot(() => a.inc2(5)));
  say('several results', () => hot(() => a.many2(7)));
  say('and their sum', () => hot(() => a.sum(10)));
  say('vectors', () => hot(() => a.vec2(21)));
  say('64 bits', () => hot(() => a.long2(5n, 2.5)));
  say('vectors among the results', () => hot(() => a.swap2(9)));
  say('nine arguments', () => hot(() => a.nine2(1)));
  say('a trap', () => a.trap2(1));
  say('a trap is no exception', () => a.safeTrap(1));
  say('a handler around it', () => hot(() => a.safe(1)));
  js.f = x => { if (x > 2999) throw 'f ' + x; return x; };
  say('exceptions of the page', () => { let n = 0; for (let i = 0; i < 6000; i++) n += a.safe(i); return n; });
  say('without a handler', () => a.inc2(3000));
  say('after it', () => [a.inc2(1), a.safe(5000)]);
  t.set(0, a.down); say('recursion', () => a.down(500));
  say('without end', () => { try { a.down(1 << 30); } catch (e) { return e instanceof RangeError || e instanceof WebAssembly.RuntimeError; } });
  t.set(0, a.tail); say('tail calls', () => a.tail(1000000));
}
// Exceptions and traps that leave one instance for another, or for the page
{
  const sec = (id, b) => [id, b.length, ...b], str = s => [s.length, ...[...s].map(c => c.charCodeAt())], body = c => [c.length + 2, 0, ...c, 11], I = 127;
  const make = (imports, fns, i) => new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, ...sec(1, [2, 96, 1, I, 1, I, 96, 1, I, 0]), ...sec(2, [imports.length + 2, ...imports.flatMap(n => [1, 109, ...str(n), 0, 0]), 1, 109, 1, 84, 4, 0, 1, 1, 109, 1, 116, 1, 112, 0, 1]),
    ...sec(3, [Object.keys(fns).length, ...Object.keys(fns).map(() => 0)]), ...sec(7, [Object.keys(fns).length, ...Object.keys(fns).flatMap((n, k) => [...str(n), 0, k + imports.length])]), ...sec(10, [Object.keys(fns).length, ...Object.values(fns).flatMap(body)])])), { m: i }).exports;
  const T = new WebAssembly.Tag({ parameters: ['i32'] }), t = new WebAssembly.Table({ initial: 1, element: 'anyfunc' });
  const say = (name, f) => { let r; try { r = f(); } catch (e) { r = e instanceof WebAssembly.Exception ? 'exception ' + (e.is(T) && e.getArg(T, 0)) : e.name; } print(name + ': ' + r); };
  const b = make([], { thrower: [32, 0, 8, 0], own: [6, I, 32, 0, 8, 0, 7, 0, 65, 100, 106, 11], trap: [0], div: [65, 1, 32, 0, 109] }, { T, t });
  const a = make(['thrower', 'own', 'trap', 'div'], { pass: [32, 0, 16, 0], table: [32, 0, 65, 0, 17, 0, 0], take: [6, I, 32, 0, 16, 0, 7, 0, 65, 10, 106, 11], takeTable: [6, I, 32, 0, 65, 0, 17, 0, 0, 7, 0, 65, 20, 106, 11],
    again: [6, I, 32, 0, 16, 0, 7, 0, 16, 1, 26, 9, 0, 11], many: [3, I, 6, I, 32, 0, 16, 0, 7, 0, 16, 1, 11, 26, 32, 0, 65, 1, 107, 34, 0, 65, 0, 74, 13, 0, 32, 0, 11], trap: [32, 0, 16, 2], div: [32, 0, 16, 3] }, { ...b, T, t });
  t.set(0, b.thrower);
  for (const n of ['pass', 'table', 'take', 'takeTable', 'again', 'trap', 'div']) say(n, () => a[n](7));
  say('division by zero', () => a.div(0)); say('pass once more', () => a.pass(8)); say('after a trap', () => { try { b.trap(1); } catch { } return a.take(1); });
  say('many', () => a.many(3000)); say('again after many', () => a.again(9));
  t.set(0, a.again); say('there and back', () => a.table(5));
}
)JS";
static const char kLinkAnswers[] =
R"JS(ref.func, undeclared: false
ref.func, exported: true
ref.func, other export: false
ref.func, global: true
ref.func, declared: true
ref.func, passive: true
ref.func, expressions: true
ref.func, table: true
ref.func, start: false
one name, two types: 3,3.5
names with points: LinkError
functions with points: 2,3
each import is read once: 5,10,2
import i as 0: 3,true
import i as 1: LinkError
import i as 2: LinkError
import f as 0: LinkError
import f as 1: 3,true
import f as 2: LinkError
import n as 0: LinkError
import n as 1: LinkError
import n as 2: ,true
import of an import: 4
import of an import, other type: LinkError
bound: 3
no function: undefined: LinkError
no function: 1: LinkError
no function: [object Object]: LinkError
no function: start: LinkError
no function: null: LinkError
no module: TypeError
no imports: TypeError
elements: RuntimeError
data: RuntimeError
data behind: RuntimeError
start: RuntimeError
start throws: RangeError
memory trap: LinkError
memory start: LinkError
memory overflow indirect: LinkError
memory x: LinkError
table: LinkError
global: LinkError
table of 20 million: CompileError
table of 10 million: 10000000
table with a large maximum: 1
stopped late: RuntimeError
and stays: 10,,77
grown by a: 1,2,2,2,5,5
grown by the page: 2,5,3,3,10,10
b grows while a runs: 5010,10010,5,5,5010,5010
the last place: 77,78,9,9,5010,5010
a new entry: 25010,45019,9,9,45028,45028
entries of b: 104028,9,18,18,95028,95028
grown in a function of the page: 135028,0,22,22,135028,135028
shared, grown by a: 1,2,2,2,5,5
shared, grown by the page: 2,5,3,3,10,10
shared, b grows while a runs: 5010,10010,5,5,5010,5010
shared, the last place: 77,78,9,9,5010,5010
shared, a new entry: 25010,45019,9,9,45028,45028
shared, entries of b: 104028,9,18,18,95028,95028
shared, grown in a function of the page: 135028,0,22,22,135028,135028
a new table over the limit: RangeError
grown to the limit: 1,9999999,10000000
grown over it: RangeError
grown over its maximum: RangeError
two calls: 7
several results: 7,-7n,3.5
and their sum: 5
vectors: 42
64 bits: 7
vectors among the results: 37
nine arguments: 91
a trap: RuntimeError
a trap is no exception: RuntimeError
a handler around it: 2
exceptions of the page: 4411500
without a handler: thrown f 3000
after it: 1,-29
recursion: 507
without end: true
tail calls: 7
pass: exception 7
table: exception 7
take: 17
takeTable: 27
again: exception 7
trap: RuntimeError
div: 0
division by zero: RuntimeError
pass once more: exception 8
after a trap: 11
many: 0
again after many: exception 9
there and back: exception 5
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
    ok &= hasAnswers("linking", kLinkTests, kLinkAnswers, mode, verifyIr);
    ok &= hasAnswers("vectors in memory", kVectorMemoryTests, kVectorMemoryAnswers, mode, verifyIr);
#endif
  }
  return ok;
}
