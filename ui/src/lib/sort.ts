import type { Entry } from '../api/types';
import type { SortKey } from '../store/settings';

export interface SortOpts {
  sortKey: SortKey;
  sortAsc: boolean;
  dirsFirst: boolean;
  showHidden: boolean;
}

const collator = typeof Intl !== 'undefined' && (Intl as any).Collator
  ? new Intl.Collator(undefined, { numeric: true, sensitivity: 'base' })
  : null;
const cmpName = (a: string, b: string) => {
  if (collator) return collator.compare(a, b);
  const x = a.toLowerCase();
  const y = b.toLowerCase();
  return x < y ? -1 : x > y ? 1 : 0;
};

export function visibleEntries(entries: Entry[], o: SortOpts, filter: string): Entry[] {
  let list = entries;
  if (!o.showHidden) list = list.filter((e) => e.name[0] !== '.');
  const f = filter.trim().toLowerCase();
  if (f) {
    const words = f.split(/\s+/);
    list = list.filter((e) => {
      const n = e.name.toLowerCase();
      return words.every((w) => n.includes(w));
    });
  }
  const dir = o.sortAsc ? 1 : -1;
  return list.slice().sort((a, b) => {
    if (o.dirsFirst && a.dir !== b.dir) return a.dir ? -1 : 1;
    let r = 0;
    switch (o.sortKey) {
      case 'size': r = a.size - b.size; break;
      case 'mtime': r = a.mtime - b.mtime; break;
      case 'kind': r = a.kind === b.kind ? 0 : a.kind < b.kind ? -1 : 1; break;
      default: r = 0;
    }
    if (r === 0) r = cmpName(a.name, b.name);
    return r * dir;
  });
}
