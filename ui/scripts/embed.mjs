// Copies the single-file build into the payload's asset directory.
import { copyFileSync, statSync, existsSync } from 'node:fs';
import { resolve, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const from = resolve(here, '../dist/index.html');
const to = resolve(here, '../../assets/files.html');
if (!existsSync(from)) throw new Error('dist/index.html missing - run vite build first');
copyFileSync(from, to);
const kb = (statSync(to).size / 1024).toFixed(0);
console.log(`embedded ${kb} KiB -> assets/files.html`);
if (statSync(to).size > 2.5 * 1024 * 1024) console.warn('warning: UI is larger than 2.5 MiB');
