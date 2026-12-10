import type { Entry } from '../api/types';

// Entries currently dragged inside the app (HTML5 DnD cannot carry objects).
let dragged: Entry[] = [];
export const dnd = {
  set(entries: Entry[]) { dragged = entries; },
  get() { return dragged; },
  clear() { dragged = []; },
};

export const hasExternalFiles = (ev: DragEvent): boolean => {
  const t = ev.dataTransfer ? Array.from(ev.dataTransfer.types || []) : [];
  return t.indexOf('Files') >= 0 && dragged.length === 0;
};
