// Typed client for the Dosyahan payload API (see transfer.c / ntfs.c).
import type {
  ArchiveStatus, Entry, FsJob, NtfsProgress, NtfsVolume, PkgStatus, Place, RawEntry,
  SearchResult, SearchStatus, SysStatus,
} from './types';
import { cleanPath, extOf, isNtfsPath, joinPath, NTFS_PREFIX, ntfsVirtual, splitNtfs } from '../lib/paths';
import { kindOf } from '../lib/kinds';

export class ApiError extends Error {
  status: number;
  constructor(message: string, status = 0) {
    super(message);
    this.status = status;
  }
}

async function readJson(resp: Response): Promise<any> {
  const text = await resp.text();
  try { return text ? JSON.parse(text) : {}; } catch { return {}; }
}

async function request(url: string, init?: RequestInit): Promise<any> {
  let resp: Response;
  try {
    resp = await fetch(url, { cache: 'no-store', ...init });
  } catch {
    throw new ApiError('network', 0);
  }
  const body = await readJson(resp);
  if (!resp.ok || body.ok === false) {
    throw new ApiError(body.error || body.msg || `HTTP ${resp.status}`, resp.status);
  }
  return body;
}

export const getJSON = (url: string) => request(url);

export function postForm(url: string, fields: Record<string, string | string[]>, headers: Record<string, string> = {}) {
  const body = new URLSearchParams();
  for (const k of Object.keys(fields)) {
    const v = fields[k];
    if (Array.isArray(v)) v.forEach((x) => body.append(k, x));
    else body.set(k, v);
  }
  return request(url, {
    method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded', ...headers },
    body: body.toString(),
  });
}

const q = encodeURIComponent;

// ── entries ────────────────────────────────────────────────────────────────
export function toEntry(parent: string, raw: RawEntry, ntfs?: { vol: number; sub: string }): Entry {
  const path = joinPath(parent, raw.name);
  return {
    name: raw.name,
    path,
    dir: !!raw.dir,
    size: raw.size || 0,
    mtime: raw.mtime || 0,
    mode: raw.mode || 0,
    ext: raw.dir ? '' : extOf(raw.name),
    kind: kindOf(raw.name, !!raw.dir),
    partial: raw.size === undefined && !raw.dir,
    ntfs: ntfs ? { vol: ntfs.vol, src: joinPath(ntfs.sub, raw.name) } : undefined,
  };
}

export async function listDir(path: string, fast = false): Promise<Entry[]> {
  const p = cleanPath(path);
  const nt = splitNtfs(p);
  if (nt) {
    const d = await request(`/api/ntfs/ls?vol=${nt.vol}&path=${q(nt.sub)}`);
    return (d.entries || []).map((e: RawEntry) => toEntry(p, e, nt));
  }
  const d = await request(`/api/fs/list?path=${q(p)}${fast ? '&fast=1' : ''}`);
  return (d.entries || []).map((e: RawEntry) => toEntry(p, e));
}

// ── status / places / volumes ──────────────────────────────────────────────
export const getStatus = (): Promise<SysStatus> => request('/api/status');
export const getDiag = (): Promise<any> => request('/api/diag');

export async function getPlaces(): Promise<{ places: Place[]; mounts: Place[] }> {
  const d = await request('/api/fs/places');
  return { places: d.places || [], mounts: d.mounts || [] };
}

export async function getNtfsVolumes(rescan = false): Promise<NtfsVolume[]> {
  try {
    const d = await request(`/api/ntfs/volumes${rescan ? '?rescan=1' : ''}`);
    return d.volumes || [];
  } catch {
    return [];
  }
}

export const ejectNtfs = (vol: number): Promise<any> =>
  request(`/api/ntfs/eject?vol=${vol}`, { method: 'POST' });

export function ntfsPlace(v: NtfsVolume): Place {
  const free = v.freeBytes || 0;
  const used = v.totalBytes > free ? v.totalBytes - free : 0;
  const pct = v.totalBytes > 0 && free > 0 ? (used / v.totalBytes) * 100 : 0;
  return {
    label: v.label || v.dev,
    path: ntfsVirtual(v.vol, '/'),
    kind: 'ntfs',
    custom: false,
    mounted: true,
    statvfs: free > 0,
    totalBytes: v.totalBytes,
    freeBytes: free,
    usedBytes: used,
    usedPercent: pct,
    ntfs: { vol: v.vol, dev: v.dev, clusterSize: v.clusterSize, dirty: v.dirty, writable: v.writable },
  };
}

