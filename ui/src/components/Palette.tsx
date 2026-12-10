import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { AnimatePresence, motion } from 'framer-motion';
import { Icon, kindIcon, type IconName } from './Icon';
import { useSettings, useT } from '../store/settings';
import { useUi, type Route } from '../store/ui';
import { usePanes } from '../store/panes';
import { useSystem } from '../store/system';
import { search } from '../api/client';
import type { SearchResult } from '../api/types';
import { kindOf, KIND_HUE } from '../lib/kinds';
import { baseName, cleanPath, parentPath } from '../lib/paths';
import { fmtBytes } from '../lib/format';
import { installUrlFlow, newFolder, pickAndUpload } from '../lib/actions';

interface Cmd {
  id: string;
  icon: IconName;
  label: string;
  hint?: string;
  hue?: number;
  run: () => void;
}

export function Palette() {
  const open = useUi((s) => s.palette);
  return <AnimatePresence>{open && <PaletteBody />}</AnimatePresence>;
}

function PaletteBody() {
  const t = useT();
  const close = () => useUi.getState().setPalette(false);
  const [q, setQ] = useState('');
  const [sel, setSel] = useState(0);
  const [remote, setRemote] = useState<SearchResult[]>([]);
  const [busy, setBusy] = useState(false);
  const recents = useSettings((s) => s.recents);
  const drives = useSystem((s) => s.drives);
  const inputRef = useRef<HTMLInputElement>(null);
  const settings = useSettings();

  const go = useCallback((route: Route) => { useUi.getState().setRoute(route); close(); }, []);
  const openPath = useCallback((path: string, file = false) => {
    useUi.getState().setRoute('files');
    const pane = useUi.getState().activePane;
    void usePanes.getState().load(pane, file ? parentPath(path) : path, { reveal: file ? path : undefined });
    close();
  }, []);

  const base: Cmd[] = useMemo(() => [
    { id: 'home', icon: 'home', label: t('Ana sayfaya git', 'Go to Home'), run: () => go('home') },
    { id: 'files', icon: 'folder', label: t('Dosyaları aç', 'Open Files'), run: () => go('files') },
    { id: 'transfers', icon: 'transfer', label: t('Aktarımları göster', 'Show Transfers'), run: () => go('transfers') },
    { id: 'payloads', icon: 'rocket', label: t('Payloadları göster', 'Show Payloads'), run: () => go('payloads') },
    { id: 'system', icon: 'cpu', label: t('Sistem bilgisi', 'System info'), run: () => go('system') },
    { id: 'settings', icon: 'sliders', label: t('Ayarlar', 'Settings'), run: () => go('settings') },
    { id: 'upload', icon: 'upload', label: t('Dosya yükle…', 'Upload files…'), run: () => { close(); pickAndUpload(useUi.getState().activePane); } },
    { id: 'pkgurl', icon: 'pkg', label: t('URL’den doğrudan PKG kur…', 'Direct install PKG from URL…'), run: () => { close(); void installUrlFlow(); } },
    { id: 'mkdir', icon: 'folderPlus', label: t('Yeni klasör oluştur', 'New folder'), run: () => { close(); void newFolder(useUi.getState().activePane); } },
    { id: 'dual', icon: 'columns', label: settings.dual ? t('Tek panele dön', 'Single pane') : t('Çift panel modu', 'Dual pane mode'), run: () => { settings.set({ dual: !settings.dual }); useUi.getState().setRoute('files'); close(); } },
    { id: 'view', icon: settings.view === 'grid' ? 'list' : 'grid', label: settings.view === 'grid' ? t('Liste görünümü', 'List view') : t('Izgara görünümü', 'Grid view'), run: () => { settings.set({ view: settings.view === 'grid' ? 'list' : 'grid' }); close(); } },
    { id: 'theme', icon: settings.theme === 'daybreak' ? 'moon' : 'sun', label: t('Temayı değiştir', 'Cycle theme'), run: () => { const order = ['nebula', 'amoled', 'daybreak', 'prospero'] as const; settings.set({ theme: order[(order.indexOf(settings.theme) + 1) % order.length] }); close(); } },
    { id: 'lang', icon: 'sparkle', label: settings.lang === 'tr' ? 'Switch to English' : 'Türkçeye geç', run: () => { settings.set({ lang: settings.lang === 'tr' ? 'en' : 'tr' }); close(); } },
    ...drives.map((d): Cmd => ({ id: 'drive' + d.path, icon: d.kind === 'usb' || d.kind === 'ext' ? 'usb' : 'disk', label: `${t('Sürücü', 'Drive')}: ${d.label}`, hint: d.ntfs ? 'NTFS' : d.path, run: () => openPath(d.path) })),
    ...recents.slice(0, 5).map((p): Cmd => ({ id: 'recent' + p, icon: 'history', label: p, hint: t('son', 'recent'), run: () => openPath(p) })),
  ], [t, go, drives, recents, settings, openPath]);

  const typed = q.trim();
  const local = useMemo(() => {
    if (!typed) return base;
    const words = typed.toLowerCase().split(/\s+/);
    return base.filter((c) => words.every((w) => c.label.toLowerCase().includes(w) || (c.hint || '').toLowerCase().includes(w)));
  }, [typed, base]);

  // indexed file search (debounced)
  useEffect(() => {
    if (typed.length < 2 || typed[0] === '/') { setRemote([]); return; }
    let live = true;
    setBusy(true);
    const id = window.setTimeout(() => {
      search(typed, 40).then((r) => { if (live) setRemote(r.results); }).catch(() => { if (live) setRemote([]); }).finally(() => { if (live) setBusy(false); });
    }, 220);
    return () => { live = false; window.clearTimeout(id); };
  }, [typed]);

  const results: Cmd[] = useMemo(() => {
    const list: Cmd[] = [];
    if (typed[0] === '/') list.push({ id: 'goto', icon: 'arrowRight', label: `${t('Git', 'Go to')}: ${cleanPath(typed)}`, hint: 'Enter', run: () => openPath(cleanPath(typed)) });
    list.push(...local);
    for (const r of remote) list.push({ id: 'r' + r.path, icon: kindIcon(kindOf(r.name, r.dir)), label: r.name, hint: r.dir ? r.path : `${r.path.slice(0, r.path.lastIndexOf('/')) || '/'} · ${fmtBytes(r.size)}`, hue: KIND_HUE[kindOf(r.name, r.dir)], run: () => openPath(r.path, !r.dir) });
    return list;
  }, [typed, local, remote, t, openPath]);

  useEffect(() => { setSel(0); }, [typed, remote.length]);
  useEffect(() => { inputRef.current?.focus(); }, []);
  useEffect(() => {
    const el = document.querySelector('.nv-pal-item.sel');
    if (el && (el as any).scrollIntoView) (el as HTMLElement).scrollIntoView({ block: 'nearest' });
  }, [sel]);

  const onKey = (e: React.KeyboardEvent) => {
    if (e.key === 'ArrowDown') { e.preventDefault(); setSel((s) => Math.min(results.length - 1, s + 1)); }
    else if (e.key === 'ArrowUp') { e.preventDefault(); setSel((s) => Math.max(0, s - 1)); }
    else if (e.key === 'Enter') { e.preventDefault(); results[sel]?.run(); }
    else if (e.key === 'Escape') { e.preventDefault(); close(); }
    e.stopPropagation();
  };

  return (
    <motion.div className="nv-scrim nv-pal-scrim" initial={{ opacity: 0 }} animate={{ opacity: 1 }} exit={{ opacity: 0 }} onMouseDown={(e) => { if (e.target === e.currentTarget) close(); }}>
      <motion.div className="nv-pal glass" initial={{ opacity: 0, y: -30, scale: 0.95 }} animate={{ opacity: 1, y: 0, scale: 1 }} exit={{ opacity: 0, y: -16, scale: 0.97 }} transition={{ type: 'spring', stiffness: 500, damping: 34 }}>
        <div className="nv-pal-input">
          <Icon name="search" size={22} />
          <input ref={inputRef} value={q} onChange={(e) => setQ(e.target.value)} onKeyDown={onKey} placeholder={t('Komut, klasör veya dosya ara…  ( / ile yola git )', 'Search commands, folders or files…  ( / to jump to a path )')} spellCheck={false} />
          {busy && <span className="nv-spinner" />}
          <span className="kbd">Esc</span>
        </div>
        <div className="nv-pal-list">
          {results.length === 0 && <div className="nv-pal-empty">{t('Sonuç yok', 'No results')}</div>}
          {results.map((c, i) => (
            <button key={c.id} className={'nv-pal-item' + (i === sel ? ' sel' : '')} onMouseEnter={() => setSel(i)} onClick={() => c.run()}>
              <span className="ico" style={c.hue !== undefined ? { ['--k' as any]: c.hue } : undefined}><Icon name={c.icon} size={18} /></span>
              <span className="lbl">{c.label}</span>
              {c.hint && <span className="hint">{c.hint}</span>}
            </button>
          ))}
        </div>
        <div className="nv-pal-foot"><span><span className="kbd">↑</span><span className="kbd">↓</span> {t('gezin', 'navigate')}</span><span><span className="kbd">Enter</span> {t('seç', 'select')}</span><span className="nv-grow" /><span>{baseName(usePanes.getState().panes[useUi.getState().activePane].path) || '/'}</span></div>
      </motion.div>
    </motion.div>
  );
}
