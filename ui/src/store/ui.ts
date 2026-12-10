import { create } from 'zustand';
import type { Entry } from '../api/types';
import { uid } from '../lib/format';

export type Route = 'home' | 'files' | 'transfers' | 'payloads' | 'system' | 'settings';
export type PaneId = 'a' | 'b';

export interface Toast {
  id: string;
  kind: 'ok' | 'err' | 'info';
  text: string;
}

export type ConflictChoice = 'overwrite' | 'skip' | 'overwriteAll' | 'skipAll' | 'cancel';

export type Dialog =
  | { id: string; type: 'confirm'; title: string; body: string; confirmLabel: string; danger?: boolean; resolve: (ok: boolean) => void }
  | { id: string; type: 'prompt'; title: string; label: string; initial: string; confirmLabel: string; secret?: boolean; resolve: (v: string | null) => void }
  | { id: string; type: 'conflict'; name: string; isDir: boolean; resolve: (c: ConflictChoice) => void }
  | { id: string; type: 'extract'; entry: Entry; suggested: string; resolve: (v: { dst: string; password: string } | null) => void }
  | { id: string; type: 'dest'; title: string; start: string; confirmLabel: string; resolve: (path: string | null) => void };

export interface ContextMenuState {
  x: number;
  y: number;
  pane: PaneId;
  /** entry the menu was opened on (null = empty area) */
  entry: Entry | null;
}

export type Viewer =
  | { type: 'image'; entries: Entry[]; index: number }
  | { type: 'editor'; path: string }
  | { type: 'log'; path: string; title: string }
  | null;

interface UiState {
  route: Route;
  toasts: Toast[];
  dialogs: Dialog[];
  menu: ContextMenuState | null;
  viewer: Viewer;
  palette: boolean;
  inspector: boolean;
  activePane: PaneId;
  gamepad: boolean;
  lite: boolean;       // resolved performance mode
  online: boolean;
  setRoute: (r: Route) => void;
  setPalette: (v: boolean) => void;
  setInspector: (v: boolean) => void;
  setActivePane: (p: PaneId) => void;
  openMenu: (m: ContextMenuState | null) => void;
  setViewer: (v: Viewer) => void;
  toast: (kind: Toast['kind'], text: string) => void;
  dismissToast: (id: string) => void;
  pushDialog: (d: Dialog) => void;
  closeDialog: (id: string) => void;
  set: (patch: Partial<Pick<UiState, 'gamepad' | 'lite' | 'online'>>) => void;
}

export const useUi = create<UiState>((set, get) => ({
  route: 'home',
  toasts: [],
  dialogs: [],
  menu: null,
  viewer: null,
  palette: false,
  inspector: false,
  activePane: 'a',
  gamepad: false,
  lite: true,
  online: true,
  setRoute: (route) => set({ route, menu: null }),
  setPalette: (palette) => set({ palette }),
  setInspector: (inspector) => set({ inspector }),
  setActivePane: (activePane) => set({ activePane }),
  openMenu: (menu) => set({ menu }),
  setViewer: (viewer) => set({ viewer, menu: null }),
  toast: (kind, text) => {
    const id = uid();
    set({ toasts: [...get().toasts.slice(-3), { id, kind, text }] });
    window.setTimeout(() => get().dismissToast(id), kind === 'err' ? 6000 : 3400);
  },
  dismissToast: (id) => set({ toasts: get().toasts.filter((t) => t.id !== id) }),
  pushDialog: (d) => set({ dialogs: [...get().dialogs, d], menu: null }),
  closeDialog: (id) => set({ dialogs: get().dialogs.filter((d) => d.id !== id) }),
  set: (patch) => set(patch),
}));

export const toast = (kind: Toast['kind'], text: string) => useUi.getState().toast(kind, text);

// ── promise-style dialogs ───────────────────────────────────────────────────
export function confirmDialog(opts: { title: string; body: string; confirmLabel: string; danger?: boolean }): Promise<boolean> {
  return new Promise((resolve) => {
    const id = uid();
    useUi.getState().pushDialog({ id, type: 'confirm', ...opts, resolve: (ok) => { useUi.getState().closeDialog(id); resolve(ok); } });
  });
}

export function promptDialog(opts: { title: string; label: string; initial?: string; confirmLabel: string; secret?: boolean }): Promise<string | null> {
  return new Promise((resolve) => {
    const id = uid();
    useUi.getState().pushDialog({ id, type: 'prompt', title: opts.title, label: opts.label, initial: opts.initial || '', confirmLabel: opts.confirmLabel, secret: opts.secret, resolve: (v) => { useUi.getState().closeDialog(id); resolve(v); } });
  });
}

export function conflictDialog(name: string, isDir: boolean): Promise<ConflictChoice> {
  return new Promise((resolve) => {
    const id = uid();
    useUi.getState().pushDialog({ id, type: 'conflict', name, isDir, resolve: (c) => { useUi.getState().closeDialog(id); resolve(c); } });
  });
}

export function extractDialog(entry: Entry, suggested: string): Promise<{ dst: string; password: string } | null> {
  return new Promise((resolve) => {
    const id = uid();
    useUi.getState().pushDialog({ id, type: 'extract', entry, suggested, resolve: (v) => { useUi.getState().closeDialog(id); resolve(v); } });
  });
}

export function destDialog(opts: { title: string; start: string; confirmLabel: string }): Promise<string | null> {
  return new Promise((resolve) => {
    const id = uid();
    useUi.getState().pushDialog({ id, type: 'dest', ...opts, resolve: (v) => { useUi.getState().closeDialog(id); resolve(v); } });
  });
}
