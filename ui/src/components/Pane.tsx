import { memo, useCallback, useEffect, useLayoutEffect, useMemo, useRef, useState } from 'react';
import { AnimatePresence, motion } from 'framer-motion';
import type { Entry } from '../api/types';
import { Icon, kindIcon } from './Icon';
import { KIND_HUE } from '../lib/kinds';
import { fmtAgo, fmtBytes } from '../lib/format';
import { breadcrumbs, rawUrl } from '../lib/paths';
import { visibleEntries } from '../lib/sort';
import { dnd, hasExternalFiles } from '../lib/dnd';
import {
  clipCopy, deleteFlow, dropOn, filesFromDrop, newFolder, openEntry, paneSelection, pasteInto, renameEntry,
} from '../lib/actions';
import { usePanes } from '../store/panes';
import { useSettings, useT } from '../store/settings';
import { useUi, type PaneId } from '../store/ui';
import { useSystem } from '../store/system';
import { useClip } from '../store/clip';
import { upload } from '../store/transfers';

// ── thumbnails ──────────────────────────────────────────────────────────────
const THUMB_MAX: Record<string, number> = { off: 0, small: 1.5 * 1048576, all: Infinity };

function Thumb({ entry, size }: { entry: Entry; size: number }) {
  const thumbs = useSettings((s) => s.thumbs);
  const hue = KIND_HUE[entry.kind];
  const [bad, setBad] = useState(false);
  const show = entry.kind === 'image' && !entry.ntfs && !bad && entry.size <= THUMB_MAX[thumbs];
  return (
    <div className="nv-art" style={{ ['--k' as any]: hue }}>
      {show ? (
        <img src={rawUrl(entry.path)} alt="" loading="lazy" decoding="async" draggable={false} onError={() => setBad(true)} />
      ) : (
        <Icon name={kindIcon(entry.kind)} size={Math.round(size)} stroke={1.5} />
      )}
    </div>
  );
}

interface ItemProps {
  entry: Entry;
  index: number;
  x: number;
  y: number;
  w: number;
  h: number;
  list: boolean;
  selected: boolean;
  focused: boolean;
  cut: boolean;
  pane: PaneId;
  onSelect: (e: Entry, ev: React.MouseEvent) => void;
  onOpen: (e: Entry) => void;
  onMenu: (e: Entry, ev: React.MouseEvent) => void;
  onDragStart: (e: Entry, ev: React.DragEvent) => void;
  onDropOn: (e: Entry, ev: React.DragEvent) => void;
}

const Item = memo(function Item(p: ItemProps) {
  const { entry: e } = p;
  const [over, setOver] = useState(false);
  const delay = p.index < 36 ? Math.min(p.index * 12, 300) : 0;
  const cls = 'nv-item' + (p.list ? ' row' : ' tile') + (p.selected ? ' sel' : '') + (p.focused ? ' foc' : '') + (over ? ' over' : '') + (p.cut ? ' cut' : '') + (e.dir ? ' dir' : '');
  return (
    <div className="nv-slot" style={{ transform: `translate3d(${p.x}px,${p.y}px,0)`, width: p.w, height: p.h }}>
    <div
      className={cls}
      data-path={e.path}
      style={{ animationDelay: `${delay}ms` }}
      draggable
      onClick={(ev) => p.onSelect(e, ev)}
      onDoubleClick={() => p.onOpen(e)}
      onContextMenu={(ev) => p.onMenu(e, ev)}
      onDragStart={(ev) => p.onDragStart(e, ev)}
      onDragEnd={() => dnd.clear()}
      onDragOver={e.dir ? (ev) => { ev.preventDefault(); ev.stopPropagation(); setOver(true); } : undefined}
      onDragLeave={e.dir ? () => setOver(false) : undefined}
      onDrop={e.dir ? (ev) => { setOver(false); p.onDropOn(e, ev); } : undefined}
    >
      <button className="nv-check" tabIndex={-1} aria-label="select" onClick={(ev) => { ev.stopPropagation(); p.onSelect(e, { ...ev, ctrlKey: true, metaKey: true } as any); }}>
        <Icon name="check" size={14} stroke={3} />
      </button>
      {p.list ? (
        <>
          <div className="nv-row-icon" style={{ ['--k' as any]: KIND_HUE[e.kind] }}><Icon name={kindIcon(e.kind)} size={22} /></div>
          <div className="nv-row-name" title={e.name}>{e.name}{e.ntfs && <span className="nv-tag">NTFS</span>}</div>
          <div className="nv-row-kind">{e.dir ? '' : e.ext.toUpperCase()}</div>
          <div className="nv-row-size">{e.dir ? '—' : e.partial ? '…' : fmtBytes(e.size)}</div>
          <div className="nv-row-date">{e.mtime ? fmtAgo(e.mtime) : '—'}</div>
          {e.dir && <Icon name="chevR" size={18} className="nv-row-go" />}
        </>
      ) : (
        <>
          <Thumb entry={e} size={Math.min(64, p.w * 0.34)} />
          {!e.dir && e.ext && <span className="nv-ext">{e.ext.length > 5 ? e.ext.slice(0, 5) : e.ext}</span>}
          <div className="nv-tile-name" title={e.name}>{e.name}</div>
          <div className="nv-tile-meta">{e.dir ? (e.ntfs ? 'NTFS' : '') : e.partial ? '…' : fmtBytes(e.size)}{e.mtime ? ` · ${fmtAgo(e.mtime)}` : ''}</div>
        </>
      )}
    </div>
    </div>
  );
});

