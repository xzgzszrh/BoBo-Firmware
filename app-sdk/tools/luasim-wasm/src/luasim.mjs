// luasim.mjs: the BoBo light-app (Lua, API 7) simulator and checker as one WebAssembly module, for Node (>= 18)
// and browsers. The module is the firmware's own code: lib/BoboLua (Lua 5.5.1 runtime and bindings),
// src/apps/lua/LuaGfxCanvas, lib/GfxRenderer and the embedded system font through FreeType, at each board's
// sizes, with the SD-card system font (BoBo 宋体, BoBoSerifSC-Regular.ttf) chained behind it as on every shipped
// device. Same inputs give the same frames on every machine. Reference: app-sdk/ai/README.md.
//
//   import { loadLuaSim } from './luasim.mjs';
//   const sim = await loadLuaSim();                     // Node: files next to this module; browser: same-origin URLs
//   sim.systemFont                                      // true when the SD system font is chained (see loadLuaSim)
//   sim.check({ files, manifest })                      // static check (milliseconds)
//   sim.bundle({ files })                               // src files + kit.lua -> one main.lua
//   sim.run({ files, manifest, board: 's3', script, shots: 'none' })   // headless run, optional PNGs
//   const s = sim.session({ board, files, manifest }); s.start(); s.cmd('tap 100 200'); s.rgba(); s.close();
import createLuaSimCore from './luasim-core.mjs';

export const VERSION = '1.3.0';
export const SYSTEM_FONT = 'BoBoSerifSC-Regular.ttf';
const isNode = typeof process !== 'undefined' && !!process.versions?.node && typeof window === 'undefined';

async function readAsset(name, given, url) {
  if (given) return given instanceof Uint8Array ? given : new Uint8Array(given);
  const where = url || new URL(`./${name}`, import.meta.url);
  if (isNode && (typeof where !== 'string' || !/^https?:/.test(where))) {
    const { readFile } = await import('node:fs/promises');
    return new Uint8Array(await readFile(where instanceof URL ? where : new URL(where, import.meta.url)));
  }
  const res = await fetch(where);
  if (!res.ok) throw new Error(`luasim: cannot load ${where} (${res.status})`);
  return new Uint8Array(await res.arrayBuffer());
}

const text = bytes => new TextDecoder().decode(bytes);

/**
 * The SD-card system font, or null. opts.systemFont: bytes, or false for a board without it (debugging only);
 * opts.systemFontUrl: where to fetch it. Otherwise, on Node: $BOBO_SYSTEM_FONT, then BoBoSerifSC-Regular.ttf next to
 * this module (app-sdk/tools/luasim/system_font.py installs it there); in a browser none (9.7 MB: pass the URL).
 */
async function systemFontBytes(opts) {
  if (opts.systemFont === false) return null;
  if (opts.systemFont || opts.systemFontUrl) return readAsset(SYSTEM_FONT, opts.systemFont, opts.systemFontUrl);
  if (!isNode) return null;
  const { existsSync } = await import('node:fs');
  const env = process.env.BOBO_SYSTEM_FONT;
  if (env) {
    if (!existsSync(env)) throw new Error(`luasim: BOBO_SYSTEM_FONT=${env} does not exist`);
    const { readFile } = await import('node:fs/promises');
    return new Uint8Array(await readFile(env));
  }
  const local = new URL(`./${SYSTEM_FONT}`, import.meta.url);
  return existsSync(local) ? readAsset(SYSTEM_FONT, null, local) : null;
}

/**
 * Loads the module once; reuse the returned object (instantiation is the expensive part, ~50-150 ms).
 * opts: { wasmBinary?, wasmUrl?, font?, fontUrl?, kit?, kitUrl?, systemFont? (bytes | false), systemFontUrl? }
 */
export async function loadLuaSim(opts = {}) {
  const [wasmBinary, font, kit, systemFont] = await Promise.all([
    readAsset('luasim-core.wasm', opts.wasmBinary, opts.wasmUrl),
    readAsset('BoBoSerifSC-Base.ttf', opts.font, opts.fontUrl),
    readAsset('kit.lua', opts.kit, opts.kitUrl),
    systemFontBytes(opts),
  ]);
  const M = await createLuaSimCore({ wasmBinary, print: () => {}, printErr: () => {} });
  return new LuaSim(M, font, text(kit), systemFont);
}

