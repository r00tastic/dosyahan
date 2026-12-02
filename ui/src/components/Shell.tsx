import { useEffect, useMemo } from 'react';
import { AnimatePresence, LayoutGroup, motion } from 'framer-motion';
import { Icon, type IconName } from './Icon';
import { useSettings, useT } from '../store/settings';
import { useUi, type Route } from '../store/ui';
import { useTransfers } from '../store/transfers';
import { LOGO_MARK } from '../assets/logoMark';

export function Aurora() {
  const lite = useUi((s) => s.lite);
  const speed = useTransfers((s) => (lite ? 0 : s.tasks.filter((t) => t.state === 'running').reduce((a, t) => a + t.speed, 0)));
  // the background breathes faster while data flows
  const boost = Math.min(3.2, 1 + Math.log10(1 + speed / 1048576) * 0.9);
  return (
    <div className="nv-bg" style={{ ['--speed' as any]: boost.toFixed(2) }}>
      {!lite && <><div className="nv-blob a" /><div className="nv-blob b" /><div className="nv-blob c" /><div className="nv-grain" /></>}
    </div>
  );
}

const NAV: { route: Route; icon: IconName; tr: string; en: string }[] = [
  { route: 'home', icon: 'home', tr: 'Ana sayfa', en: 'Home' },
  { route: 'files', icon: 'folder', tr: 'Dosyalar', en: 'Files' },
  { route: 'transfers', icon: 'transfer', tr: 'Aktarımlar', en: 'Transfers' },
  { route: 'payloads', icon: 'rocket', tr: 'Payloadlar', en: 'Payloads' },
  { route: 'system', icon: 'cpu', tr: 'Sistem', en: 'System' },
  { route: 'settings', icon: 'sliders', tr: 'Ayarlar', en: 'Settings' },
];

export function Dock() {
  const route = useUi((s) => s.route);
  const setRoute = useUi((s) => s.setRoute);
  const gamepad = useUi((s) => s.gamepad);
  const running = useTransfers((s) => s.tasks.filter((t) => t.state === 'running').length);
  const lang = useSettings((s) => s.lang);
  return (
    <nav className="nv-dock" aria-label="Navigation">
      <motion.div className="nv-logo" whileHover={{ rotate: -8, scale: 1.08 }} whileTap={{ scale: 0.94 }}>
        <img className="nv-logo-img" src={LOGO_MARK} alt="" aria-hidden="true" />
      </motion.div>
      <LayoutGroup id="dock">
        {NAV.map((n) => {
          const active = route === n.route;
          return (
            <button
              key={n.route}
              className={'nv-dock-btn' + (active ? ' active' : '')}
              onClick={() => setRoute(n.route)}
              aria-label={lang === 'tr' ? n.tr : n.en}
              data-focusable
            >
              {active && <motion.span layoutId="dock-pill" className="nv-dock-pill" transition={{ type: 'spring', stiffness: 460, damping: 34 }} />}
              <Icon name={n.icon} size={24} />
              {n.route === 'transfers' && running > 0 && <span className="nv-badge">{running}</span>}
              <span className="tip">{lang === 'tr' ? n.tr : n.en}</span>
            </button>
          );
        })}
      </LayoutGroup>
      <div className="nv-dock-spacer" />
      {gamepad && (
        <div className="nv-dock-btn" style={{ color: 'var(--ok)' }} title="DualSense">
          <Icon name="gamepad" size={22} />
        </div>
      )}
    </nav>
  );
}

export function Toasts() {
  const toasts = useUi((s) => s.toasts);
  return (
    <div className="nv-toasts">
      <AnimatePresence>
        {toasts.map((t) => (
          <motion.div
            key={t.id}
            className={'nv-toast glass ' + t.kind}
            initial={{ opacity: 0, y: -26, scale: 0.92 }}
            animate={{ opacity: 1, y: 0, scale: 1 }}
            exit={{ opacity: 0, y: -16, scale: 0.94 }}
            transition={{ type: 'spring', stiffness: 420, damping: 30 }}
            layout
          >
            <span className="ico"><Icon name={t.kind === 'ok' ? 'check' : t.kind === 'err' ? 'x' : 'info'} size={16} stroke={2.4} /></span>
            <span>{t.text}</span>
          </motion.div>
        ))}
      </AnimatePresence>
    </div>
  );
}

export function useGreeting() {
  const t = useT();
  return useMemo(() => {
    const h = new Date().getHours();
    if (h < 5) return t('İyi geceler', 'Good night');
    if (h < 12) return t('Günaydın', 'Good morning');
    if (h < 18) return t('İyi günler', 'Good afternoon');
    return t('İyi akşamlar', 'Good evening');
  }, [t]);
}

export function useBodyTheme() {
  const theme = useSettings((s) => s.theme);
  const hue = useSettings((s) => s.hue);
  const lite = useUi((s) => s.lite);
  useEffect(() => {
    document.documentElement.setAttribute('data-theme', theme);
    document.documentElement.style.setProperty('--hue', String(hue));
    document.documentElement.classList.toggle('lite', lite);
  }, [theme, hue, lite]);
}
