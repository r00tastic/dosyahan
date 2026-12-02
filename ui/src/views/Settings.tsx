import { motion } from 'framer-motion';
import { Icon } from '../components/Icon';
import { useSettings, useT, type Perf, type Theme, type Thumbs } from '../store/settings';
import { APP_VERSION } from '../lib/version';
import { useUi } from '../store/ui';
import { LOGO_MARK } from '../assets/logoMark';

function Switch({ on, onChange }: { on: boolean; onChange: (v: boolean) => void }) {
  return (
    <button role="switch" aria-checked={on} className={'nv-switch' + (on ? ' on' : '')} onClick={() => onChange(!on)} data-focusable>
      <motion.i layout transition={{ type: 'spring', stiffness: 600, damping: 32 }} />
    </button>
  );
}

function Row({ title, sub, children }: { title: string; sub?: string; children: React.ReactNode }) {
  return (
    <div className="nv-set-row">
      <div><b>{title}</b>{sub && <small>{sub}</small>}</div>
      <div className="nv-set-ctl">{children}</div>
    </div>
  );
}

const THEMES: { id: Theme; tr: string; en: string; a: string; b: string }[] = [
  { id: 'nebula', tr: 'Boğaz', en: 'Bosphorus', a: '#123b6b', b: '#05080f' },
  { id: 'amoled', tr: 'AMOLED', en: 'AMOLED', a: '#161616', b: '#000000' },
  { id: 'daybreak', tr: 'Gündoğumu', en: 'Daybreak', a: '#f4d7a1', b: '#fffdf7' },
  { id: 'prospero', tr: 'Konsol', en: 'Console', a: '#1b1d22', b: '#0d0e11' },
];

