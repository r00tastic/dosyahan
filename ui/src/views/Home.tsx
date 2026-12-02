import { useEffect, useMemo, useRef, useState } from 'react';
import { motion } from 'framer-motion';
import { Icon, type IconName } from '../components/Icon';
import { Ring, TaskCard } from '../components/Transfers';
import { useGreeting } from '../components/Shell';
import { Ps5Art } from '../components/Ps5Art';
import { useSystem } from '../store/system';
import { useSettings, useT } from '../store/settings';
import { confirmDialog, useUi } from '../store/ui';
import { usePanes } from '../store/panes';
import { useTransfers } from '../store/transfers';
import { fmtBytes } from '../lib/format';
import { labelCapacityMismatch } from '../lib/format';
import { baseName } from '../lib/paths';
import { pickAndUpload } from '../lib/actions';
import { ejectNtfs } from '../api/client';
import type { Place } from '../api/types';

const container = { hidden: {}, show: { transition: { staggerChildren: 0.06, delayChildren: 0.05 } } };
const item = { hidden: { opacity: 0, y: 26, scale: 0.97 }, show: { opacity: 1, y: 0, scale: 1, transition: { type: 'spring' as const, stiffness: 340, damping: 28 } } };

function Clock() {
  const [now, setNow] = useState(new Date());
  const lang = useSettings((s) => s.lang);
  useEffect(() => { const id = window.setInterval(() => setNow(new Date()), 1000); return () => window.clearInterval(id); }, []);
  const loc = lang === 'tr' ? 'tr-TR' : 'en-GB';
  return (
    <div className="nv-clock">
      <div className="time">{now.toLocaleTimeString(loc, { hour: '2-digit', minute: '2-digit' })}</div>
      <div className="date">{now.toLocaleDateString(loc, { weekday: 'long', day: 'numeric', month: 'long' })}</div>
    </div>
  );
}

function DriveCard({ drive }: { drive: Place }) {
  const t = useT();
  const ref = useRef<HTMLDivElement>(null);
  const lite = useUi((s) => s.lite);
  const ntfs = !!drive.ntfs;
  const usb = drive.kind === 'usb' || drive.kind === 'ext';
  const known = drive.statvfs && drive.totalBytes > 0;
  const pct = known ? drive.usedPercent / 100 : 0;
  const hue = ntfs ? 8 : usb ? 174 : 218;
  const mismatch = labelCapacityMismatch(drive.label, drive.totalBytes);
  const open = () => {
    useUi.getState().setRoute('files');
    void usePanes.getState().load(useUi.getState().activePane, drive.path);
  };
  const eject = async (ev: React.MouseEvent) => {
    ev.stopPropagation();
    if (!drive.ntfs) return;
    const ok = await confirmDialog({
      title: t('Güvenli çıkar', 'Safe eject'),
      body: t(
        `${drive.label} için bekleyen yazmalar diske aktarılacak ve birim ayrılacak. Devam edilsin mi?`,
        `Pending writes for ${drive.label} will be flushed and the volume released. Continue?`,
      ),
      confirmLabel: t('Çıkar', 'Eject'),
      danger: true,
    });
    if (!ok) return;
    try {
      await ejectNtfs(drive.ntfs.vol);
      useUi.getState().toast('ok', t(`${drive.label} güvenle çıkarıldı`, `${drive.label} ejected safely`));
      await useSystem.getState().refreshPlaces(false);
    } catch (e: any) {
      useUi.getState().toast('err', e.message || t('Birim çıkarılamadı', 'Could not eject the volume'));
    }
  };
  const onMove = (e: React.MouseEvent) => {
    if (lite) return;
    const el = ref.current;
    if (!el) return;
    const r = el.getBoundingClientRect();
    const x = (e.clientX - r.left) / r.width;
    const y = (e.clientY - r.top) / r.height;
    el.style.setProperty('--rx', `${((0.5 - y) * 12).toFixed(2)}deg`);
    el.style.setProperty('--ry', `${((x - 0.5) * 14).toFixed(2)}deg`);
    el.style.setProperty('--mx', `${(x * 100).toFixed(1)}%`);
    el.style.setProperty('--my', `${(y * 100).toFixed(1)}%`);
  };
  const onLeave = () => {
    const el = ref.current;
    if (el) {
      el.style.setProperty('--rx', '0deg');
      el.style.setProperty('--ry', '0deg');
    }
  };
  return (
    <motion.div
      ref={ref}
      variants={item}
      className="nv-drive"
      style={{ ['--k' as any]: hue }}
      onClick={open}
      onKeyDown={(e) => {
        if (e.key === 'Enter' || e.key === ' ') {
          e.preventDefault();
          open();
        }
      }}
      onMouseMove={onMove}
      onMouseLeave={onLeave}
      role="button"
      tabIndex={0}
      data-focusable
    >
      <span className="shine" />
      <div className="nv-drive-top">
        <Ring value={pct} size={74} stroke={7} hue={hue}>
          <Icon name={ntfs ? 'hdd' : usb ? 'usb' : 'disk'} size={26} />
        </Ring>
        <div className="nv-drive-badges">
          {ntfs && <span className="nv-tag glow">NTFS</span>}
          {ntfs && <span className="nv-tag">{drive.ntfs?.writable === false || drive.ntfs?.dirty ? t('Salt okunur', 'Read-only') : t('Okuma/Yazma', 'Read/Write')}</span>}
          {usb && !ntfs && <span className="nv-tag">USB</span>}
          {drive.ntfs?.dirty && <span className="nv-tag warn">{t('kirli', 'dirty')}</span>}
          {mismatch && <span className="nv-tag warn">{t('etiket farklı', 'label mismatch')}</span>}
        </div>
      </div>
      <div className="nv-drive-name">{drive.label}</div>
      <div className="nv-drive-path">{ntfs ? drive.ntfs!.dev : drive.path}</div>
      <div className="nv-drive-foot">
        {known ? (
          <>
            <div className="bar" style={{ height: 6 }}><i style={{ width: `${Math.min(100, drive.usedPercent)}%` }} /></div>
            <span><b>{fmtBytes(drive.usedBytes)}</b> / {fmtBytes(drive.totalBytes)} · {drive.usedPercent.toFixed(0)}%</span>
          </>
        ) : (
          <span>{drive.totalBytes ? fmtBytes(drive.totalBytes) : t('Kapasite bilinmiyor', 'Capacity unknown')}</span>
        )}
      </div>
      {mismatch && (
        <div className="nv-drive-note">
          {t(
            `Etiket "${drive.label}" diyor; algılanan kapasite ${fmtBytes(mismatch.actual)}.`,
            `Label says "${drive.label}"; detected capacity is ${fmtBytes(mismatch.actual)}.`,
          )}
        </div>
      )}
      {ntfs && (
        <div className="nv-drive-actions">
          <button type="button" className="btn sm nv-drive-eject" onClick={(e) => void eject(e)} onKeyDown={(e) => e.stopPropagation()}>
            <Icon name="power" size={14} />
            {t('Güvenli çıkar', 'Eject safely')}
          </button>
        </div>
      )}
    </motion.div>
  );
}

