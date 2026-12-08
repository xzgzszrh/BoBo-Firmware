// node app-sdk/tools/luasim/tests/three-keys.mjs  (offline, shipped WASM and the real bundled kit)
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { loadLuaSim } from '../../luasim-wasm/dist/luasim.mjs';
const sim = await loadLuaSim();
const file = p => readFile(new URL(`../../../ai/${p}`, import.meta.url), 'utf8');
const manifest = JSON.parse(await file('examples-api8/key-list.app.json'));
const files = {'app.lua': await file('examples-api8/key-list.lua')};
assert.equal(manifest.api, 8);  // never downgrade this opt-in example to the default API 7 profile
const script = await file('examples-api8/key-list.play.txt');
for (const board of ['s3','plus','sf57']) {
  const r = sim.run({board, manifest, files, script, shots:'none'});
  assert.equal(r.ok, true, JSON.stringify(r.summary));
  for (const findings of Object.values(r.layout)) assert.deepEqual(findings, []);
}
const check = sim.check({manifest, files});
assert.equal(check.ok, true, JSON.stringify(check.issues));
const oldApi = await file('lua-api7.json');
assert.equal(sim.check({manifest: {...manifest, api: 7}, files, api: oldApi}).ok, false);
assert.equal(sim.check({manifest: {...manifest, api: 7}, files}).ok, false);
const invalid = `return {start=function() bobo.buttons.claim{keys={'home'}, gestures={'touch'}} end}`;
assert.equal(sim.check({manifest, source: invalid}).issues.filter(i => i.code === 'lua_api_args').length, 2);

assert.equal(sim.check({manifest, source: `return {start=function() bobo.buttons.claim{keys={'left'}} end}`}).ok, false);

// Compare persistent state before and after actual touches/keys, not just an empty scriptErrors array.
for (const [board, permissions, lent] of [['s3', ['buttons'], true], ['plus', ['buttons'], true],
                                         ['s3', [], false], ['sf57', ['buttons'], false]]) {
  const s = sim.session({board, manifest: {...manifest, permissions}, files});
  const kv = () => s.files()['kv.txt'];
  const step = cmd => { const v = s.cmd(cmd); assert.equal(v.error, null, JSON.stringify(v)); return v; };
  try {
    assert.equal(s.start().error, null);
    step('tap_id item 1'); const touched = kv(); assert.ok(touched);
    step('key down'); assert.equal(kv(), touched); // focus only
    step('key confirm long'); step('key confirm double'); assert.equal(kv(), touched);
    step('cover'); step('key confirm'); step('uncover'); assert.equal(kv(), touched);
    step('key confirm'); assert.equal(kv() !== touched, lent);
    const after = kv(); step('key down long'); assert.notEqual(kv(), after); // two-key fallback
    const stored = kv(); step('restart'); assert.equal(kv(), stored);
    assert.deepEqual(s.summary().scriptErrors, []); assert.deepEqual(s.summary().errors, []);
  } finally { s.close(); }
}
const source = `return {start=function() assert(bobo.api == 8)
  local lent = assert(bobo.buttons.claim{keys={'up','confirm'}, gestures={'short','double'}})
  assert(#lent.keys == 2 and #bobo.buttons.available().confirm == 1)
end, event=function(e) if e.type=='key' then print(e.key, e.gesture or 'plain', e.claimed or false)
  if e.key=='confirm' then assert(bobo.buttons.release()) end end end}`;
const out = sim.run({manifest, source, script:'key up double\nkey confirm\nkey confirm\nkey up', shots:'none'});
assert.equal(out.ok, true, JSON.stringify(out));
const logs = out.steps.flatMap(s => s.logs).join(' ');
assert.match(logs, /up\s+double\s+true/); assert.equal((logs.match(/confirm/g) || []).length, 1);
assert.match(logs, /up\s+plain\s+false/);
const bad = sim.run({manifest, source, script:'key left\nkey back\nkey page_forward\nkey down typo', shots:'none'});
assert.equal(bad.summary.scriptErrors.length, 4);
console.log('three-key checks passed: API levels, touch, focus, grant/denial/absence, gestures, cover, release, restart');
