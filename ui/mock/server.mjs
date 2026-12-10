// Dosyahan - mock backend for UI development and automated checks.
// Mirrors the JSON contract of the real PS5 payload (transfer.c / ntfs.c).
//   node mock/server.mjs            -> serves ../dist/index.html (or vite dev proxy via --dev)
//   PORT=6006 node mock/server.mjs
import http from 'node:http';
import { readFileSync, existsSync } from 'node:fs';
import { resolve, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const PORT = Number(process.env.PORT || 6006);
const DIST = resolve(here, '../dist/index.html');
const LAT = Number(process.env.MOCK_LATENCY || 35);

// ── deterministic helpers ──────────────────────────────────────────────────
let seed = 1337;
const rnd = () => ((seed = (seed * 1664525 + 1013904223) >>> 0) / 4294967296);
const pick = (a) => a[Math.floor(rnd() * a.length)];
const now = () => Math.floor(Date.now() / 1000);
const GB = 1024 ** 3, MB = 1024 ** 2, KB = 1024;

// ── virtual file systems ───────────────────────────────────────────────────
const mk = (name, dir, size = 0, extra = {}) => ({
  name, dir, size, mtime: now() - Math.floor(rnd() * 86400 * 200), mode: dir ? 0o777 : 0o666,
  children: dir ? new Map() : undefined, ...extra,
});
const add = (parent, node) => { parent.children.set(node.name, node); return node; };
const dirOf = (parent, name) => add(parent, mk(name, true));
const fileOf = (parent, name, size, extra) => add(parent, mk(name, false, size, extra));
const TEXTS = {
  'log.txt': () => Array.from({ length: 80 }, (_, i) => `${1792693000 + i * 7} pid=100 checkpoint=first-http-request transfer job end verb=copy rc=0 bytes=${(i + 3) * 1048576}`).join('\n'),
  'boot.log': () => '1792673173 payload=dosyahan mode=file-manager pid=100 tag=dosyahan-v1.0.0 entered main\n',
  'crash.log': () => '',
  'commandline.txt': () => '-level levels/i20_city/i20_city.level\r\n-lobby\r\n-language English\r\n-nodbgmsg\r\n',
  'readme.txt': () => 'Dosyahan demo file.\nEdit me and press Save.\n',
};

const root = mk('', true);
const data = dirOf(root, 'data');
const user = dirOf(root, 'user');
const mnt = dirOf(root, 'mnt');
dirOf(root, 'system'); dirOf(root, 'dev'); dirOf(root, 'tmp');

const hb = dirOf(data, 'homebrew');
const games = ['Marvel\'s Spider-Man 2', 'God of War Ragnarok', 'Astro Bot', 'Returnal', 'Gran Turismo 7', 'Ratchet & Clank', 'Horizon Forbidden West', 'Demon\'s Souls'];
games.forEach((g, i) => {
  fileOf(hb, `${g} [PPSA0${3000 + i * 17}].exfat`, (38 + i * 9) * GB);
});
['etaHEN.elf', 'ps5-dump-forge-0.3.1-ps5.elf', 'kstuff.elf', 'websrv.elf', 'blackbox.elf'].forEach((n) => fileOf(hb, n, (1 + rnd() * 40) * MB));
['Store-R2.pkg', 'PS4_NPXX51363_v1.00.pkg', 'UP0177-CUSA07023_SONICMANIA.pkg'].forEach((n) => fileOf(hb, n, (200 + rnd() * 1800) * MB));
fileOf(hb, 'spiderman2_tr.csv', 7161647);
fileOf(hb, 'Anonymous-Ceviri-Patch.rar', 410 * MB);
fileOf(hb, 'Backups.zip', 2.3 * GB);
fileOf(hb, 'Spiderman2.7z.001', 4 * GB);
const bf = dirOf(data, 'Dosyahan');
['log.txt', 'boot.log', 'crash.log', 'commandline.txt'].forEach((n) => fileOf(bf, n, TEXTS[n]().length));
const shots = dirOf(user, 'home');
const caps = dirOf(shots, 'screenshots');
for (let i = 0; i < 48; i++) fileOf(caps, `Spider-Man 2_20261022_${100000 + i * 137}.png`, (1.5 + rnd() * 4) * MB, { img: true });
fileOf(shots, 'readme.txt', 60);
const big = dirOf(data, 'big-folder');
for (let i = 0; i < 4200; i++) fileOf(big, `asset_${String(i).padStart(5, '0')}.${pick(['bin', 'png', 'txt', 'dat', 'pkg', 'zip'])}`, Math.floor(rnd() * 90 * MB));
dirOf(data, 'etaHEN'); dirOf(user, 'app');

// USB exFAT drive
const usb0 = dirOf(mnt, 'usb0');
const usbGames = dirOf(usb0, 'PS5');
dirOf(usbGames, 'Backups'); dirOf(usbGames, 'Updates');
fileOf(usbGames, 'Gran Turismo 7.pkg', 52 * GB);
fileOf(usb0, 'notes.txt', 1200);
const ext0 = dirOf(mnt, 'ext0');
fileOf(ext0, 'archive.7z', 3.2 * GB);

// NTFS volume
const ntfsRoot = mk('', true);
const ng = dirOf(ntfsRoot, 'Games');
const nps5 = dirOf(ng, 'PS5');
games.forEach((g, i) => { fileOf(nps5, `${g}.exfat`, (30 + i * 11) * GB); });
fileOf(nps5, 'Spider-Man 2 Türkçe yama.zip', 74 * MB);
const nmovies = dirOf(ntfsRoot, 'Filmler');
['Interstellar (2014).mkv', 'Dune Part Two.mkv', 'Spider-Verse.mkv'].forEach((n) => fileOf(nmovies, n, (8 + rnd() * 20) * GB));
const ndocs = dirOf(ntfsRoot, 'Belgeler');
fileOf(ndocs, 'liste.txt', 4096);
const nbk = dirOf(ntfsRoot, 'Yedek');
for (let i = 0; i < 22000; i++) fileOf(nbk, `foto_${String(i).padStart(6, '0')}.jpg`, Math.floor(2 * MB + rnd() * 6 * MB));
fileOf(ntfsRoot, 'hello world.txt', 6);
const ntfsVols = [{ vol: 0, dev: '/dev/da0', label: 'SEAGATE 4TB', totalBytes: 2000398934016, freeBytes: 1200000000000, clusterSize: 4096, dirty: false, writable: true, openRw: true, reason: 'ok', root: ntfsRoot }];

function resolvePath(fsRoot, path) {
  const parts = path.split('/').filter(Boolean);
  let cur = fsRoot;
  for (const p of parts) {
    if (!cur.dir) return null;
    cur = cur.children.get(p);
    if (!cur) return null;
  }
  return cur;
}
const splitParent = (path) => {
  const i = path.lastIndexOf('/');
  return [path.slice(0, i) || '/', path.slice(i + 1)];
};
const cleanPath = (p) => '/' + p.split('/').filter(Boolean).join('/');

// ── response helpers ───────────────────────────────────────────────────────
const json = (res, obj, status = 200) => {
  const b = Buffer.from(JSON.stringify(obj));
  res.writeHead(status, { 'Content-Type': 'application/json', 'Content-Length': b.length, 'Cache-Control': 'no-store' });
  res.end(b);
};
const err = (res, status, message) => json(res, { ok: false, error: message }, status);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
async function body(req, limit = 1 << 20) {
  const chunks = []; let n = 0;
  for await (const c of req) { n += c.length; if (n <= limit) chunks.push(c); }
  return Buffer.concat(chunks);
}
const form = async (req) => {
  const b = (await body(req)).toString('utf8');
  const out = new URLSearchParams(b);
  return out;
};

// ── job simulation (fs copy/move) ──────────────────────────────────────────
const job = { busy: false, cancelling: false, verb: '', current: '', error: '', source: '', destination: '', totalBytes: 0, copiedBytes: 0, totalFiles: 0, doneFiles: 0, failedFiles: 0, startedAt: 0, endedAt: 0, speed: 0 };
let jobTimer = null;
function sizeOfNode(n) {
  if (!n.dir) return [n.size, 1];
  let s = 0, f = 0;
  for (const c of n.children.values()) { const [a, b] = sizeOfNode(c); s += a; f += b; }
  return [s, f];
}
function startJob(verb, src, dst, overwrite, fsRoot, applyFn) {
  const [sdir, sname] = splitParent(src);
  const node = resolvePath(fsRoot, src);
  if (!node) return [404, 'source not found'];
  const parent = resolvePath(fsRoot, dst);
  if (!parent || !parent.dir) return [404, 'destination not found'];
  if (job.busy) return [409, 'job already running'];
  if (parent.children.has(node.name) && !overwrite) return [409, 'destination already exists'];
  const [total, files] = sizeOfNode(node);
  Object.assign(job, { busy: true, cancelling: false, verb, current: node.name, error: '', source: src, destination: dst, totalBytes: total, copiedBytes: 0, totalFiles: files, doneFiles: 0, failedFiles: 0, startedAt: Date.now(), endedAt: 0, speed: 0 });
  const speed = verb === 'move' ? 4e9 : 230 * MB;
  let last = Date.now();
  clearInterval(jobTimer);
  jobTimer = setInterval(() => {
    const t = Date.now(); const dt = (t - last) / 1000; last = t;
    const inst = speed * (0.75 + Math.sin(t / 700) * 0.2 + rnd() * 0.1);
    job.speed = inst;
    job.copiedBytes = Math.min(job.totalBytes, job.copiedBytes + inst * dt);
    job.doneFiles = Math.floor(job.totalFiles * (job.copiedBytes / Math.max(1, job.totalBytes)));
    if (job.cancelling) { finish('cancelled'); return; }
    if (job.copiedBytes >= job.totalBytes) finish('');
  }, 120);
  function finish(e) {
    clearInterval(jobTimer);
    job.busy = false; job.cancelling = false; job.endedAt = Date.now(); job.error = e; job.speed = 0;
    if (!e) applyFn(node, parent);
  }
  return [200];
}
const jobJson = () => {
  const el = (job.busy ? Date.now() : job.endedAt || Date.now()) - (job.startedAt || Date.now());
  const speed = job.busy ? job.speed : 0;
  const eta = speed > 0 ? Math.round((job.totalBytes - job.copiedBytes) / speed) : 0;
  return {
    ok: true, busy: job.busy, cancelling: job.cancelling, verb: job.verb, current: job.current, error: job.error,
    source: job.source, destination: job.destination, totalBytes: Math.round(job.totalBytes), copiedBytes: Math.round(job.copiedBytes),
    totalFiles: job.totalFiles, doneFiles: job.doneFiles, failedFiles: job.failedFiles, startedAt: Math.floor(job.startedAt / 1000),
    endedAt: Math.floor(job.endedAt / 1000), elapsedSeconds: Math.floor(el / 1000), elapsedMs: el, bytesRead: Math.round(job.copiedBytes),
    bytesWritten: Math.round(job.copiedBytes), speedBytesPerSec: Math.round(speed), averageMBps: +(job.copiedBytes / Math.max(1, el) / 1048.576).toFixed(2), etaSeconds: eta,
  };
};

// ── NTFS copy simulation ───────────────────────────────────────────────────
const nprog = { active: 0, scanning: 0, file_done: 0, file_total: 0, total_done: 0, total_all: 0, files: 0, total_files: 0, name: '', result_failed: 0, result_copied: 0, skipped: 0, canceled: 0, error: '' };
let ntimer = null;
function startNtfsCopy(node, dstFs, dstParent, overwrite) {
  if (nprog.active) return [503, 'copy in progress'];
  if (dstParent.children.has(node.name) && !overwrite && !node.dir) return [409, 'destination already exists'];
  Object.assign(nprog, { active: 1, scanning: 1, file_done: 0, file_total: 0, total_done: 0, total_all: 0, files: 0, total_files: 0, name: node.name, result_failed: 0, result_copied: 0, skipped: 0, canceled: 0, error: '' });
  const [total, files] = sizeOfNode(node);
  let phase = 0; const t0 = Date.now(); let last = t0;
  clearInterval(ntimer);
  ntimer = setInterval(() => {
    const t = Date.now(); const dt = (t - last) / 1000; last = t;
    if (phase === 0) {
      nprog.total_files = Math.min(files, Math.floor((t - t0) / 40));
      if (t - t0 > 900) { phase = 1; nprog.scanning = 0; nprog.total_all = total; nprog.total_files = files; }
      return;
    }
    const inst = 95 * MB * (0.8 + Math.sin(t / 500) * 0.15 + rnd() * 0.1);
    nprog.total_done = Math.min(total, nprog.total_done + inst * dt);
    nprog.files = Math.floor(files * nprog.total_done / Math.max(1, total));
    nprog.file_total = Math.min(total, 8 * GB);
    nprog.file_done = nprog.total_done % nprog.file_total;
    nprog.result_copied = nprog.files;
    if (nprog.canceled) { nprog.active = 0; nprog.error = 'canceled'; clearInterval(ntimer); return; }
    if (nprog.total_done >= total) { nprog.active = 0; nprog.result_copied = files; clearInterval(ntimer); }
  }, 120);
  return [200];
}

// ── uploads / downloads / pkg / archive state ──────────────────────────────
const pkg = { state: 'idle', busy: false, message: '', percent: 0, packageCount: 0, submitted: 0 };
const arch = { state: 'idle', percent: 0, message: '', src: '', dst: '' };
let searchIdx = { running: false, indexed: 4812, builtAt: now() - 3600 };
const downloads = new Map();
let shortcuts = [{ label: 'Spider-Man dumps', path: '/data/homebrew' }];

// ── places ─────────────────────────────────────────────────────────────────
const place = (label, path, kind, total, used, extra = {}) => ({
  label, path, kind, custom: false, mounted: true, dev: 1, statvfs: true,
  totalBytes: total, freeBytes: total - used, availableBytes: total - used, reservedBytes: 0, usedBytes: used,
  usedPercent: +(used / total * 100).toFixed(2), usableTotalBytes: total, usableUsedBytes: used, usableUsedPercent: +(used / total * 100).toFixed(2), writable: null, ...extra,
});
const placesJson = () => ({
  ok: true,
  places: [
    place('Root', '/', 'root', 0, 0, { statvfs: false }),
    place('Homebrew', '/data/homebrew', 'homebrew', 825 * GB, 512 * GB),
    place('Mounts', '/mnt', 'mounts', 0, 0, { statvfs: false }),
    place('User', '/user', 'user', 825 * GB, 512 * GB),
    place('Data', '/data', 'internal', 825 * GB, 512 * GB),
    place('usb0', '/mnt/usb0', 'usb', 1000 * GB, 640 * GB),
    ...shortcuts.map((s) => ({ ...place(s.label, s.path, 'custom', 0, 0, { statvfs: false }), custom: true })),
  ],
  mounts: [place('usb0', '/mnt/usb0', 'usb', 1000 * GB, 640 * GB), place('ext0', '/mnt/ext0', 'ext', 2000 * GB, 1200 * GB)],
});

// ── raw file content ───────────────────────────────────────────────────────
function rawFile(res, path, node, query) {
  const name = node.name;
  if (node.img || /\.(png|jpe?g|gif|webp|svg|bmp)$/i.test(name)) {
    const h = [...name].reduce((a, c) => (a * 31 + c.charCodeAt(0)) % 360, 7);
    const svg = `<svg xmlns="http://www.w3.org/2000/svg" width="640" height="360" viewBox="0 0 640 360"><defs><linearGradient id="g" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="hsl(${h},80%,55%)"/><stop offset="1" stop-color="hsl(${(h + 70) % 360},80%,35%)"/></linearGradient></defs><rect width="640" height="360" fill="url(#g)"/><circle cx="${100 + h}" cy="140" r="70" fill="rgba(255,255,255,.18)"/><text x="24" y="330" font-family="sans-serif" font-size="20" fill="rgba(255,255,255,.8)">${name.replace(/[<&>]/g, '')}</text></svg>`;
    res.writeHead(200, { 'Content-Type': 'image/svg+xml', 'Cache-Control': 'no-store' });
    return res.end(svg);
  }
  const t = TEXTS[name] ? TEXTS[name]() : (/\.(txt|csv|log|json|ini|md|cfg|js|html)$/i.test(name) ? `Demo content of ${name}\n` + 'lorem ipsum dolor sit amet\n'.repeat(40) : null);
  if (t != null) {
    const tail = Number(query.get('tail') || 0);
    res.writeHead(200, { 'Content-Type': 'text/plain; charset=utf-8', 'Cache-Control': 'no-store' });
    return res.end(tail ? t.slice(-tail) : t);
  }
  res.writeHead(200, { 'Content-Type': 'application/octet-stream' });
  res.end(Buffer.alloc(1024, 7));
}

// ── router ─────────────────────────────────────────────────────────────────
const server = http.createServer(async (req, res) => {
  const url = new URL(req.url, 'http://x');
  const p = decodeURIComponent(url.pathname);
  const q = url.searchParams;
  await sleep(LAT * (0.4 + Math.random()));
  try {
    if (req.method === 'GET' && (p === '/' || p === '/index.html' || p === '/files')) {
      if (!existsSync(DIST)) { res.writeHead(404); return res.end('run `npm run build` first'); }
      res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8', 'Cache-Control': 'no-store' });
      return res.end(readFileSync(DIST));
    }
    if (p === '/api/status' || p === '/api/version') {
      return json(res, { ok: true, name: 'Dosyahan', tag: 'dosyahan-v1.0.0', version: 'v1.0.0', mode: 'file-manager', pid: 100, now: now(), services: ['web', 'file-manager', 'archive', 'tile-installer', 'pkg-installer'], diagReadOnly: true, allInOne: true, launcherCompiled: true, launcherDisabled: false, tileBusy: false, pkgBusy: pkg.busy, fileJobBusy: job.busy, port: PORT });
    }
    if (p === '/api/diag') return json(res, { ok: true, fw: '13.60', uptime: 12345, notes: 'mock' });
    if (p === '/api/control/shutdown') return json(res, { ok: true, shutdown: true });

    // raw files
    if (p.startsWith('/fs/') || p === '/fs') {
      const path = cleanPath(p.slice(3));
      const node = resolvePath(root, path);
      if (!node) return err(res, 404, 'not found');
      if (node.dir) return err(res, 400, 'directory');
      return rawFile(res, path, node, q);
    }

    // ── fs api ──
    if (p === '/api/fs/places' || p === '/api/fs/usb') return json(res, placesJson());
    if (p === '/api/fs/list') {
      const path = cleanPath(q.get('path') || '/');
      const n = resolvePath(root, path);
      if (!n || !n.dir) return err(res, 404, 'No such file or directory');
      const fast = (q.get('fast') || '0') !== '0';
      const entries = [...n.children.values()].map((c) => ({ name: c.name, dir: c.dir, mode: c.mode, ...(fast ? {} : { size: Math.round(c.size), mtime: c.mtime }) }));
      return json(res, { ok: true, path, fast, entries });
    }
    if (p === '/api/fs/stat') {
      const path = cleanPath(q.get('path') || '/'); const n = resolvePath(root, path);
      if (!n) return err(res, 404, 'No such file or directory');
      const pl = path.startsWith('/mnt/usb0') ? place('', '', '', 1000 * GB, 640 * GB) : place('', '', '', 825 * GB, 512 * GB);
      return json(res, { ok: true, path, dir: n.dir, mode: n.mode, size: Math.round(n.size), mtime: n.mtime, dev: 1, statvfs: true, ...pick2(pl) });
    }
    if (p === '/api/fs/du') {
      const path = cleanPath(q.get('path') || '/'); const n = resolvePath(root, path);
      if (!n) return err(res, 404, 'not found');
      const [s, f] = sizeOfNode(n);
      return json(res, { ok: true, path, size: Math.round(s), entries: n.dir ? n.children.size : 1, files: f, dirs: n.dir ? 1 : 0, truncated: false });
    }
    if (p === '/api/fs/mkdir') {
      const path = cleanPath(q.get('path') || ''); const [par, name] = splitParent(path); const n = resolvePath(root, par);
      if (!n || !n.dir) return err(res, 404, 'parent not found');
      if (n.children.has(name)) return err(res, 409, 'destination already exists');
      dirOf(n, name); return json(res, { ok: true, path });
    }
    if (p === '/api/fs/rename') {
      const src = cleanPath(q.get('src') || ''); const dst = cleanPath(q.get('dst') || '');
      const [sp, sn] = splitParent(src); const [dp, dn] = splitParent(dst);
      const a = resolvePath(root, sp); const b = resolvePath(root, dp);
      if (!a || !b || !a.children.has(sn)) return err(res, 404, 'not found');
      if (b.children.has(dn)) return err(res, 409, 'destination already exists');
      const node = a.children.get(sn); a.children.delete(sn); node.name = dn; b.children.set(dn, node);
      return json(res, { ok: true, src, dst });
    }
    if (p === '/api/fs/delete') {
      const f = req.method === 'POST' ? await form(req) : q; const path = cleanPath(f.get('path') || '');
      const [par, name] = splitParent(path); const n = resolvePath(root, par);
      if (!n || !n.children.has(name)) return err(res, 404, 'not found');
      n.children.delete(name); return json(res, { ok: true });
    }
    if (p === '/api/fs/copy' || p === '/api/fs/move') {
      const f = await form(req); const verb = p.endsWith('move') ? 'move' : 'copy';
      const [st, msg] = startJob(verb, cleanPath(f.get('src') || ''), cleanPath(f.get('dst') || ''), f.get('overwrite') === '1', root, (node, parent) => {
        const copy = structuredCloneNode(node);
        if (verb === 'move') { const [sp, sn] = splitParent(job.source); resolvePath(root, sp).children.delete(sn); }
        parent.children.set(copy.name, copy);
      });
      return st === 200 ? json(res, { ok: true, started: true, verb }) : err(res, st, msg);
    }
    if (p === '/api/fs/job/status') return json(res, jobJson());
    if (p === '/api/fs/job/cancel') { if (job.busy) job.cancelling = true; return json(res, { ok: true }); }
    if (p === '/api/fs/transfer/stats') return json(res, { ok: true, bufferSize: 2097152, lastUpload: { path: '', bytes: 0, elapsedMs: 0, averageMBps: 0 }, lastDownload: { path: '', bytes: 0, elapsedMs: 0, averageMBps: 0 } });
    if (p === '/api/fs/download/prepare') {
      const f = await form(req); const paths = f.getAll('path'); const id = Math.random().toString(36).slice(2, 10);
      downloads.set(id, paths); return json(res, { ok: true, id, count: paths.length });
    }
    if (p === '/api/fs/download') {
      res.writeHead(200, { 'Content-Type': 'application/octet-stream', 'Content-Disposition': 'attachment; filename="download.bin"' });
      return res.end(Buffer.alloc(2048, 1));
    }
    if (p === '/api/fs/text') {
      const path = cleanPath(q.get('path') || ''); const n = resolvePath(root, path);
      if (!n || n.dir) return err(res, 404, 'not found');
      const t = TEXTS[n.name] ? TEXTS[n.name]() : `Demo content of ${n.name}\n`.repeat(3);
      return json(res, { ok: true, version: 'v' + (n.v || 1), size: t.length, text: t });
    }
    if (p === '/api/fs/text/save') {
      const path = cleanPath(q.get('path') || ''); const n = resolvePath(root, path);
      const b = (await body(req, 8 << 20)).toString('utf8');
      if (!n) return err(res, 404, 'not found');
      TEXTS[n.name] = () => b; n.v = (n.v || 1) + 1; n.size = b.length;
      return json(res, { ok: true, version: 'v' + n.v });
    }
    if (p === '/api/fs/text/create') {
      const f = await form(req); const path = cleanPath(f.get('path') || '/'); const n = resolvePath(root, path);
      const name = f.get('name'); if (!n || !n.dir) return err(res, 404, 'not found');
      if (n.children.has(name)) return err(res, 409, 'destination already exists');
      fileOf(n, name, 0); return json(res, { ok: true, path: cleanPath(path + '/' + name) });
    }
    if (p === '/api/fs/upload') {
      const path = cleanPath(q.get('path') || '/'); const fname = q.get('filename') || 'upload.bin'; const rel = q.get('relpath') || '';
      let n = resolvePath(root, path); if (!n || !n.dir) { await body(req, 0); return err(res, 404, 'not found'); }
      for (const part of rel.split('/').filter(Boolean)) { n = n.children.get(part) || dirOf(n, part); }
      let total = 0; for await (const c of req) total += c.length;
      const old = n.children.get(fname); if (old) old.size = total; else fileOf(n, fname, total);
      return json(res, { ok: true, path: cleanPath(`${path}/${rel}/${fname}`), bytes: total });
    }
    if (p === '/api/fs/chmod') return json(res, { ok: true, path_ok: true, mode: 777, mode_bits: 511 });
    if (p === '/api/fs/launch') return json(res, { ok: true, port: 9021 });
    if (p === '/api/fs/shortcut/add') { shortcuts.push({ label: q.get('label') || 'Shortcut', path: q.get('path') }); return json(res, { ok: true }); }
    if (p === '/api/fs/shortcut/delete') { shortcuts = shortcuts.filter((s) => s.path !== q.get('path')); return json(res, { ok: true }); }
    if (p === '/api/fs/shortcut/rename') { const s = shortcuts.find((x) => x.path === q.get('path')); if (s) s.label = q.get('label'); return json(res, { ok: true }); }

    // archive / pkg
    if (p === '/api/fs/archive/support') return json(res, { ok: true, worker: 'dosyahan-integrated-archive', supported: ['rar', '7z', '7z.001', 'zip'], allowedRoots: ['/data', '/mnt/usb0-7', '/mnt/ext0-7'] });
    if (p === '/api/fs/archive/prepare') {
      const f = await form(req); Object.assign(arch, { state: 'running', percent: 0, src: f.get('src'), dst: f.get('dst'), message: 'Extracting' });
      const iv = setInterval(() => { arch.percent += 4 + rnd() * 6; if (arch.percent >= 100) { arch.percent = 100; arch.state = 'done'; clearInterval(iv); } }, 300);
      return json(res, { ok: true, state: 'prepared' });
    }
    if (p === '/api/fs/archive/status') return json(res, { ok: true, worker: 'dosyahan-integrated-archive', state: arch.state, percent: Math.round(arch.percent), src: arch.src, dst: arch.dst, message: arch.message, effectiveThreads: 4, speedMBps: 160, files: 1200, doneFiles: Math.round(arch.percent * 12), totalBytes: 3 * GB, doneBytes: Math.round(3 * GB * arch.percent / 100) });
    if (p === '/api/fs/pkg/install') {
      const f = await form(req); const paths = f.getAll('path');
      Object.assign(pkg, { state: 'submitting', busy: true, percent: 0, packageCount: paths.length, submitted: 0, message: 'Submitting' });
      const iv = setInterval(() => { pkg.percent += 12; pkg.submitted = Math.min(pkg.packageCount, Math.floor(pkg.percent / (100 / pkg.packageCount))); if (pkg.percent >= 100) { pkg.state = 'done'; pkg.busy = false; pkg.message = 'Submitted to the PS5 installer'; clearInterval(iv); } }, 400);
      return json(res, { ok: true });
    }
    if (p === '/api/fs/pkg/status') return json(res, { ok: true, state: pkg.state, busy: pkg.busy, message: pkg.message, packageCount: pkg.packageCount, submitted: pkg.submitted, failed: 0, percent: Math.min(100, pkg.percent), result: 0, resultHex: '0x00000000' });

    // search
    if (p === '/api/fs/search/status') return json(res, { ok: true, running: searchIdx.running, cancelling: false, indexed: searchIdx.indexed, stale: false, truncated: false, root: 'all', current: '', error: '', entries: searchIdx.indexed, files: searchIdx.indexed - 400, dirs: 400, builtAt: searchIdx.builtAt, elapsedMs: 8400 });
    if (p === '/api/fs/search/rebuild') { searchIdx.running = true; setTimeout(() => { searchIdx.running = false; searchIdx.builtAt = now(); }, 2500); return json(res, { ok: true, running: true, root: 'all' }); }
    if (p === '/api/fs/search/cancel') { searchIdx.running = false; return json(res, { ok: true, running: false }); }
    if (p === '/api/fs/search') {
      const needle = (q.get('q') || '').toLowerCase().split(/\s+/).filter(Boolean); const out = []; const t0 = Date.now();
      (function walk(n, path) { if (out.length >= 500) return; for (const c of n.children.values()) { const cp = path === '/' ? '/' + c.name : path + '/' + c.name; if (needle.every((w) => cp.toLowerCase().includes(w))) out.push({ path: cp, name: c.name, dir: c.dir, size: Math.round(c.size), mtime: c.mtime }); if (c.dir) walk(c, cp); } })(root, '/');
      return json(res, { ok: true, query: q.get('q'), root: 'all', indexedRoot: 'all', scope: 'path', stale: false, indexTruncated: false, offset: 0, limit: 500, results: out.slice(0, 500), scanned: 9999, matched: out.length, returned: Math.min(500, out.length), matchedExact: true, hasMore: out.length > 500, elapsedMs: Date.now() - t0 });
    }

    // ── ntfs api ──
    if (p === '/api/ntfs/volumes') return json(res, { volumes: ntfsVols.map(({ root: _r, ...v }) => v) });
  if (p === '/api/ntfs/eject') { const v = ntfsVols[Number(q.get('vol'))]; if (!v) return err(res, 404, 'volume not found'); ntfsVols.splice(Number(q.get('vol')), 1); return json(res, { ok: true, ejected: true, safe: true, dev: v.dev, label: v.label }); }
    if (p === '/api/ntfs/ls') {
      const v = ntfsVols[Number(q.get('vol'))]; if (!v) return err(res, 404, 'volume not found');
      const path = cleanPath(q.get('path') || '/'); const n = resolvePath(v.root, path);
      if (!n || !n.dir) return err(res, 404, 'not found');
      const entries = [...n.children.values()].map((c) => ({ name: c.name, size: Math.round(c.size), dir: c.dir, mtime: c.mtime })).sort((a, b) => (b.dir - a.dir) || a.name.localeCompare(b.name));
      return json(res, { vol: v.vol, path, dev: v.dev, entries });
    }
    if (p === '/api/ntfs/dl') { res.writeHead(200, { 'Content-Type': 'application/octet-stream' }); return res.end(Buffer.alloc(1024, 3)); }
    if (p === '/api/ntfs/progress') return json(res, { ...nprog, file_done: Math.round(nprog.file_done), file_total: Math.round(nprog.file_total), total_done: Math.round(nprog.total_done), total_all: Math.round(nprog.total_all) });
    if (p === '/api/ntfs/cancel') { if (nprog.active) nprog.canceled = 1; return json(res, { ok: true, canceling: !!nprog.active }); }
    if (p === '/api/ntfs/copyto') {
      const b = JSON.parse((await body(req)).toString('utf8'));
      const v = ntfsVols[b.vol]; const node = v && resolvePath(v.root, cleanPath(b.src)); const dst = resolvePath(root, cleanPath(b.dst));
      if (!node) return err(res, 404, 'not found'); if (!dst || !dst.dir) return err(res, 404, 'not found');
      const [st, msg] = startNtfsCopy(node, root, dst, !!b.overwrite);
      return st === 200 ? json(res, { started: true }) : err(res, st, msg);
    }
    if (p === '/api/ntfs/install') return json(res, { ok: true, msg: 'Install submitted', result: 0 });
    if (p === '/api/ntfs/debug') return json(res, { volumes: ntfsVols.map((v) => ({ vol: v.vol, dev: v.dev, dead: 0, refs: 0, clus: v.clusterSize, rec: 1024, sector: 512, dirty: 0, totalBytes: v.totalBytes })), devnodes: [{ dev: '/dev/da0', probed: true, read: 512, errno: 0, ntfs: true }, { dev: '/dev/da1', probed: true, read: 512, errno: 0, ntfs: false }, { dev: '/dev/cd0', probed: false, read: -1, errno: 0, ntfs: false }] });

    return err(res, 404, 'not found: ' + p);
  } catch (e) {
    console.error(e);
    return err(res, 500, String(e && e.message || e));
  }
});

function structuredCloneNode(n) {
  const c = { ...n, children: n.dir ? new Map() : undefined };
  if (n.dir) for (const [k, v] of n.children) c.children.set(k, structuredCloneNode(v));
  return c;
}
function pick2(pl) {
  const { totalBytes, freeBytes, availableBytes, reservedBytes, usedBytes, usedPercent, usableTotalBytes, usableUsedBytes, usableUsedPercent } = pl;
  return { totalBytes, freeBytes, availableBytes, reservedBytes, usedBytes, usedPercent, usableTotalBytes, usableUsedBytes, usableUsedPercent };
}

server.listen(PORT, () => console.log(`Dosyahan mock backend on http://localhost:${PORT}  (latency ~${LAT}ms)`));
