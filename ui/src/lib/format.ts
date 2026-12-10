export function fmtBytes(n: number, digits = 1): string {
  if (!isFinite(n) || n < 0) n = 0;
  if (n < 1024) return `${Math.round(n)} B`;
  const units = ['KB', 'MB', 'GB', 'TB', 'PB'];
  let v = n / 1024;
  let i = 0;
  while (v >= 1024 && i < units.length - 1) { v /= 1024; i++; }
  const d = v >= 100 ? 0 : v >= 10 ? Math.min(digits, 1) : digits;
  return `${v.toFixed(d)} ${units[i]}`;
}

export function fmtRate(bps: number): string {
  return `${fmtBytes(bps)}/s`;
}

/** Parse a marketing capacity from a volume label (e.g. "SEAGATE 4TB"). */
export function capacityInLabel(label: string): number | null {
  const m = /(\d+(?:[.,]\d+)?)\s*(TB|T|GB|G)\b/i.exec(label || '');
  if (!m) return null;
  const value = Number(m[1].replace(',', '.'));
  if (!isFinite(value) || value <= 0) return null;
  return value * (/^T/i.test(m[2]) ? 1e12 : 1e9);
}

/** A label like "SEAGATE 4TB" on a 2 TB disk is worth surfacing. */
export function labelCapacityMismatch(label: string, totalBytes: number): { expected: number; actual: number } | null {
  const expected = capacityInLabel(label);
  if (!expected || !totalBytes || totalBytes <= 0) return null;
  if (Math.abs(totalBytes - expected) / expected <= 0.15) return null;
  return { expected, actual: totalBytes };
}

export function fmtDuration(sec: number, lang: 'tr' | 'en' = 'tr'): string {
  if (!isFinite(sec) || sec <= 0) return '—';
  const s = Math.round(sec);
  const h = Math.floor(s / 3600);
  const m = Math.floor((s % 3600) / 60);
  const x = s % 60;
  const [H, M, S] = lang === 'tr' ? ['sa', 'dk', 'sn'] : ['h', 'm', 's'];
  if (h) return `${h} ${H} ${m} ${M}`;
  if (m) return `${m} ${M} ${x} ${S}`;
  return `${x} ${S}`;
}

export function fmtPercent(v: number): string {
  return `${Math.max(0, Math.min(100, v)).toFixed(v >= 10 ? 0 : 1)}%`;
}

export function fmtDate(sec: number, lang: 'tr' | 'en' = 'tr'): string {
  if (!sec) return '—';
  const d = new Date(sec * 1000);
  return d.toLocaleString(lang === 'tr' ? 'tr-TR' : 'en-GB', {
    year: 'numeric', month: 'short', day: '2-digit', hour: '2-digit', minute: '2-digit',
  });
}

export function fmtAgo(sec: number, lang: 'tr' | 'en' = 'tr'): string {
  if (!sec) return '—';
  const diff = Math.max(0, Date.now() / 1000 - sec);
  if (diff < 45) return lang === 'tr' ? 'şimdi' : 'now';
  const steps: [number, string, string][] = [
    [86400 * 365, 'yıl', 'y'], [86400 * 30, 'ay', 'mo'], [86400, 'gün', 'd'], [3600, 'sa', 'h'], [60, 'dk', 'm'],
  ];
  for (const [size, tr, en] of steps) {
    if (diff >= size) {
      const v = Math.floor(diff / size);
      return lang === 'tr' ? `${v} ${tr} önce` : `${v}${en} ago`;
    }
  }
  return lang === 'tr' ? 'şimdi' : 'now';
}

export function fmtCount(n: number): string {
  return n.toLocaleString('tr-TR');
}

export function clamp(v: number, lo: number, hi: number): number {
  return Math.max(lo, Math.min(hi, v));
}

export function uid(): string {
  return Math.random().toString(36).slice(2, 10) + Date.now().toString(36).slice(-4);
}
