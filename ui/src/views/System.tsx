import { useCallback, useEffect, useState } from 'react';
import { motion } from 'framer-motion';
import { Icon } from '../components/Icon';
import { Ring } from '../components/Transfers';
import { cancelSearch, getSearchStatus, ntfsDebug, rebuildSearch, shutdownPayload } from '../api/client';
import type { SearchStatus } from '../api/types';
import { fmtAgo, fmtBytes, fmtCount, labelCapacityMismatch } from '../lib/format';
import { useSettings, useT } from '../store/settings';
import { confirmDialog, toast, useUi } from '../store/ui';
import { useSystem } from '../store/system';

const LOGS: { path: string; tr: string; en: string }[] = [
  { path: '/data/Dosyahan/log.txt', tr: 'Ana günlük', en: 'Main log' },
  { path: '/data/Dosyahan/boot.log', tr: 'Açılış günlüğü', en: 'Boot log' },
  { path: '/data/Dosyahan/crash.log', tr: 'Çökme günlüğü', en: 'Crash log' },
  { path: '/data/Dosyahan/search_crawl.log', tr: 'Arama dizinleme', en: 'Search crawl' },
  { path: '/data/Dosyahan/pkg-installer.log', tr: 'PKG kurucu', en: 'PKG installer' },
];

