import { create } from 'zustand';
import type { Entry } from '../api/types';

interface ClipState {
  verb: 'copy' | 'move';
  entries: Entry[];
  set: (verb: 'copy' | 'move', entries: Entry[]) => void;
  clear: () => void;
}

export const useClip = create<ClipState>((set) => ({
  verb: 'copy',
  entries: [],
  set: (verb, entries) => set({ verb, entries }),
  clear: () => set({ entries: [] }),
}));