export function SettingsView() {
  const t = useT();
  const s = useSettings();
  const lite = useUi((u) => u.lite);
  return (
    <div className="nv-view">
      <div className="nv-set">
        <motion.div className="card" initial={{ opacity: 0, y: 20 }} animate={{ opacity: 1, y: 0 }}>
          <h3>{t('Görünüm', 'Appearance')}</h3>
          <div className="nv-themes">
            {THEMES.map((th) => (
              <button key={th.id} className={'nv-theme' + (s.theme === th.id ? ' on' : '')} onClick={() => s.set({ theme: th.id })} data-focusable>
                <span className="sw" style={{ background: `linear-gradient(135deg, ${th.a}, ${th.b})` }}><i style={{ background: `hsl(${s.hue},90%,66%)` }} /></span>
                <b>{t(th.tr, th.en)}</b>
                {s.theme === th.id && <span className="chk"><Icon name="check" size={14} stroke={3} /></span>}
              </button>
            ))}
          </div>
          <Row title={t('Vurgu rengi', 'Accent color')} sub={`${s.hue}°`}>
            <input className="nv-hue" type="range" min={0} max={360} value={s.hue} onChange={(e) => s.set({ hue: Number(e.target.value) })} />
          </Row>
          <Row title={t('Dil', 'Language')}>
            <div className="nv-seg"><button className={s.lang === 'tr' ? 'on' : ''} onClick={() => s.set({ lang: 'tr' })}>Türkçe</button><button className={s.lang === 'en' ? 'on' : ''} onClick={() => s.set({ lang: 'en' })}>English</button></div>
          </Row>
          <Row title={t('Performans', 'Performance')} sub={lite ? t('Şu an: hızlı mod (önerilen)', 'Now: fast mode (recommended)') : t('Şu an: tam efektler', 'Now: full effects')}>
            <div className="nv-seg">
              {(['lite', 'high'] as Perf[]).map((p) => <button key={p} className={s.perf === p ? 'on' : ''} onClick={() => s.set({ perf: p })}>{p === 'high' ? t('Tam efekt', 'Full effects') : t('Hızlı', 'Fast')}</button>)}
            </div>
          </Row>
        </motion.div>

        <motion.div className="card" initial={{ opacity: 0, y: 20 }} animate={{ opacity: 1, y: 0 }} transition={{ delay: 0.05 }}>
          <h3>{t('Dosya yöneticisi', 'File manager')}</h3>
          <Row title={t('Varsayılan görünüm', 'Default view')}>
            <div className="nv-seg"><button className={s.view === 'grid' ? 'on' : ''} onClick={() => s.set({ view: 'grid' })}><Icon name="grid" size={15} /></button><button className={s.view === 'list' ? 'on' : ''} onClick={() => s.set({ view: 'list' })}><Icon name="list" size={15} /></button></div>
          </Row>
          <Row title={t('Tek tıkla klasör aç', 'Single-click opens folders')} sub={t('Kumanda veya dokunmatik için önerilir', 'Recommended for controller / touch')}><Switch on={s.clickOpen} onChange={(v) => s.set({ clickOpen: v })} /></Row>
          <Row title={t('Gizli dosyaları göster', 'Show hidden files')}><Switch on={s.showHidden} onChange={(v) => s.set({ showHidden: v })} /></Row>
          <Row title={t('Klasörler önce', 'Folders first')}><Switch on={s.dirsFirst} onChange={(v) => s.set({ dirsFirst: v })} /></Row>
          <Row title={t('Resim küçük önizlemeleri', 'Image thumbnails')} sub={t('Büyük görseller konsolu yavaşlatabilir', 'Large images can slow the console down')}>
            <div className="nv-seg">{(['off', 'small', 'all'] as Thumbs[]).map((x) => <button key={x} className={s.thumbs === x ? 'on' : ''} onClick={() => s.set({ thumbs: x })}>{x === 'off' ? t('Kapalı', 'Off') : x === 'small' ? t('≤1,5 MB', '≤1.5 MB') : t('Hepsi', 'All')}</button>)}</div>
          </Row>
          <Row title={t('Çift panel', 'Dual pane')}><Switch on={s.dual} onChange={(v) => s.set({ dual: v })} /></Row>
          <Row title={t('Kumanda ipuçları', 'Controller hints')} sub={t('Kumanda bağlıyken alt ipucu barını göster', 'Show the bottom hint bar while a controller is connected')}><Switch on={s.gamepadHints} onChange={(v) => s.set({ gamepadHints: v })} /></Row>
        </motion.div>

        <motion.div className="card" initial={{ opacity: 0, y: 20 }} animate={{ opacity: 1, y: 0 }} transition={{ delay: 0.1 }}>
          <h3>{t('Kısayollar', 'Shortcuts')}</h3>
          <div className="nv-keys">
            {[['Ctrl+K', t('Komut paleti', 'Command palette')], ['Enter', t('Aç', 'Open')], ['Space', t('Seç', 'Toggle select')], ['Ctrl+A', t('Tümünü seç', 'Select all')], ['Ctrl+C / X / V', t('Kopyala / Kes / Yapıştır', 'Copy / Cut / Paste')], ['F2', t('Yeniden adlandır', 'Rename')], ['Delete', t('Sil', 'Delete')], ['Backspace', t('Üst klasör', 'Up')], ['Shift + sürükle', t('Taşı', 'Move (drag)')], ['A–Z', t('Ada göre atla', 'Type to jump')]].map(([k, v]) => (
              <div key={k}><span className="kbd">{k}</span><span>{v}</span></div>
            ))}
          </div>
          <h3 style={{ marginTop: 22 }}>{t('Kumanda (DualSense)', 'Controller (DualSense)')}</h3>
          <div className="nv-keys">
            {[['✕', t('Aç / Seç', 'Activate')], ['○', t('Geri', 'Back')], ['□', t('Seçimi aç/kapat', 'Toggle select')], ['△', t('Bağlam menüsü', 'Context menu')], ['L1 / R1', t('Sayfa değiştir', 'Switch page')], ['Options', t('Komut paleti', 'Command palette')]].map(([k, v]) => (
              <div key={k}><span className="kbd">{k}</span><span>{v}</span></div>
            ))}
          </div>
        </motion.div>

        <motion.div className="card nv-about" initial={{ opacity: 0, y: 20 }} animate={{ opacity: 1, y: 0 }} transition={{ delay: 0.15 }}>
          <h3>{t('Hakkında', 'About')}</h3>
          <div className="nv-about-logo"><img className="nv-about-logo-img" src={LOGO_MARK} alt="" /></div>
          <div className="nv-grad-text" style={{ fontSize: 26, fontWeight: 800 }}>Dosyahan</div>
          <p className="nv-muted">{t('PS5 için web tabanlı dosya yöneticisi — NTFS okuma/yazma, canlı aktarım takibi ve yeni nesil arayüz.', 'A web-based file manager for PS5 — NTFS read/write, live transfer tracking and a next-generation UI.')}</p>
          <small className="nv-muted">UI {APP_VERSION} · React 18 · MIT</small>
        </motion.div>
      </div>
    </div>
  );
}
