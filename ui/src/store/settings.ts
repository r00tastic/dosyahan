import { create } from 'zustand';
import { loadJSON, saveJSON } from '../lib/storage';

export type Lang = 'tr' | 'en';
export type Theme = 'nebula' | 'daybreak' | 'amoled' | 'prospero';
export type Perf = 'auto' | 'high' | 'lite';
export type ViewMode = 'grid' | 'list';
export type SortKey = 'name' | 'size' | 'mtime' | 'kind';
export type Thumbs = 'off' | 'small' | 'all';

export interface SettingsState {
  lang: Lang;
  theme: Theme;
  hue: number;          // accent hue 0..360
  perf: Perf;
  view: ViewMode;
  sortKey: SortKey;
  sortAsc: boolean;
  dual: boolean;
  showHidden: boolean;
  dirsFirst: boolean;
  clickOpen: boolean;
  thumbs: Thumbs;
  gamepadHints: boolean;
  recents: string[];
  set: (patch: Partial<Omit<SettingsState, 'set' | 'pushRecent'>>) => void;
  pushRecent: (path: string) => void;
}

const KEY = 'dosyahan.settings.v1';
const defaults = {
  lang: 'tr' as Lang,
  theme: 'prospero' as Theme,
  hue: 218,
  perf: 'lite' as Perf,
  view: 'grid' as ViewMode,
  sortKey: 'name' as SortKey,
  sortAsc: true,
  dual: false,
  showHidden: true,
  dirsFirst: true,
  clickOpen: false,
  thumbs: 'small' as Thumbs,
  gamepadHints: true,
  recents: [] as string[],
};

const initial = loadJSON(KEY, defaults);
// v0.5.1: 'auto' (frame probe) was dropped; old saved value falls back to the fast mode
if ((initial.perf as string) === 'auto') initial.perf = 'lite';
// The restored dashboard opens in the Console theme. Existing browsers get the
// new default once; after that, an explicit theme choice is respected.
try {
  if (!localStorage.getItem('dosyahan.ui.console')) {
    initial.theme = 'prospero';
    saveJSON(KEY, initial);
    localStorage.setItem('dosyahan.ui.console', '1');
  }
} catch { /* private mode / no storage */ }
// Showroom was a temporary direction; migrate any leftover value.
if ((initial.theme as string) === 'showroom') {
  initial.theme = 'prospero';
  saveJSON(KEY, initial);
}

export const useSettings = create<SettingsState>((set, get) => ({
  ...initial,
  set: (patch) => {
    set(patch);
    persist(get());
  },
  pushRecent: (path) => {
    const cur = get().recents.filter((p) => p !== path);
    cur.unshift(path);
    set({ recents: cur.slice(0, 8) });
    persist(get());
  },
}));

function persist(s: SettingsState) {
  const { lang, theme, hue, perf, view, sortKey, sortAsc, dual, showHidden, dirsFirst, clickOpen, thumbs, gamepadHints, recents } = s;
  saveJSON(KEY, { lang, theme, hue, perf, view, sortKey, sortAsc, dual, showHidden, dirsFirst, clickOpen, thumbs, gamepadHints, recents });
}

/** t('Türkçe', 'English') */
export function useT() {
  const lang = useSettings((s) => s.lang);
  return (tr: string, en: string) => (lang === 'tr' ? tr : en);
}
export const tr = (tr: string, en: string) => (useSettings.getState().lang === 'tr' ? tr : en);
