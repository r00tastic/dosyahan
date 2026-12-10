import { AnimatePresence, motion } from 'framer-motion';
import { Icon } from '../components/Icon';
import { AnimatedNumber, Sparkline, TaskCard, useStats } from '../components/Transfers';
import { useTransfers } from '../store/transfers';
import { useT } from '../store/settings';
import { fmtRate } from '../lib/format';

export function TransfersView() {
  const t = useT();
  const tasks = useTransfers((s) => s.tasks);
  const stats = useStats();
  const running = tasks.filter((x) => x.state === 'running');
  const finished = tasks.filter((x) => x.state !== 'running' && x.state !== 'queued');
  const speed = running.reduce((a, x) => a + (x.kind === 'extract' || x.kind === 'pkg' || x.kind === 'delete' ? 0 : x.speed), 0);
  return (
    <div className="nv-view">
      <div className="nv-tx-hero card">
        <div className="nv-tx-hero-l">
          <div className="nv-eyebrow">{running.length ? t('Canlı aktarım hızı', 'Live throughput') : t('Boşta', 'Idle')}</div>
          <div className="nv-tx-speed"><AnimatedNumber value={speed} format={fmtRate} ms={500} /></div>
          <div className="nv-tx-meta">
            <span><b>{running.length}</b> {t('aktif', 'active')}</span>
            <span><b>{finished.filter((x) => x.state === 'done').length}</b> {t('tamamlandı', 'done')}</span>
            {stats.peak > 0 && <span>{t('zirve', 'peak')} <b>{fmtRate(stats.peak)}</b></span>}
          </div>
        </div>
        <div className="nv-tx-graph">
          <Sparkline samples={stats.samples.length > 1 ? stats.samples : [0, 0]} height={120} hue={174} />
          <span className="nv-tx-graph-lbl">{t('son 2 dakika', 'last 2 minutes')}</span>
        </div>
      </div>

      <div className="section-title">
        <h2>{t('Aktarımlar', 'Transfers')}</h2>
        <span>{tasks.length}</span>
        <div className="nv-grow" />
        {finished.length > 0 && <button className="btn sm" onClick={() => useTransfers.getState().clearFinished()}><Icon name="trash" size={14} />{t('Bitenleri temizle', 'Clear finished')}</button>}
      </div>

      <div className="nv-task-list">
        <AnimatePresence initial={false}>
          {tasks.map((x) => <TaskCard key={x.id} task={x} />)}
        </AnimatePresence>
        {tasks.length === 0 && (
          <motion.div className="nv-tx-empty" initial={{ opacity: 0 }} animate={{ opacity: 1 }}>
            <div className="orbit"><i /><i /><i /><Icon name="transfer" size={40} stroke={1.4} /></div>
            <strong>{t('Henüz aktarım yok', 'No transfers yet')}</strong>
            <span>{t('Dosya kopyalayın, yükleyin veya arşiv çıkarın — burada canlı izleyin.', 'Copy, upload or extract — watch it live here.')}</span>
          </motion.div>
        )}
      </div>
    </div>
  );
}
