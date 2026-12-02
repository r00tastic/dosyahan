import { useCallback, useEffect, useRef, useState } from 'react';
import { AnimatePresence, motion } from 'framer-motion';
import { Aurora, Dock, Toasts, useBodyTheme } from './components/Shell';
import { Icon } from './components/Icon';
import { ContextMenu } from './components/Menus';
import { Dialogs } from './components/Dialogs';
import { Viewers } from './components/Viewers';
import { Palette } from './components/Palette';
import { TransferOrb, startStats } from './components/Transfers';
import { HomeView } from './views/Home';
import { FilesView } from './views/Files';
import { TransfersView } from './views/Transfers';
import { PayloadsView } from './views/Payloads';
import { SystemView } from './views/System';
import { SettingsView } from './views/Settings';
import { startGamepad } from './lib/gamepad';
import { installBackGuard } from './lib/back';
import { filesFromDrop } from './lib/actions';
import { hasExternalFiles } from './lib/dnd';
import { useSettings, useT } from './store/settings';
import { useUi, type Route } from './store/ui';
import { usePanes } from './store/panes';
import { useSystem } from './store/system';
import { resumeRunning, upload } from './store/transfers';
import { cleanPath } from './lib/paths';

const TITLES: Record<Route, [string, string, string, string]> = {
  home: ['Ana sayfa', 'Home', 'Konsolun kontrol merkezi', 'Your console control center'],
  files: ['Dosyalar', 'Files', '', ''],
  transfers: ['Aktarımlar', 'Transfers', 'Canlı hız ve ilerleme', 'Live speed and progress'],
  payloads: ['Payloadlar', 'Payloads', 'Tek dokunuşla çalıştır', 'Launch with one tap'],
  system: ['Sistem', 'System', 'Durum, günlükler, NTFS teşhisi', 'Status, logs, NTFS diagnostics'],
  settings: ['Ayarlar', 'Settings', 'Görünüm ve davranış', 'Appearance and behavior'],
};

function TopBar() {
  const t = useT();
  const route = useUi((s) => s.route);
  const online = useUi((s) => s.online);
  const status = useSystem((s) => s.status);
  const [a, b, c, d] = TITLES[route];
  return (
    <header className="nv-top">
      <div className="nv-title">
        <div key={route}>
          <h1>{t(a, b)}</h1>
          <small>{t(c, d)}</small>
        </div>
      </div>
      <div className="nv-top-spacer" />
      <button className="nv-chip click nv-search-btn" onClick={() => useUi.getState().setPalette(true)} data-focusable>
        <Icon name="search" size={15} />{t('Ara veya komut ver', 'Search or run a command')}<span className="kbd">Ctrl K</span>
      </button>
      <span className="nv-chip"><span className={'dot' + (online ? '' : ' off')} />{online ? (status ? status.version : t('Bağlı', 'Online')) : t('Çevrimdışı', 'Offline')}</span>
    </header>
  );
}

function DropZone() {
  const t = useT();
  const [over, setOver] = useState(false);
  const depth = useRef(0);
  const pane = useUi((s) => s.activePane);
  const path = usePanes((s) => s.panes[pane].path);
  useEffect(() => {
    const enter = (e: DragEvent) => { if (hasExternalFiles(e)) { depth.current++; setOver(true); } };
    const leave = (e: DragEvent) => { if (hasExternalFiles(e)) { depth.current = Math.max(0, depth.current - 1); if (!depth.current) setOver(false); } };
    const dropEv = async (e: DragEvent) => {
      if (!hasExternalFiles(e)) return;
      e.preventDefault();
      depth.current = 0;
      setOver(false);
      const st = usePanes.getState();
      const ui = useUi.getState();
      const target = st.panes[ui.activePane].path;
      const items = await filesFromDrop(e);
      if (items.length) void upload(items, target);
    };
    const over2 = (e: DragEvent) => { if (hasExternalFiles(e)) e.preventDefault(); };
    window.addEventListener('dragenter', enter);
    window.addEventListener('dragleave', leave);
    window.addEventListener('dragover', over2);
    window.addEventListener('drop', dropEv);
    return () => { window.removeEventListener('dragenter', enter); window.removeEventListener('dragleave', leave); window.removeEventListener('dragover', over2); window.removeEventListener('drop', dropEv); };
  }, []);
  return (
    <AnimatePresence>
      {over && (
        <motion.div className="nv-drop" initial={{ opacity: 0 }} animate={{ opacity: 1 }} exit={{ opacity: 0 }}>
          <motion.div className="nv-drop-card" initial={{ scale: 0.8, y: 20 }} animate={{ scale: 1, y: 0 }}>
            <div className="ring"><Icon name="upload" size={46} stroke={1.5} /></div>
            <strong>{t('Yüklemek için bırakın', 'Drop to upload')}</strong>
            <span>{cleanPath(path)}</span>
          </motion.div>
        </motion.div>
      )}
    </AnimatePresence>
  );
}

