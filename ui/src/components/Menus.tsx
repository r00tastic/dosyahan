import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import { AnimatePresence, motion } from 'framer-motion';
import type { Entry } from '../api/types';
import { Icon, type IconName } from './Icon';
import { isArchive, isEditable, isLaunchable, isPkg } from '../lib/kinds';
import { isReadOnlyPath } from '../lib/ntfs';
import {
  clipCopy, deleteFlow, downloadEntries, extractFlow, installFlow, installUrlFlow, launchFlow, newFolder, newTextFile, openEntry,
  paneSelection, pasteInto, pickAndUpload, pinFolder, renameEntry, transferTo,
} from '../lib/actions';
import { usePanes } from '../store/panes';
import { useSettings, useT } from '../store/settings';
import { useUi, type PaneId } from '../store/ui';
import { useClip } from '../store/clip';
import { copyMove } from '../store/transfers';
import { splitNtfs } from '../lib/paths';

interface MenuItem {
  icon?: IconName;
  label: string;
  hint?: string;
  danger?: boolean;
  disabled?: boolean;
  run?: () => void;
  sep?: boolean;
}

function useEntryActions(pane: PaneId, entry: Entry | null): MenuItem[] {
  const t = useT();
  const clip = useClip((s) => s.entries.length);
  const st = usePanes.getState();
  const dir = st.panes[pane].path;
  const ro = isReadOnlyPath(dir);
  const isNtfs = !!splitNtfs(dir);
  const sel = paneSelection(pane);
  const items: MenuItem[] = [];
  const add = (m: MenuItem) => items.push(m);
  if (entry) {
    const many = sel.length > 1;
    const selRo = sel.some((e) => isReadOnlyPath(e.path));
    if (!many) {
      add({ icon: entry.dir ? 'folder' : 'eye', label: entry.dir ? t('Aç', 'Open') : t('Aç / Görüntüle', 'Open / View'), hint: 'Enter', run: () => void openEntry(entry, pane) });
      if (!entry.dir && isEditable(entry.name, entry.size) && !entry.ntfs) add({ icon: 'edit', label: t('Düzenle', 'Edit'), run: () => useUi.getState().setViewer({ type: 'editor', path: entry.path }) });
      if (!entry.dir && isArchive(entry.name) && !entry.ntfs) add({ icon: 'archive', label: t('Arşivi çıkar…', 'Extract…'), run: () => void extractFlow(entry) });
      if (!entry.dir && isLaunchable(entry.name) && !entry.ntfs) add({ icon: 'rocket', label: t('Payload olarak çalıştır', 'Launch as payload'), run: () => void launchFlow(entry) });
    }
    if (sel.some((e) => !e.dir && isPkg(e.name))) add({ icon: 'pkg', label: t('PKG kur (Doğrudan)', 'Install PKG (Direct)'), run: () => void installFlow(sel) });
    add({ sep: true, label: '' });
    add({ icon: 'copy', label: t('Kopyala', 'Copy'), hint: 'Ctrl+C', run: () => clipCopy(sel, 'copy') });
    add({ icon: 'move', label: t('Kes', 'Cut'), hint: 'Ctrl+X', disabled: selRo, run: () => clipCopy(sel, 'move') });
    if (!many && entry.dir && clip) add({ icon: 'download', label: t('İçine yapıştır', 'Paste into'), hint: 'Ctrl+V', disabled: isReadOnlyPath(entry.path), run: () => void pasteInto(entry.path) });
    add({ icon: 'copy', label: t('Şuraya kopyala…', 'Copy to…'), run: () => void transferTo('copy', sel, pane) });
    add({ icon: 'move', label: t('Şuraya taşı…', 'Move to…'), disabled: selRo, run: () => void transferTo('move', sel, pane) });
    add({ sep: true, label: '' });
    if (!many) add({ icon: 'edit', label: t('Yeniden adlandır', 'Rename'), hint: 'F2', disabled: isReadOnlyPath(entry.path), run: () => void renameEntry(entry) });
    add({ icon: 'download', label: t('İndir', 'Download'), run: () => void downloadEntries(sel) });
    if (!many && entry.dir && !entry.ntfs) add({ icon: 'star', label: t('Kısayol ekle', 'Pin shortcut'), run: () => void pinFolder(entry) });
    if (!many) add({ icon: 'info', label: t('Özellikler', 'Properties'), run: () => useUi.getState().setInspector(true) });
    add({ sep: true, label: '' });
    add({ icon: 'trash', label: t('Sil', 'Delete'), hint: 'Del', danger: true, disabled: selRo, run: () => void deleteFlow(sel) });
  } else {
    add({ icon: 'folderPlus', label: t('Yeni klasör', 'New folder'), disabled: ro, run: () => void newFolder(pane) });
    add({ icon: 'filePlus', label: t('Yeni metin dosyası', 'New text file'), disabled: isNtfs, run: () => void newTextFile(pane) });
    add({ icon: 'upload', label: t('Dosya yükle…', 'Upload files…'), disabled: ro, run: () => pickAndUpload(pane) });
    add({ icon: 'upload', label: t('Klasör yükle…', 'Upload folder…'), disabled: ro, run: () => pickAndUpload(pane, true) });
    add({ icon: 'pkg', label: t('URL’den PKG kur…', 'Install PKG from URL…'), run: () => void installUrlFlow() });
    add({ sep: true, label: '' });
    add({ icon: 'copy', label: t('Yapıştır', 'Paste'), hint: 'Ctrl+V', disabled: !clip || ro, run: () => void pasteInto(dir) });
    add({ icon: 'refresh', label: t('Yenile', 'Refresh'), run: () => void usePanes.getState().refresh(pane, false) });
    add({ icon: 'check', label: t('Tümünü seç', 'Select all'), hint: 'Ctrl+A', run: () => {
      const { sortKey, sortAsc, dirsFirst, showHidden } = useSettings.getState();
      void import('../lib/sort').then(({ visibleEntries }) => usePanes.getState().selectAll(pane, visibleEntries(usePanes.getState().panes[pane].entries, { sortKey, sortAsc, dirsFirst, showHidden }, usePanes.getState().panes[pane].filter)));
    } });
  }
  return items;
}

