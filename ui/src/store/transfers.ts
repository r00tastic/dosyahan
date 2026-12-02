// Unified task engine: file copy/move (PS5 + NTFS), uploads, extraction, PKG installs, deletes.
// Every long-running operation shows up as a Task with live speed/ETA and a sparkline.
import { create } from 'zustand';
import type { Entry, Task, TaskKind } from '../api/types';
import {
  ApiError, cancelArchive, cancelFsJob, getArchiveStatus, getDu, getFsJob, getPkgStatus,
  installPkgs, ntfsCancel, ntfsCopyFrom, ntfsCopyTo, ntfsProgress, prepareExtract, removePath, startFsJob,
  uploadFile,
} from '../api/client';
import { uid } from '../lib/format';
import { baseName, joinPath, splitNtfs } from '../lib/paths';
import { ntfsWriteBlockReason } from '../lib/ntfs';
import { conflictDialog, toast } from './ui';
import { tr } from './settings';
import { usePanes } from './panes';

interface TransfersState {
  tasks: Task[];
  add: (t: Task) => void;
  patch: (id: string, p: Partial<Task>) => void;
  clearFinished: () => void;
  remove: (id: string) => void;
}

const MAX_TASKS = 30;

export const useTransfers = create<TransfersState>((set, get) => ({
  tasks: [],
  add: (t) => set({ tasks: [t, ...get().tasks].slice(0, MAX_TASKS) }),
  patch: (id, p) => set({ tasks: get().tasks.map((t) => (t.id === id ? { ...t, ...p } : t)) }),
  clearFinished: () => set({ tasks: get().tasks.filter((t) => t.state === 'running' || t.state === 'queued') }),
  remove: (id) => set({ tasks: get().tasks.filter((t) => t.id !== id) }),
}));

const T = () => useTransfers.getState();
const sleep = (ms: number) => new Promise<void>((r) => setTimeout(r, ms));

// ── per-task control state ──────────────────────────────────────────────────
interface Control {
  canceled: boolean;
  cancel: () => void;
}
const controls = new Map<string, Control>();

function newTask(kind: TaskKind, title: string, subtitle: string, cancelable = true): Task {
  const t: Task = {
    id: uid(), kind, title, subtitle, state: 'running', done: 0, total: 0, speed: 0, eta: 0,
    samples: [], startedAt: Date.now(), cancelable, indeterminate: true,
  };
  T().add(t);
  return t;
}

function sample(task: Task, speed: number): Partial<Task> {
  const cur = T().tasks.find((x) => x.id === task.id);
  const samples = [...(cur ? cur.samples : []), Math.max(0, speed)].slice(-90);
  return { samples, speed };
}

function finish(id: string, state: 'done' | 'error' | 'canceled', error?: string) {
  T().patch(id, { state, error, endedAt: Date.now(), speed: 0, eta: 0, indeterminate: false, cancelable: false });
  controls.delete(id);
}

export function cancelTask(id: string) {
  const c = controls.get(id);
  if (c) { c.canceled = true; c.cancel(); }
}

// ── FS job helpers ──────────────────────────────────────────────────────────
async function waitFsJob(prevStartedAt: number, onTick: (s: Awaited<ReturnType<typeof getFsJob>>) => void, ctl: Control): Promise<{ error: string }> {
  const t0 = Date.now();
  let seen = false;
  let failures = 0;
  for (;;) {
    await sleep(seen ? 320 : 150);
    let s;
    try { s = await getFsJob(); failures = 0; } catch { if (++failures > 12) throw new ApiError('network'); continue; }
    if (s.busy || s.startedAt !== prevStartedAt) seen = true;
    if (s.busy) onTick(s);
    if (seen && !s.busy) return { error: s.error || '' };
    if (!seen && Date.now() - t0 > 4000) return { error: '' };
    if (ctl.canceled && !s.busy) return { error: 'cancelled' };
  }
}

async function waitNtfs(onTick: (p: Awaited<ReturnType<typeof ntfsProgress>>) => void, ctl: Control): Promise<{ failed: number; error: string; canceled: boolean; copied: number }> {
  const t0 = Date.now();
  let seen = false;
  let failures = 0;
  for (;;) {
    await sleep(seen ? 350 : 200);
    let p;
    try { p = await ntfsProgress(); failures = 0; } catch { if (++failures > 12) throw new ApiError('network'); continue; }
    if (p.active) { seen = true; onTick(p); }
    if (seen && !p.active) return { failed: p.result_failed, error: p.error, canceled: !!p.canceled, copied: p.result_copied };
    if (!seen && Date.now() - t0 > 4000) return { failed: p.result_failed, error: p.error, canceled: !!p.canceled, copied: p.result_copied };
    void ctl;
  }
}

