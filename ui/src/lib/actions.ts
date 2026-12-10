// User-level file operations shared by buttons, context menus, hotkeys and drag & drop.
import type { Entry } from '../api/types';
import {
  addShortcut, createText, deleteShortcut, launchPayload, mkdir, ntfsDownloadUrl, prepareDownload, rename as apiRename,
} from '../api/client';
import { baseName, joinPath, parentPath, splitNtfs } from './paths';
import { isReadOnlyPath, ntfsWriteBlockReason } from './ntfs';
import { isArchive, isEditable, isLaunchable, isPkg } from './kinds';
import { visibleEntries } from './sort';
import { useSettings, tr } from '../store/settings';
import { usePanes } from '../store/panes';
import { useClip } from '../store/clip';
import { useSystem } from '../store/system';
import {
  confirmDialog, destDialog, extractDialog, promptDialog, toast, useUi, type PaneId,
} from '../store/ui';
import { copyMove, deleteEntries, extract, installPackages, upload, type UploadItem } from '../store/transfers';

export function paneSelection(pane: PaneId): Entry[] {
  const p = usePanes.getState().panes[pane];
  const set = new Set(p.selection);
  return p.entries.filter((e) => set.has(e.path));
}

export function paneVisible(pane: PaneId): Entry[] {
  const p = usePanes.getState().panes[pane];
  const s = useSettings.getState();
  return visibleEntries(p.entries, s, p.filter);
}

// ── open ────────────────────────────────────────────────────────────────────
export async function openEntry(entry: Entry, pane: PaneId): Promise<void> {
  if (entry.dir) { await usePanes.getState().load(pane, entry.path); return; }
  const ui = useUi.getState();
  if (entry.kind === 'image' && !entry.ntfs) {
    const imgs = paneVisible(pane).filter((e) => e.kind === 'image' && !e.ntfs);
    ui.setViewer({ type: 'image', entries: imgs, index: Math.max(0, imgs.findIndex((e) => e.path === entry.path)) });
    return;
  }
  if (isEditable(entry.name, entry.size) && !entry.ntfs) { ui.setViewer({ type: 'editor', path: entry.path }); return; }
  if (isArchive(entry.name) && !entry.ntfs) { await extractFlow(entry); return; }
  if (isPkg(entry.name)) { await installFlow([entry]); return; }
  if (isLaunchable(entry.name) && !entry.ntfs) { await launchFlow(entry); return; }
  toast('info', entry.ntfs
    ? tr('Bu dosyayı önizlemek için önce PS5’e kopyalayın.', 'Copy this file to the PS5 first to preview it.')
    : tr('Bu dosya türü için görüntüleyici yok — indirebilirsiniz.', 'No viewer for this file type — you can download it.'));
}

// ── create / rename / delete ────────────────────────────────────────────────
export async function newFolder(pane: PaneId): Promise<void> {
  const dir = usePanes.getState().panes[pane].path;
  const blocked = ntfsWriteBlockReason(dir);
  if (blocked) { toast('err', blocked); return; }
  const name = await promptDialog({ title: tr('Yeni klasör', 'New folder'), label: tr('Klasör adı', 'Folder name'), initial: tr('Yeni klasör', 'New folder'), confirmLabel: tr('Oluştur', 'Create') });
  if (!name) return;
  try {
    await mkdir(joinPath(dir, name));
    toast('ok', tr('Klasör oluşturuldu', 'Folder created'));
    await usePanes.getState().refreshAll();
  } catch (e: any) { toast('err', e.message); }
}