// ── breadcrumbs ─────────────────────────────────────────────────────────────
function Breadcrumbs({ id }: { id: PaneId }) {
  const path = usePanes((s) => s.panes[id].path);
  const load = usePanes((s) => s.load);
  const ntfsLabel = useSystem((s) => s.ntfsLabel);
  const crumbs = useMemo(() => breadcrumbs(path, ntfsLabel), [path, ntfsLabel]);
  const [over, setOver] = useState<string | null>(null);
  let shown = crumbs.map((c, i) => ({ ...c, i }));
  if (shown.length > 5) shown = [shown[0], { label: '…', path: shown[shown.length - 4].path, i: -1 }, ...shown.slice(-3)];
  return (
    <div className="nv-crumbs" role="navigation">
      {shown.map((c, k) => (
        <span key={c.path + c.i} className="nv-crumb-wrap">
          {k > 0 && <Icon name="chevR" size={14} className="nv-crumb-sep" />}
          <motion.button
            className={'nv-crumb' + (c.i === crumbs.length - 1 ? ' last' : '') + (over === c.path ? ' over' : '')}
            layout="position"
            onClick={() => void load(id, c.path)}
            onDragOver={(ev) => { ev.preventDefault(); setOver(c.path); }}
            onDragLeave={() => setOver(null)}
            onDrop={(ev) => { ev.preventDefault(); setOver(null); void dropOn(c.path, dnd.get(), ev.shiftKey); dnd.clear(); }}
          >
            {k === 0 && <Icon name="home" size={15} />}
            {c.label}
          </motion.button>
        </span>
      ))}
    </div>
  );
}

// ── header ──────────────────────────────────────────────────────────────────
export function PaneHeader({ id }: { id: PaneId }) {
  const t = useT();
  const pane = usePanes((s) => s.panes[id]);
  const { goBack, goForward, up, refresh, setFilter } = usePanes.getState();
  const active = useUi((s) => s.activePane === id);
  const dual = useSettings((s) => s.dual);
  const clip = useClip((s) => s.entries.length);
  return (
    <div className={'nv-pane-head' + (active && dual ? ' active' : '')}>
      <div className="nv-nav">
        <button className="btn icon sm ghost" disabled={!pane.back.length} onClick={() => goBack(id)} aria-label="back"><Icon name="arrowLeft" size={18} /></button>
        <button className="btn icon sm ghost" disabled={!pane.forward.length} onClick={() => goForward(id)} aria-label="forward"><Icon name="arrowRight" size={18} /></button>
        <button className="btn icon sm ghost" disabled={pane.path === '/'} onClick={() => up(id)} aria-label="up"><Icon name="arrowUp" size={18} /></button>
      </div>
      <Breadcrumbs id={id} />
      <div className="nv-grow" />
      {clip > 0 && (
        <button className="btn sm" onClick={() => void pasteInto(pane.path)} title={t('Yapıştır', 'Paste')}>
          <Icon name="copy" size={15} />{t('Yapıştır', 'Paste')} <span className="nv-tag">{clip}</span>
        </button>
      )}
      <label className="nv-filter">
        <Icon name="search" size={15} />
        <input
          value={pane.filter}
          onChange={(e) => setFilter(id, e.target.value)}
          placeholder={t('Bu klasörde filtrele…', 'Filter this folder…')}
          spellCheck={false}
          onKeyDown={(e) => { if (e.key === 'Escape') { setFilter(id, ''); (e.target as HTMLInputElement).blur(); } e.stopPropagation(); }}
        />
        {pane.filter && <button className="nv-x" onClick={() => setFilter(id, '')} aria-label="clear"><Icon name="x" size={13} /></button>}
      </label>
      <button className={'btn icon sm ghost' + (pane.loading ? ' spin' : '')} onClick={() => void refresh(id, false)} aria-label="refresh"><Icon name="refresh" size={17} /></button>
    </div>
  );
}