// ── copy / move ─────────────────────────────────────────────────────────────
export async function copyMove(verb: 'copy' | 'move', entries: Entry[], dstDir: string): Promise<boolean> {
  if (!entries.length) return false;
  const dstNtfs = splitNtfs(dstDir);
  if (dstNtfs) {
    const blocked = ntfsWriteBlockReason(dstDir);
    if (blocked) {
      toast('err', blocked);
      return false;
    }
  }
  const hasNtfs = entries.some((e) => e.ntfs) || !!dstNtfs;
  const title = entries.length === 1 ? entries[0].name : tr(`${entries.length} öğe`, `${entries.length} items`);
  const task = newTask(hasNtfs ? 'ntfs' : verb, title, tr('Hazırlanıyor…', 'Preparing…'));
  const ctl: Control = { canceled: false, cancel: () => { void (hasNtfs ? ntfsCancel() : cancelFsJob()).catch(() => undefined); } };
  controls.set(task.id, ctl);
  T().patch(task.id, { items: { done: 0, total: entries.length } });

  // best-effort size estimate for the overall bar
  const sizes = entries.map((e) => (e.dir ? 0 : e.size));
  const dirIdx = entries.map((e, i) => (e.dir && !e.ntfs ? i : -1)).filter((i) => i >= 0);
  await Promise.all(dirIdx.slice(0, 6).map(async (i) => {
    try {
      const d = await Promise.race([getDu(entries[i].path), sleep(3500).then(() => null)]);
      if (d) sizes[i] = d.size;
    } catch { /* unknown */ }
  }));
  let doneBytes = 0;
  let failed = 0;
  let firstError = '';
  let policy: 'overwrite' | 'skip' | null = null;
  const knownTotal = () => sizes.reduce((a, b) => a + b, 0);
  T().patch(task.id, { total: knownTotal() });

  try {
    for (let i = 0; i < entries.length; i++) {
      if (ctl.canceled) break;
      const e = entries[i];
      T().patch(task.id, { subtitle: e.name, items: { done: i, total: entries.length } });
      let overwrite = policy === 'overwrite';
      let skipped = false;
      const useNtfsJob = !!e.ntfs || !!dstNtfs;
      for (let attempt = 0; attempt < 3; attempt++) {
        let prevStarted = 0;
        try {
          if (e.ntfs) {
            await ntfsCopyTo(e.ntfs.vol, e.ntfs.src, dstDir, overwrite);
          } else if (dstNtfs) {
            await ntfsCopyFrom(dstNtfs.vol, e.path, dstNtfs.sub, overwrite);
          } else {
            try { prevStarted = (await getFsJob()).startedAt; } catch { /* ignore */ }
            await startFsJob(verb, e.path, dstDir, overwrite);
          }
        } catch (err: any) {
          const msg = String(err.message || '');
          if (err.status === 409 && /already exists/i.test(msg)) {
            if (policy === 'skip') { skipped = true; break; }
            const c = await conflictDialog(e.name, e.dir);
            if (c === 'cancel') { ctl.canceled = true; break; }
            if (c === 'skip' || c === 'skipAll') { if (c === 'skipAll') policy = 'skip'; skipped = true; break; }
            if (c === 'overwriteAll') policy = 'overwrite';
            overwrite = true;
            continue;
          }
          if (err.status === 409 || err.status === 503) { await sleep(900); continue; } // another job is running: retry
          failed++; firstError = firstError || `${e.name}: ${msg}`;
          skipped = true;
          break;
        }
        // started: follow progress
        let itemTotal = sizes[i];
        let lastDone = 0;
        if (useNtfsJob) {
          const r = await waitNtfs((p) => {
            itemTotal = p.total_all || itemTotal;
            const done = p.total_done + p.file_done;
            lastDone = done;
            const total = doneBytes + Math.max(itemTotal, done) + sizes.slice(i + 1).reduce((a, b) => a + b, 0);
            const cur = T().tasks.find((x) => x.id === task.id);
            const dt = 0.35;
            const inst = cur ? Math.max(0, (doneBytes + done - cur.done) / dt) : 0;
            const smooth = cur && cur.speed ? cur.speed * 0.6 + inst * 0.4 : inst;
            T().patch(task.id, {
              ...sample(task, smooth), done: doneBytes + done, total,
              eta: smooth > 1 ? (total - doneBytes - done) / smooth : 0, indeterminate: p.scanning === 1,
              subtitle: p.scanning ? tr(`${p.total_files} dosya bulundu…`, `${p.total_files} files found…`) : p.name || e.name,
            });
          }, ctl);
          if (r.failed > 0 && !r.canceled) { failed++; firstError = firstError || r.error || `${e.name}`; }
          else if (!r.canceled && verb === 'move') {
            try { await removePath(e.path); } catch (delErr: any) { failed++; firstError = firstError || `${e.name}: ${delErr.message}`; }
          }
          if (r.canceled) ctl.canceled = true;
          doneBytes += Math.max(itemTotal, lastDone);
        } else {
          const r = await waitFsJob(prevStarted, (s) => {
            itemTotal = s.totalBytes || itemTotal;
            lastDone = s.copiedBytes;
            const total = doneBytes + Math.max(itemTotal, s.copiedBytes) + sizes.slice(i + 1).reduce((a, b) => a + b, 0);
            const speed = s.speedBytesPerSec || 0;
            T().patch(task.id, {
              ...sample(task, speed), done: doneBytes + s.copiedBytes, total,
              eta: speed > 1 ? (total - doneBytes - s.copiedBytes) / speed : s.etaSeconds || 0,
              indeterminate: false, subtitle: s.current || e.name,
              items: { done: i, total: entries.length },
            });
          }, ctl);
          if (r.error && !/cancel/i.test(r.error)) { failed++; firstError = firstError || `${e.name}: ${r.error}`; }
          if (/cancel/i.test(r.error)) ctl.canceled = true;
          doneBytes += Math.max(itemTotal, lastDone);
        }
        break;
      }
      void skipped;
      T().patch(task.id, { items: { done: i + 1, total: entries.length } });
    }
  } catch (err: any) {
    failed++; firstError = firstError || err.message || 'error';
  }

  if (ctl.canceled) finish(task.id, 'canceled');
  else if (failed) finish(task.id, 'error', firstError);
  else { T().patch(task.id, { done: T().tasks.find((x) => x.id === task.id)?.total || 0 }); finish(task.id, 'done'); }
  void usePanes.getState().refreshAll();
  const final = T().tasks.find((x) => x.id === task.id);
  if (final) {
    if (final.state === 'done') toast('ok', tr(`Tamamlandı: ${title}`, `Finished: ${title}`));
    else if (final.state === 'error') toast('err', final.error || tr('İşlem başarısız', 'Operation failed'));
  }
  return !ctl.canceled && !failed;
}