export async function newTextFile(pane: PaneId): Promise<void> {
  const dir = usePanes.getState().panes[pane].path;
  if (splitNtfs(dir)) { toast('err', tr('Metin düzenleyici NTFS üzerinde desteklenmiyor.', 'Text editor is not supported directly on NTFS.')); return; }
  const name = await promptDialog({ title: tr('Yeni metin dosyası', 'New text file'), label: tr('Dosya adı', 'File name'), initial: 'new-file.txt', confirmLabel: tr('Oluştur', 'Create') });
  if (!name) return;
  try {
    const r = await createText(dir, name);
    await usePanes.getState().refreshAll();
    useUi.getState().setViewer({ type: 'editor', path: r.path || joinPath(dir, name) });
  } catch (e: any) { toast('err', e.message); }
}

export async function renameEntry(entry: Entry): Promise<void> {
  const blocked = ntfsWriteBlockReason(entry.path);
  if (blocked) { toast('err', blocked); return; }
  const name = await promptDialog({ title: tr('Yeniden adlandır', 'Rename'), label: tr('Yeni ad', 'New name'), initial: entry.name, confirmLabel: tr('Kaydet', 'Save') });
  if (!name || name === entry.name) return;
  try {
    await apiRename(entry.path, joinPath(parentPath(entry.path), name));
    toast('ok', tr('Yeniden adlandırıldı', 'Renamed'));
    await usePanes.getState().refreshAll();
  } catch (e: any) { toast('err', e.message); }
}

export async function deleteFlow(entries: Entry[]): Promise<void> {
  if (!entries.length) return;
  const blocked = entries.map((e) => ntfsWriteBlockReason(e.path)).find(Boolean);
  if (blocked) { toast('err', blocked); return; }
  const names = entries.slice(0, 3).map((e) => e.name).join(', ');
  const ok = await confirmDialog({
    title: tr(`${entries.length} öğe silinsin mi?`, `Delete ${entries.length} item(s)?`),
    body: names + (entries.length > 3 ? ` +${entries.length - 3}` : '') + '\n' + tr('Bu işlem geri alınamaz.', 'This cannot be undone.'),
    confirmLabel: tr('Sil', 'Delete'), danger: true,
  });
  if (ok) await deleteEntries(entries);
}

// ── clipboard / transfers ───────────────────────────────────────────────────
export function clipCopy(entries: Entry[], verb: 'copy' | 'move' = 'copy'): void {
  if (!entries.length) return;
  useClip.getState().set(verb, entries);
  toast('info', verb === 'copy'
    ? tr(`${entries.length} öğe kopyalandı — hedefe gidip yapıştırın`, `${entries.length} item(s) copied — go to the destination and paste`)
    : tr(`${entries.length} öğe kesildi — hedefe gidip yapıştırın`, `${entries.length} item(s) cut — go to the destination and paste`));
}

export async function pasteInto(dir: string): Promise<void> {
  const clip = useClip.getState();
  if (!clip.entries.length) { toast('info', tr('Panoda öğe yok', 'Clipboard is empty')); return; }
  const entries = clip.entries;
  const verb = clip.verb;
  if (verb === 'move') useClip.getState().clear();
  await copyMove(verb, entries, dir);
}

export async function transferTo(verb: 'copy' | 'move', entries: Entry[], pane: PaneId): Promise<void> {
  if (!entries.length) return;
  const start = usePanes.getState().panes[pane === 'a' ? 'b' : 'a'].path;
  const startOk = isReadOnlyPath(start) ? '/data' : start;
  const dst = await destDialog({
    title: verb === 'copy' ? tr('Şuraya kopyala', 'Copy to') : tr('Şuraya taşı', 'Move to'),
    start: startOk,
    confirmLabel: verb === 'copy' ? tr('Buraya kopyala', 'Copy here') : tr('Buraya taşı', 'Move here'),
  });
  if (dst) await copyMove(verb, entries, dst);
}

export async function dropOn(dir: string, entries: Entry[], move: boolean): Promise<void> {
  if (!entries.length) return;
  const blocked = ntfsWriteBlockReason(dir);
  if (blocked) { toast('err', blocked); return; }
  const loops = entries.some((e) => e.dir && (dir === e.path || dir.startsWith(e.path + '/')));
  if (loops) { toast('err', tr('Klasör kendi içine kopyalanamaz.', 'A folder cannot be copied into itself.')); return; }
  if (entries.every((e) => parentPath(e.path) === dir)) return;
  await copyMove(move ? 'move' : 'copy', entries, dir);
}

