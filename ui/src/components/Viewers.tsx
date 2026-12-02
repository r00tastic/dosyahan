import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { AnimatePresence, motion } from 'framer-motion';
import { Icon } from './Icon';
import { useT } from '../store/settings';
import { toast, useUi, confirmDialog } from '../store/ui';
import { usePanes } from '../store/panes';
import { fetchRawText, readText, saveText } from '../api/client';
import { baseName, rawUrl } from '../lib/paths';
import { fmtBytes } from '../lib/format';
import { clamp } from '../lib/format';

// ── image viewer ────────────────────────────────────────────────────────────
function ImageViewer({ viewer }: { viewer: Extract<NonNullable<ReturnType<typeof useUi.getState>['viewer']>, { type: 'image' }> }) {
  const t = useT();
  const close = () => useUi.getState().setViewer(null);
  const [index, setIndex] = useState(viewer.index);
  const [scale, setScale] = useState(1);
  const [pos, setPos] = useState({ x: 0, y: 0 });
  const drag = useRef<{ x: number; y: number; px: number; py: number } | null>(null);
  const entry = viewer.entries[index];
  const go = useCallback((d: number) => { setIndex((i) => (i + d + viewer.entries.length) % viewer.entries.length); setScale(1); setPos({ x: 0, y: 0 }); }, [viewer.entries.length]);
  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (e.key === 'Escape') close();
      else if (e.key === 'ArrowRight') go(1);
      else if (e.key === 'ArrowLeft') go(-1);
      else if (e.key === '+' || e.key === '=') setScale((s) => clamp(s * 1.25, 0.5, 8));
      else if (e.key === '-') setScale((s) => clamp(s / 1.25, 0.5, 8));
      else if (e.key === '0') { setScale(1); setPos({ x: 0, y: 0 }); }
    };
    window.addEventListener('keydown', key);
    return () => window.removeEventListener('keydown', key);
  }, [go]);
  if (!entry) return null;
  return (
    <motion.div className="nv-viewer" initial={{ opacity: 0 }} animate={{ opacity: 1 }} exit={{ opacity: 0 }}
      onWheel={(e) => setScale((s) => clamp(s * (e.deltaY < 0 ? 1.12 : 0.89), 0.5, 8))}>
      <div className="nv-viewer-top">
        <strong>{entry.name}</strong>
        <span>{index + 1} / {viewer.entries.length} · {fmtBytes(entry.size)}</span>
        <div className="nv-grow" />
        <button className="btn icon sm" onClick={() => setScale((s) => clamp(s / 1.25, 0.5, 8))} aria-label="zoom out"><span style={{ fontSize: 20 }}>−</span></button>
        <button className="btn sm" onClick={() => { setScale(1); setPos({ x: 0, y: 0 }); }}>{Math.round(scale * 100)}%</button>
        <button className="btn icon sm" onClick={() => setScale((s) => clamp(s * 1.25, 0.5, 8))} aria-label="zoom in"><Icon name="plus" size={16} /></button>
        <button className="btn icon sm" onClick={close} aria-label="close"><Icon name="x" size={18} /></button>
      </div>
      <div
        className="nv-viewer-stage"
        onMouseDown={(e) => { drag.current = { x: e.clientX, y: e.clientY, px: pos.x, py: pos.y }; }}
        onMouseMove={(e) => { const d = drag.current; if (d) setPos({ x: d.px + e.clientX - d.x, y: d.py + e.clientY - d.y }); }}
        onMouseUp={() => { drag.current = null; }}
        onMouseLeave={() => { drag.current = null; }}
        onDoubleClick={() => { setScale((s) => (s > 1 ? 1 : 2.2)); setPos({ x: 0, y: 0 }); }}
      >
        <AnimatePresence mode="wait" initial={false}>
          <motion.img
            key={entry.path}
            src={rawUrl(entry.path)}
            alt={entry.name}
            draggable={false}
            initial={{ opacity: 0, scale: 0.96 }}
            animate={{ opacity: 1, scale: 1 }}
            exit={{ opacity: 0 }}
            transition={{ duration: 0.18 }}
            style={{ transform: `translate(${pos.x}px, ${pos.y}px) scale(${scale})`, cursor: scale > 1 ? 'grab' : 'zoom-in' }}
          />
        </AnimatePresence>
      </div>
      {viewer.entries.length > 1 && (
        <>
          <button className="nv-viewer-nav l" onClick={() => go(-1)} aria-label="previous"><Icon name="chevL" size={28} /></button>
          <button className="nv-viewer-nav r" onClick={() => go(1)} aria-label="next"><Icon name="chevR" size={28} /></button>
        </>
      )}
      <div className="nv-viewer-hint">{t('Tekerlek: yakınlaştır · Çift tıkla: 2,2× · ← → gezin', 'Wheel: zoom · Double-click: 2.2× · ← → browse')}</div>
    </motion.div>
  );
}

