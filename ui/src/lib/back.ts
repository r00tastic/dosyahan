// Circle / browser-back handling for the file manager.
//
// On PS5 the browser can translate Circle into a history back before the page
// sees it.  A small guard entry keeps that back inside Dosyahan; popstate then
// walks one folder up.  The gamepad loop calls the same action directly, and
// the two timestamps stop a single Circle press from moving two folders.
import { usePanes } from '../store/panes';
import { useUi } from '../store/ui';

let lastPad = 0;
let lastPop = 0;
let installed = false;

function closeOverlay(): boolean {
  const ui = useUi.getState();
  if (!(ui.dialogs.length || ui.viewer || ui.palette || ui.menu)) return false;
  const el = document.activeElement as HTMLElement | null;
  el?.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true, cancelable: true }));
  window.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape' }));
  return true;
}

function doBack(): void {
  if (closeOverlay()) return;
  const ui = useUi.getState();
  if (ui.route === 'files') {
    const panes = usePanes.getState();
    if (panes.panes[ui.activePane].path !== '/') {
      panes.up(ui.activePane);
      return;
    }
  }
  if (ui.route !== 'home') ui.setRoute('home');
}

/** Circle on the controller. */
export function gamepadBack(): void {
  const now = performance.now();
  if (now - lastPop < 350) {
    lastPad = now;
    return;
  }
  lastPad = now;
  doBack();
}

/**
 * Keep one history entry behind the app so the PS5 browser's back gesture does
 * not close the payload.  Returns an uninstall function for effect cleanup.
 */
export function installBackGuard(): () => void {
  if (installed) return () => {};
  installed = true;

  const arm = () => {
    const prev = window.history.state;
    const base = prev && typeof prev === 'object' ? prev : {};
    if (base.nvBackGuard) return;
    window.history.pushState({ ...base, nvBackGuard: true }, '', window.location.href);
  };

  const onPop = () => {
    lastPop = performance.now();
    if (performance.now() - lastPad >= 350) doBack();
    if (useUi.getState().route !== 'home') arm();
  };

  if (useUi.getState().route !== 'home') arm();
  const unsubscribe = useUi.subscribe((state) => {
    if (state.route !== 'home') arm();
  });
  window.addEventListener('popstate', onPop);

  return () => {
    installed = false;
    unsubscribe();
    window.removeEventListener('popstate', onPop);
  };
}
