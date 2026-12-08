#!/usr/bin/env node
// luasim command line on Node (the WebAssembly module next to this file). Same results as the native build.
//
//   node cli.mjs check APP_DIR [--json]
//   node cli.mjs run APP_DIR SCRIPT OUT_DIR [--board s3|plus|sf57|both|all] [--shots none|named|changed|every]
//                [--locale zh_CN] [--seed N] [--data] [--json]      (--data: keep OUT/<board>/data/kv.txt)
//   node cli.mjs bundle APP_DIR [--out FILE]
//   node cli.mjs serve                       JSON lines on stdin -> JSON lines on stdout, one module for many calls
//                                            (harnesses such as app-sdk/tools/luagen_eval.py):
//     {"id": 0, "op": "info"} -> {"id": 0, "version", "systemFont": true|false}
//     {"id": 1, "op": "check", "files": {"app.lua": "..."} | "source": "...", "manifest": {...}}
//       -> {"id": 1, "ok", "issues", "summary"}
//     {"id": 2, "op": "run", ...app, "script": "...", "boards": ["s3", "plus"], "shots": "none"|"named", "out": DIR,
//      "data": {"s3": {"kv.txt": "..."}}}
//       -> {"id": 2, "ok", "boards": {"s3": {"ok", "error", "scriptErrors", "layout", "peaks", "commits", "steps",
//                                             "shots": [PNG paths under DIR/<board>/], "data"}}}
//          error.source = {file, line} in the app's own files; error.step = the script line that failed
//     {"id": 3, "op": "bundle", "files": {...}} -> {"id": 3, "source", "bytes", "map", "issues"}
//     A request that cannot be served answers {"id", "fault": "message"}.
//
// APP_DIR holds app.json and either src/ (with or without src/bundle.json) or a main.lua. Exit 1 when the check
// has errors or the app failed during the run.
//
// System font (every command, options after the positional arguments): the SD-card system font every shipped device
// has is chained behind the UI font when found ($BOBO_SYSTEM_FONT, else BoBoSerifSC-Regular.ttf next to this file;
// app-sdk/tools/luasim/system_font.py installs it). --system-font FILE picks another copy; --no-system-font simulates
// a board without it (debugging only: text the embedded base font lacks is then blank).
import { mkdir, readFile, readdir, writeFile } from 'node:fs/promises';
import { existsSync } from 'node:fs';
import { join } from 'node:path';
import { createInterface } from 'node:readline';
import { loadLuaSim } from './luasim.mjs';

