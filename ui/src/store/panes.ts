import { create } from 'zustand';
import type { Entry } from '../api/types';
import { listDir } from '../api/client';
import { cleanPath, NTFS_PREFIX } from '../lib/paths';
import { useSettings } from './settings';
import { toast, type PaneId } from './ui';

export interface PaneState {
  id: PaneId;
  path: string;
  entries: Entry[];
  loading: boolean;
  error: string | null;
  selection: string[];
  anchor: string | null;
  focus: string | null;
  back: string[];
  forward: string[];
  filter: string;
  /** path to scroll into view after load (e.g. the folder we just left) */
  reveal: string | null;
  /** bumps on every navigation so views can run enter animations */
  navSeq: number;
  navDir: 1 | -1;
}

type History = 'push' | 'replace' | 'none';

interface PanesState {
  panes: Record<PaneId, PaneState>;
  load: (id: PaneId, path: string, opts?: { history?: History; reveal?: string; silent?: boolean; dir?: 1 | -1 }) => Promise<boolean>;
  refresh: (id: PaneId, silent?: boolean) => Promise<void>;
  refreshAll: (silent?: boolean) => Promise<void>;
  up: (id: PaneId) => void;
  goBack: (id: PaneId) => void;
  goForward: (id: PaneId) => void;
  selectOnly: (id: PaneId, path: string | null) => void;
  toggle: (id: PaneId, path: string) => void;
  range: (id: PaneId, visible: Entry[], to: string) => void;
  selectMany: (id: PaneId, paths: string[]) => void;
  selectAll: (id: PaneId, visible: Entry[]) => void;
  clearSelection: (id: PaneId) => void;
  setFocus: (id: PaneId, path: string | null) => void;
  setFilter: (id: PaneId, f: string) => void;
}

const fresh = (id: PaneId, path: string): PaneState => ({
  id, path, entries: [], loading: false, error: null, selection: [], anchor: null, focus: null,
  back: [], forward: [], filter: '', reveal: null, navSeq: 0, navDir: 1,
});

const tokens: Record<PaneId, number> = { a: 0, b: 0 };

export const usePanes = create<PanesState>((set, get) => {
  const patch = (id: PaneId, p: Partial<PaneState>) =>
    set({ panes: { ...get().panes, [id]: { ...get().panes[id], ...p } } });

  return {
    panes: { a: fresh('a', '/data'), b: fresh('b', '/') },

    load: async (id, rawPath, opts = {}) => {
      let path = cleanPath(rawPath);
      if (path === NTFS_PREFIX) path = '/';
      const token = ++tokens[id];
      if (!opts.silent) patch(id, { loading: true, error: null });
      try {
        const entries = await listDir(path);
        if (token !== tokens[id]) return false;
        const p = get().panes[id];
        const mode = opts.history || 'push';
        const changed = p.path !== path;
        const back = mode === 'push' && changed ? [...p.back, p.path].slice(-60) : p.back;
        const forward = mode === 'push' && changed ? [] : p.forward;
        const keepSel = !changed ? p.selection.filter((s) => entries.some((e) => e.path === s)) : [];
        patch(id, {
          path, entries, loading: false, error: null, back, forward,
          selection: keepSel,
          anchor: changed ? null : p.anchor,
          focus: changed ? null : p.focus,
          reveal: opts.reveal || null,
          navSeq: changed ? p.navSeq + 1 : p.navSeq,
          navDir: opts.dir || (mode === 'none' && changed ? -1 : 1),
        });
        useSettings.getState().pushRecent(path);
        return true;
      } catch (e: any) {
        if (token !== tokens[id]) return false;
        patch(id, { loading: false, error: e.message || 'error' });
        toast('err', `${path}: ${e.message || 'error'}`);
        return false;
      }
    },

    refresh: (id, silent = true) =>
      get().load(id, get().panes[id].path, { history: 'replace', silent }).then(() => undefined),
    refreshAll: async (silent = true) => {
      await Promise.all([get().refresh('a', silent), get().refresh('b', silent)]);
    },

    up: (id) => {
      const p = get().panes[id];
      if (p.path === '/') return;
      const c = cleanPath(p.path);
      let par = c.slice(0, c.lastIndexOf('/')) || '/';
      if (par === NTFS_PREFIX) par = '/';
      void get().load(id, par, { reveal: p.path, dir: -1 });
    },
    goBack: (id) => {
      const p = get().panes[id];
      if (!p.back.length) return;
      const target = p.back[p.back.length - 1];
      patch(id, { back: p.back.slice(0, -1), forward: [p.path, ...p.forward].slice(0, 60) });
      void get().load(id, target, { history: 'none', reveal: p.path, dir: -1 });
    },
    goForward: (id) => {
      const p = get().panes[id];
      if (!p.forward.length) return;
      const target = p.forward[0];
      patch(id, { forward: p.forward.slice(1), back: [...p.back, p.path].slice(-60) });
      void get().load(id, target, { history: 'none', dir: 1 });
    },

    selectOnly: (id, path) => patch(id, { selection: path ? [path] : [], anchor: path, focus: path }),
    toggle: (id, path) => {
      const p = get().panes[id];
      const has = p.selection.includes(path);
      patch(id, { selection: has ? p.selection.filter((x) => x !== path) : [...p.selection, path], anchor: path, focus: path });
    },
    range: (id, visible, to) => {
      const p = get().panes[id];
      const from = p.anchor || p.focus || to;
      const i = visible.findIndex((e) => e.path === from);
      const j = visible.findIndex((e) => e.path === to);
      if (i < 0 || j < 0) { get().selectOnly(id, to); return; }
      const [lo, hi] = i < j ? [i, j] : [j, i];
      patch(id, { selection: visible.slice(lo, hi + 1).map((e) => e.path), focus: to });
    },
    selectMany: (id, paths) => patch(id, { selection: paths }),
    selectAll: (id, visible) => patch(id, { selection: visible.map((e) => e.path) }),
    clearSelection: (id) => {
      if (get().panes[id].selection.length) patch(id, { selection: [] });
    },
    setFocus: (id, path) => {
      if (get().panes[id].focus !== path) patch(id, { focus: path });
    },
    setFilter: (id, filter) => patch(id, { filter }),
  };
});