function cstr(M, s) {
  const n = M.lengthBytesUTF8(s) + 1;
  const p = M._malloc(n);
  M.stringToUTF8(s, p, n);
  return p;
}
function cbytes(M, bytes) {
  const p = M._malloc(bytes.length + 1);
  M.HEAPU8.set(bytes, p);
  M.HEAPU8[p + bytes.length] = 0;
  return p;
}
function withStrings(M, values, fn) {
  const ptrs = values.map(v => (v instanceof Uint8Array ? cbytes(M, v) : cstr(M, String(v ?? ''))));
  try { return fn(...ptrs); } finally { ptrs.forEach(p => M._free(p)); }
}
const json = (M, p) => JSON.parse(M.UTF8ToString(p));

function permissionsOf(manifest) {
  return (manifest?.permissions ?? []).map(p => (typeof p === 'string' ? p : p?.name)).filter(Boolean);
}

// ---------------------------------------------------------------- bundling
/**
 * files: { 'app.lua': '...', 'model.lua': '...' } (keys may carry a src/ prefix).
 * spec (optional, src/bundle.json): { modules: [[name, file], ...], main: 'ui.lua' }.
 * Without a spec: main = app.lua (the cloud's name), main.lua or ui.lua; every other .lua file is a module named
 * after the file;
 * kit.lua (the SDK's component library) is added as module `kit` when the code mentions `kit`.
 * Returns { source, bytes, map: [{file, from, to}] (1-based lines of the bundle), issues }.
 */
export const BUNDLE_HEADER = "-- main.lua: bundled from the app's Lua files (edit those, not this one).\n";