export function SystemView() {
  const t = useT();
  const lang = useSettings((s) => s.lang);
  const status = useSystem((s) => s.status);
  const drives = useSystem((s) => s.drives);
  const volumes = useSystem((s) => s.volumes);
  const [search, setSearch] = useState<SearchStatus | null>(null);
  const [dbg, setDbg] = useState<any>(null);
  const [dbgBusy, setDbgBusy] = useState(false);

  const loadSearch = useCallback(() => { getSearchStatus().then(setSearch).catch(() => undefined); }, []);
  useEffect(() => { loadSearch(); void useSystem.getState().refreshStatus(); const id = window.setInterval(loadSearch, 2500); return () => window.clearInterval(id); }, [loadSearch]);

  const runDebug = async () => {
    setDbgBusy(true);
    try { setDbg(await ntfsDebug()); } catch (e: any) { toast('err', e.message); }
    setDbgBusy(false);
  };
  const shutdown = async () => {
    const ok = await confirmDialog({ title: t('Dosyahan kapatılsın mı?', 'Shut down Dosyahan?'), body: t('Web arayüzü ve 6006 portu kapanır. Yeniden başlatmak için payloadı tekrar gönderin.', 'The web UI and port 6006 will close. Send the payload again to restart.'), confirmLabel: t('Kapat', 'Shut down'), danger: true });
    if (!ok) return;
    try { await shutdownPayload(); toast('info', t('Kapatılıyor…', 'Shutting down…')); } catch (e: any) { toast('err', e.message); }
  };

  return (
    <div className="nv-view">
      <div className="nv-sys-grid">
        <motion.div className="card nv-sys-status" initial={{ opacity: 0, y: 20 }} animate={{ opacity: 1, y: 0 }}>
          <h3>{t('Durum', 'Status')}</h3>
          <div className="nv-sys-ver"><span className="nv-grad-text">{status ? status.version : '—'}</span><small>{status?.tag}</small></div>
          <div className="nv-chips">
            <span className="nv-chip"><span className="dot" />{t('Çalışıyor', 'Running')}</span>
            {status && <span className="nv-chip">PID {status.pid}</span>}
            {status && <span className="nv-chip">:{status.port}</span>}
            {status?.fileJobBusy && <span className="nv-chip">{t('Dosya işi aktif', 'File job busy')}</span>}
            {status?.pkgBusy && <span className="nv-chip">PKG</span>}
          </div>
          <button className="btn danger sm" style={{ marginTop: 18 }} onClick={() => void shutdown()}><Icon name="power" size={15} />{t('Payloadı kapat', 'Shut down payload')}</button>
        </motion.div>

        <motion.div className="card" initial={{ opacity: 0, y: 20 }} animate={{ opacity: 1, y: 0 }} transition={{ delay: 0.05 }}>
          <h3>{t('Depolama', 'Storage')}</h3>
          <div className="nv-stor">
            {drives.map((d) => (
              <div key={d.path} className="nv-stor-row">
                <Ring value={d.statvfs ? d.usedPercent / 100 : 0} size={46} stroke={5} hue={d.ntfs ? 8 : 218}><Icon name={d.ntfs ? 'hdd' : d.kind === 'usb' ? 'usb' : 'disk'} size={16} /></Ring>
                <div className="nv-stor-t"><b>{d.label}</b><small>{d.ntfs ? d.ntfs.dev : d.path}</small></div>
                <div className="nv-stor-s">{d.statvfs ? <><b>{fmtBytes(d.freeBytes)}</b> {t('boş', 'free')}<small>{fmtBytes(d.totalBytes)}</small></> : fmtBytes(d.totalBytes)}</div>
              </div>
            ))}
          </div>
        </motion.div>

        <motion.div className="card" initial={{ opacity: 0, y: 20 }} animate={{ opacity: 1, y: 0 }} transition={{ delay: 0.1 }}>
          <h3>{t('Arama dizini', 'Search index')}</h3>
          <div className="nv-idx">
            <div className="big">{search ? fmtCount(search.indexed || search.entries || 0) : '—'}</div>
            <small>{t('dizinlenmiş öğe', 'indexed entries')}{search?.builtAt ? ` · ${fmtAgo(search.builtAt, lang)}` : ''}</small>
          </div>
          {search?.running && <div className="bar indet" style={{ margin: '12px 0' }}><i /></div>}
          <div style={{ display: 'flex', gap: 10, marginTop: 14 }}>
            <button className="btn sm primary" disabled={!!search?.running} onClick={() => void rebuildSearch().then(() => { toast('ok', t('Dizinleme başladı', 'Indexing started')); loadSearch(); })}><Icon name="refresh" size={15} />{t('Yeniden dizinle', 'Rebuild')}</button>
            {search?.running && <button className="btn sm danger" onClick={() => void cancelSearch().then(loadSearch)}>{t('İptal', 'Cancel')}</button>}
          </div>
        </motion.div>

        <motion.div className="card" initial={{ opacity: 0, y: 20 }} animate={{ opacity: 1, y: 0 }} transition={{ delay: 0.15 }}>
          <h3>{t('Günlükler', 'Logs')}</h3>
          <div className="nv-logs">
            {LOGS.map((l) => (
              <button key={l.path} className="nv-log-btn" onClick={() => useUi.getState().setViewer({ type: 'log', path: l.path, title: t(l.tr, l.en) })}>
                <Icon name="terminal" size={16} /><span>{t(l.tr, l.en)}</span><small>{l.path.slice(l.path.lastIndexOf('/') + 1)}</small>
              </button>
            ))}
          </div>
        </motion.div>

        <motion.div className="card nv-wide" initial={{ opacity: 0, y: 20 }} animate={{ opacity: 1, y: 0 }} transition={{ delay: 0.2 }}>
          <h3>NTFS</h3>
          <div className="nv-ntfs-row">
            <div>
              <b>{volumes.length}</b> {t('NTFS birim bulundu', 'NTFS volume(s) found')}
              <div className="nv-muted" style={{ fontSize: 13 }}>{t('Disk görünmüyorsa teşhis çıktısına bakın: aygıt düğümleri ve okuma hataları listelenir.', 'If a disk does not show up, run diagnostics: device nodes and read errors are listed.')}</div>
            </div>
            <div className="nv-grow" />
            <button className="btn sm" onClick={() => void useSystem.getState().refreshPlaces(true)}><Icon name="refresh" size={15} />{t('Yeniden tara', 'Rescan')}</button>
            <button className="btn sm primary" disabled={dbgBusy} onClick={() => void runDebug()}><Icon name="cpu" size={15} />{t('Teşhis', 'Diagnostics')}</button>
          </div>
          {volumes.map((v) => {
            const blocked = v.writable === false || v.dirty;
            const mismatch = labelCapacityMismatch(v.label || v.dev, v.totalBytes);
            return (
              <div key={v.vol} className="nv-vol-wrap">
                <div className="nv-vol">
                  <Icon name="hdd" size={18} /><b>{v.label || v.dev}</b><span className="nv-tag">{v.dev}</span><span>{fmtBytes(v.totalBytes)}</span><span className="nv-muted">{t('küme', 'cluster')} {fmtBytes(v.clusterSize, 0)}</span>{blocked ? <span className="nv-tag warn">{t('salt okunur', 'read-only')}</span> : <span className="nv-tag">{t('yazılabilir', 'writable')}</span>}{v.freeBytes != null && <span className="nv-muted">{fmtBytes(v.freeBytes)} {t('boş', 'free')}</span>}{v.dirty && <span className="nv-tag warn">{t('kirli bayrağı', 'dirty flag')}</span>}{mismatch && <span className="nv-tag warn">{t('etiket farklı', 'label mismatch')}</span>}
                </div>
                {mismatch && (
                  <div className="nv-cap-note">
                    {t(
                      `Etiket "${v.label || v.dev}" diyor; algılanan kapasite ${fmtBytes(mismatch.actual)}.`,
                      `Label says "${v.label || v.dev}"; detected capacity is ${fmtBytes(mismatch.actual)}.`,
                    )}
                  </div>
                )}
                {blocked && (
                  <div className="nv-ntfs-why">
                    {v.dirty
                      ? t('Windows Fast Startup, hazırda bekletme veya güvenli olmayan çıkarma NTFS kirli bayrağını bırakır. Windows’ta chkdsk /f çalıştırın veya Fast Startup’ı kapatıp diski yeniden takın.', 'Windows Fast Startup, hibernation or an unsafe removal left the NTFS dirty flag. Run chkdsk /f on Windows, or disable Fast Startup and reconnect the drive.')
                      : t('Birim açılırken salt okunur açıldı. Diski kullanan başka bir uygulama olabilir; USB adaptörünü ve yazma koruma anahtarını kontrol edip yeniden tarayın.', 'The volume was opened read-only. Another application may be using the drive; check the USB adapter and write-protect switch, then rescan.')}
                  </div>
                )}
              </div>
            );
          })}
          {dbg && (
            <div className="nv-table">
              <div className="nv-tr head"><span>{t('Aygıt düğümü', 'Device node')}</span><span>{t('Okuma', 'Read')}</span><span>errno</span><span>NTFS</span></div>
              {(dbg.devnodes || []).map((d: any) => (
                <div key={d.dev} className="nv-tr"><span>{d.dev}</span><span>{d.probed ? d.read : '—'}</span><span>{d.probed ? d.errno : '—'}</span><span>{d.ntfs ? '✓' : ''}</span></div>
              ))}
              {(dbg.devnodes || []).length === 0 && <div className="nv-tr"><span className="nv-muted">{t('/dev altında disk düğümü yok — USB disk takılı mı?', 'No disk nodes under /dev — is the USB drive attached?')}</span></div>}
            </div>
          )}
        </motion.div>
      </div>
    </div>
  );
}