async function loadApp(dir) {
  const manifest = JSON.parse(await readFile(join(dir, 'app.json'), 'utf8'));
  const src = join(dir, 'src');
  if (existsSync(src)) {
    const files = {};
    for (const f of await readdir(src)) if (f.endsWith('.lua')) files[f] = await readFile(join(src, f), 'utf8');
    let spec;
    if (existsSync(join(src, 'bundle.json'))) {
      spec = JSON.parse(await readFile(join(src, 'bundle.json'), 'utf8'));
      // bundle.json may point outside src/ (shared engines): read those files too.
      for (const [, file] of spec.modules) {
        const base = file.replace(/^.*\//, '');
        if (!(base in files) && !file.endsWith('kit.lua')) files[base] = await readFile(join(src, file), 'utf8');
      }
      spec = { modules: spec.modules.map(([n, f]) => [n, f.replace(/^.*\//, '')]), main: spec.main };
    }
    return { manifest, files, spec };
  }
  // A main.lua that a bundler already produced runs as it is; otherwise the .lua files beside app.json are the
  // sources (main.lua + optional modules), bundled with kit.lua when the code uses kit.
  const main = existsSync(join(dir, 'main.lua')) ? await readFile(join(dir, 'main.lua'), 'utf8') : '';
  if (/^-- main\.lua: (generated|bundled)/.test(main)) return { manifest, source: main };
  const files = {};
  for (const f of await readdir(dir)) if (f.endsWith('.lua')) files[f] = await readFile(join(dir, f), 'utf8');
  const spec = existsSync(join(dir, 'bundle.json')) ? JSON.parse(await readFile(join(dir, 'bundle.json'), 'utf8')) : undefined;
  return { manifest, files, spec };
}

async function serveOne(sim, req) {
  if (req.op === 'info') return { version: sim.version, systemFont: sim.systemFont };
  const app = { manifest: req.manifest ?? {}, ...(typeof req.source === 'string' ? { source: req.source } : { files: req.files ?? {}, spec: req.spec }) };
  if (req.op === 'check') return sim.check(app);
  if (req.op === 'bundle') return sim.bundle(app);
  if (req.op !== 'run') throw new Error(`unknown op ${req.op}`);
  const res = { ok: true, boards: {} };
  for (const board of req.boards ?? ['s3', 'plus']) {
    const r = sim.run({ ...app, board, script: req.script ?? '', shots: req.shots ?? 'none', seed: req.seed, locale: req.locale,
                        data: req.data?.[board] });
    const failing = r.steps.find(s => s.error);
    const shots = [];
    if (req.out && r.shots.length) {
      const dest = join(req.out, board);
      await mkdir(dest, { recursive: true });
      for (const s of r.shots) {
        const file = join(dest, `${s.name}.png`);
        await writeFile(file, s.png);
        shots.push(file);
      }
    }
    const s = r.summary;
    res.boards[board] = {
      ok: r.ok, error: r.error && { ...r.error, source: failing?.error?.source, step: failing?.cmd },
      scriptErrors: s.scriptErrors ?? [], layout: s.layout, peaks: s.peaks, commits: s.commits, steps: r.steps.length,
      shots, data: r.data,
    };
    res.ok &&= r.ok;
  }
  return res;
}

function args(argv) {
  const pos = [], opt = {};
  for (let i = 0; i < argv.length; i++) {
    if (argv[i].startsWith('--')) {
      const k = argv[i].slice(2);
      opt[k] = argv[i + 1] && !argv[i + 1].startsWith('--') ? argv[++i] : true;
    } else pos.push(argv[i]);
  }
  return { pos, opt };
}

const { pos: [cmd, ...rest], opt } = args(process.argv.slice(2));
const sim = await loadLuaSim(opt['no-system-font'] ? { systemFont: false }
  : typeof opt['system-font'] === 'string' ? { systemFont: await readFile(opt['system-font']) } : {});
if (cmd !== 'serve' && cmd !== 'check' && !sim.systemFont) {
  console.error('luasim: no SD system font (--no-system-font, or not installed: app-sdk/tools/luasim/system_font.py); ' +
                'text the embedded base font lacks is blank, unlike on a device');
}
let failed = false;
if (cmd === 'check') {
  const app = await loadApp(rest[0]);
  const r = sim.check(app);
  if (opt.json) console.log(JSON.stringify(r, null, 2));
  else {
    for (const i of r.issues) console.log(`${i.level.toUpperCase().padEnd(7)} ${i.code} ${i.file ?? 'main.lua'}:${i.line ?? '-'} ${i.message}${i.hint ? `\n        → ${i.hint}` : ''}`);
    console.log(r.ok ? 'OK' : 'REJECTED', JSON.stringify(r.summary));
  }
  failed = !r.ok;
} else if (cmd === 'run') {
  const [dir, scriptFile, out] = rest;
  const app = await loadApp(dir);
  const script = await readFile(scriptFile, 'utf8');
  const boards = { both: ['s3', 'plus'], all: ['s3', 'plus', 'sf57'] }[opt.board] ?? [opt.board ?? 's3'];
  for (const board of boards) {
    const dest = join(out, board);
    await mkdir(dest, { recursive: true });
    // --data: the app's data folder (kv.txt) persists in OUT/<board>/data between runs (else every run is fresh)
    const dataDir = opt.data ? join(dest, 'data') : null;
    let data;
    if (dataDir && existsSync(join(dataDir, 'kv.txt'))) data = { 'kv.txt': await readFile(join(dataDir, 'kv.txt'), 'utf8') };
    const r = sim.run({ ...app, board, script, shots: opt.shots ?? 'named', locale: opt.locale, data,
                        seed: opt.seed ? Number(opt.seed) : undefined });
    if (dataDir) {
      await mkdir(dataDir, { recursive: true });
      for (const [name, content] of Object.entries(r.data ?? {})) await writeFile(join(dataDir, name), content);
    }
    for (const s of r.shots) await writeFile(join(dest, `${s.name}.png`), s.png);
    await writeFile(join(dest, 'result.json'), JSON.stringify({ summary: r.summary, steps: r.steps }, null, 1));
    console.log(opt.json ? JSON.stringify(r.summary) : `${board}: ${r.ok ? 'ok' : 'FAILED'} ${r.steps.length} steps, ${r.shots.length} PNG -> ${dest}` +
      (r.error ? `\n  ${r.error.kind}: ${r.error.message}` : ''));
    failed ||= !r.ok;
  }
} else if (cmd === 'bundle') {
  const app = await loadApp(rest[0]);
  const b = app.source ? { source: app.source, bytes: app.source.length, issues: [] } : sim.bundle(app);
  if (opt.out) await writeFile(opt.out, b.source);
  else process.stdout.write(b.source);
  for (const i of b.issues) console.error(`${i.level} ${i.code}: ${i.message}`);
  failed = b.issues.some(i => i.level === 'error');
} else if (cmd === 'serve') {
  for await (const line of createInterface({ input: process.stdin, crlfDelay: Infinity })) {
    if (!line.trim()) continue;
    let id = null, res;
    try {
      const req = JSON.parse(line);
      id = req.id ?? null;
      res = await serveOne(sim, req);
    } catch (e) {
      res = { fault: String(e?.message ?? e) };
    }
    process.stdout.write(JSON.stringify({ id, ...res }) + '\n');
  }
} else {
  console.error('usage: node cli.mjs check|run|bundle APP_DIR ... | serve (see the header of cli.mjs)');
  process.exit(2);
}
process.exit(failed ? 1 : 0);
