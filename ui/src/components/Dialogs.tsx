import { useEffect, useMemo, useRef, useState } from 'react';
import { AnimatePresence, motion } from 'framer-motion';
import { Icon } from './Icon';
import { useT } from '../store/settings';
import { useUi, promptDialog, type Dialog } from '../store/ui';
import { useSystem } from '../store/system';
import { listDir, mkdir } from '../api/client';
import { baseName, breadcrumbs, cleanPath, joinPath } from '../lib/paths';
import { isReadOnlyPath } from '../lib/ntfs';
import { fmtBytes } from '../lib/format';
import type { Entry } from '../api/types';

function Scrim({ children, onCancel }: { children: React.ReactNode; onCancel: () => void }) {
  return (
    <motion.div
      className="nv-scrim"
      initial={{ opacity: 0 }}
      animate={{ opacity: 1 }}
      exit={{ opacity: 0 }}
      onMouseDown={(e) => { if (e.target === e.currentTarget) onCancel(); }}
      onKeyDown={(e) => { if (e.key === 'Escape') { e.stopPropagation(); onCancel(); } }}
    >
      {children}
    </motion.div>
  );
}

const modalAnim = {
  initial: { opacity: 0, y: 30, scale: 0.94 },
  animate: { opacity: 1, y: 0, scale: 1 },
  exit: { opacity: 0, y: 14, scale: 0.96 },
  transition: { type: 'spring' as const, stiffness: 460, damping: 32 },
};

function Confirm({ d }: { d: Extract<Dialog, { type: 'confirm' }> }) {
  const t = useT();
  const ref = useRef<HTMLButtonElement>(null);
  useEffect(() => { ref.current?.focus(); }, []);
  return (
    <Scrim onCancel={() => d.resolve(false)}>
      <motion.div className="nv-modal glass" {...modalAnim}>
        <h2>{d.title}</h2>
        <p style={{ whiteSpace: 'pre-line', wordBreak: 'break-word' }}>{d.body}</p>
        <div className="actions">
          <button className="btn" onClick={() => d.resolve(false)}>{t('Vazgeç', 'Cancel')}</button>
          <button ref={ref} className={'btn ' + (d.danger ? 'danger' : 'primary')} onClick={() => d.resolve(true)}>{d.confirmLabel}</button>
        </div>
      </motion.div>
    </Scrim>
  );
}

function Prompt({ d }: { d: Extract<Dialog, { type: 'prompt' }> }) {
  const t = useT();
  const [v, setV] = useState(d.initial);
  const ref = useRef<HTMLInputElement>(null);
  useEffect(() => { ref.current?.focus(); ref.current?.select(); }, []);
  return (
    <Scrim onCancel={() => d.resolve(null)}>
      <motion.form className="nv-modal glass" {...modalAnim} onSubmit={(e) => { e.preventDefault(); if (v.trim()) d.resolve(v.trim()); }}>
        <h2>{d.title}</h2>
        <label>{d.label}</label>
        <input ref={ref} className="field" type={d.secret ? 'password' : 'text'} value={v} onChange={(e) => setV(e.target.value)} spellCheck={false} />
        <div className="actions">
          <button type="button" className="btn" onClick={() => d.resolve(null)}>{t('Vazgeç', 'Cancel')}</button>
          <button type="submit" className="btn primary" disabled={!v.trim()}>{d.confirmLabel}</button>
        </div>
      </motion.form>
    </Scrim>
  );
}