export const getStat = (path: string): Promise<any> => request(`/api/fs/stat?path=${q(path)}`);
export const getDu = (path: string): Promise<{ size: number; files: number; dirs: number; entries: number }> =>
  request(`/api/fs/du?path=${q(path)}`);

// ── file operations ────────────────────────────────────────────────────────
export const mkdir = (path: string) => {
  const nt = splitNtfs(path);
  if (nt) {
    return request('/api/ntfs/mkdir', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ vol: nt.vol, path: nt.sub }),
    });
  }
  return request(`/api/fs/mkdir?path=${q(path)}`);
};
export const rename = (src: string, dst: string) => {
  const ns = splitNtfs(src);
  const nd = splitNtfs(dst);
  if (ns || nd) {
    if (!ns || !nd || ns.vol !== nd.vol) throw new ApiError('cross-volume NTFS rename is not supported', 400);
    return request('/api/ntfs/rename', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ vol: ns.vol, src: ns.sub, dst: nd.sub }),
    });
  }
  return request(`/api/fs/rename?src=${q(src)}&dst=${q(dst)}`);
};
export const removePath = (path: string) => {
  const nt = splitNtfs(path);
  if (nt) {
    return request('/api/ntfs/delete', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ vol: nt.vol, path: nt.sub }),
    });
  }
  return postForm('/api/fs/delete', { path, recursive: '1' });
};
export const startFsJob = (verb: 'copy' | 'move', src: string, dst: string, overwrite: boolean) =>
  postForm(`/api/fs/${verb}`, { src, dst, overwrite: overwrite ? '1' : '0' });
export const getFsJob = (): Promise<FsJob> => request('/api/fs/job/status');
export const cancelFsJob = () => request('/api/fs/job/cancel');
export const chmod = (path: string, mode: string) => request(`/api/fs/chmod?path=${q(path)}&mode=${q(mode)}`);

export async function prepareDownload(paths: string[]): Promise<string> {
  const d = await postForm('/api/fs/download/prepare', { path: paths });
  if (!d.id) throw new ApiError('download not prepared');
  return `/api/fs/download?id=${q(d.id)}&t=${Date.now()}`;
}

export const readText = (path: string): Promise<{ version: string; size: number; text: string }> =>
  request(`/api/fs/text?path=${q(path)}`);

export function saveText(path: string, version: string, text: string): Promise<{ version: string }> {
  return request(`/api/fs/text/save?path=${q(path)}&version=${q(version)}`, {
    method: 'POST',
    headers: { 'Content-Type': 'text/plain; charset=UTF-8' },
    body: text,
  });
}
export const createText = (dir: string, name: string): Promise<{ path: string }> =>
  postForm('/api/fs/text/create', { path: dir, name });

export async function fetchRawText(path: string, tail = 0): Promise<string> {
  const r = await fetch('/fs' + cleanPath(path).split('/').map(encodeURIComponent).join('/') + (tail ? `?tail=${tail}` : ''), { cache: 'no-store' });
  if (!r.ok) throw new ApiError(`HTTP ${r.status}`, r.status);
  return r.text();
}

