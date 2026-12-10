// DualSense / gamepad navigation: D-pad & left stick move focus, ✕ activates, ○ closes
// overlays or walks one folder up, □ toggles selection, △ opens the context menu,
// Options opens the palette, L1/R1 switch pages.
import { useUi, type Route } from '../store/ui';
import { gamepadBack } from './back';

const ROUTES: Route[] = ['home', 'files', 'transfers', 'payloads', 'system', 'settings'];
let raf = 0;
let started = false;
const held: Record<string, number> = {};

function fireKey(target: Element | null, key: string, extra: KeyboardEventInit = {}) {
  const el = target || document.body;
  el.dispatchEvent(new KeyboardEvent('keydown', { key, bubbles: true, cancelable: true, ...extra }));
}

function focusables(): HTMLElement[] {
  const sel = 'button:not([disabled]), [data-focusable], input, textarea, .nv-scroll, [tabindex="0"]';
  const modal = document.querySelector('.nv-scrim, .nv-menu, .nv-viewer');
  const root: ParentNode = modal || document;
  return Array.from(root.querySelectorAll<HTMLElement>(sel)).filter((el) => {
    const r = el.getBoundingClientRect();
    if (r.width < 4 || r.height < 4) return false;
    const s = getComputedStyle(el);
    return s.visibility !== 'hidden' && s.display !== 'none';
  });
}

function spatial(dir: 'up' | 'down' | 'left' | 'right') {
  const cur = document.activeElement as HTMLElement | null;
  const list = focusables();
  if (!list.length) return;
  if (!cur || cur === document.body || !list.includes(cur)) { list[0].focus(); return; }
  const a = cur.getBoundingClientRect();
  const ax = a.left + a.width / 2, ay = a.top + a.height / 2;
  let best: HTMLElement | null = null;
  let bestScore = Infinity;
  for (const el of list) {
    if (el === cur) continue;
    const b = el.getBoundingClientRect();
    const bx = b.left + b.width / 2, by = b.top + b.height / 2;
    const dx = bx - ax, dy = by - ay;
    const ok = dir === 'up' ? dy < -6 : dir === 'down' ? dy > 6 : dir === 'left' ? dx < -6 : dx > 6;
    if (!ok) continue;
    const primary = dir === 'up' || dir === 'down' ? Math.abs(dy) : Math.abs(dx);
    const secondary = dir === 'up' || dir === 'down' ? Math.abs(dx) : Math.abs(dy);
    const score = primary + secondary * 2.2;
    if (score < bestScore) { bestScore = score; best = el; }
  }
  if (best) { best.focus(); best.scrollIntoView({ block: 'nearest', inline: 'nearest' }); }
}

function press(name: string, now: number, delay = 380, rate = 90): boolean {
  const t = held[name];
  if (t === undefined) { held[name] = now + delay; return true; }
  if (now >= t) { held[name] = now + rate; return true; }
  return false;
}
function release(name: string) { delete held[name]; }

function dirOnPane(dir: 'up' | 'down' | 'left' | 'right'): boolean {
  const a = document.activeElement as HTMLElement | null;
  if (a && a.classList.contains('nv-scroll')) {
    fireKey(a, { up: 'ArrowUp', down: 'ArrowDown', left: 'ArrowLeft', right: 'ArrowRight' }[dir]);
    return true;
  }
  return false;
}

function tick() {
  raf = requestAnimationFrame(tick);
  const pads = (navigator.getGamepads ? navigator.getGamepads() : []) as (Gamepad | null)[];
  const gp = pads.find((p) => p && p.connected);
  const ui = useUi.getState();
  if (!gp) { if (ui.gamepad) ui.set({ gamepad: false }); return; }
  if (!ui.gamepad) ui.set({ gamepad: true });
  const now = performance.now();
  const b = (i: number) => !!gp.buttons[i] && gp.buttons[i].pressed;
  const ax = gp.axes[0] || 0, ay = gp.axes[1] || 0;
  const dirs: [string, boolean, 'up' | 'down' | 'left' | 'right'][] = [
    ['up', b(12) || ay < -0.6, 'up'], ['down', b(13) || ay > 0.6, 'down'], ['left', b(14) || ax < -0.6, 'left'], ['right', b(15) || ax > 0.6, 'right'],
  ];
  for (const [name, on, d] of dirs) {
    if (on) { if (press(name, now) && !dirOnPane(d)) spatial(d); } else release(name);
  }
  const one = (name: string, idx: number, fn: () => void) => { if (b(idx)) { if (held[name] === undefined) { held[name] = Infinity; fn(); } } else release(name); };
  one('cross', 0, () => {
    const a = document.activeElement as HTMLElement | null;
    if (a && a.classList.contains('nv-scroll')) fireKey(a, 'Enter'); else if (a && a !== document.body) a.click();
  });
  one('circle', 1, gamepadBack);
  one('square', 2, () => { const a = document.activeElement as HTMLElement | null; if (a && a.classList.contains('nv-scroll')) fireKey(a, ' '); });
  one('triangle', 3, () => {
    const a = document.activeElement as HTMLElement | null;
    const f = document.querySelector('.nv-item.foc, .nv-item.sel') as HTMLElement | null;
    const r = (f || a || document.body).getBoundingClientRect();
    const path = f ? f.getAttribute('data-path') : null;
    void import('../store/panes').then(({ usePanes }) => {
      const pane = ui.activePane;
      const entry = usePanes.getState().panes[pane].entries.find((e) => e.path === path) || null;
      ui.openMenu({ x: r.left + Math.min(60, r.width / 2), y: r.top + Math.min(40, r.height / 2), pane, entry });
    });
  });
  one('options', 9, () => ui.setPalette(!ui.palette));
  one('l1', 4, () => { const i = ROUTES.indexOf(ui.route); ui.setRoute(ROUTES[(i + ROUTES.length - 1) % ROUTES.length]); });
  one('r1', 5, () => { const i = ROUTES.indexOf(ui.route); ui.setRoute(ROUTES[(i + 1) % ROUTES.length]); });
  if (b(6) && press('l2', now, 250, 120)) fireKey(document.activeElement, 'PageUp');
  else if (!b(6)) release('l2');
  if (b(7) && press('r2', now, 250, 120)) fireKey(document.activeElement, 'PageDown');
  else if (!b(7)) release('r2');
}

export function startGamepad() {
  if (started) return;
  started = true;
  window.addEventListener('gamepadconnected', () => { if (!raf) raf = requestAnimationFrame(tick); });
  // some browsers only report pads after the first button press; poll lightly
  raf = requestAnimationFrame(tick);
}
