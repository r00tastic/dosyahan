// Path helpers.  NTFS volumes live in a virtual namespace: /__ntfs/<vol>/<path>.

export const NTFS_PREFIX = '/__ntfs';

export function cleanPath(p: string): string {
  const parts: string[] = [];
  for (const seg of (p || '/').split('/')) {
    if (!seg || seg === '.') continue;
    if (seg === '..') { parts.pop(); continue; }
    parts.push(seg);
  }
  return '/' + parts.join('/');
}

export function joinPath(a: string, b: string): string {
  return cleanPath(a + '/' + b);
}

export function parentPath(p: string): string {
  const c = cleanPath(p);
  if (c === '/') return '/';
  const i = c.lastIndexOf('/');
  const par = i <= 0 ? '/' : c.slice(0, i);
  // leaving a volume root goes back to the filesystem root
  if (par === NTFS_PREFIX) return '/';
  return par;
}

export function baseName(p: string): string {
  const c = cleanPath(p);
  return c === '/' ? '/' : c.slice(c.lastIndexOf('/') + 1);
}

export function extOf(name: string): string {
  const lower = name.toLowerCase();
  if (lower.endsWith('.7z.001')) return '7z.001';
  const i = lower.lastIndexOf('.');
  return i <= 0 ? '' : lower.slice(i + 1);
}

export function isNtfsPath(p: string): boolean {
  return p === NTFS_PREFIX || p.indexOf(NTFS_PREFIX + '/') === 0;
}

export function splitNtfs(p: string): { vol: number; sub: string } | null {
  const m = /^\/__ntfs\/(\d+)(\/.*)?$/.exec(p);
  if (!m) return null;
  let sub = m[2] || '/';
  if (sub.length > 1 && sub.endsWith('/')) sub = sub.slice(0, -1);
  return { vol: parseInt(m[1], 10), sub };
}

export function ntfsVirtual(vol: number, sub: string): string {
  return sub === '/' ? `${NTFS_PREFIX}/${vol}` : `${NTFS_PREFIX}/${vol}${sub}`;
}

/** URL of the raw file endpoint (images, logs, text). */
export function rawUrl(path: string, query = ''): string {
  return '/fs' + cleanPath(path).split('/').map(encodeURIComponent).join('/') + query;
}

export function breadcrumbs(path: string, ntfsLabel?: (vol: number) => string): { label: string; path: string }[] {
  const c = cleanPath(path);
  const out: { label: string; path: string }[] = [{ label: 'PS5', path: '/' }];
  if (c === '/') return out;
  const parts = c.split('/').filter(Boolean);
  let acc = '';
  for (let i = 0; i < parts.length; i++) {
    acc += '/' + parts[i];
    if (parts[i] === '__ntfs') continue;
    if (i === 1 && parts[0] === '__ntfs') {
      const vol = parseInt(parts[1], 10);
      out.push({ label: ntfsLabel ? ntfsLabel(vol) : `NTFS ${vol}`, path: acc });
    } else {
      out.push({ label: parts[i], path: acc });
    }
  }
  return out;
}