// ── body (virtualised grid / list) ──────────────────────────────────────────
const PAD = 8;

export function PaneBody({ id }: { id: PaneId }) {
  const t = useT();
  const pane = usePanes((s) => s.panes[id]);
  const view = useSettings((s) => s.view);
  const sortKey = useSettings((s) => s.sortKey);
  const sortAsc = useSettings((s) => s.sortAsc);
  const dirsFirst = useSettings((s) => s.dirsFirst);
  const showHidden = useSettings((s) => s.showHidden);
  const clickOpen = useSettings((s) => s.clickOpen);
  const clipPaths = useClip((s) => (s.verb === 'move' ? s.entries.map((e) => e.path) : []));
  const setActive = useUi((s) => s.setActivePane);
  const openMenu = useUi((s) => s.openMenu);
  const lite = useUi((s) => s.lite);

  const visible = useMemo(
    () => visibleEntries(pane.entries, { sortKey, sortAsc, dirsFirst, showHidden }, pane.filter),
    [pane.entries, sortKey, sortAsc, dirsFirst, showHidden, pane.filter],
  );
  const visibleRef = useRef(visible);
  visibleRef.current = visible;

  const scrollRef = useRef<HTMLDivElement>(null);
  const [box, setBox] = useState({ w: 900, h: 600 });
  const [scrollTop, setScrollTop] = useState(0);
  const [rubber, setRubber] = useState<{ x: number; y: number; w: number; h: number } | null>(null);
  const [dropOver, setDropOver] = useState(false);

  useLayoutEffect(() => {
    const el = scrollRef.current;
    if (!el) return;
    const measure = () => setBox({ w: el.clientWidth, h: el.clientHeight });
    measure();
    if (typeof ResizeObserver === 'undefined') { window.addEventListener('resize', measure); return () => window.removeEventListener('resize', measure); }
    const ro = new ResizeObserver(measure);
    ro.observe(el);
    return () => ro.disconnect();
  }, []);

  const list = view === 'list';
  const gap = list ? 6 : 14;
  const minW = 172;
  const innerW = Math.max(200, box.w - PAD * 2 - 4);
  const cols = list ? 1 : Math.max(1, Math.floor((innerW + gap) / (minW + gap)));
  const itemW = list ? innerW : (innerW - gap * (cols - 1)) / cols;
  const itemH = list ? 58 : Math.round(itemW * 0.62) + 66;
  const rowH = itemH + gap;
  const n = visible.length;
  const rows = Math.ceil(n / cols);
  const totalH = rows * rowH + PAD * 2;
  const firstRow = Math.max(0, Math.floor((scrollTop - PAD) / rowH) - 2);
  const lastRow = Math.min(rows, Math.ceil((scrollTop + box.h) / rowH) + 2);
  const first = firstRow * cols;
  const last = Math.min(n, lastRow * cols);

  const indexOf = useCallback((path: string | null) => (path ? visibleRef.current.findIndex((e) => e.path === path) : -1), []);

  const scrollToIndex = useCallback((idx: number) => {
    const el = scrollRef.current;
    if (!el || idx < 0) return;
    const y = PAD + Math.floor(idx / cols) * rowH;
    if (y < el.scrollTop) el.scrollTop = Math.max(0, y - 8);
    else if (y + itemH > el.scrollTop + el.clientHeight) el.scrollTop = y + itemH - el.clientHeight + 12;
  }, [cols, rowH, itemH]);

  // enter animation + reveal (the folder we just left)
  useEffect(() => {
    const el = scrollRef.current;
    if (!el) return;
    el.scrollTop = 0;
    setScrollTop(0);
  }, [pane.navSeq]);
  useEffect(() => {
    if (!pane.reveal) return;
    const idx = indexOf(pane.reveal);
    if (idx >= 0) {
      scrollToIndex(idx);
      usePanes.getState().setFocus(id, pane.reveal);
      usePanes.getState().selectOnly(id, pane.reveal);
    }
  }, [pane.reveal, pane.entries, indexOf, scrollToIndex, id]);

  // ── selection & opening ──
  const onSelect = useCallback((e: Entry, ev: React.MouseEvent) => {
    const st = usePanes.getState();
    setActive(id);
    if (ev.shiftKey) st.range(id, visibleRef.current, e.path);
    else if (ev.ctrlKey || ev.metaKey) st.toggle(id, e.path);
    else {
      st.selectOnly(id, e.path);
      if (useSettings.getState().clickOpen && e.dir) void openEntry(e, id);
    }
  }, [id, setActive]);
  const onOpen = useCallback((e: Entry) => { void openEntry(e, id); }, [id]);
  const onMenu = useCallback((e: Entry, ev: React.MouseEvent) => {
    ev.preventDefault();
    const st = usePanes.getState();
    setActive(id);
    if (!st.panes[id].selection.includes(e.path)) st.selectOnly(id, e.path);
    openMenu({ x: ev.clientX, y: ev.clientY, pane: id, entry: e });
  }, [id, openMenu, setActive]);
  const onDragStart = useCallback((e: Entry, ev: React.DragEvent) => {
    const st = usePanes.getState();
    if (!st.panes[id].selection.includes(e.path)) st.selectOnly(id, e.path);
    const list2 = paneSelection(id);
    dnd.set(list2.length ? list2 : [e]);
    ev.dataTransfer.effectAllowed = 'copyMove';
    try { ev.dataTransfer.setData('text/plain', (list2.length ? list2 : [e]).map((x) => x.name).join('\n')); } catch { /* ignore */ }
  }, [id]);
  const onDropOn = useCallback((target: Entry, ev: React.DragEvent) => {
    ev.preventDefault();
    ev.stopPropagation();
    const items = dnd.get().filter((x) => x.path !== target.path);
    dnd.clear();
    void dropOn(target.path, items, ev.shiftKey);
  }, []);

  // ── keyboard ──
  const typeahead = useRef({ s: '', t: 0 });
  const onKeyDown = (ev: React.KeyboardEvent) => {
    const st = usePanes.getState();
    const v = visibleRef.current;
    const cur = indexOf(st.panes[id].focus);
    const move = (to: number, extend: boolean) => {
      const idx = Math.max(0, Math.min(v.length - 1, to));
      if (!v[idx]) return;
      st.setFocus(id, v[idx].path);
      if (extend) st.range(id, v, v[idx].path); else st.selectOnly(id, v[idx].path);
      scrollToIndex(idx);
    };
    const key = ev.key;
    const mod = ev.ctrlKey || ev.metaKey;
    if (key === 'ArrowDown') { ev.preventDefault(); move(cur < 0 ? 0 : cur + cols, ev.shiftKey); }
    else if (key === 'ArrowUp') { ev.preventDefault(); move(cur < 0 ? 0 : cur - cols, ev.shiftKey); }
    else if (key === 'ArrowRight' && !list) { ev.preventDefault(); move(cur + 1, ev.shiftKey); }
    else if (key === 'ArrowLeft' && !list) { ev.preventDefault(); move(cur - 1, ev.shiftKey); }
    else if (key === 'Home') { ev.preventDefault(); move(0, ev.shiftKey); }
    else if (key === 'End') { ev.preventDefault(); move(v.length - 1, ev.shiftKey); }
    else if (key === 'PageDown') { ev.preventDefault(); move(cur + cols * Math.max(1, Math.floor(box.h / rowH) - 1), ev.shiftKey); }
    else if (key === 'PageUp') { ev.preventDefault(); move(cur - cols * Math.max(1, Math.floor(box.h / rowH) - 1), ev.shiftKey); }
    else if (key === 'Enter') { const e = v[cur]; if (e) { ev.preventDefault(); void openEntry(e, id); } }
    else if (key === ' ') { const e = v[cur]; if (e) { ev.preventDefault(); st.toggle(id, e.path); } }
    else if (key === 'Backspace' || (ev.altKey && key === 'ArrowLeft')) { ev.preventDefault(); st.up(id); }
    else if (key === 'F2') { const sel = paneSelection(id); if (sel[0]) void renameEntry(sel[0]); }
    else if (key === 'Delete') { void deleteFlow(paneSelection(id)); }
    else if (mod && key.toLowerCase() === 'a') { ev.preventDefault(); st.selectAll(id, v); }
    else if (mod && key.toLowerCase() === 'c') { ev.preventDefault(); clipCopy(paneSelection(id), 'copy'); }
    else if (mod && key.toLowerCase() === 'x') { ev.preventDefault(); clipCopy(paneSelection(id), 'move'); }
    else if (mod && key.toLowerCase() === 'v') { ev.preventDefault(); void pasteInto(st.panes[id].path); }
    else if (key === 'Escape') { st.clearSelection(id); }
    else if (key.length === 1 && !mod && !ev.altKey) {
      const now = Date.now();
      const ta = typeahead.current;
      ta.s = now - ta.t > 900 ? key.toLowerCase() : ta.s + key.toLowerCase();
      ta.t = now;
      const startAt = ta.s.length === 1 ? cur + 1 : Math.max(0, cur);
      let idx = v.findIndex((e, i) => i >= startAt && e.name.toLowerCase().startsWith(ta.s));
      if (idx < 0) idx = v.findIndex((e) => e.name.toLowerCase().startsWith(ta.s));
      if (idx >= 0) move(idx, false);
    }
  };

  // ── rubber-band selection ──
  const rb = useRef<{ x0: number; y0: number; add: boolean; base: string[]; active: boolean } | null>(null);
  const onPointerDown = (ev: React.PointerEvent) => {
    if (ev.button !== 0) return;
    const target = ev.target as HTMLElement;
    if (target.closest('.nv-item')) return;
    const el = scrollRef.current!;
    const rect = el.getBoundingClientRect();
    setActive(id);
    el.focus();
    const add = ev.ctrlKey || ev.metaKey || ev.shiftKey;
    rb.current = { x0: ev.clientX - rect.left, y0: ev.clientY - rect.top + el.scrollTop, add, base: add ? usePanes.getState().panes[id].selection : [], active: false };
    if (!add) usePanes.getState().clearSelection(id);
    el.setPointerCapture(ev.pointerId);
  };
  const onPointerMove = (ev: React.PointerEvent) => {
    const r = rb.current;
    if (!r) return;
    const el = scrollRef.current!;
    const rect = el.getBoundingClientRect();
    const x = ev.clientX - rect.left;
    const y = ev.clientY - rect.top + el.scrollTop;
    if (!r.active && Math.abs(x - r.x0) + Math.abs(y - r.y0) < 6) return;
    r.active = true;
    const x1 = Math.min(r.x0, x), x2 = Math.max(r.x0, x), y1 = Math.min(r.y0, y), y2 = Math.max(r.y0, y);
    setRubber({ x: x1, y: y1, w: x2 - x1, h: y2 - y1 });
    // intersect with layout math (no DOM reads)
    const picked: string[] = [];
    const v = visibleRef.current;
    const rowA = Math.max(0, Math.floor((y1 - PAD) / rowH));
    const rowB = Math.min(rows - 1, Math.floor((y2 - PAD) / rowH));
    for (let row = rowA; row <= rowB; row++) {
      const top = PAD + row * rowH;
      if (y2 < top || y1 > top + itemH) continue;
      for (let c = 0; c < cols; c++) {
        const left = PAD + c * (itemW + gap);
        if (x2 < left || x1 > left + itemW) continue;
        const it = v[row * cols + c];
        if (it) picked.push(it.path);
      }
    }
    usePanes.getState().selectMany(id, r.add ? Array.from(new Set([...r.base, ...picked])) : picked);
  };
  const onPointerUp = (ev: React.PointerEvent) => {
    if (rb.current) {
      try { scrollRef.current!.releasePointerCapture(ev.pointerId); } catch { /* ignore */ }
      rb.current = null;
      setRubber(null);
    }
  };

  // ── drop of external files / entries on the empty area ──
  const onDragOver = (ev: React.DragEvent) => {
    ev.preventDefault();
    setDropOver(true);
  };
  const onDrop = async (ev: React.DragEvent) => {
    ev.preventDefault();
    setDropOver(false);
    const dir = usePanes.getState().panes[id].path;
    if (hasExternalFiles(ev.nativeEvent)) {
      const items = await filesFromDrop(ev.nativeEvent);
      if (items.length) void upload(items, dir);
      return;
    }
    const items = dnd.get();
    dnd.clear();
    void dropOn(dir, items, ev.shiftKey);
  };

  const selSet = useMemo(() => new Set(pane.selection), [pane.selection]);
  const cutSet = useMemo(() => new Set(clipPaths), [clipPaths]);
  const dirNum = pane.entries.filter((e) => e.dir).length;
  const empty = !pane.loading && !pane.error && visible.length === 0;

  return (
    <div className={'nv-pane-body' + (dropOver ? ' drop' : '')} onMouseDown={() => setActive(id)}>
      <div
        ref={scrollRef}
        className="nv-scroll"
        tabIndex={0}
        onKeyDown={onKeyDown}
        onScroll={(e) => { const st = (e.target as HTMLDivElement).scrollTop; const b = Math.floor(st / rowH) * rowH; setScrollTop((p) => (p === b ? p : b)); }}
        onPointerDown={onPointerDown}
        onPointerMove={onPointerMove}
        onPointerUp={onPointerUp}
        onPointerCancel={onPointerUp}
        onDragOver={onDragOver}
        onDragLeave={() => setDropOver(false)}
        onDrop={onDrop}
        onContextMenu={(e) => { if (!(e.target as HTMLElement).closest('.nv-item')) { e.preventDefault(); setActive(id); openMenu({ x: e.clientX, y: e.clientY, pane: id, entry: null }); } }}
      >
        <div key={pane.navSeq + ':' + pane.navDir} className={'nv-canvas ' + (lite ? '' : pane.navDir > 0 ? 'enter-fwd' : 'enter-back')} style={{ height: totalH }}>
          {visible.slice(first, last).map((e, k) => {
            const idx = first + k;
            const row = Math.floor(idx / cols);
            const col = idx % cols;
            return (
              <Item
                key={e.path}
                entry={e}
                index={k}
                x={PAD + col * (itemW + gap)}
                y={PAD + row * rowH}
                w={itemW}
                h={itemH}
                list={list}
                selected={selSet.has(e.path)}
                focused={pane.focus === e.path}
                cut={cutSet.has(e.path)}
                pane={id}
                onSelect={onSelect}
                onOpen={onOpen}
                onMenu={onMenu}
                onDragStart={onDragStart}
                onDropOn={onDropOn}
              />
            );
          })}
          {rubber && <div className="nv-rubber" style={{ left: rubber.x, top: rubber.y, width: rubber.w, height: rubber.h }} />}
        </div>
      </div>
      {pane.loading && pane.entries.length === 0 && <div className="nv-loading"><span /><span /><span /></div>}
      <AnimatePresence>
        {empty && (
          <motion.div className="nv-empty" initial={{ opacity: 0, y: 14 }} animate={{ opacity: 1, y: 0 }} exit={{ opacity: 0 }}>
            <Icon name={pane.filter ? 'search' : 'folder'} size={54} stroke={1.2} />
            <strong>{pane.filter ? t('Eşleşme yok', 'No matches') : t('Bu klasör boş', 'This folder is empty')}</strong>
            <span>{pane.filter ? t('Filtreyi temizleyin', 'Clear the filter') : t('Dosyaları buraya sürükleyip bırakın', 'Drop files here to upload')}</span>
            {!pane.filter && <button className="btn sm" onClick={() => void newFolder(id)}><Icon name="folderPlus" size={15} />{t('Yeni klasör', 'New folder')}</button>}
          </motion.div>
        )}
      </AnimatePresence>
      <div className="nv-pane-foot">
        <span>{pane.entries.length.toLocaleString('tr-TR')} {t('öğe', 'items')}{dirNum ? ` · ${dirNum} ${t('klasör', 'folders')}` : ''}</span>
        {pane.filter && <span>{visible.length.toLocaleString('tr-TR')} {t('eşleşme', 'matches')}</span>}
        {pane.selection.length > 0 && <span className="acc">{pane.selection.length} {t('seçili', 'selected')}</span>}
        <span className="nv-grow" />
        {dropOver && <span className="acc">{t('Bırakın', 'Drop')} — Shift = {t('taşı', 'move')}</span>}
      </div>
    </div>
  );
}