export function ContextMenu() {
  const menu = useUi((s) => s.menu);
  const close = () => useUi.getState().openMenu(null);
  return (
    <AnimatePresence>
      {menu && <MenuBody key={menu.x + ':' + menu.y} {...menu} onClose={close} />}
    </AnimatePresence>
  );
}

function MenuBody({ x, y, pane, entry, onClose }: { x: number; y: number; pane: PaneId; entry: Entry | null; onClose: () => void }) {
  const items = useEntryActions(pane, entry);
  const ref = useRef<HTMLDivElement>(null);
  const [pos, setPos] = useState({ x, y });
  useLayoutEffect(() => {
    const el = ref.current;
    if (!el) return;
    const w = el.offsetWidth, h = el.offsetHeight;
    setPos({ x: Math.max(8, Math.min(x, window.innerWidth - w - 8)), y: Math.max(8, Math.min(y, window.innerHeight - h - 8)) });
  }, [x, y]);
  useEffect(() => {
    const down = (e: MouseEvent) => { if (ref.current && !ref.current.contains(e.target as Node)) onClose(); };
    const key = (e: KeyboardEvent) => { if (e.key === 'Escape') onClose(); };
    const scroll = () => onClose();
    window.addEventListener('mousedown', down);
    window.addEventListener('keydown', key);
    window.addEventListener('wheel', scroll, { passive: true });
    return () => { window.removeEventListener('mousedown', down); window.removeEventListener('keydown', key); window.removeEventListener('wheel', scroll); };
  }, [onClose]);
  return (
    <motion.div
      ref={ref}
      className="nv-menu glass"
      style={{ left: pos.x, top: pos.y, transformOrigin: 'top left' }}
      initial={{ opacity: 0, scale: 0.9, y: -6 }}
      animate={{ opacity: 1, scale: 1, y: 0 }}
      exit={{ opacity: 0, scale: 0.94 }}
      transition={{ type: 'spring', stiffness: 520, damping: 34 }}
      onContextMenu={(e) => e.preventDefault()}
    >
      {entry && <div className="nv-menu-head"><strong>{entry.name}</strong></div>}
      {items.map((it, i) => it.sep ? <div key={i} className="nv-menu-sep" /> : (
        <button key={i} className={'nv-menu-item' + (it.danger ? ' danger' : '')} disabled={it.disabled} onClick={() => { onClose(); it.run && it.run(); }} data-focusable>
          {it.icon && <Icon name={it.icon} size={17} />}
          <span>{it.label}</span>
          {it.hint && <span className="kbd">{it.hint}</span>}
        </button>
      ))}
    </motion.div>
  );
}

