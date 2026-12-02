# Dosyahan — Showroom UI concept

A full-screen design prototype for the next Dosyahan interface. The winning direction is now implemented in the app as the default **Showroom** theme (commit `186b523`); the standalone HTML remains the design reference.

## Files

- `dosyahan-device-stage.html` — interactive prototype. Open it in a browser.
- `dosyahan-device-stage.png` — 1600×1000 capture.

## What to try

- **Left rail** — click Overview, Files, Transfers, Storage, System, Settings.
- **Controller model** — Up/Down moves focus through the rail and footer actions; Enter selects; Escape returns to Overview. The bottom-right hint shows the mapping.
- **Preview type** — SSD / HDD / USB switches the centre device, storage page, files path and stats. This is a demo control; the real app selects the type automatically.
- **Transfers** — Pause/Resume and Cancel update the progress rows, speed, top status and cable flow. With no active transfers the cable goes idle.
- **Files** — the search field filters the file list.
- **Settings** — toggles are interactive.
- **Rescan / Exit** — demo toasts.

## Design notes

- Slate/teal palette: `#1d2c35`, `#3a515e`, `#8fb4c0`, silver text `#dee2e4`.
- One vertical navigation on the left, sized for a controller; no bottom navigation.
- The bottom bar is read-only status: capacity, free space, filesystem, USB link.
- The PS5 + device scene scales to the viewport; the page fills the screen at any size.
- Base scene is 1104×668 and scales with `--scene-scale`.
- No rounded cards or neon; hairlines, wide spacing, restrained accents.

## Backup

The app UI before this concept is tagged `ui-backup-pre-showroom` in git.
