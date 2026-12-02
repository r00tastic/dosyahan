import { useEffect, useRef, useState } from 'react';
import { AnimatePresence, motion } from 'framer-motion';
import { Icon } from '../components/Icon';
import { ActionBar } from '../components/Menus';
import { Inspector } from '../components/Inspector';
import { PaneBody, PaneHeader } from '../components/Pane';
import { installUrlFlow, newFolder, newTextFile, pickAndUpload } from '../lib/actions';
import { useSettings, useT, type SortKey } from '../store/settings';
import { useUi } from '../store/ui';
import { usePanes } from '../store/panes';
import { useSystem } from '../store/system';

function SortMenu() {
  const t = useT();
  const s = useSettings();
  const [open, setOpen] = useState(false);
  const ref = useRef<HTMLDivElement>(null);
  useEffect(() => {
    if (!open) return;
    const down = (e: MouseEvent) => { if (ref.current && !ref.current.contains(e.target as Node)) setOpen(false); };
    window.addEventListener('mousedown', down);
    return () => window.removeEventListener('mousedown', down);
  }, [open]);
  const keys: [SortKey, string, string][] = [['name', 'Ad', 'Name'], ['size', 'Boyut', 'Size'], ['mtime', 'Tarih', 'Date'], ['kind', 'Tür', 'Kind']];
  return (
    <div className="nv-pop-wrap" ref={ref}>
      <button className={'btn sm' + (open ? ' on' : '')} onClick={() => setOpen(!open)}><Icon name="sort" size={15} />{t(keys.find((k) => k[0] === s.sortKey)![1], keys.find((k) => k[0] === s.sortKey)![2])}<Icon name={s.sortAsc ? 'chevU' : 'chevD'} size={13} /></button>
      <AnimatePresence>
        {open && (
          <motion.div className="nv-pop glass" initial={{ opacity: 0, y: -8, scale: 0.95 }} animate={{ opacity: 1, y: 0, scale: 1 }} exit={{ opacity: 0, y: -6, scale: 0.97 }} transition={{ type: 'spring', stiffness: 520, damping: 34 }}>
            {keys.map(([k, tr, en]) => (
              <button key={k} className={'nv-pop-item' + (s.sortKey === k ? ' on' : '')} onClick={() => s.set(s.sortKey === k ? { sortAsc: !s.sortAsc } : { sortKey: k, sortAsc: k === 'name' || k === 'kind' })}>
                <span>{t(tr, en)}</span>{s.sortKey === k && <Icon name={s.sortAsc ? 'chevU' : 'chevD'} size={14} />}
              </button>
            ))}
            <div className="nv-menu-sep" />
            <button className="nv-pop-item" onClick={() => s.set({ dirsFirst: !s.dirsFirst })}><span>{t('Klasörler önce', 'Folders first')}</span>{s.dirsFirst && <Icon name="check" size={14} />}</button>
            <button className="nv-pop-item" onClick={() => s.set({ showHidden: !s.showHidden })}><span>{t('Gizlileri göster', 'Show hidden')}</span>{s.showHidden && <Icon name="check" size={14} />}</button>
          </motion.div>
        )}
      </AnimatePresence>
    </div>
  );
}