// ── delete ──────────────────────────────────────────────────────────────────
export async function deleteEntries(entries: Entry[]): Promise<void> {
  const task = newTask('delete', entries.length === 1 ? entries[0].name : tr(`${entries.length} öğe`, `${entries.length} items`), tr('Siliniyor…', 'Deleting…'));
  const ctl: Control = { canceled: false, cancel: () => undefined };
  controls.set(task.id, ctl);
  T().patch(task.id, { total: entries.length, items: { done: 0, total: entries.length }, indeterminate: false });
  let failed = 0;
  let err = '';
  for (let i = 0; i < entries.length; i++) {
    if (ctl.canceled) break;
    T().patch(task.id, { subtitle: entries[i].name, done: i });
    try { await removePath(entries[i].path); } catch (e: any) { failed++; err = err || `${entries[i].name}: ${e.message}`; }
  }
  T().patch(task.id, { done: entries.length });
  if (ctl.canceled) finish(task.id, 'canceled');
  else if (failed) { finish(task.id, 'error', err); toast('err', err); }
  else finish(task.id, 'done');
  void usePanes.getState().refreshAll();
}

// ── upload ──────────────────────────────────────────────────────────────────
export interface UploadItem { file: File; relPath: string }

export async function upload(items: UploadItem[], dir: string): Promise<void> {
  if (!items.length) return;
  const nt = splitNtfs(dir);
  if (nt) {
    const blocked = ntfsWriteBlockReason(dir);
    if (blocked) {
      toast('err', blocked);
      return;
    }
  }
  const total = items.reduce((a, b) => a + b.file.size, 0);
  const task = newTask('upload', items.length === 1 ? items[0].file.name : tr(`${items.length} dosya`, `${items.length} files`), tr('Yükleniyor…', 'Uploading…'));
  let abort: () => void = () => undefined;
  const ctl: Control = { canceled: false, cancel: () => abort() };
  controls.set(task.id, ctl);
  T().patch(task.id, { total, items: { done: 0, total: items.length }, indeterminate: false });

  let done = 0;
  let lastT = Date.now();
  let lastB = 0;
  let speed = 0;
  let failed = 0;
  let err = '';
  for (let i = 0; i < items.length; i++) {
    if (ctl.canceled) break;
    const it = items[i];
    T().patch(task.id, { subtitle: it.file.name, items: { done: i, total: items.length } });
    const up = uploadFile(dir, it.file, it.relPath, (loaded) => {
      const cur = done + loaded;
      const now = Date.now();
      if (now - lastT >= 400) {
        const inst = ((cur - lastB) / (now - lastT)) * 1000;
        speed = speed ? speed * 0.6 + inst * 0.4 : inst;
        lastT = now; lastB = cur;
        T().patch(task.id, { ...sample(task, speed), done: cur, eta: speed > 1 ? (total - cur) / speed : 0 });
      } else {
        T().patch(task.id, { done: cur });
      }
    });
    abort = up.abort;
    try { await up.promise; done += it.file.size; } catch (e: any) {
      if (ctl.canceled) break;
      failed++; err = err || `${it.file.name}: ${e.message}`;
      done += it.file.size;
    }
  }
  T().patch(task.id, { done: total, items: { done: items.length, total: items.length } });
  if (ctl.canceled) finish(task.id, 'canceled');
  else if (failed) { finish(task.id, 'error', err); toast('err', err); }
  else { finish(task.id, 'done'); toast('ok', tr('Yükleme tamamlandı', 'Upload finished')); }
  void usePanes.getState().refreshAll();
}