// ── text editor ─────────────────────────────────────────────────────────────
function Editor({ path }: { path: string }) {
  const t = useT();
  const [text, setText] = useState('');
  const [orig, setOrig] = useState('');
  const [version, setVersion] = useState('');
  const [state, setState] = useState<'loading' | 'ready' | 'error' | 'saving'>('loading');
  const [error, setError] = useState('');
  const taRef = useRef<HTMLTextAreaElement>(null);
  const gutterRef = useRef<HTMLDivElement>(null);
  const dirty = text !== orig;
  const lines = useMemo(() => Math.max(1, text.split('\n').length), [text]);

  useEffect(() => {
    let live = true;
    readText(path).then((r) => { if (!live) return; setText(r.text); setOrig(r.text); setVersion(r.version); setState('ready'); })
      .catch((e) => { if (live) { setError(e.message); setState('error'); } });
    return () => { live = false; };
  }, [path]);

  const close = useCallback(async () => {
    if (dirty && !(await confirmDialog({ title: t('Kaydedilmemiş değişiklikler', 'Unsaved changes'), body: t('Kapatırsanız değişiklikler kaybolur.', 'Closing will discard your changes.'), confirmLabel: t('Kapat', 'Discard'), danger: true }))) return;
    useUi.getState().setViewer(null);
  }, [dirty, t]);

  const save = useCallback(async () => {
    if (state === 'saving') return;
    setState('saving');
    try {
      const r = await saveText(path, version, text);
      setVersion(r.version || version);
      setOrig(text);
      toast('ok', t('Kaydedildi', 'Saved'));
      void usePanes.getState().refreshAll();
    } catch (e: any) { toast('err', e.message); }
    setState('ready');
  }, [path, version, text, state, t]);

  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 's') { e.preventDefault(); void save(); }
      else if (e.key === 'Escape') { void close(); }
    };
    window.addEventListener('keydown', key);
    return () => window.removeEventListener('keydown', key);
  }, [save, close]);

  return (
    <motion.div className="nv-viewer nv-editor" initial={{ opacity: 0, y: 24 }} animate={{ opacity: 1, y: 0 }} exit={{ opacity: 0, y: 24 }} transition={{ type: 'spring', stiffness: 380, damping: 34 }}>
      <div className="nv-viewer-top">
        <Icon name="text" size={20} style={{ color: 'var(--acc)' }} />
        <strong>{baseName(path)}</strong>
        <span className={dirty ? 'dirty' : ''}>{dirty ? t('● değiştirildi', '● modified') : fmtBytes(new Blob([text]).size)}</span>
        <span className="nv-path">{path}</span>
        <div className="nv-grow" />
        <button className="btn primary sm" disabled={!dirty || state !== 'ready'} onClick={() => void save()}><Icon name="check" size={15} />{state === 'saving' ? t('Kaydediliyor…', 'Saving…') : t('Kaydet', 'Save')}<span className="kbd" style={{ marginLeft: 6 }}>Ctrl+S</span></button>
        <button className="btn icon sm" onClick={() => void close()} aria-label="close"><Icon name="x" size={18} /></button>
      </div>
      {state === 'loading' && <div className="nv-center">…</div>}
      {state === 'error' && <div className="nv-center" style={{ color: 'var(--err)' }}>{error}</div>}
      {(state === 'ready' || state === 'saving') && (
        <div className="nv-editor-body">
          <div className="nv-gutter" ref={gutterRef} aria-hidden="true">{Array.from({ length: Math.min(lines, 20000) }, (_, i) => i + 1).join('\n')}</div>
          <textarea
            ref={taRef}
            className="nv-textarea"
            value={text}
            spellCheck={false}
            autoFocus
            onChange={(e) => setText(e.target.value)}
            onScroll={(e) => { if (gutterRef.current) gutterRef.current.scrollTop = (e.target as HTMLTextAreaElement).scrollTop; }}
            onKeyDown={(e) => {
              if (e.key === 'Tab') { e.preventDefault(); const el = e.currentTarget; const s = el.selectionStart; setText(text.slice(0, s) + '  ' + text.slice(el.selectionEnd)); requestAnimationFrame(() => { el.selectionStart = el.selectionEnd = s + 2; }); }
              e.stopPropagation();
              if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 's') { e.preventDefault(); void save(); }
              if (e.key === 'Escape') void close();
            }}
          />
        </div>
      )}
    </motion.div>
  );
}

