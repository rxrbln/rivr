// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// The order of jobs of promises, asynchronous functions and generators, with the answers of node
static const char kPromiseTests[] =
    R"JS(const log = [], say = (...a) => log.push(a.join(':'));
const cases = {
  resolvePromise() { new Promise((r) => r(Promise.resolve())).then(() => log.push('x')); },
  returnPromise() { (async () => Promise.resolve())().then(() => log.push('x')); },
  thenReturns() { Promise.resolve().then(() => Promise.resolve()).then(() => log.push('x')); },
  awaits() { (async () => { await null; log.push('a'); await Promise.resolve(); log.push('b'); await { then(f) { log.push('t'); f(); } }; log.push('c'); })(); },
  rejected() { (async () => { try { await Promise.reject(1); } catch (e) { log.push('e' + e); } })().then(() => log.push('x')); },
  ownThen() { const p = Promise.resolve(5); p.then = function (f, r) { log.push('own'); return Promise.prototype.then.call(this, f, r); }; new Promise((r) => r(p)).then((v) => log.push('x' + v)); },
  asyncGen() { const g = (async function* () { yield 1; yield Promise.resolve(2); return Promise.resolve(3); })(); for (const k of 'abcd') g.next().then((v) => log.push(k + v.value + v.done)); },
  genReturn() { const g = (async function* () { try { yield 1; } finally { log.push('f'); } })(); g.next(); g.return(Promise.resolve(9)).then((v) => log.push('r' + v.value)); },
  forAwait() { (async () => { for await (const v of [Promise.resolve(1), 2]) log.push('v' + v); log.push('end'); })(); },
  throwsIn() { (async () => { await 0; throw 7; })().catch((e) => log.push('c' + e)); },
  cycle() { let r; const p = new Promise((f) => r = f); r(p); p.catch((e) => log.push(e.constructor.name)); },
  thenThrows() { new Promise((r) => r({ get then() { throw 1; } })).catch((e) => say('c', e)); },
  awaitThenThrows() { (async () => { try { await { get then() { throw 2; } }; } catch (e) { say('c', e); } })(); },
  returnThenThrows() { (async () => ({ get then() { throw 3; } }))().catch((e) => say('c', e)); },
  ctorThrows() { const p = Promise.resolve(1); Object.defineProperty(p, 'constructor', { get() { throw 4; } }); (async () => { try { await p; } catch (e) { say('c', e); } })(); say('sync'); },
  ctorOther() { const p = Promise.resolve(1); p.constructor = Object; (async () => { say('v', await p); })(); },
  subclass() { class P extends Promise { then(...a) { say('then'); return super.then(...a); } } (async () => { say('v', await P.resolve(6)); })(); },
  finallyOrder() { Promise.resolve(1).finally(() => say('f')).then((v) => say('v', v)); },
  finallyPromise() { Promise.resolve(1).finally(() => Promise.resolve(2)).then((v) => say('v', v)); },
  allOrder() { Promise.all([1, Promise.resolve(2)]).then((v) => say('all', v)); },
  anyOrder() { Promise.any([Promise.reject(1), 2]).then((v) => say('any', v)); },
  settled() { Promise.allSettled([Promise.reject(1), 2]).then((v) => say(JSON.stringify(v))); },
  race() { Promise.race([new Promise(() => {}), Promise.resolve(3)]).then((v) => say('race', v)); },
  many() { let r; const p = new Promise((f) => r = f); for (let i = 0; i < 4; i++) p.then((v) => say(i, v)); (async () => say('a', await p))(); r(5); },
  syncRejects() { (async () => { const it = { [Symbol.iterator]() { return { next: () => ({ value: Promise.reject(8), done: false }), return() { say('closed'); return {}; } }; } }; try { for await (const x of it); } catch (e) { say('c', e); } })(); },
  genThrow() { const g = (async function* () { try { yield 1; } catch (e) { say('in', e); yield 2; } })(); g.next(); g.throw(5).then((v) => say(v.value, v.done)); g.return(Promise.reject(7)).catch((e) => say('r', e)); g.next().then((v) => say(v.value, v.done)); },
  queue() { const g = (async function* () { for (let i = 0; i < 5; i++) yield i; })(); for (let i = 0; i < 7; i++) g.next().then((v) => say(v.value, v.done)); },
  argsOps() { const f = async (a, b) => { const o = { x: 1 }; return [o.x + (await a), await b, ...[await 3, 4]]; }; f(1, Promise.resolve(2)).then((v) => say(v)); },
  thenable() { Promise.resolve({ then(a) { say('called'); a({ then(b) { say('inner'); b(9); } }); } }).then((v) => say('v', v)); },
};
(async () => {
  for (let k = 0; k < 60; k++)  // at first interpreted, then compiled
    for (const name in cases) {
      log.length = 0;
      cases[name]();
      let p = Promise.resolve();
      for (let i = 1; i <= 9; i++) p = p.then(() => log.push(i));
      await new Promise((r) => { let n = 40; const f = () => n-- ? Promise.resolve().then(f) : r(); f(); });
      if (!k || k === 59) print(name + ' ' + log.join(' '));
    }
})();
)JS";
static const char kPromiseAnswers[] =
    R"JS(resolvePromise 1 2 x 3 4 5 6 7 8 9
