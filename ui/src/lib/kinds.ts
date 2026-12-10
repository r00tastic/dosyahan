import type { Kind } from '../api/types';
import { extOf } from './paths';

const MAP: Record<string, Kind> = {};
const reg = (kind: Kind, list: string) => list.split(' ').forEach((e) => { MAP[e] = kind; });

reg('image', 'png jpg jpeg gif bmp webp ico svg avif');
reg('video', 'mp4 mkv avi mov webm m4v ts mpg wmv');
reg('audio', 'mp3 flac ogg wav m4a aac opus at9');
reg('archive', 'zip rar 7z 7z.001 tar gz tgz xz bz2 zst');
reg('pkg', 'pkg fpkg');
reg('elf', 'elf bin self sprx prx');
reg('text', 'txt log md ini cfg conf csv tsv nfo');
reg('code', 'js json html css c h cpp py sh xml yml yaml lua toml sfo');
reg('exfat', 'exfat ffpkg ffpfs ffpfsc');
reg('disc', 'iso img dmg');
reg('doc', 'pdf doc docx xls xlsx ppt');

export function kindOf(name: string, dir: boolean): Kind {
  if (dir) return 'folder';
  return MAP[extOf(name)] || 'other';
}

/** Accent hue per kind (HSL hue) used by icons and thumbnails. */
export const KIND_HUE: Record<Kind, number> = {
  folder: 38, image: 150, video: 8, audio: 174, archive: 38, pkg: 190, elf: 8,
  text: 205, code: 158, exfat: 195, disc: 55, doc: 20, other: 218,
};

export const isImage = (k: Kind) => k === 'image';
export const isEditable = (name: string, size: number) =>
  size <= 5 * 1024 * 1024 && /\.(txt|log|md|ini|cfg|conf|csv|tsv|nfo|js|json|html|css|c|h|cpp|py|sh|xml|yml|yaml|lua|toml)$/i.test(name);
export const isLaunchable = (name: string) => /\.(elf|bin|js)$/i.test(name);
export const isArchive = (name: string) => /\.(zip|rar|7z|7z\.001)$/i.test(name);
export const isPkg = (name: string) => /\.pkg$/i.test(name);
