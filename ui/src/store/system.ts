import { create } from 'zustand';
import type { NtfsVolume, Place, SysStatus } from '../api/types';
import { getNtfsVolumes, getPlaces, getStatus, ntfsPlace } from '../api/client';
import { useUi } from './ui';

interface SystemState {
  status: SysStatus | null;
  places: Place[];
  mounts: Place[];
  volumes: NtfsVolume[];
  /** drives shown on the home screen / dock: internal storage, USB/EXT mounts and NTFS volumes */
  drives: Place[];
  loaded: boolean;
  refreshStatus: () => Promise<void>;
  refreshPlaces: (rescanNtfs?: boolean) => Promise<void>;
  ntfsLabel: (vol: number) => string;
}

export const useSystem = create<SystemState>((set, get) => ({
  status: null,
  places: [],
  mounts: [],
  volumes: [],
  drives: [],
  loaded: false,

  refreshStatus: async () => {
    try {
      const status = await getStatus();
      set({ status });
      useUi.getState().set({ online: true });
    } catch {
      useUi.getState().set({ online: false });
    }
  },

  refreshPlaces: async (rescanNtfs = false) => {
    try {
      const [{ places, mounts }, volumes] = await Promise.all([getPlaces(), getNtfsVolumes(rescanNtfs)]);
      const real = places.filter((p) => p.kind !== 'mounts' && p.kind !== 'root');
      const withSpace = real.filter((p) => p.statvfs && p.totalBytes > 0 && p.kind !== 'custom' && p.kind !== 'homebrew' && p.kind !== 'user');
      const mountPlaces = mounts.filter((m) => m.mounted);
      const seen = new Set(withSpace.map((p) => p.path));
      const drives = [...withSpace];
      for (const m of mountPlaces) if (!seen.has(m.path)) { drives.push(m); seen.add(m.path); }
      for (const v of volumes) drives.push(ntfsPlace(v));
      set({ places, mounts, volumes, drives, loaded: true });
    } catch {
      set({ loaded: true });
    }
  },

  ntfsLabel: (vol) => {
    const v = get().volumes.find((x) => x.vol === vol);
    return v ? v.label || v.dev : `NTFS ${vol}`;
  },
}));
