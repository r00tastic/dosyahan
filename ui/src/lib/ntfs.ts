// NTFS write-block diagnostics shared by menus, dialogs, actions and transfers.
// The backend sends the same wording in 403 responses; these helpers keep the
// instant client-side guard just as specific.
import { splitNtfs } from './paths';
import { useSystem } from '../store/system';
import { tr } from '../store/settings';

export function ntfsWriteBlockReason(path: string): string | null {
  const nt = splitNtfs(path);
  if (!nt) return null;
  const vol = useSystem.getState().volumes.find((v) => v.vol === nt.vol);
  if (!vol || (vol.writable !== false && !vol.dirty)) return null;
  if (vol.dirty) {
    return tr(
      'NTFS kirli bayrağı ayarlı. Windows\'ta chkdsk /f çalıştırın veya Fast Startup\'ı kapatıp diski yeniden takın.',
      'The NTFS dirty flag is set. Run chkdsk /f on Windows, or disable Fast Startup and reconnect the drive.',
    );
  }
  if (vol.openRw === false) {
    return tr(
      'NTFS birimi salt okunur açıldı. Diski kullanan başka uygulamaları kapatın, USB adaptörünü ve yazma koruma anahtarını kontrol edip yeniden tarayın.',
      'The NTFS volume was opened read-only. Close other users of the drive, check the USB adapter and write-protect switch, then rescan.',
    );
  }
  return tr('Bu NTFS birimi salt okunur.', 'This NTFS volume is read-only.');
}

export function isReadOnlyPath(path: string): boolean {
  return ntfsWriteBlockReason(path) !== null;
}