function Conflict({ d }: { d: Extract<Dialog, { type: 'conflict' }> }) {
  const t = useT();
  return (
    <Scrim onCancel={() => d.resolve('cancel')}>
      <motion.div className="nv-modal glass" {...modalAnim}>
        <h2>{t('Çakışma', 'Conflict')}</h2>
        <p><b>{d.name}</b> {t('hedefte zaten var.', 'already exists in the destination.')} {d.isDir ? t('Klasörler birleştirilir.', 'Folders are merged.') : ''}</p>
        <div className="nv-conflict">
          <button className="btn primary" onClick={() => d.resolve('overwrite')}><Icon name="check" size={16} />{d.isDir ? t('Birleştir', 'Merge') : t('Üzerine yaz', 'Overwrite')}</button>
          <button className="btn" onClick={() => d.resolve('skip')}>{t('Atla', 'Skip')}</button>
          <button className="btn" onClick={() => d.resolve('overwriteAll')}>{t('Hepsinin üzerine yaz', 'Overwrite all')}</button>
          <button className="btn" onClick={() => d.resolve('skipAll')}>{t('Hepsini atla', 'Skip all')}</button>
          <button className="btn danger" onClick={() => d.resolve('cancel')}>{t('İptal', 'Cancel')}</button>
        </div>
      </motion.div>
    </Scrim>
  );
}

function ExtractD({ d }: { d: Extract<Dialog, { type: 'extract' }> }) {
  const t = useT();
  const [dst, setDst] = useState(d.suggested);
  const [pw, setPw] = useState('');
  const ref = useRef<HTMLInputElement>(null);
  useEffect(() => { ref.current?.focus(); ref.current?.select(); }, []);
  const ok = dst.startsWith('/') && dst !== '/';
  return (
    <Scrim onCancel={() => d.resolve(null)}>
      <motion.form className="nv-modal glass" {...modalAnim} onSubmit={(e) => { e.preventDefault(); if (ok) d.resolve({ dst: cleanPath(dst), password: pw }); }}>
        <h2><Icon name="archive" size={22} style={{ verticalAlign: '-4px', marginRight: 10, color: 'var(--acc)' }} />{t('Arşivi çıkar', 'Extract archive')}</h2>
        <p>{d.entry.name} · {fmtBytes(d.entry.size)}</p>
        <label>{t('Hedef klasör', 'Destination folder')}</label>
        <input ref={ref} className="field" value={dst} onChange={(e) => setDst(e.target.value)} spellCheck={false} />
        <label>{t('Parola (yoksa boş bırakın)', 'Password (leave empty if none)')}</label>
        <input className="field" type="password" value={pw} onChange={(e) => setPw(e.target.value)} />
        <p style={{ marginTop: 12, fontSize: 13, color: 'var(--text-3)' }}>{t('Yalnızca /data ve USB/EXT bağlantılarına çıkarılabilir.', 'Extraction is allowed under /data and USB/EXT mounts only.')}</p>
        <div className="actions">
          <button type="button" className="btn" onClick={() => d.resolve(null)}>{t('Vazgeç', 'Cancel')}</button>
          <button type="submit" className="btn primary" disabled={!ok}><Icon name="archive" size={16} />{t('Çıkar', 'Extract')}</button>
        </div>
      </motion.form>
    </Scrim>
  );
}