export function FilesView() {
  const t = useT();
  const view = useSettings((s) => s.view);
  const dual = useSettings((s) => s.dual);
  const set = useSettings((s) => s.set);
  const active = useUi((s) => s.activePane);
  const inspector = useUi((s) => s.inspector);
  const loadedA = usePanes((s) => s.panes.a.navSeq);
  const loadedB = usePanes((s) => s.panes.b.navSeq);
  const drives = useSystem((s) => s.drives);
  const attach = drives.find((d) => !!d.ntfs) || drives.find((d) => d.kind === 'usb' || d.kind === 'ext');
  const attached = drives.filter((d) => d.kind === 'usb' || d.kind === 'ext' || !!d.ntfs);

  // lazy first load
  useEffect(() => {
    const st = usePanes.getState();
    if (st.panes.a.navSeq === 0 && !st.panes.a.loading) void st.load('a', st.panes.a.path, { history: 'replace' });
    if (dual && st.panes.b.navSeq === 0 && !st.panes.b.loading) {
      const target = st.panes.b.path === '/' ? (attach?.path || '/data') : st.panes.b.path;
      void st.load('b', target, { history: 'replace' });
    }
  }, [dual, loadedA, loadedB, attach?.path]);

  const pane = dual ? active : 'a';
  return (
    <div className="nv-files">
      <div className="nv-toolbar">
        <div className="nv-seg">
          <button className={view === 'grid' ? 'on' : ''} onClick={() => set({ view: 'grid' })} aria-label="grid"><Icon name="grid" size={16} /></button>
          <button className={view === 'list' ? 'on' : ''} onClick={() => set({ view: 'list' })} aria-label="list"><Icon name="list" size={16} /></button>
        </div>
        <SortMenu />
        <button className={'btn sm' + (dual ? ' on' : '')} onClick={() => set({ dual: !dual })}><Icon name="columns" size={15} />{t('Çift panel', 'Dual pane')}</button>
        <button
          className="btn sm"
          onClick={() => {
            if (!attach) {
              useUi.getState().toast('info', t('Bağlı harici disk bulunamadı', 'No attached external drive found'));
              return;
            }
            void usePanes.getState().load(pane, attach.path);
          }}
          title={attach ? `${attach.label} · ${attach.path}` : t('Harici disk takın', 'Connect an external drive')}
        >
          <Icon name="usb" size={15} />{t('Bağlı disk', 'Attached disk')}{attached.length > 1 ? ` (${attached.length})` : ''}
        </button>
        <div className="nv-toolbar-sep" />
        <button className="btn sm" onClick={() => void newFolder(pane)}><Icon name="folderPlus" size={15} />{t('Klasör', 'Folder')}</button>
        <button className="btn sm" onClick={() => void newTextFile(pane)}><Icon name="filePlus" size={15} />{t('Dosya', 'File')}</button>
        <button className="btn sm" onClick={() => void installUrlFlow()} title={t('HTTP/HTTPS bağlantısından doğrudan PKG kur', 'Direct install PKG from HTTP/HTTPS URL')}><Icon name="pkg" size={15} />{t('URL PKG', 'URL PKG')}</button>
        <button className="btn sm primary" onClick={() => pickAndUpload(pane)}><Icon name="upload" size={15} />{t('Yükle', 'Upload')}</button>
        <button className="btn sm" onClick={() => pickAndUpload(pane, true)}><Icon name="folder" size={15} />{t('Klasör Yükle', 'Upload folder')}</button>
        <div className="nv-grow" />
        <button className={'btn sm' + (inspector ? ' on' : '')} onClick={() => useUi.getState().setInspector(!inspector)}><Icon name="info" size={15} />{t('Ayrıntılar', 'Details')}</button>
      </div>
      <div className="nv-panes">
        <div className="nv-panes-main">
          <motion.div layout className={'nv-pane glass' + (dual && active === 'a' ? ' active' : '')} onMouseDown={() => useUi.getState().setActivePane('a')}>
            <PaneHeader id="a" />
            <PaneBody id="a" />
          </motion.div>
          <AnimatePresence initial={false}>
            {dual && (
              <motion.div
                key="b"
                layout
                className={'nv-pane glass' + (active === 'b' ? ' active' : '')}
                initial={{ opacity: 0, flexGrow: 0.0001, scale: 0.96 }}
                animate={{ opacity: 1, flexGrow: 1, scale: 1 }}
                exit={{ opacity: 0, flexGrow: 0.0001, scale: 0.96 }}
                transition={{ type: 'spring', stiffness: 300, damping: 32 }}
                onMouseDown={() => useUi.getState().setActivePane('b')}
              >
                <PaneHeader id="b" />
                <PaneBody id="b" />
              </motion.div>
            )}
          </AnimatePresence>
        </div>
        <AnimatePresence>{inspector && <Inspector key="insp" pane={pane} />}</AnimatePresence>
      </div>
      <ActionBar pane={pane} />
    </div>
  );
}
