import type { CSSProperties } from 'react';

// Hand-drawn 24x24 stroke icons (no icon font, no network).
const P: Record<string, string> = {
  home: 'M3 11.5 12 4l9 7.5V20a1 1 0 0 1-1 1h-5v-6h-6v6H4a1 1 0 0 1-1-1z',
  folder: 'M3 6.5A1.5 1.5 0 0 1 4.5 5H9l2 2.5h8.5A1.5 1.5 0 0 1 21 9v9.5a1.5 1.5 0 0 1-1.5 1.5h-15A1.5 1.5 0 0 1 3 18.5z',
  folderPlus: 'M3 6.5A1.5 1.5 0 0 1 4.5 5H9l2 2.5h8.5A1.5 1.5 0 0 1 21 9v9.5a1.5 1.5 0 0 1-1.5 1.5h-15A1.5 1.5 0 0 1 3 18.5z M12 11v5 M9.5 13.5h5',
  file: 'M6 3h8l5 5v12a1 1 0 0 1-1 1H6a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1z M14 3v5h5',
  filePlus: 'M6 3h8l5 5v12a1 1 0 0 1-1 1H6a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1z M14 3v5h5 M12 12v6 M9 15h6',
  image: 'M5 4h14a1 1 0 0 1 1 1v14a1 1 0 0 1-1 1H5a1 1 0 0 1-1-1V5a1 1 0 0 1 1-1z M9 10a1.4 1.4 0 1 0 .01 0 M4 17l5-5 4 4 3-3 4 4',
  video: 'M4 6h11a1 1 0 0 1 1 1v10a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1V7a1 1 0 0 1 1-1z M16 10l5-3v10l-5-3',
  audio: 'M9 18V6l10-2v12 M9 18a3 3 0 1 1-6 0 3 3 0 0 1 6 0z M19 16a3 3 0 1 1-6 0 3 3 0 0 1 6 0z',
  archive: 'M4 4h16v4H4z M5 8h14v11a1 1 0 0 1-1 1H6a1 1 0 0 1-1-1z M10 12h4',
  pkg: 'M12 3l8 4.5v9L12 21l-8-4.5v-9z M4 7.5l8 4.5 8-4.5 M12 12v9',
  bolt: 'M13 2 4 14h7l-1 8 9-12h-7z',
  text: 'M6 3h8l5 5v12a1 1 0 0 1-1 1H6a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1z M14 3v5h5 M8 13h8 M8 17h6',
  code: 'M9 8l-5 4 5 4 M15 8l5 4-5 4 M13 6l-2 12',
  disk: 'M3 12h18 M5.5 5h13l2.5 7v6a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1v-6z M7 16h.01 M11 16h.01',
  usb: 'M12 3v12 M9 7l3-4 3 4z M12 15a2.2 2.2 0 1 0 .01 0 M6 10v3a2 2 0 0 0 2 2h4 M18 9v4a2 2 0 0 1-2 2h-4',
  transfer: 'M7 4v14 M3 8l4-4 4 4 M17 20V6 M13 16l4 4 4-4',
  rocket: 'M5 15c-1.5 1-2 4-2 5 1 0 4-.5 5-2 M12 3c4 0 8 1 9 1 0 1 1 5 1 9l-5 5-4.5-1-5.5-5.5L7 7.5z M15 9h.01',
  cpu: 'M6 6h12v12H6z M9.5 9.5h5v5h-5z M9 2v4 M15 2v4 M9 18v4 M15 18v4 M2 9h4 M2 15h4 M18 9h4 M18 15h4',
  sliders: 'M4 7h9 M17 7h3 M4 12h3 M11 12h9 M4 17h11 M19 17h1 M15 5v4 M9 10v4 M17 15v4',
  search: 'M11 4a7 7 0 1 0 0 14 7 7 0 0 0 0-14z M20 20l-4-4',
  upload: 'M12 16V4 M7 9l5-5 5 5 M4 16v3a1 1 0 0 0 1 1h14a1 1 0 0 0 1-1v-3',
  download: 'M12 4v12 M7 11l5 5 5-5 M4 16v3a1 1 0 0 0 1 1h14a1 1 0 0 0 1-1v-3',
  copy: 'M9 9h10a1 1 0 0 1 1 1v10a1 1 0 0 1-1 1H9a1 1 0 0 1-1-1V10a1 1 0 0 1 1-1z M5 15H4a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1h10a1 1 0 0 1 1 1v1',
  move: 'M4 12h14 M13 6l6 6-6 6',
  trash: 'M4 7h16 M9 7V4h6v3 M6 7l1 13h10l1-13 M10 11v6 M14 11v6',
  edit: 'M4 20h4L19 9l-4-4L4 16z M14 6l4 4',
  plus: 'M12 5v14 M5 12h14',
  check: 'M5 12l5 5 9-10',
  x: 'M6 6l12 12 M18 6 6 18',
  chevL: 'M15 5l-7 7 7 7',
  chevR: 'M9 5l7 7-7 7',
  chevU: 'M5 15l7-7 7 7',
  chevD: 'M5 9l7 7 7-7',
  arrowUp: 'M12 19V5 M6 11l6-6 6 6',
  arrowLeft: 'M19 12H5 M11 6l-6 6 6 6',
  arrowRight: 'M5 12h14 M13 6l6 6-6 6',
  grid: 'M4 4h7v7H4z M13 4h7v7h-7z M4 13h7v7H4z M13 13h7v7h-7z',
  list: 'M8 6h13 M8 12h13 M8 18h13 M3.5 6h.01 M3.5 12h.01 M3.5 18h.01',
  columns: 'M4 4h7v16H4z M13 4h7v16h-7z',
  info: 'M12 11v6 M12 7.2h.01 M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18z',
  play: 'M7 4l13 8-13 8z',
  refresh: 'M20 11a8 8 0 1 0-2.3 5.7 M20 4v7h-7',
  star: 'M12 3l2.7 5.6 6.1.9-4.4 4.3 1 6.1L12 17l-5.4 2.9 1-6.1L3.2 9.5l6.1-.9z',
  terminal: 'M4 5h16a1 1 0 0 1 1 1v12a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1V6a1 1 0 0 1 1-1z M7 10l3 2-3 2 M12 15h5',
  power: 'M12 3v9 M6.3 6.3a8 8 0 1 0 11.4 0',
  sun: 'M12 8a4 4 0 1 0 0 8 4 4 0 0 0 0-8z M12 2v2 M12 20v2 M2 12h2 M20 12h2 M5 5l1.5 1.5 M17.5 17.5 19 19 M5 19l1.5-1.5 M17.5 6.5 19 5',
  moon: 'M20 14.5A8 8 0 1 1 9.5 4a6.5 6.5 0 0 0 10.5 10.5z',
  gamepad: 'M7 8h10a4 4 0 0 1 4 4v3a2.5 2.5 0 0 1-4.3 1.7L15 15H9l-1.7 1.7A2.5 2.5 0 0 1 3 15v-3a4 4 0 0 1 4-4z M8 10.5v3 M6.5 12h3 M15.5 11.2h.01 M17.5 13h.01',
  lock: 'M6 11h12v9H6z M8 11V8a4 4 0 0 1 8 0v3',
  eye: 'M2 12s4-7 10-7 10 7 10 7-4 7-10 7S2 12 2 12z M12 9.5a2.5 2.5 0 1 0 .01 0',
  dots: 'M5 12h.01 M12 12h.01 M19 12h.01',
  sort: 'M7 4v16 M3 16l4 4 4-4 M17 20V4 M13 8l4-4 4 4',
  sparkle: 'M12 3l1.8 5.2L19 10l-5.2 1.8L12 17l-1.8-5.2L5 10l5.2-1.8z M19 16l.8 2.2L22 19l-2.2.8L19 22l-.8-2.2L16 19l2.2-.8z',
  history: 'M3 12a9 9 0 1 0 3-6.7 M3 4v5h5 M12 8v4l3 2',
  link: 'M10 14a4 4 0 0 0 5.7 0l3-3a4 4 0 0 0-5.7-5.7l-1 1 M14 10a4 4 0 0 0-5.7 0l-3 3A4 4 0 0 0 11 18.7l1-1',
  stack: 'M12 3 3 8l9 5 9-5z M3 13l9 5 9-5',
  stop: 'M6 6h12v12H6z',
  wifi: 'M2.5 9a15 15 0 0 1 19 0 M5.5 12.5a10 10 0 0 1 13 0 M8.7 16a5 5 0 0 1 6.6 0 M12 19.5h.01',
  heart: 'M12 20s-7-4.4-9-9a5 5 0 0 1 9-3 5 5 0 0 1 9 3c-2 4.6-9 9-9 9z',
  shield: 'M12 3l8 3v6c0 5-3.5 8-8 9-4.5-1-8-4-8-9V6z M9 12l2 2 4-4',
  hdd: 'M4 4h16v6H4z M4 14h16v6H4z M7.5 7h.01 M7.5 17h.01',
  clock: 'M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18z M12 7v5l3 2',
  pause: 'M8 5v14 M16 5v14',
  sidebar: 'M4 4h16v16H4z M9 4v16',
  keyboard: 'M3 7h18a1 1 0 0 1 1 1v8a1 1 0 0 1-1 1H3a1 1 0 0 1-1-1V8a1 1 0 0 1 1-1z M6 11h.01 M10 11h.01 M14 11h.01 M18 11h.01 M7 14h10',
};

export type IconName = keyof typeof P;

interface Props {
  name: IconName;
  size?: number;
  stroke?: number;
  style?: CSSProperties;
  className?: string;
}

export function Icon({ name, size = 20, stroke = 1.8, style, className }: Props) {
  const d = P[name] || P.file;
  return (
    <svg
      className={className}
      width={size}
      height={size}
      viewBox="0 0 24 24"
      fill="none"
      stroke="currentColor"
      strokeWidth={stroke}
      strokeLinecap="round"
      strokeLinejoin="round"
      aria-hidden="true"
      style={{ flex: 'none', ...style }}
    >
      <path d={d} />
    </svg>
  );
}

export function kindIcon(kind: string): IconName {
  switch (kind) {
    case 'folder': return 'folder';
    case 'image': return 'image';
    case 'video': return 'video';
    case 'audio': return 'audio';
    case 'archive': return 'archive';
    case 'pkg': return 'pkg';
    case 'elf': return 'bolt';
    case 'text': return 'text';
    case 'code': return 'code';
    case 'exfat': return 'disk';
    case 'disc': return 'disk';
    default: return 'file';
  }
}
