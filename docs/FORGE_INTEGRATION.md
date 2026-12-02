# Dump Forge integration plan (Dosyahan)

Source reviewed: https://github.com/quer3q/ps5-dump-forge v0.3.1 (GPL-3.0-or-later).

## What Forge is
- Rust workspace (~58k lines): exfat/ufs2/pfs/fpkg writers+readers, zip/7z/rar sources, LZ4 packs.
- Ships a complete PS5 payload (`ps5-dump-forge-0.3.1-ps5.elf`, 13.9 MB) built with Docker and a custom
  Rust target. It serves its own UI + JSON API on port 8095 and registers its own tile.
- API (POST JSON unless noted): `GET /api/session`, `GET /api/jobs`, `library_scan`, `inspect`,
  `default_output`, `generated_output`, `start_job`, `cancel_job`, `list_dir`, `edit_check`, `quit`.
- No CORS headers.

## Why not merge it into dosyahan.elf
Rust vs C, Docker/custom std toolchain, GPL-3 vs MIT. Not feasible and not maintainable.

## Plan: companion payload + native Dosyahan screen
1. Ship Forge's ELF unchanged next to Dosyahan (`/data/Dosyahan/ps5-dump-forge.elf`); keep its license/notice files.
2. Dosyahan C side: small reverse proxy `/api/forge/*` -> `127.0.0.1:8095` (avoids CORS), plus
   `/api/forge/start` that launches the ELF through the existing launch path (elfldr 9021) if :8095 is down.
3. Dosyahan UI "Dönüştür" view (own animated UI): pick a source (game folder / exfat / ffpkg / archive from
   the file manager, "Convert" in the context menu) -> pick target format (Folder, fpkg, exfat, ffpkg,
   ffpfs, ffpfsc) with Forge's size/compat notes -> `start_job` -> live progress/speed in the transfer orb
   and Transfers view -> cancel/resume.
4. Library tab fed by `library_scan` (covers, title, firmware).
5. Fallback: an "open full Forge UI" button (new tab to :8095).
6. Mock server gets `/api/forge/*` emulation so the UI can be tested without a console.

## Open decisions
- Download the Forge ELF (13.9 MB) from the GitHub release: needs your OK.
- Proxy vs iframe: proxy gives a native look; iframe is zero C code but looks different.