// ── floating action bar ─────────────────────────────────────────────────────
export function ActionBar({ pane }: { pane: PaneId }) {
  const t = useT();
  const sel = usePanes((s) => s.panes[pane].selection);
  const entries = usePanes((s) => s.panes[pane].entries);
  const dual = useSettings((s) => s.dual);
  const otherPath = usePanes((s) => s.panes[pane === 'a' ? 'b' : 'a'].path);
  const list = entries.filter((e) => sel.includes(e.path));
  const one = list.length === 1 ? list[0] : null;
  const selRo = list.some((e) => isReadOnlyPath(e.path));
  const pkgs = list.some((e) => !e.dir && isPkg(e.name));
  const otherRO = isReadOnlyPath(otherPath);
  const Btn = ({ icon, label, onClick, danger, primary, disabled }: { icon: IconName; label: string; onClick: () => void; danger?: boolean; primary?: boolean; disabled?: boolean }) => (
    <motion.button whileHover={{ y: -2 }} whileTap={{ scale: 0.94 }} className={'btn sm' + (danger ? ' danger' : primary ? ' primary' : '')} disabled={disabled} onClick={onClick} data-focusable>
      <Icon name={icon} size={15} />{label}
    </motion.button>
  );
  return (
    <AnimatePresence>
      {list.length > 0 && (
        <motion.div
          className="nv-actionbar glass"
          initial={{ opacity: 0, y: 40, scale: 0.94 }}
          animate={{ opacity: 1, y: 0, scale: 1 }}
          exit={{ opacity: 0, y: 30, scale: 0.96 }}
          transition={{ type: 'spring', stiffness: 440, damping: 32 }}
        >
          <div className="nv-ab-count"><b>{list.length}</b><span>{t('seçili', 'selected')}</span></div>
          {one && one.dir && <Btn icon="folder" label={t('Aç', 'Open')} onClick={() => void openEntry(one, pane)} />}
          {one && !one.dir && isArchive(one.name) && !one.ntfs && <Btn icon="archive" label={t('Çıkar', 'Extract')} primary onClick={() => void extractFlow(one)} />}
          {pkgs && <Btn icon="pkg" label={t('PKG kur', 'Install')} primary onClick={() => void installFlow(list)} />}
          {one && !one.dir && isLaunchable(one.name) && !one.ntfs && <Btn icon="rocket" label={t('Çalıştır', 'Launch')} primary onClick={() => void launchFlow(one)} />}
          {dual && !otherRO && <Btn icon="arrowRight" label={t('Karşıya kopyala', 'Copy across')} primary={!pkgs} onClick={() => void copyMove('copy', list, otherPath)} />}
          <Btn icon="copy" label={t('Kopyala', 'Copy')} onClick={() => clipCopy(list, 'copy')} />
          <Btn icon="move" label={t('Taşı…', 'Move to…')} disabled={selRo} onClick={() => void transferTo('move', list, pane)} />
          <Btn icon="download" label={t('İndir', 'Download')} onClick={() => void downloadEntries(list)} />
          <Btn icon="trash" label={t('Sil', 'Delete')} danger disabled={selRo} onClick={() => void deleteFlow(list)} />
          <button className="btn icon sm ghost" onClick={() => usePanes.getState().clearSelection(pane)} aria-label="clear"><Icon name="x" size={16} /></button>
        </motion.div>
      )}
    </AnimatePresence>
  );
}
