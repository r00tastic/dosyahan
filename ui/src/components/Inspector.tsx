import { useEffect, useState } from 'react';
import { motion } from 'framer-motion';
import type { Entry } from '../api/types';
import { Icon, kindIcon } from './Icon';
import { KIND_HUE } from '../lib/kinds';
import { chmod, getDu, getStat } from '../api/client';
import { rawUrl } from '../lib/paths';
import { fmtAgo, fmtBytes, fmtDate } from '../lib/format';
import { useSettings, useT } from '../store/settings';
import { usePanes } from '../store/panes';
import { toast, useUi, type PaneId } from '../store/ui';
import { useSystem } from '../store/system';
import { Ring } from './Transfers';
import { splitNtfs } from '../lib/paths';

export function Inspector({ pane }: { pane: PaneId }) {
  const t = useT();
  const lang = useSettings((s) => s.lang);
  const p = usePanes((s) => s.panes[pane]);
  const entry: Entry | null = p.entries.find((e) => e.path === p.selection[p.selection.length - 1]) || null;
  const path = entry ? entry.path : p.path;
  const [du, setDu] = useState<{ size: number; files: number; dirs: number } | null>(null);
  const [duBusy, setDuBusy] = useState(false);
  const [stat, setStat] = useState<any>(null);
  const [mode, setMode] = useState('');
  const ntfs = !!splitNtfs(path);
  const drive = useSystem((s) => s.places.find((x) => path === x.path || path.startsWith(x.path + '/')));

  useEffect(() => {
    setDu(null);
    setStat(null);
    if (ntfs) return;
    let live = true;
    getStat(path).then((s) => { if (live) { setStat(s); setMode((s.mode & 0o7777).toString(8)); } }).catch(() => undefined);
    return () => { live = false; };
  }, [path, ntfs]);

  const calcDu = async () => {
    setDuBusy(true);
    try { setDu(await getDu(path)); } catch (e: any) { toast('err', e.message); }
    setDuBusy(false);
  };
  const applyMode = async () => {
    try { await chmod(path, mode); toast('ok', 'chmod ' + mode); } catch (e: any) { toast('err', e.message); }
  };
  const hue = entry ? KIND_HUE[entry.kind] : 215;
  const used = stat && stat.statvfs ? stat.usedPercent / 100 : drive && drive.statvfs ? drive.usedPercent / 100 : 0;
  return (
    <motion.aside className="nv-inspector glass" initial={{ x: 60, opacity: 0 }} animate={{ x: 0, opacity: 1 }} exit={{ x: 60, opacity: 0 }} transition={{ type: 'spring', stiffness: 420, damping: 36 }}>
      <div className="nv-insp-head">
        <strong>{t('Ayrıntılar', 'Details')}</strong>
        <button className="btn icon sm ghost" onClick={() => useUi.getState().setInspector(false)} aria-label="close"><Icon name="x" size={16} /></button>
      </div>
      <div className="nv-insp-art" style={{ ['--k' as any]: hue }}>
        {entry && entry.kind === 'image' && !entry.ntfs ? <img src={rawUrl(entry.path)} alt="" /> : <Icon name={entry ? kindIcon(entry.kind) : 'folder'} size={64} stroke={1.3} />}
      </div>
      <div className="nv-insp-name">{entry ? entry.name : p.path === '/' ? 'PS5' : p.path.slice(p.path.lastIndexOf('/') + 1)}</div>
      <div className="nv-insp-path" onClick={() => { try { navigator.clipboard.writeText(path); toast('ok', t('Yol kopyalandı', 'Path copied')); } catch { /* ignore */ } }} title={t('Kopyalamak için tıkla', 'Click to copy')}>{path}</div>
      <dl className="nv-insp-list">
        <dt>{t('Tür', 'Kind')}</dt><dd>{entry ? (entry.dir ? t('Klasör', 'Folder') : entry.ext ? entry.ext.toUpperCase() : t('Dosya', 'File')) : t('Klasör', 'Folder')}{ntfs && <span className="nv-tag" style={{ marginLeft: 8 }}>NTFS</span>}</dd>
        {entry && !entry.dir && (<><dt>{t('Boyut', 'Size')}</dt><dd>{fmtBytes(entry.size)} <small>({entry.size.toLocaleString('tr-TR')} B)</small></dd></>)}
        {entry && (<><dt>{t('Değiştirilme', 'Modified')}</dt><dd>{fmtDate(entry.mtime, lang)} <small>{fmtAgo(entry.mtime, lang)}</small></dd></>)}
        {!entry && <><dt>{t('Öğe', 'Items')}</dt><dd>{p.entries.length.toLocaleString('tr-TR')}</dd></>}
        {(!entry || entry.dir) && (
          <><dt>{t('Toplam boyut', 'Total size')}</dt>
          <dd>{du ? <>{fmtBytes(du.size)} <small>{du.files.toLocaleString('tr-TR')} {t('dosya', 'files')}</small></> : ntfs ? '—' : <button className="btn sm" disabled={duBusy} onClick={() => void calcDu()}>{duBusy ? '…' : t('Hesapla', 'Calculate')}</button>}</dd></>
        )}
        {p.selection.length > 1 && (<><dt>{t('Seçili', 'Selected')}</dt><dd>{p.selection.length}</dd></>)}
      </dl>
      {!ntfs && stat && (
        <div className="nv-insp-mode">
          <label>{t('İzinler (sekizlik)', 'Permissions (octal)')}</label>
          <div style={{ display: 'flex', gap: 8 }}>
            <input className="field" style={{ height: 38 }} value={mode} onChange={(e) => setMode(e.target.value.replace(/[^0-7]/g, '').slice(0, 4))} />
            <button className="btn sm" onClick={() => void applyMode()}>{t('Uygula', 'Apply')}</button>
          </div>
        </div>
      )}
      {(drive || (stat && stat.statvfs)) && (
        <div className="nv-insp-disk">
          <Ring value={used} size={64} stroke={7} hue={218}><b style={{ fontSize: 13 }}>{Math.round(used * 100)}%</b></Ring>
          <div>
            <div style={{ fontWeight: 700 }}>{drive ? drive.label : t('Disk', 'Disk')}</div>
            <small>{stat && stat.statvfs ? `${fmtBytes(stat.freeBytes)} ${t('boş', 'free')} / ${fmtBytes(stat.totalBytes)}` : drive ? fmtBytes(drive.totalBytes) : ''}</small>
          </div>
        </div>
      )}
    </motion.aside>
  );
}