// ── upload (XHR for progress) ──────────────────────────────────────────────
export function uploadFile(
  dir: string, file: File, relPath: string, onProgress: (loaded: number) => void,
): { promise: Promise<void>; abort: () => void } {
  const xhr = new XMLHttpRequest();
  const promise = new Promise<void>((resolve, reject) => {
    const nt = splitNtfs(dir);
    let url = nt
      ? `/api/ntfs/upload?vol=${nt.vol}&path=${q(nt.sub)}&filename=${q(file.name)}`
      : `/api/fs/upload?path=${q(dir)}&filename=${q(file.name)}`;
    if (relPath) url += `&relpath=${q(relPath)}`;
    xhr.open('POST', url);
    try { xhr.setRequestHeader('Content-Type', 'application/octet-stream'); } catch { /* ignore */ }
    xhr.upload.onprogress = (ev) => onProgress(Math.min(file.size, Number(ev.loaded || 0)));
    xhr.onload = () => {
      let body: any = {};
      try { body = JSON.parse(xhr.responseText || '{}'); } catch { /* ignore */ }
      if (xhr.status >= 200 && xhr.status < 300 && body.ok !== false) resolve();
      else reject(new ApiError(body.error || `HTTP ${xhr.status}`, xhr.status));
    };
    xhr.onerror = () => reject(new ApiError('network'));
    xhr.onabort = () => reject(new ApiError('cancelled'));
    xhr.send(file);
  });
  return { promise, abort: () => xhr.abort() };
}

// ── archives / packages / payloads ─────────────────────────────────────────
export const prepareExtract = (src: string, dst: string, password: string) =>
  postForm('/api/fs/archive/prepare', { src, dst, password, threads: '0' });
export const getArchiveStatus = (): Promise<ArchiveStatus> => request('/api/fs/archive/status');
export const cancelArchive = () => request('/api/fs/job/cancel');

export const installPkgs = (paths: string[]) =>
  postForm('/api/fs/pkg/install', { path: paths }, { 'X-Dosyahan-Action': 'install-pkg' });
export const getPkgStatus = (): Promise<PkgStatus> => request('/api/fs/pkg/status');
export const launchPayload = (path: string): Promise<{ port: number }> => request(`/api/fs/launch?path=${q(path)}`);

// ── search ─────────────────────────────────────────────────────────────────
export const getSearchStatus = (): Promise<SearchStatus> => request('/api/fs/search/status');
export const rebuildSearch = (): Promise<SearchStatus> => request('/api/fs/search/rebuild');
export const cancelSearch = (): Promise<SearchStatus> => request('/api/fs/search/cancel');
export async function search(query: string, limit = 200): Promise<{ results: SearchResult[]; matched: number; hasMore: boolean; elapsedMs: number; stale: boolean }> {
  const d = await request(`/api/fs/search?q=${q(query)}&limit=${limit}&scope=path`);
  return {
    results: (d.results || []).map((r: SearchResult) => ({ ...r, path: cleanPath(r.path) })),
    matched: d.matched || 0,
    hasMore: !!d.hasMore,
    elapsedMs: d.elapsedMs || 0,
    stale: !!d.stale,
  };
}

// ── shortcuts ──────────────────────────────────────────────────────────────
export const addShortcut = (path: string, label: string) => request(`/api/fs/shortcut/add?path=${q(path)}&label=${q(label)}`);
export const deleteShortcut = (path: string) => request(`/api/fs/shortcut/delete?path=${q(path)}`);
export const renameShortcut = (path: string, label: string) => request(`/api/fs/shortcut/rename?path=${q(path)}&label=${q(label)}`);

// ── NTFS ───────────────────────────────────────────────────────────────────
export const ntfsProgress = (): Promise<NtfsProgress> => request('/api/ntfs/progress');
export const ntfsCancel = () => request('/api/ntfs/cancel', { method: 'POST' });
export const ntfsCopyTo = (vol: number, src: string, dst: string, overwrite: boolean) =>
  request('/api/ntfs/copyto', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ vol, src, dst, overwrite: overwrite ? 1 : 0 }),
  });
export const ntfsCopyFrom = (vol: number, src: string, dst: string, overwrite: boolean) =>
  request('/api/ntfs/copyfrom', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ vol, src, dst, overwrite: overwrite ? 1 : 0 }),
  });
export const ntfsInstall = (vol: number, path: string, direct = true) =>
  request('/api/ntfs/install', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ vol, path, direct: direct ? 1 : 0 }),
  });
export const ntfsDebug = (): Promise<any> => request('/api/ntfs/debug');
export const ntfsDownloadUrl = (vol: number, path: string) => `/api/ntfs/dl?vol=${vol}&path=${q(path)}`;

export const shutdownPayload = () => request('/api/control/shutdown?token=bs5fm-local-reload');

export { NTFS_PREFIX, isNtfsPath };
