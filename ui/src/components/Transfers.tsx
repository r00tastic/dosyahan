import { useEffect, useMemo, useRef, useState } from 'react';
import { AnimatePresence, motion } from 'framer-motion';
import { create } from 'zustand';
import type { Task, TaskKind } from '../api/types';
import { Icon, type IconName } from './Icon';
import { cancelTask, useTransfers } from '../store/transfers';
import { useT } from '../store/settings';
import { useUi } from '../store/ui';
import { fmtBytes, fmtDuration, fmtRate } from '../lib/format';

export const KIND_META: Record<TaskKind, { icon: IconName; hue: number; tr: string; en: string }> = {
  copy: { icon: 'copy', hue: 218, tr: 'Kopyalama', en: 'Copy' },
  move: { icon: 'move', hue: 174, tr: 'Taşıma', en: 'Move' },
  ntfs: { icon: 'hdd', hue: 8, tr: 'NTFS → PS5', en: 'NTFS → PS5' },
  upload: { icon: 'upload', hue: 38, tr: 'Yükleme', en: 'Upload' },
  extract: { icon: 'archive', hue: 174, tr: 'Arşiv çıkarma', en: 'Extract' },
  pkg: { icon: 'pkg', hue: 190, tr: 'PKG kurulumu', en: 'PKG install' },
  delete: { icon: 'trash', hue: 8, tr: 'Silme', en: 'Delete' },
};

// ── tiny visual building blocks ─────────────────────────────────────────────
export function AnimatedNumber({ value, format, ms = 600 }: { value: number; format: (n: number) => string; ms?: number }) {
  const [shown, setShown] = useState(value);
  const from = useRef(value);
  useEffect(() => {
    const start = performance.now();
    const a = from.current;
    let raf = 0;
    const tick = (now: number) => {
      const k = Math.min(1, (now - start) / ms);
      const e = 1 - Math.pow(1 - k, 3);
      const v = a + (value - a) * e;
      setShown(v);
      from.current = v;
      if (k < 1) raf = requestAnimationFrame(tick);
    };
    raf = requestAnimationFrame(tick);
    return () => cancelAnimationFrame(raf);
  }, [value, ms]);
  return <>{format(shown)}</>;
}

export function Sparkline({ samples, height = 44, hue = 174, fill = true }: { samples: number[]; height?: number; hue?: number; fill?: boolean }) {
  const W = 200;
  const pts = samples.length > 1 ? samples : [0, 0];
  const max = Math.max(1, ...pts) * 1.15;
  const step = W / Math.max(1, pts.length - 1);
  const y = (v: number) => height - 3 - (v / max) * (height - 8);
  let d = `M0 ${y(pts[0]).toFixed(1)}`;
  for (let i = 1; i < pts.length; i++) {
    const x0 = (i - 1) * step, x1 = i * step, yc = (y(pts[i - 1]) + y(pts[i])) / 2;
    d += ` C${(x0 + step / 2).toFixed(1)} ${y(pts[i - 1]).toFixed(1)}, ${(x0 + step / 2).toFixed(1)} ${yc.toFixed(1)}, ${x1.toFixed(1)} ${y(pts[i]).toFixed(1)}`;
  }
  const gid = useMemo(() => 'g' + Math.random().toString(36).slice(2, 7), []);
  const last = pts[pts.length - 1];
  const lastY = y(last);
  return (
    <div className="nv-spark-wrap" style={{ height }}>
      <svg className="nv-spark" viewBox={`0 0 ${W} ${height}`} preserveAspectRatio="none" style={{ height }}>
        <defs>
          <linearGradient id={gid} x1="0" y1="0" x2="0" y2="1">
            <stop offset="0" stopColor={`hsl(${hue},90%,66%)`} stopOpacity="0.55" />
            <stop offset="1" stopColor={`hsl(${hue},90%,66%)`} stopOpacity="0" />
          </linearGradient>
        </defs>
        {fill && <path d={`${d} L${W} ${height} L0 ${height} Z`} fill={`url(#${gid})`} />}
        <path d={d} fill="none" stroke={`hsl(${hue},95%,72%)`} strokeWidth="2" strokeLinecap="round" vectorEffect="non-scaling-stroke" />
      </svg>
      <i className="nv-spark-dot" style={{ top: `${(lastY / height) * 100}%` }} />
    </div>
  );
}

export function Ring({ value, size = 64, stroke = 7, hue = 174, children }: { value: number; size?: number; stroke?: number; hue?: number; children?: React.ReactNode }) {
  const r = (size - stroke) / 2;
  const c = 2 * Math.PI * r;
  const v = Math.max(0, Math.min(1, value));
  return (
    <div className="nv-ring" style={{ width: size, height: size }}>
      <svg width={size} height={size} viewBox={`0 0 ${size} ${size}`} style={{ transform: 'rotate(-90deg)' }}>
        <circle cx={size / 2} cy={size / 2} r={r} fill="none" stroke="var(--surface-3)" strokeWidth={stroke} />
        <motion.circle
          cx={size / 2} cy={size / 2} r={r} fill="none" strokeWidth={stroke} strokeLinecap="round"
          stroke={`hsl(${hue},92%,66%)`} strokeDasharray={c}
          initial={{ strokeDashoffset: c }} animate={{ strokeDashoffset: c * (1 - v) }}
          transition={{ type: 'spring', stiffness: 80, damping: 20 }}
          style={{ filter: `drop-shadow(0 0 6px hsla(${hue},95%,62%,.6))` }}
        />
      </svg>
      <div className="nv-ring-in">{children}</div>
    </div>
  );
}