// ── log viewer (auto-refreshing tail) ───────────────────────────────────────
function LogViewer({ path, title }: { path: string; title: string }) {
  const t = useT();
  const [text, setText] = useState('');
  const [err, setErr] = useState('');
  const [follow, setFollow] = useState(true);
  const [filter, setFilter] = useState('');
  const boxRef = useRef<HTMLPreElement>(null);
  const load = useCallback(async () => {
    try { setText(await fetchRawText(path, 160000)); setErr(''); } catch (e: any) { setErr(e.message); }
  }, [path]);
  useEffect(() => {
    void load();
    const id = window.setInterval(() => { if (follow) void load(); }, 2000);
    return () => window.clearInterval(id);
  }, [load, follow]);
  useEffect(() => { if (follow && boxRef.current) boxRef.current.scrollTop = boxRef.current.scrollHeight; }, [text, follow]);
  useEffect(() => {
    const key = (e: KeyboardEvent) => { if (e.key === 'Escape') useUi.getState().setViewer(null); };
    window.addEventListener('keydown', key);
    return () => window.removeEventListener('keydown', key);
  }, []);
  const shown = useMemo(() => {
    if (!filter.trim()) return text;
    const f = filter.toLowerCase();
    return text.split('\n').filter((l) => l.toLowerCase().includes(f)).join('\n');
  }, [text, filter]);
  return (
    <motion.div className="nv-viewer nv-editor" initial={{ opacity: 0, y: 24 }} animate={{ opacity: 1, y: 0 }} exit={{ opacity: 0, y: 24 }} transition={{ type: 'spring', stiffness: 380, damping: 34 }}>
      <div className="nv-viewer-top">
        <Icon name="terminal" size={20} style={{ color: 'var(--acc)' }} />
        <strong>{title}</strong>
        <span className="nv-path">{path}</span>
        <div className="nv-grow" />
        <label className="nv-filter" style={{ width: 220 }}><Icon name="search" size={15} /><input value={filter} onChange={(e) => setFilter(e.target.value)} placeholder={t('Filtrele…', 'Filter…')} /></label>
        <button className={'btn sm' + (follow ? ' on' : '')} onClick={() => setFollow(!follow)}><Icon name={follow ? 'pause' : 'play'} size={14} />{follow ? t('Canlı', 'Live') : t('Durdu', 'Paused')}</button>
        <button className="btn icon sm" onClick={() => useUi.getState().setViewer(null)} aria-label="close"><Icon name="x" size={18} /></button>
      </div>
      {err ? <div className="nv-center" style={{ color: 'var(--err)' }}>{err}</div> : <pre className="nv-log" ref={boxRef}>{shown || t('(boş)', '(empty)')}</pre>}
    </motion.div>
  );
}

export function Viewers() {
  const viewer = useUi((s) => s.viewer);
  return (
    <AnimatePresence>
      {viewer && viewer.type === 'image' && <ImageViewer key={'img' + viewer.entries[0]?.path} viewer={viewer} />}
      {viewer && viewer.type === 'editor' && <Editor key={'ed' + viewer.path} path={viewer.path} />}
      {viewer && viewer.type === 'log' && <LogViewer key={'log' + viewer.path} path={viewer.path} title={viewer.title} />}
    </AnimatePresence>
  );
}
