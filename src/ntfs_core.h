/*
 * ntfs_core.h - read-only NTFS parser for Dosyahan.
 *
 * Pure C, no HTTP, no globals.  Works on any seekable byte source
 * (a /dev/daN raw device, a partition inside a whole-disk device, or a plain
 * image file on the host for unit tests).
 *
 * Thread-safety: every function on a volume handle may be called from any
 * thread at the same time.  File reads (ntfs_file_read) take no lock at all.
 *
 * Errors are returned as negative errno values.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NTFS_ROOT_REC        5u
#define NTFS_NAME_MAX_UTF8   1024   /* 255 UTF-16 units * 4 bytes + NUL */
#define NTFS_PATH_MAX_DEPTH  128

typedef struct ntfs_vol    ntfs_vol_t;
typedef struct ntfs_file   ntfs_file_t;
typedef struct ntfs_writer ntfs_writer_t;

/* FILE_NAME.file_attributes bits we care about */
#define NTFS_ATTR_HIDDEN     0x00000002u
#define NTFS_ATTR_SYSTEM     0x00000004u
#define NTFS_ATTR_REPARSE    0x00000400u
#define NTFS_ATTR_COMPRESSED 0x00000800u
#define NTFS_ATTR_ENCRYPTED  0x00004000u
#define NTFS_ATTR_DIRECTORY  0x10000000u   /* index-view directory flag */

typedef struct {
  char     name[NTFS_NAME_MAX_UTF8];
  uint64_t rec;        /* MFT record number */
  uint64_t size;       /* size cached in the directory index (may be stale) */
  int64_t  mtime;      /* unix seconds, 0 when unknown */
  uint32_t attrs;      /* NTFS_ATTR_* */
  int      is_dir;
} ntfs_dirent_t;

typedef struct {
  char     label[256];
  uint64_t total_bytes;
  uint32_t cluster_size;
  uint32_t record_size;
  uint32_t sector_size;
  uint64_t serial;
  int      dirty;      /* $Volume has the dirty flag set */
} ntfs_vol_info_t;

/* Return 0 to continue, non-zero to stop the walk (that value is returned). */
typedef int (*ntfs_dir_cb)(void *ctx, const ntfs_dirent_t *ent);

/* ── volume ─────────────────────────────────────────────────────────────── */

/*
 * Open an NTFS volume that starts `base_off` bytes into `fd`.
 * `limit` is the number of bytes available (0 = trust the boot sector).
 * When `own_fd` is non-zero the fd is closed by ntfs_vol_close().
 */
int  ntfs_vol_open_fd(int fd, int own_fd, uint64_t base_off, uint64_t limit,
                      ntfs_vol_t **out);
void ntfs_vol_close(ntfs_vol_t *v);
void ntfs_vol_info(const ntfs_vol_t *v, ntfs_vol_info_t *out);
/* 0 when the first sector can still be read and the serial is unchanged. */
int  ntfs_vol_probe(ntfs_vol_t *v);

/* Quick check on a raw sector: does it look like an NTFS boot sector?
 * `sector` must hold at least 512 bytes.  Returns the volume serial or 0. */
uint64_t ntfs_boot_serial(const uint8_t *sector, size_t len);

/* ── directories ────────────────────────────────────────────────────────── */

int ntfs_dir_foreach(ntfs_vol_t *v, uint64_t dir_rec, ntfs_dir_cb cb,
                     void *ctx);
int ntfs_dir_lookup(ntfs_vol_t *v, uint64_t dir_rec, const char *name,
                    ntfs_dirent_t *out);
/* `path` uses '/' separators; "" and "/" are the root.  ".." is rejected. */
int ntfs_resolve(ntfs_vol_t *v, const char *path, ntfs_dirent_t *out);

/* ── files ──────────────────────────────────────────────────────────────── */