returnPromise 1 2 x 3 4 5 6 7 8 9
thenReturns 1 2 3 x 4 5 6 7 8 9
awaits a 1 b 2 t 3 c 4 5 6 7 8 9
rejected e1 1 x 2 3 4 5 6 7 8 9
ownThen own 1 2 x5 3 4 5 6 7 8 9
asyncGen 1 a1false 2 b2false 3 c3true dundefinedtrue 4 5 6 7 8 9
genReturn 1 f 2 r9 3 4 5 6 7 8 9
forAwait 1 v1 2 3 v2 4 5 end 6 7 8 9
throwsIn 1 c7 2 3 4 5 6 7 8 9
cycle TypeError 1 2 3 4 5 6 7 8 9
thenThrows c:1 1 2 3 4 5 6 7 8 9
awaitThenThrows c:2 1 2 3 4 5 6 7 8 9
returnThenThrows c:3 1 2 3 4 5 6 7 8 9
ctorThrows c:4 sync 1 2 3 4 5 6 7 8 9
ctorOther 1 2 v:1 3 4 5 6 7 8 9
subclass then 1 2 v:6 3 4 5 6 7 8 9
finallyOrder f 1 2 3 v:1 4 5 6 7 8 9
finallyPromise 1 2 3 v:1 4 5 6 7 8 9
allOrder 1 all:1,2 2 3 4 5 6 7 8 9
anyOrder 1 any:2 2 3 4 5 6 7 8 9
settled 1 [{"status":"rejected","reason":1},{"status":"fulfilled","value":2}] 2 3 4 5 6 7 8 9
race 1 race:3 2 3 4 5 6 7 8 9
many 0:5 1:5 2:5 3:5 a:5 1 2 3 4 5 6 7 8 9
syncRejects closed 1 c:8 2 3 4 5 6 7 8 9
genThrow in:5 1 2 2:false 3 r:7 :true 4 5 6 7 8 9
queue 1 0:false 2 1:false 3 2:false 4 3:false 5 4:false :true :true 6 7 8 9
argsOps 1 2 3 2,2,3,4 4 5 6 7 8 9
thenable called 1 inner 2 v:9 3 4 5 6 7 8 9
resolvePromise 1 2 x 3 4 5 6 7 8 9
returnPromise 1 2 x 3 4 5 6 7 8 9
thenReturns 1 2 3 x 4 5 6 7 8 9
awaits a 1 b 2 t 3 c 4 5 6 7 8 9
rejected e1 1 x 2 3 4 5 6 7 8 9
ownThen own 1 2 x5 3 4 5 6 7 8 9
asyncGen 1 a1false 2 b2false 3 c3true dundefinedtrue 4 5 6 7 8 9
genReturn 1 f 2 r9 3 4 5 6 7 8 9
forAwait 1 v1 2 3 v2 4 5 end 6 7 8 9
throwsIn 1 c7 2 3 4 5 6 7 8 9
cycle TypeError 1 2 3 4 5 6 7 8 9
thenThrows c:1 1 2 3 4 5 6 7 8 9
awaitThenThrows c:2 1 2 3 4 5 6 7 8 9
returnThenThrows c:3 1 2 3 4 5 6 7 8 9
ctorThrows c:4 sync 1 2 3 4 5 6 7 8 9
ctorOther 1 2 v:1 3 4 5 6 7 8 9
subclass then 1 2 v:6 3 4 5 6 7 8 9
finallyOrder f 1 2 3 v:1 4 5 6 7 8 9
finallyPromise 1 2 3 v:1 4 5 6 7 8 9
allOrder 1 all:1,2 2 3 4 5 6 7 8 9
anyOrder 1 any:2 2 3 4 5 6 7 8 9
settled 1 [{"status":"rejected","reason":1},{"status":"fulfilled","value":2}] 2 3 4 5 6 7 8 9
race 1 race:3 2 3 4 5 6 7 8 9
many 0:5 1:5 2:5 3:5 a:5 1 2 3 4 5 6 7 8 9
syncRejects closed 1 c:8 2 3 4 5 6 7 8 9
genThrow in:5 1 2 2:false 3 r:7 :true 4 5 6 7 8 9
queue 1 0:false 2 1:false 3 2:false 4 3:false 5 4:false :true :true 6 7 8 9
argsOps 1 2 3 2,2,3,4 4 5 6 7 8 9
thenable called 1 inner 2 v:9 3 4 5 6 7 8 9
)JS";

static bool testPromises(bool verifyIr) {
  bool ok = true;
  for (int mode = 0; mode < 3; mode++)
    ok &= hasAnswers("jobs of promises", kPromiseTests, kPromiseAnswers, mode, verifyIr);
  return ok;
}