// ── archive extraction ──────────────────────────────────────────────────────
export async function extract(entry: Entry, dst: string, password: string): Promise<void> {
  const task = newTask('extract', entry.name, `→ ${dst}`);
  const ctl: Control = { canceled: false, cancel: () => { void cancelArchive().catch(() => undefined); } };
  controls.set(task.id, ctl);
  try {
    await prepareExtract(entry.path, dst, password);
  } catch (e: any) {
    finish(task.id, 'error', e.message);
    toast('err', e.message);
    return;
  }
  let fails = 0;
  for (;;) {
    await sleep(700);
    let s;
    try { s = await getArchiveStatus(); fails = 0; } catch { if (++fails > 10) { finish(task.id, 'error', 'network'); return; } continue; }
    const pct = s.percent || 0;
    const speed = (s.speedMBps || 0) * 1048576;
    T().patch(task.id, {
      ...sample(task, speed), done: pct, total: 100, indeterminate: s.state === 'prepared',
      subtitle: s.message || `→ ${dst}`, eta: 0,
    });
    if (s.state === 'done') { finish(task.id, 'done'); toast('ok', tr('Arşiv çıkarıldı', 'Archive extracted')); break; }
    if (s.state === 'error') { finish(task.id, 'error', s.error || s.message || 'error'); toast('err', s.error || s.message || 'extract failed'); break; }
    if (s.state === 'cancelled' || (ctl.canceled && s.state === 'idle')) { finish(task.id, 'canceled'); break; }
  }
  void usePanes.getState().refreshAll();
}

// ── PKG install ─────────────────────────────────────────────────────────────
export async function installPackages(entries: Entry[]): Promise<void> {
  if (!entries.length) return;
  const task = newTask(
    'pkg',
    entries.length === 1 ? entries[0].name : tr(`${entries.length} paket`, `${entries.length} packages`),
    tr('Doğrudan kurulum gönderiliyor…', 'Submitting direct install…'),
    false,
  );
  try {
    await installPkgs(entries.map((e) => e.path));
  } catch (err: any) {
    finish(task.id, 'error', err.message);
    toast('err', err.message);
    return;
  }
  let fails = 0;
  let lastDl = 0;
  let lastT = Date.now();
  let speed = 0;
  for (;;) {
    await sleep(650);
    let s;
    try { s = await getPkgStatus(); fails = 0; } catch { if (++fails > 10) { finish(task.id, 'error', 'network'); return; } continue; }
    const dl = Number(s.downloadedBytes || 0);
    const tot = Number(s.totalBytes || 0);
    const now = Date.now();
    if (dl > 0 && now - lastT >= 400) {
      const inst = Math.max(0, ((dl - lastDl) / (now - lastT)) * 1000);
      speed = speed ? speed * 0.6 + inst * 0.4 : inst;
      lastDl = dl;
      lastT = now;
    }
    const useBytes = tot > 0 && dl > 0;
    T().patch(task.id, {
      ...(useBytes ? sample(task, speed) : {}),
      done: useBytes ? dl : (s.percent || 0),
      total: useBytes ? tot : 100,
      eta: useBytes && speed > 1 ? Math.max(0, (tot - dl) / speed) : 0,
      indeterminate: s.state === 'starting',
      subtitle: s.message || s.state,
      items: { done: s.submitted || 0, total: s.packageCount || entries.length },
    });
    if (s.state === 'done' || s.state === 'completed') { finish(task.id, 'done'); toast('ok', tr('PKG kurulumu tamamlandı / gönderildi', 'PKG install completed / submitted')); break; }
    if (s.state === 'error' || s.state === 'failed') { finish(task.id, 'error', s.message || 'failed'); toast('err', s.message || 'PKG install failed'); break; }
    if (!s.busy && !['queued', 'starting', 'submitting'].includes(s.state)) { finish(task.id, 'done'); break; }
  }
}