function GamepadHints() {
  const t = useT();
  const on = useUi((s) => s.gamepad);
  const hints = useSettings((s) => s.gamepadHints);
  return (
    <AnimatePresence>
      {on && hints && (
        <motion.div className="nv-hints glass" initial={{ opacity: 0, y: 20 }} animate={{ opacity: 1, y: 0 }} exit={{ opacity: 0, y: 20 }}>
          <span><b className="cross">✕</b>{t('Aç', 'Open')}</span>
          <span><b className="circle">○</b>{t('Geri', 'Back')}</span>
          <span><b className="square">□</b>{t('Seç', 'Select')}</span>
          <span><b className="tri">△</b>{t('Menü', 'Menu')}</span>
          <span><b>L1</b><b>R1</b>{t('Sayfa', 'Page')}</span>
          <span><b>OPT</b>{t('Ara', 'Search')}</span>
        </motion.div>
      )}
    </AnimatePresence>
  );
}

function usePerfProbe() {
  const perf = useSettings((s) => s.perf);
  useEffect(() => {
    if (perf === 'lite') { useUi.getState().set({ lite: true }); return; }
    if (perf === 'high') { useUi.getState().set({ lite: false }); return; }
    useUi.getState().set({ lite: true });
  }, [perf]);
}

function useHotkeys() {
  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      const mod = e.ctrlKey || e.metaKey;
      if (mod && e.key.toLowerCase() === 'k') { e.preventDefault(); const ui = useUi.getState(); ui.setPalette(!ui.palette); }
      else if (e.key === '/' && !(e.target as HTMLElement)?.closest('input,textarea')) { e.preventDefault(); useUi.getState().setPalette(true); }
    };
    window.addEventListener('keydown', key);
    return () => window.removeEventListener('keydown', key);
  }, []);
}

function useBoot() {
  useEffect(() => {
    const sys = useSystem.getState();
    void sys.refreshStatus();
    void sys.refreshPlaces(true);
    void resumeRunning();
    startStats();
    startGamepad();
    const a = window.setInterval(() => { if (!document.hidden) void useSystem.getState().refreshPlaces(false); }, 8000);
    const b = window.setInterval(() => { if (!document.hidden) void useSystem.getState().refreshStatus(); }, 15000);
    const vis = () => { if (!document.hidden) { void resumeRunning(); void useSystem.getState().refreshPlaces(false); } };
    document.addEventListener('visibilitychange', vis);
    window.addEventListener('pageshow', vis);
    // deep link: #/files/data/homebrew
    const hash = window.location.hash;
    if (hash.startsWith('#/files')) {
      useUi.getState().setRoute('files');
      void usePanes.getState().load('a', cleanPath(hash.slice(7) || '/data'), { history: 'replace' });
    }
    const stopBackGuard = installBackGuard();
    return () => { window.clearInterval(a); window.clearInterval(b); document.removeEventListener('visibilitychange', vis); window.removeEventListener('pageshow', vis); stopBackGuard(); };
  }, []);
}

export function App() {
  useBodyTheme();
  usePerfProbe();
  useHotkeys();
  useBoot();
  const route = useUi((s) => s.route);
  const lite = useUi((s) => s.lite);

  // keep the URL hash in sync for the files view (browser back / reload); only after a real load
  const loadedA = usePanes((s) => (s.panes.a.navSeq > 0 || s.panes.a.entries.length > 0 ? s.panes.a.path : ''));
  useEffect(() => {
    try { if (route === 'files' && loadedA) window.history.replaceState(window.history.state, '', '#/files' + (loadedA === '/' ? '' : loadedA)); } catch { /* ignore */ }
  }, [route, loadedA]);

  const view = useCallback(() => {
    switch (route) {
      case 'home': return <HomeView />;
      case 'files': return <FilesView />;
      case 'transfers': return <TransfersView />;
      case 'payloads': return <PayloadsView />;
      case 'system': return <SystemView />;
      default: return <SettingsView />;
    }
  }, [route]);

  return (
    <div className={'nv-app' + (lite ? ' lite' : '')}>
      <Aurora />
      <Dock />
      <div className="nv-main">
        <TopBar />
        <div className="nv-content">
          <div key={route} className="nv-route" style={{ position: 'absolute', top: 0, left: 0, right: 0, bottom: 0 }}>
            {view()}
          </div>
        </div>
      </div>
      <TransferOrb />
      <ContextMenu />
      <Dialogs />
      <Viewers />
      <Palette />
      <DropZone />
      <GamepadHints />
      <Toasts />
    </div>
  );
}
