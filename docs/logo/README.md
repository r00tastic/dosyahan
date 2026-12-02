# Dosyahan logo — Ember Orb

The current mark is the attached **Ember Orb** artwork: a hot orange/red ring
with a dark negative-space sweep on a deep slate field. It is intentionally
warmer than the restored dock/dashboard UI so the PS5 tile and browser tab stand
out.

## Palette

| Role | Colour |
| --- | --- |
| Slate field | `#0d171e` → `#04070a` |
| Orb hot edge | `#ff8a28` / `#f62859` |
| Orb deep edge | `#c60f43` / `#9e0021` |
| Wordmark / frame | `#dee2e4` |

## Files

- `source/dosyahan-orb-1024.png` — original transparent 1024×1024 artwork.
- `dosyahan-logo.png` — 512×512 PS5 tile with the DOSYAHAN wordmark.
- `dosyahan-mark.png` — 512×512 mark-only tile.
- `favicon-64.png` / `rail-mark-96.png` — transparent small sizes.
- `assets-app/icon0.png` — 512×512 PS5 home-screen tile embedded in the ELF.
- `assets/icon.png` — 96×96 application icon.
- `ui/index.html` — 64px PNG favicon.
- `ui/src/assets/logoMark.ts` — 96px inline data URI used by the dock and About card.

The PS5 home tile is replaced on the next payload run; the installer rewrites
`sce_sys/icon0.png` when the bytes differ.

## Previous marks

Both earlier identities are preserved as files in `backups/`. Git history and
tags were reset for a clean project history, so restore from these files rather
than from a tag.

- `han-gate-d/` — silver gate D with teal file lines and a saffron lamp.
- `gradient-star/` — original gradient star.

See `backups/README.md` for the restore notes.
