import { useCallback, useEffect, useState } from 'react';
import { AnimatePresence, motion } from 'framer-motion';
import { Icon } from '../components/Icon';
import { listDir } from '../api/client';
import type { Entry } from '../api/types';
import { launchFlow } from '../lib/actions';
import { fmtBytes } from '../lib/format';
import { loadJSON, saveJSON } from '../lib/storage';
import { useT } from '../store/settings';
import { useUi } from '../store/ui';

const ROOTS = ['/data/homebrew', '/data/etaHEN', '/data', '/mnt/usb0', '/mnt/ext0'];
const RE = /\.(elf|bin|js)$/i;

export function PayloadsView() {
  const t = useT();
  const [root, setRoot] = useState(loadJSON('dosyahan.payroot', { v: '/data/homebrew' }).v);
  const [list, setList] = useState<Entry[]>([]);
  const [busy, setBusy] = useState(false);
  const [err, setErr] = useState('');
  const [q, setQ] = useState('');

  const scan = useCallback(async (path: string) => {
    setBusy(true);
    setErr('');
    try {
      const all = await listDir(path);
      setList(all.filter((e) => !e.dir && RE.test(e.name)).sort((a, b) => a.name.localeCompare(b.name)));
    } catch (e: any) { setList([]); setErr(e.message); }
    setBusy(false);
  }, []);
  useEffect(() => { void scan(root); saveJSON('dosyahan.payroot', { v: root }); }, [root, scan]);

  const shown = list.filter((e) => !q || e.name.toLowerCase().includes(q.toLowerCase()));
  return (
    <div className="nv-view">
      <div className="nv-pay-bar">
        <div className="nv-crumbs">
          {ROOTS.map((r) => <button key={r} className={'nv-crumb' + (r === root ? ' last' : '')} onClick={() => setRoot(r)}>{r}</button>)}
        </div>
        <div className="nv-grow" />
        <label className="nv-filter"><Icon name="search" size={15} /><input value={q} onChange={(e) => setQ(e.target.value)} placeholder={t('Payload ara…', 'Find a payload…')} /></label>
        <button className="btn sm" onClick={() => void scan(root)}><Icon name="refresh" size={15} />{t('Yenile', 'Rescan')}</button>
      </div>
      <p className="nv-muted" style={{ margin: '4px 2px 18px' }}>
        {t('Seçtiğiniz dosya konsolun payload yükleyicisine (port 9021) gönderilir. Yalnızca güvendiğiniz payloadları çalıştırın.', 'The chosen file is sent to the console’s payload loader (port 9021). Only run payloads you trust.')}
      </p>
      {busy && <div className="nv-muted">…</div>}
      {err && <div className="card" style={{ color: 'var(--err)' }}>{root}: {err}</div>}
      <div className="nv-pay-grid">
        <AnimatePresence mode="popLayout">
          {shown.map((e, i) => (
            <motion.button key={e.path} layout className="nv-pay" initial={{ opacity: 0, y: 24, scale: 0.94 }} animate={{ opacity: 1, y: 0, scale: 1 }} exit={{ opacity: 0, scale: 0.9 }} transition={{ type: 'spring', stiffness: 360, damping: 30, delay: Math.min(i * 0.03, 0.3) }} whileHover={{ y: -5 }} whileTap={{ scale: 0.97 }} onClick={() => void launchFlow(e)} data-focusable>
              <span className="ico"><Icon name="bolt" size={28} stroke={1.7} /></span>
              <b title={e.name}>{e.name}</b>
              <small>{fmtBytes(e.size)} · .{e.ext}</small>
              <span className="go"><Icon name="play" size={14} />{t('Çalıştır', 'Launch')}</span>
            </motion.button>
          ))}
        </AnimatePresence>
      </div>
      {!busy && !err && shown.length === 0 && (
        <div className="nv-tx-empty"><div className="orbit"><i /><i /><i /><Icon name="rocket" size={40} stroke={1.4} /></div><strong>{t('Payload bulunamadı', 'No payloads found')}</strong><span>{t('Başka bir klasör seçin veya dosya yükleyin.', 'Pick another folder or upload files.')}</span><button className="btn sm" onClick={() => useUi.getState().setRoute('files')}>{t('Dosyalara git', 'Open Files')}</button></div>
      )}
    </div>
  );
}
