# Dosyahan

<p align="center"><img src="docs/logo/dosyahan-mark.png" width="96" height="96" alt="Dosyahan Ember Orb logo"></p>

Dosyahan is a browser-based file manager for jailbroken PS5 consoles. It provides file transfers, NTFS storage access, archive extraction, PKG installation and payload launching in one ELF payload.

The web interface runs on port `6006`. Open `http://<PS5_IP>:6006/` in the PS5 browser or from another device on the same network. Application data is stored under `/data/Dosyahan`.

**v1.0.0** · PS5 FW **13.60** · [Türkçe](README.tr.md)

## Screenshots

<table align="center">
  <tr>
    <td align="center" width="50%"><a href="docs/screenshots/home-console.png"><img src="docs/screenshots/home-console.png" alt="Dosyahan home dashboard" width="100%"></a><br><sub><b>Home</b> — storage and quick actions</sub></td>
    <td align="center" width="50%"><a href="docs/screenshots/files-console.png"><img src="docs/screenshots/files-console.png" alt="Dosyahan file manager" width="100%"></a><br><sub><b>Files</b> — browsing and transfers</sub></td>
  </tr>
  <tr>
    <td align="center" width="50%"><a href="docs/screenshots/settings-console.png"><img src="docs/screenshots/settings-console.png" alt="Dosyahan settings" width="100%"></a><br><sub><b>Settings</b> — themes, language and controller hints</sub></td>
    <td align="center" width="50%"><a href="docs/screenshots/system-console.png"><img src="docs/screenshots/system-console.png" alt="Dosyahan system status" width="100%"></a><br><sub><b>System</b> — storage, logs and NTFS details</sub></td>
  </tr>
  <tr>
    <td align="center" width="50%"><a href="docs/screenshots/payloads-console.png"><img src="docs/screenshots/payloads-console.png" alt="Dosyahan payloads" width="100%"></a><br><sub><b>Payloads</b> — launch ELF/BIN/JS files</sub></td>
    <td align="center" width="50%"><a href="docs/screenshots/ntfs-console.png"><img src="docs/screenshots/ntfs-console.png" alt="Dosyahan NTFS volumes" width="100%"></a><br><sub><b>NTFS</b> — volume state and read/write</sub></td>
  </tr>
</table>

<p align="center"><sub>Screenshots: 02.12.2026 · Console theme · NTFS 2 TB test volume</sub></p>

<p align="center"><sub>Screenshots use the built-in mock backend; no console data is shown.</sub></p>

## Features

- **File management:** browse, copy, move, rename, delete and upload files or folders. Includes dual-pane mode, grid/list views, progress tracking and cancellation.
- **NTFS support:** read/write access for clean volumes under `/__ntfs/<vol>/`. Dirty or unsupported volumes remain read-only.
- **Storage tools:** access connected USB/NTFS volumes, inspect capacity, view diagnostics and safely eject drives.
- **PKG installation:** install standard `7F CNT` and PS5 `7F FIH` packages from PS5 storage or NTFS drives.
- **Archive extraction:** extract ZIP, RAR4/RAR5 and 7z archives, including supported passwords and split archives.
- **Payload launcher:** send ELF, BIN and JS files to `elfldr` on port `9021`.
- **Search and viewers:** indexed search, image viewer, text editor and log viewer.
- **Interface:** controller-friendly navigation, English/Turkish language support and selectable themes. Console is the default theme.

## Install

Requirements: a jailbroken PS5 and a tool that can send ELF payloads. The usual loader is `elfldr` on port `9021`.

1. Download `dosyahan.elf` from [Releases](https://github.com/r00tastic/dosyahan/releases).
2. Send it to the console:

   ```sh
   python3 payload_sender.py <PS5_IP> 9021 dosyahan.elf
   ```

3. Open `http://<PS5_IP>:6006/`.

You can also use [ps5-payload-manager](https://github.com/itsPLK/ps5-payload-manager) or [Blurfer](https://github.com/ItsBlurf/Blurfer).

## Notes

- Dirty NTFS volumes stay **read-only** until repaired or checked. Dosyahan does not write to a disk that was disconnected during an operation.
- ZIP extraction supports ZipCrypto, not AES-encrypted ZIPs. RAR and 7z passwords work normally.
- Archives can only be extracted to `/data` and USB/external mounts.
- The text editor is meant for files up to 5 MB and validates UTF-8 before saving.
- The web UI is embedded in `dosyahan.elf`; there is no separate web server to run.

## Build

You need [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk):

```sh
export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
make clean all
```

Output: `dosyahan.elf`.

The web UI lives in `ui/`. After changing it, run `npm install && npm run build` there to regenerate `assets/files.html`, then rebuild the payload. `make inspect-imports` checks the resulting ELF for the expected PS5 imports.

## Documentation

- [NTFS support](docs/NTFS.md)
- [Archive extraction](docs/ARCHIVE_EXTRACTION.md)
- [Performance and stability](docs/PERFORMANCE_STABILITY.md)
- [Upload tuning](docs/UPLOAD_PERFORMANCE.md)
- [Compatibility notes](docs/COMPATIBILITY_STRATEGY.md)
- [Changelog](CHANGELOG.md)

## Credits

Built on the work of [ps5-payload-dev](https://github.com/ps5-payload-dev) (SDK/websrv), [UnRAR](https://www.rarlab.com/rar_add.htm) (Alexander Roshal), [miniz](https://github.com/richgel999/miniz) and the [LZMA SDK](https://www.7-zip.org/sdk.html) (Igor Pavlov). The recursive drag-and-drop idea came from [Elf Arsenal](https://git.etawen.dev/soniciso/elf-arsenal), and [ps5upload](https://github.com/phantomptr/ps5upload) was a useful transfer/traversal reference. The controller-friendly layout and PKG installer were inspired by [owendswang/ps5-web-file-manager](https://github.com/owendswang/ps5-web-file-manager).

Third-party code under `third_party/` keeps its own license.

## License

MIT. See [LICENSE](LICENSE). Copyright (c) ItsBlurf and Dosyahan contributors. The software is provided "as is", without warranty of any kind.