function DestPicker({ d }: { d: Extract<Dialog, { type: 'dest' }> }) {
  const t = useT();
  const places = useSystem((s) => s.places);
  const drives = useSystem((s) => s.drives);
  const ntfsLabel = useSystem((s) => s.ntfsLabel);
  const [path, setPath] = useState(isReadOnlyPath(d.start) ? '/data' : cleanPath(d.start));
  const [dirs, setDirs] = useState<Entry[]>([]);
  const [busy, setBusy] = useState(false);
  const [err, setErr] = useState('');
  useEffect(() => {
    let live = true;
    setBusy(true);
    setErr('');
    listDir(path, true).then((e) => { if (live) setDirs(e.filter((x) => x.dir).sort((a, b) => a.name.localeCompare(b.name))); })
      .catch((e) => { if (live) { setDirs([]); setErr(e.message); } })
      .finally(() => { if (live) setBusy(false); });
    return () => { live = false; };
  }, [path]);
  const crumbs = useMemo(() => breadcrumbs(path, ntfsLabel), [path, ntfsLabel]);
  const quick = useMemo(() => {
    const base = places.filter((p) => p.kind !== 'mounts' && p.kind !== 'root');
    const seen = new Set(base.map((p) => p.path));
    const merged = [...base];
    for (const dr of drives) {
      if (!seen.has(dr.path) && !isReadOnlyPath(dr.path)) {
        merged.push(dr);
        seen.add(dr.path);
      }
    }
    return merged.slice(0, 10);
  }, [places, drives]);
  const newFolder = async () => {
    const name = await promptDialog({ title: t('Yeni klasör', 'New folder'), label: t('Klasör adı', 'Folder name'), initial: '', confirmLabel: t('Oluştur', 'Create') });
    if (!name) return;
    try { await mkdir(joinPath(path, name)); setPath(joinPath(path, name)); } catch (e: any) { setErr(e.message); }
  };
  return (
    <Scrim onCancel={() => d.resolve(null)}>
      <motion.div className="nv-modal glass nv-dest" {...modalAnim}>
        <h2>{d.title}</h2>
        <div className="nv-dest-quick">
          {quick.map((p) => (
            <button key={p.path} className={'btn sm' + (p.path === path ? ' on' : '')} onClick={() => setPath(p.path)}>
              <Icon name={p.kind === 'usb' || p.kind === 'ext' ? 'usb' : 'disk'} size={14} />{p.label}
            </button>
          ))}
        </div>
        <div className="nv-crumbs" style={{ margin: '10px 0' }}>
          {crumbs.map((c, i) => (
            <span key={c.path} className="nv-crumb-wrap">
              {i > 0 && <Icon name="chevR" size={14} className="nv-crumb-sep" />}
              <button className={'nv-crumb' + (i === crumbs.length - 1 ? ' last' : '')} onClick={() => setPath(c.path)}>{c.label}</button>
            </span>
          ))}
        </div>
        <div className="nv-dest-list">
          {path !== '/' && (
            <button className="nv-dest-row" onClick={() => setPath(cleanPath(path + '/..'))}><Icon name="arrowUp" size={16} /><span>..</span></button>
          )}
          {dirs.map((e) => (
            <button key={e.path} className="nv-dest-row" onClick={() => setPath(e.path)}><Icon name="folder" size={18} style={{ color: 'var(--acc)' }} /><span>{e.name}</span><Icon name="chevR" size={15} /></button>
          ))}
          {!busy && !dirs.length && !err && <div className="nv-dest-empty">{t('Alt klasör yok', 'No subfolders')}</div>}
          {busy && <div className="nv-dest-empty">…</div>}
          {err && <div className="nv-dest-empty" style={{ color: 'var(--err)' }}>{err}</div>}
        </div>
        <div className="actions" style={{ justifyContent: 'space-between' }}>
          <button className="btn" onClick={() => void newFolder()}><Icon name="folderPlus" size={16} />{t('Yeni klasör', 'New folder')}</button>
          <span style={{ display: 'flex', gap: 10 }}>
            <button className="btn" onClick={() => d.resolve(null)}>{t('Vazgeç', 'Cancel')}</button>
            <button className="btn primary" onClick={() => d.resolve(path)}>{d.confirmLabel}: <b style={{ maxWidth: 160, overflow: 'hidden', textOverflow: 'ellipsis' }}>{baseName(path) === '/' ? 'PS5' : baseName(path)}</b></button>
          </span>
        </div>
      </motion.div>
    </Scrim>
  );
}

export function Dialogs() {
  const dialogs = useUi((s) => s.dialogs);
  const top = dialogs[dialogs.length - 1];
  return (
    <AnimatePresence>
      {top && (
        <div key={top.id}>
          {top.type === 'confirm' && <Confirm d={top} />}
          {top.type === 'prompt' && <Prompt d={top} />}
          {top.type === 'conflict' && <Conflict d={top} />}
          {top.type === 'extract' && <ExtractD d={top} />}
          {top.type === 'dest' && <DestPicker d={top} />}
        </div>
      )}
    </AnimatePresence>
  );
}
