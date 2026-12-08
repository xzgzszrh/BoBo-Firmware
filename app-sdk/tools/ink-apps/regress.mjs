#!/usr/bin/env node
// Regression of the ink-* light apps on the WebAssembly simulator: static check + each app's sim/play.txt on
// every board, PNGs of the named shots, a summary table. Same module the cloud uses.
//
//   node app-sdk/tools/ink-apps/regress.mjs OUT_DIR [app ...] [--boards s3,plus,sf57]
//
// Writes OUT_DIR/<app>/<board>/<shot>.png, OUT_DIR/<app>/<board>/result.json and OUT_DIR/summary.json; exit 1 when
// an app fails (check error, runtime error, script step that could not run, layout warning).
import { mkdir, readFile, readdir, writeFile } from 'node:fs/promises';
import { existsSync } from 'node:fs';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
import { loadLuaSim } from '../luasim-wasm/dist/luasim.mjs';

const SDK = join(dirname(fileURLToPath(import.meta.url)), '..', '..');
const args = process.argv.slice(2);
const boardsArg = args.indexOf('--boards');
const boards = boardsArg >= 0 ? args.splice(boardsArg, 2)[1].split(',') : ['s3', 'plus'];
const [out, ...only] = args;
if (!out) { console.error('usage: regress.mjs OUT_DIR [app ...] [--boards s3,plus]'); process.exit(2); }

const sim = await loadLuaSim();
const apps = only.length ? only : (await readdir(join(SDK, 'apps'))).filter(a => a.startsWith('ink-')).sort();
const rows = [];
let failed = 0;
for (const id of apps) {
  const dir = join(SDK, 'apps', id);
  const manifest = JSON.parse(await readFile(join(dir, 'app.json'), 'utf8'));
  const source = await readFile(join(dir, 'main.lua'), 'utf8');
  const script = existsSync(join(dir, 'sim/play.txt')) ? await readFile(join(dir, 'sim/play.txt'), 'utf8') : '';
  const check = sim.check({ source, manifest });
  const issues = check.issues.filter(i => i.level !== 'note');
  const row = { id, bytes: Buffer.byteLength(source), check: check.ok ? 'ok' : 'FAIL',
                issues: issues.map(i => `${i.level[0]}:${i.code}@${i.line}${i.code === 'lua_glyph_missing' ? ' ' + i.message.split('：').pop() : ''}`),
                boards: {} };
  for (const board of boards) {
    const r = sim.run({ source, manifest, board, script, shots: 'named' });
    const dest = join(out, id, board);
    await mkdir(dest, { recursive: true });
    for (const s of r.shots) await writeFile(join(dest, `${s.name}.png`), s.png);
    await writeFile(join(dest, 'result.json'), JSON.stringify({ summary: r.summary, steps: r.steps }, null, 1));
    const s = r.summary;
    const layout = [...s.layout.fit.map(t => `FIT ${t}`), ...s.layout.off.map(t => `OFF ${t}`), ...s.layout.overlap.map(t => `OVERLAP ${t}`)];
    row.boards[board] = {
      ok: r.ok && layout.length === 0, steps: s.steps, shots: r.shots.length, commits: s.commits, half: s.half,
      maxInstructions: s.stats.maxInstructions, heapPeak: s.stats.heapPeak, timers: s.peaks.timers, regions: s.peaks.regions,
      error: r.error ? `${r.error.kind}: ${r.error.message}` : null, scriptErrors: s.scriptErrors, layout,
    };
  }
  const bad = row.check !== 'ok' || Object.values(row.boards).some(b => !b.ok);
  failed += bad;
  rows.push(row);
  const b = Object.entries(row.boards).map(([k, v]) => `${k}:${v.ok ? 'ok' : 'FAIL'} ${v.steps}st ${v.shots}png c${v.commits} i${v.maxInstructions} h${Math.round(v.heapPeak / 1024)}K t${v.timers} r${v.regions}` +
    (v.error ? ` ERR ${v.error}` : '') + (v.scriptErrors.length ? ` SCRIPT ${v.scriptErrors.join('; ')}` : '') + (v.layout.length ? ` LAYOUT ${v.layout.join('; ')}` : '')).join(' | ');
  console.log(`${bad ? 'FAIL' : 'ok  '} ${id.padEnd(11)} ${String(row.bytes).padStart(6)}B check:${row.check} ${row.issues.join(' ')}\n      ${b}`);
}
await writeFile(join(out, 'summary.json'), JSON.stringify({ boards, apps: rows }, null, 1));
console.log(`${apps.length - failed}/${apps.length} apps clean on ${boards.join(', ')}`);
process.exit(failed ? 1 : 0);
