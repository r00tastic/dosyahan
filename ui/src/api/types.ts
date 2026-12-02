// Wire types (match the C payload's JSON) and app-level models.

export interface RawEntry {
  name: string;
  dir: boolean;
  mode?: number;
  size?: number;
  mtime?: number;
}

export type Kind =
  | 'folder' | 'image' | 'video' | 'audio' | 'archive' | 'pkg' | 'elf'
  | 'text' | 'code' | 'exfat' | 'disc' | 'doc' | 'other';

export interface NtfsRef {
  vol: number;
  /** real path on the NTFS volume, e.g. /Games/PS5 */
  src: string;
}

export interface Entry {
  name: string;
  /** absolute path in the virtual namespace (NTFS lives under /__ntfs/<vol>) */
  path: string;
  dir: boolean;
  size: number;
  mtime: number;
  mode: number;
  ext: string;
  kind: Kind;
  ntfs?: NtfsRef;
  /** true when size/mtime are not known yet (fast listing) */
  partial?: boolean;
}

export interface Place {
  label: string;
  path: string;
  kind: string; // root | homebrew | mounts | user | internal | usb | ext | custom | ntfs
  custom: boolean;
  mounted: boolean;
  statvfs: boolean;
  totalBytes: number;
  freeBytes: number;
  usedBytes: number;
  usedPercent: number;
  usableTotalBytes?: number;
  usableUsedBytes?: number;
  ntfs?: { vol: number; dev: string; clusterSize: number; dirty: boolean; writable?: boolean };
}

export interface NtfsVolume {
  vol: number;
  dev: string;
  label: string;
  totalBytes: number;
  freeBytes?: number;
  clusterSize: number;
  dirty: boolean;
  writable?: boolean;
  openRw?: boolean;
  reason?: 'dirty' | 'read-only-open' | 'ok';
}

export interface FsJob {
  ok: boolean;
  busy: boolean;
  cancelling: boolean;
  verb: string;
  current: string;
  error: string;
  source: string;
  destination: string;
  totalBytes: number;
  copiedBytes: number;
  totalFiles: number;
  doneFiles: number;
  failedFiles: number;
  startedAt: number;
  endedAt: number;
  elapsedMs: number;
  speedBytesPerSec: number;
  etaSeconds: number;
}

export interface NtfsProgress {
  active: number;
  scanning: number;
  file_done: number;
  file_total: number;
  total_done: number;
  total_all: number;
  files: number;
  total_files: number;
  name: string;
  result_failed: number;
  result_copied: number;
  skipped: number;
  canceled: number;
  error: string;
}

export interface ArchiveStatus {
  ok: boolean;
  state: string; // idle | prepared | running | finalizing | done | error | cancelled
  percent?: number;
  src?: string;
  dst?: string;
  message?: string;
  error?: string;
  effectiveThreads?: number;
  speedMBps?: number;
  totalBytes?: number;
  doneBytes?: number;
}

export interface PkgStatus {
  ok: boolean;
  state: string;
  busy?: boolean;
  path?: string;
  message?: string;
  contentId?: string;
  titleId?: string;
  packageCount?: number;
  submitted?: number;
  failed?: number;
  percent?: number;
  downloadedBytes?: number;
  totalBytes?: number;
  resultHex?: string;
}

export interface SearchStatus {
  ok: boolean;
  running: boolean;
  indexed: number;
  entries?: number;
  stale?: boolean;
  builtAt?: number;
  current?: string;
  error?: string;
  elapsedMs?: number;
}

export interface SearchResult {
  path: string;
  name: string;
  dir: boolean;
  size: number;
  mtime: number;
}

export interface SysStatus {
  ok: boolean;
  name: string;
  tag: string;
  version: string;
  pid: number;
  port: number;
  fileJobBusy: boolean;
  pkgBusy: boolean;
  tileBusy: boolean;
}

export type TaskKind = 'copy' | 'move' | 'ntfs' | 'upload' | 'extract' | 'pkg' | 'delete';
export type TaskState = 'queued' | 'running' | 'done' | 'error' | 'canceled';

export interface Task {
  id: string;
  kind: TaskKind;
  title: string;
  subtitle: string;
  state: TaskState;
  done: number;
  total: number;
  speed: number;
  eta: number;
  /** bytes/s samples for the sparkline (oldest first) */
  samples: number[];
  startedAt: number;
  endedAt?: number;
  error?: string;
  items?: { done: number; total: number };
  cancelable: boolean;
  /** shows an indeterminate state until the first byte count arrives */
  indeterminate?: boolean;
}