// ── download ────────────────────────────────────────────────────────────────
let frame: HTMLIFrameElement | null = null;
function startDownload(url: string) {
  if (!frame) {
    frame = document.createElement('iframe');
    frame.style.display = 'none';
    document.body.appendChild(frame);
  }
  frame.src = url;
}

export async function downloadEntries(entries: Entry[]): Promise<void> {
  if (!entries.length) return;
  try {
    if (entries.length === 1 && entries[0].ntfs) {
      if (entries[0].dir) { toast('info', tr('NTFS klasörleri indirilemez — PS5’e kopyalayın.', 'NTFS folders cannot be downloaded — copy them to the PS5.')); return; }
      startDownload(ntfsDownloadUrl(entries[0].ntfs.vol, entries[0].ntfs.src));
    } else if (entries.some((e) => e.ntfs)) {
      toast('info', tr('NTFS dosyalarını tek tek indirin.', 'Download NTFS files one by one.'));
      return;
    } else {
      startDownload(await prepareDownload(entries.map((e) => e.path)));
    }
    toast('ok', entries.length === 1 && !entries[0].dir ? tr('İndirme başladı', 'Download started') : tr('TAR indirmesi başladı', 'TAR download started'));
  } catch (e: any) { toast('err', e.message); }
}

// ── archives / packages / payloads ──────────────────────────────────────────
export async function extractFlow(entry: Entry): Promise<void> {
  const base = entry.name.replace(/\.(7z\.001|zip|rar|7z)$/i, '');
  const here = usePanes.getState().panes.a.path;
  const suggested = joinPath(isReadOnlyPath(here) ? '/data' : here, base);
  const r = await extractDialog(entry, suggested);
  if (r) await extract(entry, r.dst, r.password);
}

export async function installFlow(entries: Entry[]): Promise<void> {
  const pkgs = entries.filter((e) => !e.dir && isPkg(e.name));
  if (!pkgs.length) { toast('err', tr('.pkg dosyası seçin', 'Select .pkg files')); return; }
  const hasNtfs = pkgs.some((p) => p.ntfs);
  const ok = await confirmDialog({
    title: tr(`${pkgs.length} paket kurulsun mu?`, `Install ${pkgs.length} package(s)?`),
    body: pkgs.slice(0, 4).map((p) => p.name).join('\n')
      + (pkgs.length > 4 ? `\n+${pkgs.length - 4}` : '')
      + (hasNtfs ? '\n\n' + tr('NTFS paketleri /data kopyası olmadan doğrudan (HTTP Range akışı ile) kurulur.', 'NTFS packages are installed directly via HTTP Range streaming without copying to /data.') : ''),
    confirmLabel: tr('Doğrudan Kur', 'Direct Install'),
  });
  if (ok) await installPackages(pkgs);
}

export async function installUrlFlow(): Promise<void> {
  const raw = await promptDialog({
    title: tr('URL’den Doğrudan PKG Kur', 'Direct Install PKG from URL'),
    label: tr('HTTP / HTTPS PKG bağlantısı', 'HTTP / HTTPS PKG URL'),
    initial: 'http://',
    confirmLabel: tr('Kur', 'Install'),
  });
  if (!raw) return;
  const url = raw.trim();
  if (!/^https?:\/\/.+/i.test(url)) {
    toast('err', tr('Geçerli bir http:// veya https:// adresi girin.', 'Enter a valid http:// or https:// URL.'));
    return;
  }
  const name = url.split('/').pop() || 'remote.pkg';
  const ok = await confirmDialog({
    title: tr('Uzak PKG kurulsun mu?', 'Install remote PKG?'),
    body: name + '\n' + url + '\n\n' + tr('Bu işlem geri alınamaz. Yalnızca güvendiğiniz sunuculardan kullanın.', 'This cannot be undone. Only use sources you trust.'),
    confirmLabel: tr('Kur', 'Install'),
    danger: true,
  });
  if (!ok) return;
  const entry: Entry = {
    name,
    path: url,
    dir: false,
    size: 0,
    mtime: 0,
    mode: 0,
    ext: 'pkg',
    kind: 'pkg',
  };
  await installPackages([entry]);
}