// ── resume after reload / reopen ────────────────────────────────────────────
let resumed = false;
export async function resumeRunning(): Promise<void> {
  if (resumed && T().tasks.some((t) => t.state === 'running')) return;
  resumed = true;
  const known = (kind: TaskKind) => T().tasks.some((t) => t.kind === kind && t.state === 'running');

  try {
    const j = await getFsJob();
    if (j.busy && !known('copy') && !known('move')) {
      const kind: TaskKind = j.verb === 'move' ? 'move' : 'copy';
      const task = newTask(kind, baseName(j.source) || j.current, `${j.destination}`);
      const ctl: Control = { canceled: false, cancel: () => { void cancelFsJob().catch(() => undefined); } };
      controls.set(task.id, ctl);
      void waitFsJob(-1, (s) => {
        T().patch(task.id, {
          ...sample(task, s.speedBytesPerSec), done: s.copiedBytes, total: s.totalBytes, indeterminate: false,
          eta: s.etaSeconds, subtitle: s.current,
        });
      }, ctl).then((r) => {
        if (r.error && !/cancel/i.test(r.error)) { finish(task.id, 'error', r.error); toast('err', r.error); } else finish(task.id, /cancel/i.test(r.error) ? 'canceled' : 'done');
        void usePanes.getState().refreshAll();
      });
    }
  } catch { /* ignore */ }

  try {
    const p = await ntfsProgress();
    if (p.active && !known('ntfs')) {
      const task = newTask('ntfs', p.name, tr('Devam ediyor…', 'In progress…'));
      const ctl: Control = { canceled: false, cancel: () => { void ntfsCancel().catch(() => undefined); } };
      controls.set(task.id, ctl);
      void waitNtfs((q) => {
        const done = q.total_done + q.file_done;
        const cur = T().tasks.find((x) => x.id === task.id);
        const inst = cur ? Math.max(0, (done - cur.done) / 0.35) : 0;
        const sm = cur && cur.speed ? cur.speed * 0.6 + inst * 0.4 : inst;
        T().patch(task.id, { ...sample(task, sm), done, total: q.total_all || q.file_total, indeterminate: q.scanning === 1, subtitle: q.name, eta: sm > 1 ? ((q.total_all || 0) - done) / sm : 0 });
      }, ctl).then((r) => {
        if (r.failed && !r.canceled) { finish(task.id, 'error', r.error); toast('err', r.error || 'copy failed'); } else finish(task.id, r.canceled ? 'canceled' : 'done');
        void usePanes.getState().refreshAll();
      });
    }
  } catch { /* ignore */ }

  try {
    const a = await getArchiveStatus();
    if (['prepared', 'running', 'finalizing'].includes(a.state) && !known('extract')) {
      const task = newTask('extract', baseName(a.src || 'archive'), `→ ${a.dst || ''}`);
      controls.set(task.id, { canceled: false, cancel: () => { void cancelArchive().catch(() => undefined); } });
      void (async () => {
        for (;;) {
          await sleep(700);
          let s;
          try { s = await getArchiveStatus(); } catch { continue; }
          T().patch(task.id, { done: s.percent || 0, total: 100, indeterminate: false, ...sample(task, (s.speedMBps || 0) * 1048576) });
          if (s.state === 'done') { finish(task.id, 'done'); break; }
          if (s.state === 'error') { finish(task.id, 'error', s.error || s.message); break; }
          if (s.state === 'idle' || s.state === 'cancelled') { finish(task.id, 'canceled'); break; }
        }
        void usePanes.getState().refreshAll();
      })();
    }
  } catch { /* ignore */ }
}

/** Convenience used by the UI for drag and drop and the paste action. */
export const destPath = (dir: string, e: Entry) => joinPath(dir, e.name);