// ── task card ───────────────────────────────────────────────────────────────
export function TaskCard({ task, compact = false }: { task: Task; compact?: boolean }) {
  const t = useT();
  const meta = KIND_META[task.kind];
  const pct = task.total > 0 ? Math.min(100, (task.done / task.total) * 100) : 0;
  const running = task.state === 'running';
  const elapsed = ((task.endedAt || Date.now()) - task.startedAt) / 1000;
  const avg = elapsed > 0 ? task.done / elapsed : 0;
  const bytesKind = task.kind !== 'extract' && task.kind !== 'pkg' && task.kind !== 'delete';
  return (
    <motion.div
      layout
      className={'nv-task card ' + task.state + (compact ? ' compact' : '')}
      style={{ ['--k' as any]: meta.hue }}
      initial={{ opacity: 0, y: 24, scale: 0.97 }}
      animate={{ opacity: 1, y: 0, scale: 1 }}
      exit={{ opacity: 0, x: -40, scale: 0.96 }}
      transition={{ type: 'spring', stiffness: 380, damping: 34 }}
    >
      <div className="nv-task-head">
        <div className="nv-task-ico"><Icon name={task.state === 'done' ? 'check' : task.state === 'error' ? 'x' : meta.icon} size={22} stroke={task.state === 'done' ? 2.6 : 1.8} /></div>
        <div className="nv-task-titles">
          <div className="nv-task-kind">{t(meta.tr, meta.en)}{task.items && task.items.total > 1 ? ` · ${Math.min(task.items.done + (running ? 1 : 0), task.items.total)}/${task.items.total}` : ''}</div>
          <div className="nv-task-title" title={task.title}>{task.title}</div>
          <div className="nv-task-sub" title={task.subtitle}>{task.state === 'error' ? task.error : task.state === 'canceled' ? t('İptal edildi', 'Canceled') : task.subtitle}</div>
        </div>
        {running && !compact && (
          <div className="nv-task-stats">
            <div className="nv-task-speed">{bytesKind ? <AnimatedNumber value={task.speed} format={fmtRate} ms={350} /> : `${Math.round(pct)}%`}</div>
            <div className="nv-task-eta">{task.eta > 0 ? `${fmtDuration(task.eta)} ${t('kaldı', 'left')}` : task.indeterminate ? t('hazırlanıyor', 'preparing') : ''}</div>
          </div>
        )}
        {!running && !compact && (
          <div className="nv-task-stats">
            <div className="nv-task-speed" style={{ fontSize: 18 }}>{task.state === 'done' ? t('Tamamlandı', 'Done') : task.state === 'error' ? t('Hata', 'Failed') : t('İptal', 'Canceled')}</div>
            <div className="nv-task-eta">{fmtDuration(elapsed)}{bytesKind && task.done > 0 && task.state === 'done' ? ` · ${fmtRate(avg)} ${t('ort.', 'avg')}` : ''}</div>
          </div>
        )}
        {task.cancelable && running && (
          <button className="btn icon sm danger" onClick={() => cancelTask(task.id)} aria-label="cancel" title={t('İptal', 'Cancel')}><Icon name="stop" size={14} /></button>
        )}
        {!running && !compact && (
          <button className="btn icon sm ghost" onClick={() => useTransfers.getState().remove(task.id)} aria-label="dismiss"><Icon name="x" size={15} /></button>
        )}
      </div>
      <div className={'bar' + (task.state === 'done' ? ' ok' : task.state === 'error' ? ' err' : task.indeterminate && running ? ' indet' : '')}>
        <i style={{ width: `${task.state === 'done' ? 100 : pct}%` }} />
      </div>
      {!compact && (
        <div className="nv-task-foot">
          <span>{bytesKind ? `${fmtBytes(task.done)} / ${task.total ? fmtBytes(task.total) : '?'}` : task.total ? `${Math.round(task.done)}%` : ''}</span>
          <span className="nv-grow" />
          <span>{running && task.total ? `${Math.round(pct)}%` : ''}</span>
        </div>
      )}
      {!compact && running && task.samples.length > 2 && bytesKind && <Sparkline samples={task.samples} hue={meta.hue} />}
    </motion.div>
  );
}