export async function launchFlow(entry: Entry): Promise<void> {
  const ok = await confirmDialog({
    title: tr('Payload çalıştırılsın mı?', 'Launch payload?'),
    body: entry.name + '\n' + tr('Dosya konsolun elfldr servisine (9021) gönderilir.', 'The file is sent to the console’s elfldr service (port 9021).'),
    confirmLabel: tr('Çalıştır', 'Launch'),
  });
  if (!ok) return;
  try {
    await launchPayload(entry.path);
    toast('ok', tr(`Gönderildi: ${entry.name}`, `Sent: ${entry.name}`));
  } catch (e: any) { toast('err', e.message); }
}

// ── shortcuts ───────────────────────────────────────────────────────────────
export async function pinFolder(entry: Entry): Promise<void> {
  if (!entry.dir) return;
  try {
    await addShortcut(entry.path, entry.name || baseName(entry.path));
    toast('ok', tr('Kısayol eklendi', 'Shortcut added'));
    await useSystem.getState().refreshPlaces();
  } catch (e: any) { toast('err', e.message); }
}
export async function unpinFolder(path: string): Promise<void> {
  try {
    await deleteShortcut(path);
    await useSystem.getState().refreshPlaces();
  } catch (e: any) { toast('err', e.message); }
}

// ── uploads from the browser ────────────────────────────────────────────────
export async function uploadFiles(files: FileList | File[], pane: PaneId): Promise<void> {
  const dir = usePanes.getState().panes[pane].path;
  const items: UploadItem[] = Array.from(files).map((f: any) => ({
    file: f as File,
    relPath: f.webkitRelativePath ? String(f.webkitRelativePath).split('/').slice(0, -1).join('/') : '',
  }));
  await upload(items, dir);
}

/** Picks files with a native dialog and uploads them into the pane's folder. */
export function pickAndUpload(pane: PaneId, folder = false): void {
  const input = document.createElement('input');
  input.type = 'file';
  input.multiple = true;
  if (folder) { (input as any).webkitdirectory = true; }
  input.onchange = () => { if (input.files && input.files.length) void uploadFiles(input.files, pane); };
  input.click();
}

/** Reads a drop event, including folders (WebKit entries API). */
export async function filesFromDrop(ev: DragEvent): Promise<UploadItem[]> {
  const out: UploadItem[] = [];
  const items = ev.dataTransfer ? Array.from(ev.dataTransfer.items || []) : [];
  const entries = items.map((it: any) => (it.webkitGetAsEntry ? it.webkitGetAsEntry() : null)).filter(Boolean);
  if (!entries.length) {
    for (const f of Array.from(ev.dataTransfer?.files || [])) out.push({ file: f, relPath: '' });
    return out;
  }
  const walk = async (entry: any, base: string): Promise<void> => {
    if (entry.isFile) {
      const file: File = await new Promise((res, rej) => entry.file(res, rej));
      out.push({ file, relPath: base });
    } else if (entry.isDirectory) {
      const reader = entry.createReader();
      const next = base ? `${base}/${entry.name}` : entry.name;
      for (;;) {
        const batch: any[] = await new Promise((res, rej) => reader.readEntries(res, rej));
        if (!batch.length) break;
        for (const child of batch) await walk(child, next);
      }
    }
  };
  for (const e of entries) await walk(e, '');
  return out;
}