export function bundleFiles(files, spec, kitSource) {
  const norm = {};
  for (const [k, v] of Object.entries(files ?? {})) norm[k.replace(/^\.?\/?(src\/)?/, '')] = String(v).replace(/\r\n/g, '\n');
  kitSource = String(kitSource ?? '').replace(/\r\n/g, '\n');
  const issues = [];
  let modules, main;
  if (spec) {
    modules = spec.modules.map(([name, file]) => [name, String(file).replace(/^.*\//, '')]);
    main = spec.main;
  } else {
    main = ['app.lua', 'main.lua', 'ui.lua'].find(f => f in norm) ?? null;
    if (!main) return { source: '', bytes: 0, map: [], issues: [{ level: 'error', code: 'lua_missing', message: '没有 app.lua（或 main.lua / ui.lua）' }] };
    modules = Object.keys(norm).filter(f => f.endsWith('.lua') && f !== main && f !== 'kit.lua').sort()
      .map(f => [f.slice(0, -4).replace(/[^A-Za-z0-9_]/g, '_'), f]);
    const all = Object.values(norm).join('\n');
    if (/\bkit\b/.test(all) && !modules.some(([n]) => n === 'kit')) modules.unshift(['kit', 'kit.lua']);
  }
  const parts = [BUNDLE_HEADER];
  const map = [];
  let line = 2;
  const add = (file, body, header, footer) => {
    parts.push(header);
    line += header.split('\n').length - 1;
    const lines = body.split('\n').length;
    map.push({ file, from: line, to: line + lines - 1 });
    parts.push(body + footer);
    line += lines - 1 + footer.split('\n').length - 1;
  };
  for (const [name, file] of modules) {
    const body = file === 'kit.lua' && !(file in norm) ? kitSource : norm[file];
    if (body == null) { issues.push({ level: 'error', code: 'lua_missing', message: `模块 ${name} 的文件 ${file} 不存在`, file }); continue; }
    add(file, body.replace(/\s+$/, ''), `\n-- ==== ${file.replace(/^.*\//, '')} ====\nlocal ${name} = (function()\n`, '\nend)()\n');
  }
  add(main, norm[main] ?? '', `\n-- ==== ${main} ====\n`, '');
  const source = parts.join('');
  const bytes = new TextEncoder().encode(source).length;
  if (bytes > 65536) issues.push({ level: 'error', code: 'lua_invalid', message: `打包后的 main.lua 有 ${bytes} 字节，超过 65536` });
  return { source, bytes, map, issues };
}

function remap(issue, map) {
  if (!map || issue.line == null) return issue;
  const at = line => {
    const seg = map.find(s => line >= s.from && line <= s.to);
    return seg ? { file: seg.file, line: line - seg.from + 1 } : { file: 'main.lua', line };
  };
  const out = { ...issue, ...at(issue.line), bundleLine: issue.line };
  if (Array.isArray(issue.lines)) out.lines = issue.lines.map(at);
  // Lua's own messages point at other lines too ("')' expected (to close '(' at line 625)"): same mapping.
  if (typeof out.message === 'string') {
    out.message = out.message.replace(/\bat line (\d+)/g, (_, n) => {
      const p = at(Number(n));
      return `at line ${p.line}${p.file !== out.file ? ` of ${p.file}` : ''}`;
    });
  }
  return out;
}

// ---------------------------------------------------------------- simulator
export class LuaSim {
  constructor(M, font, kit, systemFont = null) {
    this.M = M;
    this.kit = kit;
    this.fontPtr = cbytes(M, font);
    this.fontBytes = font.length;
    this.version = VERSION;
    this.boards = json(M, M._ls_boards());
    // The SD system font stays in the module's memory for its whole life; every session chains it.
    this.systemFont = !!(systemFont && systemFont.length);
    if (this.systemFont) M._ls_set_system_font(cbytes(M, systemFont), systemFont.length);
  }

  /** Bundle helper (see bundleFiles). */
  bundle({ files, spec } = {}) {
    return bundleFiles(files, spec, this.kit);
  }

  _source({ source, files, spec }) {
    if (typeof source === 'string') return { source, map: null, issues: [] };
    const b = this.bundle({ files, spec });
    return { source: b.source, map: b.map, issues: b.issues };
  }

  /**
   * Static check. { source | files (+spec), manifest, api? (lua-api.json text) } ->
   * { ok, issues: [{level, code, message, line, file, hint}], summary }.
   * Issues inside kit.lua are dropped (the library is checked on its own).
   */
  check(input) {
    const { M } = this;
    const { source, map, issues: bundleIssues } = this._source(input);
    const bytes = new TextEncoder().encode(source);
    const report = withStrings(M, [bytes, JSON.stringify(input.manifest ?? {}), input.api ?? ''],
      (src, man, api) => json(M, M._ls_check(src, bytes.length, man, api)));
    report.issues = [...bundleIssues, ...report.issues.map(i => remap(i, map))].filter(i => i.file !== 'kit.lua');
    report.ok = !report.issues.some(i => i.level === 'error');
    return report;
  }

  /**
   * One interactive session. { board, source | files (+spec), manifest, locale, seed, data } -> Session.
   * data: the app's data folder ({ 'kv.txt': '...' }) to start from.
   */
  session({ board = 's3', manifest = {}, locale = 'zh_CN', seed = 0x5EED2026, data, ...input } = {}) {
    const { M } = this;
    const { source, map } = this._source(input);
    if ((manifest.api ?? 7) > 8) throw new Error(`luasim: unsupported manifest API ${manifest.api}`);
    const h = withStrings(M, [board, locale], (b, l) =>
      M._ls_new(b, this.fontPtr, this.fontBytes, l, Math.floor(seed / 2 ** 32) >>> 0, seed >>> 0));
    if (!h) throw new Error(`luasim: unknown board ${board} or the font did not load`);
    const bytes = new TextEncoder().encode(source);
    withStrings(M, [manifest.id ?? 'app', permissionsOf(manifest).join(','), bytes],
      (id, perms, src) => M._ls_set_app(h, id, perms, src, bytes.length, manifest.api ?? 7));
    const s = new Session(M, h, map);
    for (const [name, content] of Object.entries(data ?? {})) s.putFile(name, content);
    return s;
  }

  /**
   * Headless run: start, every script line, stop.
   * { board, source | files, manifest, script, shots: 'none' | 'named' | 'changed' | 'every', maxSteps }
   * -> { ok, board, w, h, steps, shots: [{name, step, png}], summary, error, errors }
   * 'none' renders no PNG at all (the cheap check before publishing); 'named' only `shot NAME` lines.
   */
  run({ script = '', shots = 'named', maxSteps = 1000, ...opts } = {}) {
    const s = this.session(opts);
    const steps = [], out = [];
    let lastSerial = 0;
    const take = (step, i) => {
      if (!step) return;
      steps.push(step);
      const serial = s.serial();
      const changed = serial !== lastSerial;
      lastSerial = serial;
      if (step.shot && shots !== 'none') out.push({ name: step.shot, step: i, png: s.png() });
      else if (shots === 'every' || (shots === 'changed' && changed)) out.push({ name: `step-${String(i).padStart(3, '0')}`, step: i, png: s.png() });
    };
    try {
      take(s.start(), 0);
      const lines = String(script).split(/\r?\n/);
      let i = 1;
      for (const line of lines) {
        if (i > maxSteps) break;
        const step = s.cmd(line);
        if (step) take(step, i++);
      }
      take(s.stop(), i);
      const summary = s.summary();
      const errors = summary.errors ?? [];
      // layout: kit's FIT / OFF / OVERLAP log texts (without the prefix), also at the top for callers that only
      // look at {ok, shots, error, layout}.
      return { ok: summary.ok, board: summary.board, w: summary.w, h: summary.h, steps, shots: out, summary,
               layout: summary.layout, error: errors[0] ?? null, errors, data: s.files() };
    } finally {
      s.close();
    }
  }
}

export class Session {
  constructor(M, h, map) {
    this.M = M;
    this.h = h;
    this.map = map;
  }
  _step(p) {
    const t = this.M.UTF8ToString(p);
    if (!t) return null;
    const step = JSON.parse(t);
    if (step.error && this.map) {
      const m = /^main\.lua:(\d+):/.exec(step.error.message);
      if (m) step.error.source = remap({ line: Number(m[1]) }, this.map);
    }
    return step;
  }
  start() { return this._step(this.M._ls_start(this.h)); }
  stop() { return this._step(this.M._ls_stop(this.h)); }
  /** One script line (app-sdk/ai/SCRIPT.md); null for blank / comment lines. */
  cmd(line) { return withStrings(this.M, [line], p => this._step(this.M._ls_command(this.h, p))); }
  summary() { return json(this.M, this.M._ls_summary(this.h)); }
  serial() { return this.M._ls_serial(this.h) >>> 0; }
  get width() { return this.M._ls_width(this.h); }
  get height() { return this.M._ls_height(this.h); }
  /** What the panel shows: { w, h, bits } (rows MSB first, bit 1 = ink). */
  frame() {
    const w = this.width, h = this.height, n = ((w + 7) >> 3) * h;
    const p = this.M._ls_frame(this.h);
    return { w, h, bits: this.M.HEAPU8.slice(p, p + n) };
  }
  /** RGBA pixels for a canvas (ImageData). */
  rgba(ink = [0, 0, 0], paper = [255, 255, 255]) {
    const { w, h, bits } = this.frame();
    const out = new Uint8ClampedArray(w * h * 4), rb = (w + 7) >> 3;
    for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
      const on = (bits[y * rb + (x >> 3)] >> (7 - (x & 7))) & 1;
      const c = on ? ink : paper, o = (y * w + x) * 4;
      out[o] = c[0]; out[o + 1] = c[1]; out[o + 2] = c[2]; out[o + 3] = 255;
    }
    return { w, h, data: out };
  }
  /** 1-bit PNG of what the panel shows. */
  png() {
    const { M } = this;
    const lenPtr = M._malloc(4);
    try {
      const p = M._ls_png(this.h, lenPtr);
      const n = M.getValue(lenPtr, 'i32');
      return M.HEAPU8.slice(p, p + n);
    } finally { M._free(lenPtr); }
  }
  files() { return json(this.M, this.M._ls_files(this.h)); }
  putFile(name, content) {
    const bytes = new TextEncoder().encode(String(content));
    withStrings(this.M, [name, bytes], (n, d) => this.M._ls_put_file(this.h, n, d, bytes.length));
  }
  close() {
    if (this.h) this.M._ls_free(this.h);
    this.h = 0;
  }
}