// ── aggregate throughput store (feeds the big graph) ────────────────────────
interface Stats { samples: number[]; peak: number }
export const useStats = create<Stats>(() => ({ samples: [], peak: 0 }));
let statsTimer = 0;
export function startStats() {
  if (statsTimer) return;
  statsTimer = window.setInterval(() => {
    const running = useTransfers.getState().tasks.filter((t) => t.state === 'running');
    const sum = running.reduce((a, t) => a + (t.kind === 'extract' || t.kind === 'pkg' || t.kind === 'delete' ? 0 : t.speed), 0);
    const cur = useStats.getState();
    useStats.setState({ samples: [...cur.samples, sum].slice(-120), peak: Math.max(cur.peak, sum) });
  }, 1000);
}

// ── floating orb ────────────────────────────────────────────────────────────
export function TransferOrb() {
  const t = useT();
  const tasks = useTransfers((s) => s.tasks);
  const setRoute = useUi((s) => s.setRoute);
  const route = useUi((s) => s.route);
  const lite = useUi((s) => s.lite);
  const [open, setOpen] = useState(false);
  const running = tasks.filter((x) => x.state === 'running');
  const recentDone = tasks.find((x) => x.state === 'done' && Date.now() - (x.endedAt || 0) < 5000);
  const total = running.reduce((a, x) => a + (x.total || 0), 0);
  const done = running.reduce((a, x) => a + Math.min(x.done, x.total || x.done), 0);
  const pct = total > 0 ? done / total : 0;
  const speed = running.reduce((a, x) => a + (x.kind === 'extract' || x.kind === 'pkg' || x.kind === 'delete' ? 0 : x.speed), 0);
  const [burst, setBurst] = useState(0);
  const lastDone = useRef<string | null>(null);
  useEffect(() => {
    if (recentDone && recentDone.id !== lastDone.current) { lastDone.current = recentDone.id; setBurst((b) => b + 1); }
  }, [recentDone]);
  const visible = (running.length > 0 || !!recentDone) && route !== 'transfers';
  const particles = useMemo(() => Array.from({ length: 22 }, (_, i) => ({ a: (i / 22) * 360 + Math.random() * 12, d: 54 + Math.random() * 40, h: 150 + Math.random() * 180, s: 5 + Math.random() * 5 })), [burst]);
  return (
    <AnimatePresence>
      {visible && (
        <motion.div className="nv-orb-wrap" initial={{ opacity: 0, scale: 0.4, y: 40 }} animate={{ opacity: 1, scale: 1, y: 0 }} exit={{ opacity: 0, scale: 0.5, y: 30 }} transition={{ type: 'spring', stiffness: 380, damping: 26 }}>
          <AnimatePresence>
            {open && running.length > 0 && (
              <motion.div className="nv-orb-panel glass" initial={{ opacity: 0, y: 12, scale: 0.94 }} animate={{ opacity: 1, y: 0, scale: 1 }} exit={{ opacity: 0, y: 8, scale: 0.96 }} transition={{ type: 'spring', stiffness: 460, damping: 32 }}>
                {running.slice(0, 4).map((x) => <TaskCard key={x.id} task={x} compact />)}
                <button className="btn sm primary" style={{ width: '100%' }} onClick={() => { setOpen(false); setRoute('transfers'); }}>{t('Tümünü gör', 'View all')}</button>
              </motion.div>
            )}
          </AnimatePresence>
          <motion.button className="nv-orb" onClick={() => setOpen(!open)} whileHover={{ scale: 1.07 }} whileTap={{ scale: 0.93 }} aria-label="transfers" data-focusable>
            <div className="nv-orb-fill">
              <svg viewBox="0 0 120 120" preserveAspectRatio="none" style={{ top: `${(1 - (recentDone && !running.length ? 1 : pct)) * 100}%` }} className={lite ? '' : 'wave'}>
                <path d="M0 14 Q15 0 30 14 T60 14 T90 14 T120 14 T150 14 T180 14 T210 14 T240 14 V140 H0Z" />
              </svg>
            </div>
            <svg className="nv-orb-ring" viewBox="0 0 80 80">
              <circle cx="40" cy="40" r="36" fill="none" stroke="rgba(255,255,255,.18)" strokeWidth="3" />
              <circle cx="40" cy="40" r="36" fill="none" stroke="#fff" strokeWidth="3.5" strokeLinecap="round" strokeDasharray={226} strokeDashoffset={226 * (1 - (running.length ? pct : 1))} style={{ transition: 'stroke-dashoffset .5s', transform: 'rotate(-90deg)', transformOrigin: '50% 50%' }} />
            </svg>
            <span className="nv-orb-txt">
              {running.length ? (<><b>{Math.round(pct * 100)}%</b><small>{speed > 0 ? fmtRate(speed) : `${running.length}×`}</small></>) : <Icon name="check" size={28} stroke={3} />}
            </span>
          </motion.button>
          {!lite && burst > 0 && recentDone && (
            <div key={burst} className="nv-burst" aria-hidden="true">
              {particles.map((p, i) => (
                <i key={i} style={{ ['--a' as any]: `${p.a}deg`, ['--d' as any]: `${p.d}px`, ['--h' as any]: p.h, width: p.s, height: p.s }} />
              ))}
            </div>
          )}
        </motion.div>
      )}
    </AnimatePresence>
  );
}
