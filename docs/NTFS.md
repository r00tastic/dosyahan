# NTFS support

Dosyahan reads and writes NTFS USB/HDD volumes by parsing the raw block device in
user space (the PS5 has no NTFS driver and no FUSE). Volumes show up in the
file manager under `/__ntfs/<vol>/`; files can be listed, downloaded, copied in
both directions, uploaded, renamed and deleted, and `.pkg` files can be
installed directly.

Writes are refused (`403`) when the volume has the NTFS dirty flag set, so a
disk that was unplugged mid-write is never modified until Windows/Linux has
checked it.

## Write blocking and diagnostics

A write can be blocked for two different reasons. `GET /api/ntfs/volumes` now
reports both the raw-open result and a short reason:

```json
{"dirty":false,"writable":false,"openRw":false,"reason":"read-only-open"}
```

| Reason | Meaning | Fix |
|--------|---------|-----|
| `dirty` | Windows Fast Startup, hibernation or an unsafe removal left the NTFS dirty flag set. | Run `chkdsk /f X:` on Windows, or disable Fast Startup, shut down completely and reconnect the drive. |
| `read-only-open` | The raw device opened read-only: another process holds it, permissions failed, or the USB adapter/write-protect switch blocks writes. | Close other users of the drive, check the adapter switch, then rescan. |
| `ok` | The volume is writable. | — |

The file manager refuses writes before sending a request when it already knows
the volume is blocked, and shows the same specific reason. The backend repeats
the check for every write endpoint. Dosyahan never clears the dirty flag itself.

## Capacity detection

`totalBytes` is capped by the real source capacity (`st_size` for image files,
`DIOCGMEDIASIZE` for FreeBSD raw disks, or `SEEK_END` as a fallback), not only by
the NTFS boot sector. A filesystem cloned from a larger disk therefore cannot
report 4 TB on a 2 TB device. If the NTFS volume label itself contains a
different capacity (`SEAGATE 4TB`), the dashboard and System card show an
“label mismatch” warning with the detected size.

## Layout

| File | Role |
|------|------|
| `src/ntfs_core.c/.h` | Parser + writer. No HTTP, no globals, thread-safe. |
| `src/ntfs.c/.h` | Device scanning, volume table, JSON API, copy job. |
| `scripts/ntfs_host_tool.c` | Host driver for the core (extract/cat/ls/stat/parts). |
| `scripts/ntfs_http_host.c` | Host driver for the HTTP handlers (stubbed server). |
| `scripts/test_ntfs_core_host.py` | Core tests on real `mkntfs` images. |
| `scripts/test_ntfs_http_host.py` | HTTP-layer tests (scan, ls, dl, copy, cancel, install, bad input). |
| `scripts/test_ntfs_write_host.c` | Write/writer tests, verified with `ntfs-3g` + `ntfsfix`. |

## API

```
GET  /api/ntfs/volumes[?rescan=1]
GET  /api/ntfs/ls?vol=N&path=/dir
GET  /api/ntfs/dl?vol=N&path=/file[&name=x]        (GET and HEAD, Range)
GET  /api/ntfs/progress
GET|POST /api/ntfs/cancel
GET  /api/ntfs/debug                               device nodes, probes, geometry
POST /api/ntfs/copyto    {"vol":N,"src":"/p","dst":"/ps5/dir","overwrite":0|1}
POST /api/ntfs/copyfrom  {"vol":N,"src":"/ps5/p","dst":"/dir","overwrite":0|1}
POST /api/ntfs/mkdir     {"vol":N,"path":"/dir"}
POST /api/ntfs/rename    {"vol":N,"path":"/a","name":"b"}
POST /api/ntfs/delete    {"vol":N,"path":"/p"}
POST /api/ntfs/install   {"vol":N,"path":"/file.pkg"}
POST /api/ntfs/upload?vol=N&path=/dir&filename=x[&relpath=a/b]   (raw body)
```

Errors are `{"ok":false,"error":"..."}` (the UI reads `error`).
`copyto` answers `409 destination already exists` for a file that exists and
`overwrite` is 0, `503 copy in progress` while another job runs.

## How volumes are found

`/dev` is listed and every `daN`, `daNsM`, `daNpM` (also `ada`, `nda`, `nvd`,
`sd`) node is probed. A whole disk with no partition nodes of its own has its
MBR/GPT parsed and every NTFS partition is opened at its byte offset, so the
feature works whether or not the OS creates partition nodes. Volumes are
de-duplicated by serial number, re-checked on every scan (~1.5 s apart) and
dropped when the device disappears. A request that is still reading from a
vanished disk keeps its own reference and fails cleanly with an I/O error; it
can never read from a recycled file descriptor.

Use `/api/ntfs/debug` to see exactly which nodes exist and what a raw read of
each returns (`errno`), which is the first thing to check when a disk is not
detected.

## What the parser handles

* 512-byte and 4096-byte sector devices (I/O is always sector aligned),
  cluster sizes 512 B – 2 MiB, MFT records 1 KiB – 64 KiB
* fragmented files with any number of runs, `$ATTRIBUTE_LIST` and extension
  records (also for `$MFT`, `$INDEX_ALLOCATION`, `$BITMAP`)
* sparse files and `initialized_size` (bytes past it read as zero)
* directories of any size (INDX blocks honoured through `$BITMAP`, so stale
  blocks never show ghost entries), no entry limit
* case-insensitive lookup using the volume's `$UpCase` table
* resident and non-resident `$DATA`, run-list growth, `$Bitmap` allocation,
  `$MFT` record reuse/extension, INDX insertion/removal and size updates

## Writing files fast

`ntfs_file_append()` is the simple path: it reloads `$Bitmap`, re-reads the MFT
record and rescans the directory index for every chunk. On a 2 TB disk the
bitmap alone is ~64 MiB, so copying a large file spent most of its time
re-reading metadata.

Copy and upload paths use `ntfs_writer_t` instead:

1. `ntfs_writer_open()` reads the MFT record and the current `$DATA` stream
   once. Tiny files stay resident.
2. `ntfs_writer_write()` writes data straight to the device. The volume
   `$Bitmap` is cached on the volume handle and only the changed byte range is
   written back. Cluster space is grown in batches (up to 25% read-ahead,
   capped by the size hint) so a multi-GB file needs only a handful of
   allocations.
3. `ntfs_writer_finish()` releases unused read-ahead clusters, zeroes the tail
   of the last cluster once, updates `$DATA`, the `$FILE_NAME` sizes and the
   parent directory index once, and flushes the bitmap.
4. `ntfs_writer_abort()` frees every cluster the writer allocated.

The copy chunk is 4 MiB. Host tests write 512 MiB at ~200 MB/s on a normal
desktop image; the console is limited by the USB/HDD link, not by metadata.

## Safety notes

* Never write to a volume that is mounted read-write by another OS.
* Keep the payload the only writer: the bitmap cache assumes no external
  changes while a volume is open.
* `ntfsfix -n` / `ntfs-3g` mount checks are part of the host test procedure
  after every write-path change.