const TIPS = [
  ['İpucu: Ctrl+K ile her yere anında gidin.', 'Tip: press Ctrl+K to jump anywhere instantly.'],
  ['İpucu: Çift panel modunda dosyaları sürükleyip bırakarak kopyalayın.', 'Tip: in dual-pane mode, drag & drop files to copy.'],
  ['İpucu: Shift ile bırakırsanız kopyalama yerine taşınır.', 'Tip: hold Shift while dropping to move instead of copy.'],
  ['İpucu: Kopyalama sürerken uygulamadan çıkabilirsiniz — geri dönünce kaldığı yerden izlersiniz.', 'Tip: you can leave while a copy runs — it keeps going and reattaches when you return.'],
  ['İpucu: NTFS birimleri temizse yazılabilir; kirli birimler salt okunur kalır. PS5 dosyalarını doğrudan kopyalayıp yapıştırabilirsiniz.', 'Tip: NTFS volumes are writable when clean; dirty volumes stay read-only. Copy & paste files directly from PS5 storage.'],
];

export function HomeView() {
  const t = useT();
  const greeting = useGreeting();
  const drives = useSystem((s) => s.drives);
  const status = useSystem((s) => s.status);
  const loaded = useSystem((s) => s.loaded);
  const recents = useSettings((s) => s.recents);
  const settings = useSettings();
  const tasks = useTransfers((s) => s.tasks);
  const running = tasks.filter((x) => x.state === 'running');
  const online = useUi((s) => s.online);
  const [tip, setTip] = useState(0);
  useEffect(() => { const id = window.setInterval(() => setTip((x) => (x + 1) % TIPS.length), 7000); return () => window.clearInterval(id); }, []);
  const quick = useMemo(() => [
    { icon: 'upload' as IconName, hue: 218, title: t('Dosya yükle', 'Upload files'), sub: t('Bilgisayardan PS5’e', 'From this device to the PS5'), run: () => pickAndUpload('a') },
    { icon: 'rocket' as IconName, hue: 8, title: t('Payload çalıştır', 'Run a payload'), sub: t('ELF / BIN / JS', 'ELF / BIN / JS'), run: () => useUi.getState().setRoute('payloads') },
    { icon: 'pkg' as IconName, hue: 174, title: t('PKG kur', 'Install PKG'), sub: t('Homebrew klasöründe ara', 'Browse the homebrew folder'), run: () => { useUi.getState().setRoute('files'); void usePanes.getState().load('a', '/data/homebrew'); usePanes.getState().setFilter('a', '.pkg'); } },
    { icon: 'columns' as IconName, hue: 38, title: t('Çift panel', 'Dual pane'), sub: t('Sürükle & bırak kopyala', 'Drag & drop copy'), run: () => { settings.set({ dual: true }); useUi.getState().setRoute('files'); } },
    { icon: 'search' as IconName, hue: 190, title: t('Her yerde ara', 'Search everywhere'), sub: 'Ctrl+K', run: () => useUi.getState().setPalette(true) },
    { icon: 'hdd' as IconName, hue: 158, title: t('NTFS diskleri tara', 'Scan NTFS drives'), sub: t('USB / harici HDD', 'USB / external HDD'), run: () => { void useSystem.getState().refreshPlaces(true).then(() => { const n = useSystem.getState().volumes.length; useUi.getState().toast(n ? 'ok' : 'info', n ? t(`${n} NTFS disk bulundu`, `${n} NTFS volume(s) found`) : t('NTFS disk bulunamadı', 'No NTFS volume found')); }); } },
  ], [t, settings]);

  return (
    <div className="nv-view nv-home">
      <motion.div variants={container} initial="hidden" animate="show">
        <motion.section variants={item} className="nv-hero">
          <div>
            <div className="nv-eyebrow"><span className={'dot' + (online ? '' : ' off')} />{online ? t('Bağlı', 'Connected') : t('Çevrimdışı', 'Offline')}{status ? ` · ${status.tag}` : ''}</div>
            <h1>{greeting}, <span className="nv-grad-text">PS5</span></h1>
            <p>{t('Dosyalarını, sürücülerini ve aktarımlarını tek yerden yönet.', 'Manage your files, drives and transfers in one place.')}</p>
          </div>
          <Clock />
        </motion.section>

        <motion.section variants={item} className="nv-console-card">
          <div className="nv-console-copy">
            <div className="nv-eyebrow"><span className={`dot${online ? '' : ' off'}`} />{t('Konsol', 'Console')}</div>
            <h2>PlayStation 5</h2>
            <p>{t('Kablo yok. Dahili SSD ve harici diskler tek panelde.', 'No cable. Internal SSD and external drives in one place.')}</p>
            <div className="nv-console-meta">
              <span><b>825 GB</b> {t('dahili', 'internal')}</span>
              <span>{status ? status.tag : 'FW 13.60'}</span>
              <span>{online ? t('Bağlı', 'Connected') : t('Çevrimdışı', 'Offline')}</span>
            </div>
            <button type="button" className="btn sm primary" onClick={() => useUi.getState().setRoute('files')}>
              <Icon name="folder" size={15} />{t('Dosyaları aç', 'Open files')}
            </button>
          </div>
          <div className="nv-console-art"><Ps5Art /></div>
        </motion.section>

        {running.length > 0 && (
          <motion.section variants={item} className="nv-home-running">
            {running.slice(0, 2).map((x) => <TaskCard key={x.id} task={x} />)}
          </motion.section>
        )}

        <motion.div variants={item} className="section-title"><h2>{t('Depolama', 'Storage')}</h2><span>{drives.length} {t('sürücü', 'drives')}</span></motion.div>
        <div className="nv-drives">
          {drives.map((d) => <DriveCard key={d.path} drive={d} />)}
          {loaded && drives.length === 0 && <div className="card nv-muted">{t('Sürücü bulunamadı.', 'No drives found.')}</div>}
        </div>

        <motion.div variants={item} className="section-title"><h2>{t('Hızlı işlemler', 'Quick actions')}</h2></motion.div>
        <div className="nv-quick">
          {quick.map((q) => (
            <motion.button key={q.title} variants={item} className="nv-q" style={{ ['--k' as any]: q.hue }} whileHover={{ y: -5 }} whileTap={{ scale: 0.97 }} onClick={q.run} data-focusable>
              <span className="ico"><Icon name={q.icon} size={26} /></span>
              <b>{q.title}</b>
              <small>{q.sub}</small>
            </motion.button>
          ))}
        </div>

        {recents.length > 0 && (
          <>
            <motion.div variants={item} className="section-title"><h2>{t('Son konumlar', 'Recent places')}</h2></motion.div>
            <motion.div variants={item} className="nv-recents">
              {recents.slice(0, 8).map((p) => (
                <button key={p} className="nv-chip click" onClick={() => { useUi.getState().setRoute('files'); void usePanes.getState().load('a', p); }}>
                  <Icon name="folder" size={14} />{baseName(p) === '/' ? 'PS5' : baseName(p)}<small>{p}</small>
                </button>
              ))}
            </motion.div>
          </>
        )}

        <motion.div variants={item} className="nv-tip">
          <Icon name="sparkle" size={16} />
          <motion.span key={tip} initial={{ opacity: 0, y: 8 }} animate={{ opacity: 1, y: 0 }}>{t(TIPS[tip][0], TIPS[tip][1])}</motion.span>
        </motion.div>
      </motion.div>
    </div>
  );
}