int      ntfs_file_open(ntfs_vol_t *v, uint64_t rec, ntfs_file_t **out);
void     ntfs_file_close(ntfs_file_t *f);
uint64_t ntfs_file_size(const ntfs_file_t *f);
size_t   ntfs_file_run_count(const ntfs_file_t *f);   /* diagnostics / tests */
/* Returns bytes read (0 at EOF) or a negative errno. */
int64_t  ntfs_file_read(ntfs_file_t *f, uint64_t off, void *buf, size_t len);

/* ── write operations (clean volumes opened O_RDWR) ────────────────────── */

/* Free space in bytes (from $Bitmap), or negative errno. */
int64_t  ntfs_vol_free_bytes(ntfs_vol_t *v);

/* Create a new empty file or directory inside `dir_rec`. Fails with -EEXIST if
 * the name is already present. On success writes the new MFT record number to
 * `*rec_out` (optional). */
int      ntfs_create_entry(ntfs_vol_t *v, uint64_t dir_rec, const char *name,
                           int is_dir, uint64_t *rec_out);

/* Append `len` bytes to the end of file `rec` (extending its non-resident or
 * resident $DATA stream and updating its size in both $DATA and the parent
 * directory index). */
int      ntfs_file_append(ntfs_vol_t *v, uint64_t dir_rec, uint64_t rec,
                          const void *buf, size_t len);

/*
 * Streaming writer: the fast path for creating a file from a byte stream.
 *
 * ntfs_file_append() reloads $Bitmap and rewrites the MFT record for every
 * chunk, which makes multi-GB copies crawl.  The writer keeps the volume
 * bitmap cached, grows the cluster run list in batches, writes data straight
 * to the device, and touches the MFT record and directory index exactly once
 * in ntfs_writer_finish().
 *
 * Only one writer should be active per volume at a time; it serialises with
 * the other write calls through the volume lock, but does not hold the lock
 * between calls.
 */
int  ntfs_writer_open(ntfs_vol_t *v, uint64_t dir_rec, uint64_t rec,
                      uint64_t hint_size, ntfs_writer_t **out);
int  ntfs_writer_write(ntfs_writer_t *w, const void *buf, size_t len);
/* Flush metadata and release the writer.  Always frees `w`. */
int  ntfs_writer_finish(ntfs_writer_t *w);
/* Discard the writer, freeing clusters it allocated.  Always frees `w`. */
void ntfs_writer_abort(ntfs_writer_t *w);

/* Truncate file `rec` to 0 bytes and free its allocated clusters. */
int      ntfs_file_truncate_zero(ntfs_vol_t *v, uint64_t dir_rec, uint64_t rec);

/* Unlink a file or empty directory `name` from `dir_rec`, freeing its MFT
 * record and any data clusters. */
int      ntfs_unlink_entry(ntfs_vol_t *v, uint64_t dir_rec, const char *name);

/* Rename/move `old_name` in `old_dir_rec` to `new_name` in `new_dir_rec`. */
int      ntfs_rename_entry(ntfs_vol_t *v, uint64_t old_dir_rec,
                           const char *old_name, uint64_t new_dir_rec,
                           const char *new_name);

/* ── partition tables (MBR / GPT) ───────────────────────────────────────── */

typedef struct {
  uint64_t start;   /* bytes from the start of the device */
  uint64_t length;  /* bytes */
} ntfs_part_t;

/* Logical sector size of a raw device (512 or 4096). */
uint32_t ntfs_detect_sector_size(int fd);

/* Lists partitions that may hold NTFS (MBR types 0x07/0x27, GPT basic data).
 * Returns the number written to `out` (at most `max`) or a negative errno. */
int ntfs_list_partitions(int fd, uint32_t sector_size, ntfs_part_t *out,
                         int max);

/* ── helpers exported for tests ─────────────────────────────────────────── */

size_t ntfs_utf16_to_utf8(const uint8_t *src_le, size_t n_units, char *dst,
                          size_t cap);
/* Returns number of UTF-16 units written, or -1 on invalid input. */
int    ntfs_utf8_to_utf16(const char *src, uint16_t *dst, size_t cap_units);

#ifdef __cplusplus
}
#endif
