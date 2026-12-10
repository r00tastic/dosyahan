/*
 * ntfs_core.c - read-only NTFS parser for Dosyahan (see ntfs_core.h).
 *
 * Design rules:
 *   - no global/static mutable state, so every call is thread-safe and the
 *     file read path is lock-free (pread only);
 *   - every length / offset read from disk is validated before use;
 *   - run lists, directories, attribute lists, bitmaps are all dynamic, so
 *     there is no "max 128 runs" / "max 8192 entries" style limit;
 *   - the $ATTRIBUTE_LIST is honoured for $DATA, $INDEX_ALLOCATION,
 *     $BITMAP and even for $MFT itself.
 */

#include "ntfs_core.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/stat.h>

/* FreeBSD raw-disk ioctl; the SDK does not always install <sys/disk.h>. */
#ifndef DIOCGMEDIASIZE
#define DIOCGMEDIASIZE 0x40086481UL   /* _IOR('d', 129, off_t) */
#endif

#define NTFS_ERR_CORRUPT  EIO

/*
 * Host-test hook: -DNTFS_TEST_STRICT_ALIGN makes pread() reject requests that
 * are not a multiple of the emulated sector size, like a FreeBSD raw disk on a
 * 4Kn drive does.  Never defined in the PS5 build.
 */
#ifdef NTFS_TEST_STRICT_ALIGN
static uint32_t g_test_sector = 512;
void ntfs_test_set_sector(uint32_t s) { g_test_sector = s; }
static ssize_t strict_pread(int fd, void *b, size_t n, off_t o) {
  if ((n % g_test_sector) || ((uint64_t)o % g_test_sector)) {
    errno = EINVAL;
    return -1;
  }
  return pread(fd, b, n, o);
}
static ssize_t strict_pwrite(int fd, const void *b, size_t n, off_t o) {
  if ((n % g_test_sector) || ((uint64_t)o % g_test_sector)) {
    errno = EINVAL;
    return -1;
  }
  return pwrite(fd, b, n, o);
}
#define pread  strict_pread
#define pwrite strict_pwrite
#endif

#define MAX_RUNS          (2u * 1024u * 1024u)
#define MAX_ATTRLIST_SIZE (64u * 1024u * 1024u)
#define MAX_EXT_RECORDS   4096u
#define MAX_BITMAP_SIZE   (128u * 1024u * 1024u)
#define MAX_IO_CHUNK      (1u << 20)
#define MAX_ALIGN         4096u
#define LCN_SPARSE        UINT64_MAX

#define ATTR_STD_INFO     0x10u
#define ATTR_ATTR_LIST    0x20u
#define ATTR_FILE_NAME    0x30u
#define ATTR_VOL_NAME     0x60u
#define ATTR_VOL_INFO     0x70u
#define ATTR_DATA         0x80u
#define ATTR_INDEX_ROOT   0x90u
#define ATTR_INDEX_ALLOC  0xA0u
#define ATTR_BITMAP       0xB0u
#define ATTR_END          0xFFFFFFFFu

/* ── little-endian helpers ──────────────────────────────────────────────── */

static inline uint16_t rd16(const uint8_t *p) {
  return (uint16_t)(p[0] | (p[1] << 8));
}
static inline uint32_t rd32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}
static inline uint64_t rd64(const uint8_t *p) {
  return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static inline void wr16(uint8_t *p, uint16_t v) {
  p[0] = (uint8_t)(v & 0xFF);
  p[1] = (uint8_t)(v >> 8);
}
static inline void wr32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xFF);
  p[1] = (uint8_t)((v >> 8) & 0xFF);
  p[2] = (uint8_t)((v >> 16) & 0xFF);
  p[3] = (uint8_t)((v >> 24) & 0xFF);
}
static inline void wr64(uint8_t *p, uint64_t v) {
  wr32(p, (uint32_t)(v & 0xFFFFFFFFu));
  wr32(p + 4, (uint32_t)(v >> 32));
}

/* ── types ──────────────────────────────────────────────────────────────── */

typedef struct {
  uint64_t vcn;
  uint64_t lcn;   /* LCN_SPARSE for a hole */
  uint64_t len;   /* clusters */
} run_t;

typedef struct {
  run_t  *r;
  size_t  n;
  size_t  cap;
} runlist_t;

struct ntfs_vol {
  int       fd;
  int       own_fd;
  uint64_t  base_off;
  uint64_t  limit;        /* bytes addressable from base_off */
  uint32_t  align;        /* I/O alignment: device sector size, >= 512 */
  uint32_t  bps;
  uint32_t  clus;
  uint32_t  recsz;
  uint64_t  total_bytes;
  uint64_t  total_clus;
  uint64_t  serial;
  uint64_t  mft_size;
  runlist_t mft;
  uint16_t *upcase;       /* 65536 entries, NULL = ASCII fallback */
  char      label[256];
  int       dirty;
  pthread_mutex_t wmtx;

  /* Cached $Bitmap.  Reloading the whole cluster allocation map for every
   * write chunk was the main reason NTFS copies were slow. */
  uint8_t  *volbm;
  uint64_t  volbm_len;
  runlist_t volbm_rl;
  int       volbm_loaded;
  uint64_t  volbm_dirty_min;   /* inclusive; min > max means clean */
  uint64_t  volbm_dirty_max;
};

typedef struct {
  int       found;
  int       resident;
  uint8_t  *rdata;        /* resident content (rlen bytes) */
  uint64_t  rlen;
  runlist_t rl;
  int       have_hdr;     /* header of the VCN 0 piece seen */
  uint64_t  alloc_size;
  uint64_t  data_size;
  uint64_t  init_size;
  uint16_t  flags;
} stream_t;

struct ntfs_file {
  ntfs_vol_t *v;
  int         resident;
  uint8_t    *rdata;
  uint64_t    size;
  uint64_t    init;
  runlist_t   rl;
};

#define NTFS_WRITER_RBUF 4096u

struct ntfs_writer {
  ntfs_vol_t *v;
  uint64_t    recno;
  uint64_t    dir_rec;
  uint8_t    *rec;          /* MFT record image (fixups still applied) */
  runlist_t   rl;           /* current $DATA run list */
  uint64_t    alloc_size;
  uint64_t    size;
  uint64_t    orig_clus;    /* clusters the file owned before the writer */
  uint64_t    hint_size;    /* expected final size (0 = unknown) */
  int         resident;     /* data still buffered in rbuf */
  uint64_t    rlen;
  uint8_t     rbuf[NTFS_WRITER_RBUF];
  int         failed;
};

typedef struct {
  const uint8_t *p;
  uint32_t       type;
  uint32_t       len;
  uint8_t        nonres;
  uint8_t        namelen;
  uint16_t       nameoff;
  uint16_t       flags;
} attr_t;

static int vol_bitmap_flush(ntfs_vol_t *v);

/* ── UTF-8 / UTF-16 ─────────────────────────────────────────────────────── */

size_t ntfs_utf16_to_utf8(const uint8_t *src, size_t n, char *dst, size_t cap) {
  size_t di = 0;
  if (cap == 0) return 0;
  for (size_t i = 0; i < n; i++) {
    uint32_t c = rd16(src + i * 2);
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < n) {
      uint32_t d = rd16(src + (i + 1) * 2);
      if (d >= 0xDC00 && d <= 0xDFFF) {
        c = 0x10000u + ((c - 0xD800u) << 10) + (d - 0xDC00u);
        i++;
      } else {
        c = 0xFFFD;
      }
    } else if (c >= 0xD800 && c <= 0xDFFF) {
      c = 0xFFFD;
    }
    if (c < 0x80) {
      if (di + 1 >= cap) break;
      dst[di++] = (char)c;
    } else if (c < 0x800) {
      if (di + 2 >= cap) break;
      dst[di++] = (char)(0xC0 | (c >> 6));
      dst[di++] = (char)(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      if (di + 3 >= cap) break;
      dst[di++] = (char)(0xE0 | (c >> 12));
      dst[di++] = (char)(0x80 | ((c >> 6) & 0x3F));
      dst[di++] = (char)(0x80 | (c & 0x3F));
    } else {
      if (di + 4 >= cap) break;
      dst[di++] = (char)(0xF0 | (c >> 18));
      dst[di++] = (char)(0x80 | ((c >> 12) & 0x3F));
      dst[di++] = (char)(0x80 | ((c >> 6) & 0x3F));
      dst[di++] = (char)(0x80 | (c & 0x3F));
    }
  }
  dst[di] = '\0';
  return di;
}

int ntfs_utf8_to_utf16(const char *s, uint16_t *dst, size_t cap) {
  size_t n = 0;
  const uint8_t *p = (const uint8_t *)s;
  while (*p) {
    uint32_t c;
    int extra;
    if (*p < 0x80)           { c = *p;        extra = 0; }
    else if ((*p >> 5) == 6) { c = *p & 0x1F; extra = 1; }
    else if ((*p >> 4) == 14){ c = *p & 0x0F; extra = 2; }
    else if ((*p >> 3) == 30){ c = *p & 0x07; extra = 3; }
    else return -1;
    p++;
    for (int i = 0; i < extra; i++, p++) {
      if ((*p & 0xC0) != 0x80) return -1;
      c = (c << 6) | (*p & 0x3F);
    }
    if ((extra == 1 && c < 0x80) || (extra == 2 && c < 0x800) ||
        (extra == 3 && c < 0x10000) || c > 0x10FFFF ||
        (c >= 0xD800 && c <= 0xDFFF))
      return -1;
    if (c >= 0x10000) {
      if (n + 2 > cap) return -1;
      c -= 0x10000;
      dst[n++] = (uint16_t)(0xD800 + (c >> 10));
      dst[n++] = (uint16_t)(0xDC00 + (c & 0x3FF));
    } else {
      if (n + 1 > cap) return -1;
      dst[n++] = (uint16_t)c;
    }
  }
  return (int)n;
}

/* ── raw device I/O (sector aligned, positional, thread-safe) ───────────── */

static int pread_full(int fd, void *dst, size_t len, uint64_t off) {
  uint8_t *p = dst;
  while (len) {
    ssize_t r = pread(fd, p, len, (off_t)off);
    if (r < 0) {
      if (errno == EINTR) continue;
      return errno ? -errno : -EIO;
    }
    if (r == 0) return -EIO;
    p += r;
    off += (uint64_t)r;
    len -= (size_t)r;
  }
  return 0;
}

static int dev_read(const ntfs_vol_t *v, uint64_t off, void *dst, size_t len) {
  uint8_t *p = dst;
  uint8_t bounce[MAX_ALIGN];
  const uint64_t A = v->align;

  if (len == 0) return 0;
  if (off + len < off) return -EIO;
  if (v->limit && off + len > v->limit) return -EIO;
  uint64_t abs = v->base_off + off;

  while (len) {
    if ((abs & (A - 1)) == 0 && len >= A) {
      size_t n = len & ~(size_t)(A - 1);
      if (n > MAX_IO_CHUNK) n = MAX_IO_CHUNK;
      ssize_t r = pread(v->fd, p, n, (off_t)abs);
      if (r < 0) {
        if (errno == EINTR) continue;
        return errno ? -errno : -EIO;
      }
      if (r == 0) return -EIO;
      p += r;
      abs += (uint64_t)r;
      len -= (size_t)r;
    } else {
      uint64_t blk = abs & ~(A - 1);
      size_t inoff = (size_t)(abs - blk);
      int rc = pread_full(v->fd, bounce, (size_t)A, blk);
      if (rc) return rc;
      size_t n = (size_t)A - inoff;
      if (n > len) n = len;
      memcpy(p, bounce + inoff, n);
      p += n;
      abs += n;
      len -= n;
    }
  }
  return 0;
}

/* ── run lists ──────────────────────────────────────────────────────────── */

static void rl_free(runlist_t *rl) {
  free(rl->r);
  rl->r = NULL;
  rl->n = rl->cap = 0;
}

static int rl_push(runlist_t *rl, uint64_t vcn, uint64_t lcn, uint64_t len) {
  if (rl->n >= MAX_RUNS) return -EFBIG;
  if (rl->n == rl->cap) {
    size_t nc = rl->cap ? rl->cap * 2 : 16;
    run_t *nr = realloc(rl->r, nc * sizeof(run_t));
    if (!nr) return -ENOMEM;
    rl->r = nr;
    rl->cap = nc;
  }
  rl->r[rl->n].vcn = vcn;
  rl->r[rl->n].lcn = lcn;
  rl->r[rl->n].len = len;
  rl->n++;
  return 0;
}

static int run_cmp(const void *a, const void *b) {
  const run_t *x = a, *y = b;
  if (x->vcn < y->vcn) return -1;
  if (x->vcn > y->vcn) return 1;
  return 0;
}

/* Sort, drop duplicated pieces, require a gap-free map starting at VCN 0 and
 * merge physically adjacent runs.  Leaves an empty list for an empty file. */
static int rl_finalize(runlist_t *rl) {
  if (rl->n == 0) return 0;
  qsort(rl->r, rl->n, sizeof(run_t), run_cmp);
  size_t out = 0;
  uint64_t expect = 0;
  for (size_t i = 0; i < rl->n; i++) {
    run_t r = rl->r[i];
    if (r.vcn < expect) {
      if (r.vcn + r.len <= expect) continue;     /* exact duplicate piece */
      return -NTFS_ERR_CORRUPT;
    }
    if (r.vcn > expect) return -NTFS_ERR_CORRUPT; /* hole in the mapping */
    if (out > 0) {
      run_t *q = &rl->r[out - 1];
      int both_sparse = (q->lcn == LCN_SPARSE && r.lcn == LCN_SPARSE);
      int adjacent = (q->lcn != LCN_SPARSE && r.lcn != LCN_SPARSE &&
                      q->lcn + q->len == r.lcn);
      if (both_sparse || adjacent) {
        q->len += r.len;
        expect = r.vcn + r.len;
        continue;
      }
    }
    rl->r[out++] = r;
    expect = r.vcn + r.len;
  }
  rl->n = out;
  return 0;
}

static ssize_t rl_find(const runlist_t *rl, uint64_t vcn) {
  size_t lo = 0, hi = rl->n;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    const run_t *r = &rl->r[mid];
    if (vcn < r->vcn) hi = mid;
    else if (vcn >= r->vcn + r->len) lo = mid + 1;
    else return (ssize_t)mid;
  }
  return -1;
}

static int decode_runs(const uint8_t *p, const uint8_t *end, uint64_t start_vcn,
                       uint64_t total_clus, runlist_t *rl) {
  int64_t  lcn = 0;
  uint64_t vcn = start_vcn;
  while (p < end && *p) {
    unsigned lsz = *p & 0x0Fu;
    unsigned osz = *p >> 4;
    p++;
    if (lsz == 0 || lsz > 8 || osz > 8 || (size_t)(end - p) < lsz + osz)
      return -NTFS_ERR_CORRUPT;
    uint64_t len = 0;
    for (unsigned i = 0; i < lsz; i++) len |= (uint64_t)*p++ << (8 * i);
    if (len == 0 || len > (1ULL << 48)) return -NTFS_ERR_CORRUPT;
    uint64_t use_lcn;
    if (osz == 0) {
      use_lcn = LCN_SPARSE;
    } else {
      uint64_t d = 0;
      for (unsigned i = 0; i < osz; i++) d |= (uint64_t)*p++ << (8 * i);
      if (osz < 8 && (d >> (8 * osz - 1)) & 1) d |= ~0ULL << (8 * osz);
      lcn = (int64_t)((uint64_t)lcn + d);
      if (lcn < 0 || (uint64_t)lcn + len > total_clus)
        return -NTFS_ERR_CORRUPT;
      use_lcn = (uint64_t)lcn;
    }
    int rc = rl_push(rl, vcn, use_lcn, len);
    if (rc) return rc;
    vcn += len;
  }
  return 0;
}

/* Read `len` bytes at byte offset `off` of the stream described by `rl`. */
static int rl_read(const ntfs_vol_t *v, const runlist_t *rl, uint64_t off,
                   void *dst, size_t len) {
  uint8_t *p = dst;
  const uint64_t clus = v->clus;
  while (len) {
    uint64_t vcn = off / clus;
    ssize_t idx = rl_find(rl, vcn);
    if (idx < 0) return -NTFS_ERR_CORRUPT;
    const run_t *r = &rl->r[idx];
    uint64_t run_end = (r->vcn + r->len) * clus;
    uint64_t take = run_end - off;
    if (take > len) take = len;
    if (r->lcn == LCN_SPARSE) {
      memset(p, 0, (size_t)take);
    } else {
      uint64_t dev_off = (r->lcn + (vcn - r->vcn)) * clus + (off % clus);
      int rc = dev_read(v, dev_off, p, (size_t)take);
      if (rc) return rc;
    }
    p += take;
    off += take;
    len -= (size_t)take;
  }
  return 0;
}

/* ── multi-sector transfer protection (fixups) ──────────────────────────── */

static int apply_fixups(uint8_t *buf, size_t size) {
  uint16_t usa_off = rd16(buf + 4);
  uint16_t usa_cnt = rd16(buf + 6);
  if (usa_cnt < 2 || usa_off < 8 || (size_t)usa_off + (size_t)usa_cnt * 2 > size)
    return -NTFS_ERR_CORRUPT;
  size_t stride = size / (size_t)(usa_cnt - 1);
  if (stride < 512 || stride * (size_t)(usa_cnt - 1) != size ||
      (stride & (stride - 1)) != 0)
    return -NTFS_ERR_CORRUPT;
  uint16_t usn = rd16(buf + usa_off);
  for (uint16_t k = 1; k < usa_cnt; k++) {
    size_t pos = (size_t)k * stride - 2;
    if (rd16(buf + pos) != usn) return -NTFS_ERR_CORRUPT;  /* torn write */
    buf[pos]     = buf[usa_off + k * 2];
    buf[pos + 1] = buf[usa_off + k * 2 + 1];
  }
  return 0;
}

/* ── MFT records and attributes ─────────────────────────────────────────── */

static int mft_check_record(const uint8_t *rec, uint32_t recsz) {
  uint32_t used = rd32(rec + 0x18);
  uint16_t ao = rd16(rec + 0x14);
  if (used > recsz || used < 0x30 || ao < 0x18 || ao + 8u > used || (ao & 7))
    return -NTFS_ERR_CORRUPT;
  return 0;
}

static int mft_read(const ntfs_vol_t *v, uint64_t recno, uint8_t *buf) {
  if (recno >= (1ULL << 48)) return -ENOENT;
  uint64_t off = recno * v->recsz;
  if (off + v->recsz > v->mft_size) return -ENOENT;
  int rc = rl_read(v, &v->mft, off, buf, v->recsz);
  if (rc) return rc;
  if (memcmp(buf, "FILE", 4) != 0) return -ENOENT;
  rc = apply_fixups(buf, v->recsz);
  if (rc) return rc;
  rc = mft_check_record(buf, v->recsz);
  if (rc) return rc;
  if (!(rd16(buf + 0x16) & 0x0001)) return -ENOENT;   /* record not in use */
  return 0;
}

/* Iterate attributes: returns 1 and fills *a, 0 at the end, <0 if corrupt. */
static int attr_next(const uint8_t *rec, uint32_t recsz, uint32_t *off,
                     attr_t *a) {
  uint32_t used = rd32(rec + 0x18);
  uint32_t o = *off;
  if (used > recsz) used = recsz;
  if (o == 0) o = rd16(rec + 0x14);
  if (o + 8 > used) return 0;
  uint32_t type = rd32(rec + o);
  if (type == ATTR_END) return 0;
  uint32_t len = rd32(rec + o + 4);
  if (len < 0x18 || (len & 7) || o + len > used) return -NTFS_ERR_CORRUPT;
  uint8_t nonres = rec[o + 8];
  if (nonres > 1) return -NTFS_ERR_CORRUPT;
  if (nonres ? len < 0x40 : len < 0x18) return -NTFS_ERR_CORRUPT;
  a->p = rec + o;
  a->type = type;
  a->len = len;
  a->nonres = nonres;
  a->namelen = rec[o + 9];
  a->nameoff = rd16(rec + o + 10);
  a->flags = rd16(rec + o + 12);
  if (a->namelen && (uint32_t)a->nameoff + a->namelen * 2u > len)
    return -NTFS_ERR_CORRUPT;
  if (!nonres) {
    uint32_t vlen = rd32(a->p + 0x10);
    uint32_t voff = rd16(a->p + 0x14);
    if (voff > len || vlen > len - voff) return -NTFS_ERR_CORRUPT;
  } else {
    uint32_t ro = rd16(a->p + 0x20);
    if (ro < 0x40 || ro > len) return -NTFS_ERR_CORRUPT;
  }
  *off = o + len;
  return 1;
}

/* Compare a UTF-16LE name (n units) with an ASCII string; NULL = no name. */
static int name_is(const uint8_t *u16, unsigned n, const char *ascii) {
  size_t want = ascii ? strlen(ascii) : 0;
  if (n != want) return 0;
  for (unsigned i = 0; i < n; i++)
    if (rd16(u16 + i * 2) != (uint8_t)ascii[i]) return 0;
  return 1;
}

static int attr_matches(const attr_t *a, uint32_t type, const char *name) {
  return a->type == type &&
         name_is(a->p + a->nameoff, a->namelen, name);
}

static void stream_free(stream_t *st) {
  free(st->rdata);
  rl_free(&st->rl);
  memset(st, 0, sizeof(*st));
}

/* Add the pieces of `type`/`name` found in one MFT record to the stream. */
static int collect_from_rec(const ntfs_vol_t *v, const uint8_t *rec,
                            uint32_t type, const char *name, stream_t *st) {
  uint32_t off = 0;
  attr_t a;
  int rc;
  while ((rc = attr_next(rec, v->recsz, &off, &a)) > 0) {
    if (!attr_matches(&a, type, name)) continue;
    if (!a.nonres) {
      if (st->found && !st->resident) return -NTFS_ERR_CORRUPT;
      if (st->resident) continue;
      uint32_t vlen = rd32(a.p + 0x10);
      uint32_t voff = rd16(a.p + 0x14);
      st->rdata = malloc((size_t)vlen + 1);
      if (!st->rdata) return -ENOMEM;
      memcpy(st->rdata, a.p + voff, vlen);
      st->rdata[vlen] = 0;
      st->rlen = vlen;
      st->resident = 1;
      st->found = 1;
      st->data_size = st->init_size = st->alloc_size = vlen;
      st->have_hdr = 1;
      st->flags = a.flags;
    } else {
      if (st->found && st->resident) return -NTFS_ERR_CORRUPT;
      uint64_t svcn = rd64(a.p + 0x10);
      uint32_t ro = rd16(a.p + 0x20);
      rc = decode_runs(a.p + ro, a.p + a.len, svcn, v->total_clus, &st->rl);
      if (rc) return rc;
      st->found = 1;
      if (svcn == 0) {
        st->alloc_size = rd64(a.p + 0x28);
        st->data_size = rd64(a.p + 0x30);
        st->init_size = rd64(a.p + 0x38);
        st->flags = a.flags;
        st->have_hdr = 1;
      }
    }
  }
  return rc;
}

/* Load the complete content description of an attribute (resident data or the
 * full run list) including pieces stored in extension records. */
static int load_stream(const ntfs_vol_t *v, const uint8_t *base_rec,
                       uint64_t base_recno, uint32_t type, const char *name,
                       stream_t *st) {
  memset(st, 0, sizeof(*st));
  int rc = collect_from_rec(v, base_rec, type, name, st);
  if (rc) goto fail;

  /* $ATTRIBUTE_LIST: find pieces that live in other records. */
  {
    uint32_t off = 0;
    attr_t a;
    stream_t al;
    memset(&al, 0, sizeof(al));
    int has_al = 0;
    while ((rc = attr_next(base_rec, v->recsz, &off, &a)) > 0) {
      if (a.type == ATTR_ATTR_LIST) { has_al = 1; break; }
    }
    if (rc < 0) goto fail;
    if (has_al) {
      rc = collect_from_rec(v, base_rec, ATTR_ATTR_LIST, NULL, &al);
      if (rc) { stream_free(&al); goto fail; }
      const uint8_t *data = al.rdata;
      uint8_t *big = NULL;
      uint64_t dlen = al.rlen;
      if (!al.resident) {
        rc = rl_finalize(&al.rl);
        if (rc) { stream_free(&al); goto fail; }
        if (al.data_size > MAX_ATTRLIST_SIZE) {
          stream_free(&al); rc = -EFBIG; goto fail;
        }
        big = malloc((size_t)al.data_size + 1);
        if (!big) { stream_free(&al); rc = -ENOMEM; goto fail; }
        rc = rl_read(v, &al.rl, 0, big, (size_t)al.data_size);
        if (rc) { free(big); stream_free(&al); goto fail; }
        data = big;
        dlen = al.data_size;
      }
      uint64_t *exts = NULL;
      size_t next = 0, extcap = 0;
      uint64_t pos = 0;
      while (pos + 0x1A <= dlen) {
        uint32_t et = rd32(data + pos);
        uint16_t el = rd16(data + pos + 4);
        uint8_t  nl = data[pos + 6];
        uint8_t  no = data[pos + 7];
        if (el < 0x1A || (el & 7) || pos + el > dlen) break;
        if (et == type && (uint32_t)no + nl * 2u <= el &&
            name_is(data + pos + no, nl, name)) {
          uint64_t rec = rd64(data + pos + 0x10) & 0xFFFFFFFFFFFFULL;
          if (rec != base_recno) {
            size_t i;
            for (i = 0; i < next; i++) if (exts[i] == rec) break;
            if (i == next) {
              if (next >= MAX_EXT_RECORDS) { rc = -EFBIG; break; }
              if (next == extcap) {
                size_t nc = extcap ? extcap * 2 : 8;
                uint64_t *ne = realloc(exts, nc * sizeof(uint64_t));
                if (!ne) { rc = -ENOMEM; break; }
                exts = ne;
                extcap = nc;
              }
              exts[next++] = rec;
            }
          }
        }
        pos += el;
      }
      free(big);
      stream_free(&al);
      if (rc >= 0) {
        uint8_t *ext = malloc(v->recsz);
        if (!ext) rc = -ENOMEM;
        for (size_t i = 0; ext && rc >= 0 && i < next; i++) {
          rc = mft_read(v, exts[i], ext);
          if (rc) break;
          if ((rd64(ext + 0x20) & 0xFFFFFFFFFFFFULL) != base_recno) {
            rc = -NTFS_ERR_CORRUPT;
            break;
          }
          rc = collect_from_rec(v, ext, type, name, st);
        }
        free(ext);
      }
      free(exts);
      if (rc < 0) goto fail;
    }
  }

  if (!st->found) { rc = -ENOENT; goto fail; }
  if (!st->resident) {
    rc = rl_finalize(&st->rl);
    if (rc) goto fail;
    if (!st->have_hdr) { rc = -NTFS_ERR_CORRUPT; goto fail; }
  }
  return 0;

fail:
  stream_free(st);
  return rc < 0 ? rc : -NTFS_ERR_CORRUPT;
}

/* Read the whole content of a (small) attribute into a malloc'd buffer. */
static int stream_slurp(const ntfs_vol_t *v, const stream_t *st, uint64_t cap,
                        uint8_t **out, uint64_t *len) {
  uint64_t n = st->resident ? st->rlen : st->data_size;
  if (n > cap) return -EFBIG;
  uint8_t *b = malloc((size_t)n + 1);
  if (!b) return -ENOMEM;
  if (st->resident) {
    memcpy(b, st->rdata, (size_t)n);
  } else {
    uint64_t init = st->init_size < n ? st->init_size : n;
    int rc = rl_read(v, &st->rl, 0, b, (size_t)init);
    if (rc) { free(b); return rc; }
    memset(b + init, 0, (size_t)(n - init));
  }
  b[n] = 0;
  *out = b;
  *len = n;
  return 0;
}

/* ── case-insensitive comparison ($UpCase) ──────────────────────────────── */

static inline uint16_t fold(const ntfs_vol_t *v, uint16_t c) {
  if (v->upcase) return v->upcase[c];
  return (c >= 'a' && c <= 'z') ? (uint16_t)(c - 32) : c;
}

static int names_equal(const ntfs_vol_t *v, const uint8_t *a_le, unsigned an,
                       const uint16_t *b, unsigned bn, int exact) {
  if (an != bn) return 0;
  for (unsigned i = 0; i < an; i++) {
    uint16_t x = rd16(a_le + i * 2);
    if (exact) {
      if (x != b[i]) return 0;
    } else if (fold(v, x) != fold(v, b[i])) {
      return 0;
    }
  }
  return 1;
}

/* ── volume open ────────────────────────────────────────────────────────── */

uint32_t ntfs_detect_sector_size(int fd) {
  uint8_t buf[MAX_ALIGN];
  ssize_t r;
  do { r = pread(fd, buf, 512, 0); } while (r < 0 && errno == EINTR);
  if (r == 512) return 512;
  if (r < 0 && errno == EINVAL) {
    do { r = pread(fd, buf, 4096, 0); } while (r < 0 && errno == EINTR);
    if (r == 4096) return 4096;
  }
  return 512;
}

uint64_t ntfs_boot_serial(const uint8_t *s, size_t len) {
  if (len < 512 || memcmp(s + 3, "NTFS    ", 8) != 0) return 0;
  if (s[510] != 0x55 || s[511] != 0xAA) return 0;
  uint64_t ser = rd64(s + 0x48);
  return ser ? ser : 1;
}

void ntfs_vol_close(ntfs_vol_t *v) {
  if (!v) return;
  if (v->volbm_loaded) (void)vol_bitmap_flush(v);
  rl_free(&v->mft);
  rl_free(&v->volbm_rl);
  free(v->volbm);
  free(v->upcase);
  if (v->own_fd && v->fd >= 0) { (void)fsync(v->fd); close(v->fd); }
  pthread_mutex_destroy(&v->wmtx);
  free(v);
}

void ntfs_vol_info(const ntfs_vol_t *v, ntfs_vol_info_t *o) {
  memset(o, 0, sizeof(*o));
  memcpy(o->label, v->label, sizeof(o->label));
  o->total_bytes = v->total_bytes;
  o->cluster_size = v->clus;
  o->record_size = v->recsz;
  o->sector_size = v->align;
  o->serial = v->serial;
  o->dirty = v->dirty;
}

int ntfs_vol_probe(ntfs_vol_t *v) {
  uint8_t sec[MAX_ALIGN];
  int rc = dev_read(v, 0, sec, 512);
  if (rc) return rc;
  return ntfs_boot_serial(sec, 512) == v->serial ? 0 : -ENODEV;
}

static int load_upcase(ntfs_vol_t *v) {
  uint8_t *rec = malloc(v->recsz);
  if (!rec) return -ENOMEM;
  stream_t st;
  int rc = mft_read(v, 10, rec);
  if (rc == 0) rc = load_stream(v, rec, 10, ATTR_DATA, NULL, &st);
  free(rec);
  if (rc) return rc;
  uint8_t *raw = NULL;
  uint64_t n = 0;
  rc = stream_slurp(v, &st, 256 * 1024, &raw, &n);
  stream_free(&st);
  if (rc) return rc;
  if (n < 65536 * 2) { free(raw); return -NTFS_ERR_CORRUPT; }
  uint16_t *t = malloc(65536 * sizeof(uint16_t));
  if (!t) { free(raw); return -ENOMEM; }
  for (size_t i = 0; i < 65536; i++) t[i] = rd16(raw + i * 2);
  free(raw);
  v->upcase = t;
  return 0;
}

static void load_label_and_flags(ntfs_vol_t *v) {
  uint8_t *rec = malloc(v->recsz);
  if (!rec) return;
  if (mft_read(v, 3, rec) == 0) {
    uint32_t off = 0;
    attr_t a;
    while (attr_next(rec, v->recsz, &off, &a) > 0) {
      if (a.type == ATTR_VOL_NAME && !a.nonres) {
        uint32_t vlen = rd32(a.p + 0x10);
        uint32_t voff = rd16(a.p + 0x14);
        ntfs_utf16_to_utf8(a.p + voff, vlen / 2, v->label, sizeof(v->label));
      } else if (a.type == ATTR_VOL_INFO && !a.nonres &&
                 rd32(a.p + 0x10) >= 12) {
        uint32_t voff = rd16(a.p + 0x14);
        v->dirty = (rd16(a.p + voff + 10) & 0x0001) != 0;
      }
    }
  }
  free(rec);
}

/* Actual byte capacity of the source.  Image files answer with st_size; raw
 * disks answer with DIOCGMEDIASIZE (FreeBSD) or SEEK_END.  A cloned filesystem
 * can still advertise the old, larger size in its boot sector, so this value
 * must cap every read and the reported total. */
static uint64_t source_capacity(int fd) {
  struct stat st;
  if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0)
    return (uint64_t)st.st_size;
  off_t media = 0;
  if (ioctl(fd, DIOCGMEDIASIZE, &media) == 0 && media > 0)
    return (uint64_t)media;
  off_t end = lseek(fd, 0, SEEK_END);
  if (end > 0) {
    (void)lseek(fd, 0, SEEK_SET);
    return (uint64_t)end;
  }
  return 0;
}

int ntfs_vol_open_fd(int fd, int own_fd, uint64_t base_off, uint64_t limit,
                     ntfs_vol_t **out) {
  *out = NULL;
  ntfs_vol_t *v = calloc(1, sizeof(*v));
  if (!v) return -ENOMEM;
  pthread_mutex_init(&v->wmtx, NULL);
  v->fd = fd;
  v->own_fd = 0;                    /* only set once we can no longer fail */
  v->base_off = base_off;
  uint64_t capacity = source_capacity(fd);
  if (capacity > base_off) {
    uint64_t available = capacity - base_off;
    if (limit == 0 || limit > available) limit = available;
  }
  v->limit = limit;
  v->align = ntfs_detect_sector_size(fd);
  if (base_off % v->align) { ntfs_vol_close(v); return -EINVAL; }

  uint8_t boot[MAX_ALIGN];
  int rc = dev_read(v, 0, boot, 512);
  if (rc) { ntfs_vol_close(v); return rc; }
  v->serial = ntfs_boot_serial(boot, 512);
  if (!v->serial) { ntfs_vol_close(v); return -EINVAL; }

  uint32_t bps = rd16(boot + 0x0B);
  uint32_t spc = boot[0x0D];
  if (bps < 512 || bps > 4096 || (bps & (bps - 1))) { ntfs_vol_close(v); return -EINVAL; }
  if (spc == 0) { ntfs_vol_close(v); return -EINVAL; }
  if (spc > 0x80) {                 /* 0x80 itself is a literal 128 sectors */
    unsigned sh = 256u - spc;
    if (sh > 12) { ntfs_vol_close(v); return -EINVAL; }
    spc = 1u << sh;
  } else if (spc & (spc - 1)) {
    ntfs_vol_close(v);
    return -EINVAL;
  }
  v->bps = bps;
  v->clus = bps * spc;
  if (v->clus > (2u << 20)) { ntfs_vol_close(v); return -EINVAL; }

  uint64_t sectors = rd64(boot + 0x28);
  v->total_bytes = sectors * bps;
  if (limit && (v->total_bytes == 0 || v->total_bytes > limit))
    v->total_bytes = limit;
  if (v->total_bytes < (uint64_t)v->clus * 16) { ntfs_vol_close(v); return -EINVAL; }
  v->total_clus = v->total_bytes / v->clus;
  if (!v->limit) v->limit = v->total_bytes;

  int8_t rawrec = (int8_t)boot[0x40];
  if (rawrec > 0) v->recsz = (uint32_t)rawrec * v->clus;
  else if (rawrec < -16 || rawrec == 0) { ntfs_vol_close(v); return -EINVAL; }
  else v->recsz = 1u << (unsigned)(-rawrec);
  if (v->recsz < 512 || v->recsz > 65536 || (v->recsz & 511)) {
    ntfs_vol_close(v);
    return -EINVAL;
  }

  uint64_t mft_lcn = rd64(boot + 0x30);
  if (mft_lcn >= v->total_clus) { ntfs_vol_close(v); return -EINVAL; }

  /* $MFT record 0: read directly, then learn the real MFT layout. */
  uint8_t *rec0 = malloc(v->recsz);
  if (!rec0) { ntfs_vol_close(v); return -ENOMEM; }
  rc = dev_read(v, mft_lcn * v->clus, rec0, v->recsz);
  if (rc == 0 && memcmp(rec0, "FILE", 4) != 0) rc = -EINVAL;
  if (rc == 0) rc = apply_fixups(rec0, v->recsz);
  if (rc == 0) rc = mft_check_record(rec0, v->recsz);
  if (rc) { free(rec0); ntfs_vol_close(v); return rc < 0 ? rc : -EINVAL; }

  stream_t st;
  memset(&st, 0, sizeof(st));
  rc = collect_from_rec(v, rec0, ATTR_DATA, NULL, &st);
  if (rc == 0 && (!st.found || st.resident)) rc = -EINVAL;
  if (rc == 0) rc = rl_finalize(&st.rl);
  if (rc == 0 && !st.have_hdr) rc = -EINVAL;
  if (rc) { stream_free(&st); free(rec0); ntfs_vol_close(v); return rc; }

  v->mft = st.rl;                      /* partial map: base record only */
  v->mft_size = st.data_size;
  memset(&st.rl, 0, sizeof(st.rl));
  stream_free(&st);

  /* If $MFT has an attribute list, extension records may add more runs. */
  {
    stream_t full;
    rc = load_stream(v, rec0, 0, ATTR_DATA, NULL, &full);
    if (rc == 0) {
      if (full.resident) {
        stream_free(&full);
        rc = -EINVAL;
      } else {
        rl_free(&v->mft);
        v->mft = full.rl;
        v->mft_size = full.data_size;
        memset(&full.rl, 0, sizeof(full.rl));
        stream_free(&full);
      }
    }
  }
  free(rec0);
  if (rc) { ntfs_vol_close(v); return rc < 0 ? rc : -EINVAL; }
  if (v->mft_size < (uint64_t)v->recsz * 16) {
    ntfs_vol_close(v);
    return -EINVAL;
  }

  /* The root directory must be readable, otherwise this is not usable. */
  uint8_t *root = malloc(v->recsz);
  if (!root) { ntfs_vol_close(v); return -ENOMEM; }
  rc = mft_read(v, NTFS_ROOT_REC, root);
  free(root);
  if (rc) { ntfs_vol_close(v); return rc; }

  if (load_upcase(v) != 0) { free(v->upcase); v->upcase = NULL; }
  load_label_and_flags(v);
  v->own_fd = own_fd;
  *out = v;
  return 0;
}

/* ── directory walking ──────────────────────────────────────────────────── */

typedef int (*raw_cb)(void *ctx, const uint8_t *entry, const uint8_t *key,
                      unsigned name_units);

static int walk_entries(const uint8_t *e, const uint8_t *end, raw_cb cb,
                        void *ctx) {
  while (e + 0x10 <= end) {
    uint32_t elen = rd16(e + 8);
    uint32_t klen = rd16(e + 10);
    uint32_t flags = rd16(e + 12);
    if (elen < 0x10 || (elen & 7) || e + elen > end) return -NTFS_ERR_CORRUPT;
    if (flags & 2) break;                         /* end marker */
    if (klen >= 0x42 && 0x10 + klen <= elen) {
      const uint8_t *key = e + 0x10;
      unsigned nl = key[0x40];
      if (0x42 + nl * 2u <= klen && nl > 0) {
        int rc = cb(ctx, e, key, nl);
        if (rc) return rc;
      }
    }
    e += elen;
  }
  return 0;
}

static int bit_set(const uint8_t *bm, uint64_t nbytes, uint64_t bit) {
  if (!bm) return 1;
  if ((bit >> 3) >= nbytes) return 0;
  return (bm[bit >> 3] >> (bit & 7)) & 1;
}

/* Calls cb for each FILE_NAME index entry of a directory.  Returns 0 when the
 * whole index was walked, the callback's non-zero value if it stopped, or a
 * negative errno. */
static int dir_walk(ntfs_vol_t *v, uint64_t dir_rec, raw_cb cb, void *ctx) {
  uint8_t *rec = malloc(v->recsz);
  if (!rec) return -ENOMEM;
  int rc = mft_read(v, dir_rec, rec);
  if (rc) { free(rec); return rc; }
  if (rd64(rec + 0x20) & 0xFFFFFFFFFFFFULL) { free(rec); return -EINVAL; }
  if (!(rd16(rec + 0x16) & 0x0002)) { free(rec); return -ENOTDIR; }

  /* $INDEX_ROOT (resident, named $I30) */
  const uint8_t *iroot = NULL;
  uint32_t iroot_len = 0;
  {
    uint32_t off = 0;
    attr_t a;
    while ((rc = attr_next(rec, v->recsz, &off, &a)) > 0) {
      if (a.type == ATTR_INDEX_ROOT && !a.nonres &&
          name_is(a.p + a.nameoff, a.namelen, "$I30")) {
        iroot = a.p + rd16(a.p + 0x14);
        iroot_len = rd32(a.p + 0x10);
        break;
      }
    }
  }
  if (rc < 0) { free(rec); return rc; }
  if (!iroot || iroot_len < 0x20) { free(rec); return -NTFS_ERR_CORRUPT; }

  uint32_t block_sz = rd32(iroot + 8);
  uint32_t eoff = rd32(iroot + 0x10);
  uint32_t etot = rd32(iroot + 0x14);
  int large = iroot[0x1C] & 1;
  if (eoff < 0x10 || etot < eoff || (uint64_t)0x10 + etot > iroot_len) {
    free(rec);
    return -NTFS_ERR_CORRUPT;
  }
  rc = walk_entries(iroot + 0x10 + eoff, iroot + 0x10 + etot, cb, ctx);
  if (rc || !large) { free(rec); return rc; }

  if (block_sz < 512 || block_sz > (1u << 20) || (block_sz & (block_sz - 1))) {
    free(rec);
    return -NTFS_ERR_CORRUPT;
  }

  stream_t alloc, bitmap;
  rc = load_stream(v, rec, dir_rec, ATTR_INDEX_ALLOC, "$I30", &alloc);
  if (rc == -ENOENT) rc = 0;               /* large flag but no allocation */
  if (rc) { free(rec); return rc; }
  if (!alloc.found) { free(rec); return 0; }
  if (alloc.resident) { stream_free(&alloc); free(rec); return -NTFS_ERR_CORRUPT; }

  uint8_t *bm = NULL;
  uint64_t bm_len = 0;
  rc = load_stream(v, rec, dir_rec, ATTR_BITMAP, "$I30", &bitmap);
  if (rc == 0) {
    rc = stream_slurp(v, &bitmap, MAX_BITMAP_SIZE, &bm, &bm_len);
    stream_free(&bitmap);
  } else if (rc == -ENOENT) {
    rc = 0;                                 /* no bitmap: treat all as used */
  }
  free(rec);
  if (rc) { stream_free(&alloc); return rc; }

  uint64_t nblocks = alloc.data_size / block_sz;
  size_t batch = (size_t)((256u * 1024u) / block_sz);
  if (batch == 0) batch = 1;
  uint8_t *buf = malloc((size_t)batch * block_sz);
  if (!buf) { free(bm); stream_free(&alloc); return -ENOMEM; }

  uint64_t i = 0;
  while (i < nblocks && rc == 0) {
    if (!bit_set(bm, bm_len, i)) { i++; continue; }
    uint64_t j = i;
    while (j < nblocks && j - i < batch && bit_set(bm, bm_len, j)) j++;
    rc = rl_read(v, &alloc.rl, i * block_sz, buf, (size_t)(j - i) * block_sz);
    if (rc) break;
    for (uint64_t b = i; b < j && rc == 0; b++) {
      uint8_t *blk = buf + (size_t)(b - i) * block_sz;
      if (memcmp(blk, "INDX", 4) != 0) continue;     /* never written */
      if (apply_fixups(blk, block_sz) != 0) continue; /* damaged block */
      uint32_t beoff = rd32(blk + 0x18);
      uint32_t betot = rd32(blk + 0x1C);
      if (beoff < 0x10 || betot < beoff || (uint64_t)0x18 + betot > block_sz)
        continue;
      rc = walk_entries(blk + 0x18 + beoff, blk + 0x18 + betot, cb, ctx);
    }
    i = j;
  }
  free(buf);
  free(bm);
  stream_free(&alloc);
  return rc;
}

/* ── public: directory listing ──────────────────────────────────────────── */

typedef struct {
  ntfs_dir_cb  cb;
  void        *ctx;
  ntfs_dirent_t *ent;
} foreach_ctx_t;

static void fill_dirent(ntfs_dirent_t *e, const uint8_t *entry,
                        const uint8_t *key, unsigned nl) {
  e->rec = rd64(entry) & 0xFFFFFFFFFFFFULL;
  e->size = rd64(key + 0x30);
  uint64_t ft = rd64(key + 0x10);
  e->mtime = ft > 116444736000000000ULL
                 ? (int64_t)(ft / 10000000ULL) - 11644473600LL : 0;
  e->attrs = rd32(key + 0x38);
  e->is_dir = (e->attrs & NTFS_ATTR_DIRECTORY) != 0;
  ntfs_utf16_to_utf8(key + 0x42, nl, e->name, sizeof(e->name));
}

static int foreach_raw(void *vctx, const uint8_t *entry, const uint8_t *key,
                       unsigned nl) {
  foreach_ctx_t *c = vctx;
  uint8_t nspace = key[0x41];
  uint64_t rec = rd64(entry) & 0xFFFFFFFFFFFFULL;
  if (nspace == 2) return 0;               /* DOS 8.3 duplicate */
  if (rec < 16) return 0;                  /* $MFT, $Bitmap ... */
  fill_dirent(c->ent, entry, key, nl);
  const char *n = c->ent->name;
  if (!n[0] || !strcmp(n, ".") || !strcmp(n, "..") || strchr(n, '/'))
    return 0;
  return c->cb(c->ctx, c->ent);
}

int ntfs_dir_foreach(ntfs_vol_t *v, uint64_t dir_rec, ntfs_dir_cb cb,
                     void *ctx) {
  ntfs_dirent_t *ent = malloc(sizeof(*ent));
  if (!ent) return -ENOMEM;
  foreach_ctx_t c = { cb, ctx, ent };
  int rc = dir_walk(v, dir_rec, foreach_raw, &c);
  free(ent);
  return rc;
}

/* ── public: lookup / path resolution ───────────────────────────────────── */

typedef struct {
  ntfs_vol_t *v;
  const uint16_t *want;
  unsigned want_n;
  ntfs_dirent_t *out;
  int found;
  int exact;
} lookup_ctx_t;

static int lookup_raw(void *vctx, const uint8_t *entry, const uint8_t *key,
                      unsigned nl) {
  lookup_ctx_t *c = vctx;
  if (key[0x41] == 2) return 0;
  uint64_t rec = rd64(entry) & 0xFFFFFFFFFFFFULL;
  if (rec < 16) return 0;
  if (!names_equal(c->v, key + 0x42, nl, c->want, c->want_n, 0)) return 0;
  int exact = names_equal(c->v, key + 0x42, nl, c->want, c->want_n, 1);
  if (c->found && (c->exact || !exact)) return 0;   /* keep the better one */
  fill_dirent(c->out, entry, key, nl);
  c->found = 1;
  c->exact = exact;
  return exact ? 1 : 0;                              /* exact: stop early */
}

int ntfs_dir_lookup(ntfs_vol_t *v, uint64_t dir_rec, const char *name,
                    ntfs_dirent_t *out) {
  uint16_t w[512];
  int n = ntfs_utf8_to_utf16(name, w, 512);
  if (n <= 0 || n > 255) return -ENOENT;
  lookup_ctx_t c = { v, w, (unsigned)n, out, 0, 0 };
  int rc = dir_walk(v, dir_rec, lookup_raw, &c);
  if (rc < 0) return rc;
  return c.found ? 0 : -ENOENT;
}

int ntfs_resolve(ntfs_vol_t *v, const char *path, ntfs_dirent_t *out) {
  memset(out, 0, sizeof(*out));
  strcpy(out->name, "/");
  out->rec = NTFS_ROOT_REC;
  out->is_dir = 1;
  out->attrs = NTFS_ATTR_DIRECTORY;

  if (!path) return 0;
  char comp[NTFS_NAME_MAX_UTF8];
  int depth = 0;
  const char *p = path;
  while (*p) {
    while (*p == '/') p++;
    if (!*p) break;
    size_t n = 0;
    while (p[n] && p[n] != '/') n++;
    if (n >= sizeof(comp)) return -ENAMETOOLONG;
    memcpy(comp, p, n);
    comp[n] = '\0';
    p += n;
    if (!strcmp(comp, ".")) continue;
    if (!strcmp(comp, "..")) return -EINVAL;
    if (++depth > NTFS_PATH_MAX_DEPTH) return -ENAMETOOLONG;
    if (!out->is_dir) return -ENOTDIR;
    ntfs_dirent_t next;
    int rc = ntfs_dir_lookup(v, out->rec, comp, &next);
    if (rc) return rc;
    *out = next;
  }
  return 0;
}

/* ── public: files ──────────────────────────────────────────────────────── */

int ntfs_file_open(ntfs_vol_t *v, uint64_t rec, ntfs_file_t **out) {
  *out = NULL;
  uint8_t *buf = malloc(v->recsz);
  if (!buf) return -ENOMEM;
  int rc = mft_read(v, rec, buf);
  if (rc) { free(buf); return rc; }
  if (rd64(buf + 0x20) & 0xFFFFFFFFFFFFULL) { free(buf); return -EINVAL; }
  if (rd16(buf + 0x16) & 0x0002) { free(buf); return -EISDIR; }

  stream_t st;
  rc = load_stream(v, buf, rec, ATTR_DATA, NULL, &st);
  free(buf);
  if (rc) return rc;
  if (st.flags & (0x0001 | 0x4000 | 0x00FF)) {      /* compressed / encrypted */
    stream_free(&st);
    return -ENOTSUP;
  }
  ntfs_file_t *f = calloc(1, sizeof(*f));
  if (!f) { stream_free(&st); return -ENOMEM; }
  f->v = v;
  f->resident = st.resident;
  f->rdata = st.rdata;
  f->rl = st.rl;
  f->size = st.resident ? st.rlen : st.data_size;
  f->init = st.resident ? st.rlen : st.init_size;
  if (f->init > f->size) f->init = f->size;
  st.rdata = NULL;
  memset(&st.rl, 0, sizeof(st.rl));
  stream_free(&st);
  *out = f;
  return 0;
}

void ntfs_file_close(ntfs_file_t *f) {
  if (!f) return;
  free(f->rdata);
  rl_free(&f->rl);
  free(f);
}

uint64_t ntfs_file_size(const ntfs_file_t *f) { return f->size; }

size_t ntfs_file_run_count(const ntfs_file_t *f) { return f->rl.n; }

int64_t ntfs_file_read(ntfs_file_t *f, uint64_t off, void *buf, size_t len) {
  if (off >= f->size || len == 0) return 0;
  uint64_t n = f->size - off;
  if (n > len) n = len;
  uint8_t *p = buf;
  if (f->resident) {
    memcpy(p, f->rdata + off, (size_t)n);
    return (int64_t)n;
  }
  uint64_t real = 0;
  if (off < f->init) {
    real = f->init - off;
    if (real > n) real = n;
    int rc = rl_read(f->v, &f->rl, off, p, (size_t)real);
    if (rc) return rc;
  }
  if (real < n) memset(p + real, 0, (size_t)(n - real));  /* beyond init size */
  return (int64_t)n;
}

/* ── partition tables ───────────────────────────────────────────────────── */

static int part_read(int fd, uint32_t ss, uint64_t off, void *dst, size_t len) {
  uint8_t tmp[MAX_ALIGN];
  uint8_t *p = dst;
  while (len) {
    uint64_t blk = off - off % ss;
    int rc = pread_full(fd, tmp, ss, blk);
    if (rc) return rc;
    size_t in = (size_t)(off - blk);
    size_t n = ss - in;
    if (n > len) n = len;
    memcpy(p, tmp + in, n);
    p += n; off += n; len -= n;
  }
  return 0;
}

static int part_add(ntfs_part_t *out, int n, int max, uint64_t start,
                    uint64_t len) {
  if (n >= max || len == 0) return n;
  out[n].start = start;
  out[n].length = len;
  return n + 1;
}

int ntfs_list_partitions(int fd, uint32_t ss, ntfs_part_t *out, int max) {
  uint8_t mbr[512];
  int n = 0;
  if (ss < 512 || ss > MAX_ALIGN || (ss & (ss - 1))) return -EINVAL;
  int rc = part_read(fd, ss, 0, mbr, 512);
  if (rc) return rc;
  if (mbr[510] != 0x55 || mbr[511] != 0xAA) return 0;

  int gpt = 0;
  for (int i = 0; i < 4; i++)
    if (mbr[446 + i * 16 + 4] == 0xEE) gpt = 1;

  if (!gpt) {
    for (int i = 0; i < 4; i++) {
      const uint8_t *e = mbr + 446 + i * 16;
      uint8_t type = e[4];
      uint64_t lba = rd32(e + 8), cnt = rd32(e + 12);
      if (type == 0x07 || type == 0x27 || type == 0x17) {
        n = part_add(out, n, max, lba * ss, cnt * ss);
      } else if (type == 0x05 || type == 0x0F || type == 0x85) {
        /* extended partition: follow the EBR chain */
        uint64_t ext0 = lba, cur = lba;
        for (int hop = 0; hop < 32; hop++) {
          uint8_t ebr[512];
          if (part_read(fd, ss, cur * ss, ebr, 512) != 0) break;
          if (ebr[510] != 0x55 || ebr[511] != 0xAA) break;
          const uint8_t *l = ebr + 446;
          uint8_t lt = l[4];
          if (lt == 0x07 || lt == 0x27 || lt == 0x17)
            n = part_add(out, n, max, (cur + rd32(l + 8)) * ss,
                         (uint64_t)rd32(l + 12) * ss);
          const uint8_t *nx = ebr + 446 + 16;
          uint32_t nrel = rd32(nx + 8);
          if ((nx[4] != 0x05 && nx[4] != 0x0F && nx[4] != 0x85) || !nrel) break;
          cur = ext0 + nrel;
        }
      }
    }
    return n;
  }

  uint8_t hdr[512];
  rc = part_read(fd, ss, ss, hdr, 512);
  if (rc) return rc;
  if (memcmp(hdr, "EFI PART", 8) != 0) return 0;
  uint64_t ent_lba = rd64(hdr + 0x48);
  uint32_t ent_cnt = rd32(hdr + 0x50);
  uint32_t ent_sz = rd32(hdr + 0x54);
  if (ent_sz < 128 || ent_sz > 4096 || ent_cnt == 0 || ent_cnt > 256) return 0;
  static const uint8_t basic[16] = {0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33,
                                    0x44, 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26,
                                    0x99, 0xC7};
  uint8_t *ents = malloc((size_t)ent_cnt * ent_sz);
  if (!ents) return -ENOMEM;
  rc = part_read(fd, ss, ent_lba * ss, ents, (size_t)ent_cnt * ent_sz);
  if (rc == 0) {
    for (uint32_t i = 0; i < ent_cnt; i++) {
      const uint8_t *e = ents + (size_t)i * ent_sz;
      if (memcmp(e, basic, 16) != 0) continue;
      uint64_t first = rd64(e + 0x20), last = rd64(e + 0x28);
      if (last < first) continue;
      n = part_add(out, n, max, first * ss, (last - first + 1) * ss);
    }
  }
  free(ents);
  return rc ? rc : n;
}

/* ── write support ──────────────────────────────────────────────────────── */

static int pwrite_full(int fd, const void *src, size_t len, uint64_t off) {
  const uint8_t *p = src;
  while (len) {
    ssize_t w = pwrite(fd, p, len, (off_t)off);
    if (w < 0) {
      if (errno == EINTR) continue;
      return errno ? -errno : -EIO;
    }
    if (w == 0) return -EIO;
    p += w;
    off += (uint64_t)w;
    len -= (size_t)w;
  }
  return 0;
}

static int dev_write(const ntfs_vol_t *v, uint64_t off, const void *src,
                     size_t len) {
  const uint8_t *p = src;
  uint8_t bounce[MAX_ALIGN];
  const uint64_t A = v->align;

  if (len == 0) return 0;
  if (off + len < off) return -EIO;
  if (v->limit && off + len > v->limit) return -EIO;
  uint64_t abs = v->base_off + off;

  while (len) {
    if ((abs & (A - 1)) == 0 && len >= A) {
      size_t n = len & ~(size_t)(A - 1);
      if (n > MAX_IO_CHUNK) n = MAX_IO_CHUNK;
      ssize_t w = pwrite(v->fd, p, n, (off_t)abs);
      if (w < 0) {
        if (errno == EINTR) continue;
        return errno ? -errno : -EIO;
      }
      if (w == 0) return -EIO;
      p += w;
      abs += (uint64_t)w;
      len -= (size_t)w;
    } else {
      uint64_t blk = abs & ~(A - 1);
      size_t inoff = (size_t)(abs - blk);
      int rc = pread_full(v->fd, bounce, (size_t)A, blk);
      if (rc) return rc;
      size_t n = (size_t)A - inoff;
      if (n > len) n = len;
      memcpy(bounce + inoff, p, n);
      rc = pwrite_full(v->fd, bounce, (size_t)A, blk);
      if (rc) return rc;
      p += n;
      abs += n;
      len -= n;
    }
  }
  return 0;
}

static int rl_write(const ntfs_vol_t *v, const runlist_t *rl, uint64_t off,
                    const void *src, size_t len) {
  const uint8_t *p = src;
  const uint64_t clus = v->clus;
  while (len) {
    uint64_t vcn = off / clus;
    ssize_t idx = rl_find(rl, vcn);
    if (idx < 0) return -NTFS_ERR_CORRUPT;
    const run_t *r = &rl->r[idx];
    if (r->lcn == LCN_SPARSE) return -ENOTSUP;
    uint64_t run_end = (r->vcn + r->len) * clus;
    uint64_t take = run_end - off;
    if (take > len) take = len;
    uint64_t dev_off = (r->lcn + (vcn - r->vcn)) * clus + (off % clus);
    int rc = dev_write(v, dev_off, p, (size_t)take);
    if (rc) return rc;
    p += take;
    off += take;
    len -= (size_t)take;
  }
  return 0;
}

static int encode_fixups(uint8_t *buf, size_t size) {
  uint16_t usa_off = rd16(buf + 4);
  uint16_t usa_cnt = rd16(buf + 6);
  if (usa_cnt < 2 || usa_off < 8 || (size_t)usa_off + (size_t)usa_cnt * 2 > size)
    return -NTFS_ERR_CORRUPT;
  size_t stride = size / (size_t)(usa_cnt - 1);
  if (stride < 512 || stride * (size_t)(usa_cnt - 1) != size ||
      (stride & (stride - 1)) != 0)
    return -NTFS_ERR_CORRUPT;
  uint16_t usn = (uint16_t)(rd16(buf + usa_off) + 1);
  if (usn == 0 || usn == 0xFFFF) usn = 1;
  wr16(buf + usa_off, usn);
  for (uint16_t k = 1; k < usa_cnt; k++) {
    size_t pos = (size_t)k * stride - 2;
    buf[usa_off + k * 2]     = buf[pos];
    buf[usa_off + k * 2 + 1] = buf[pos + 1];
    wr16(buf + pos, usn);
  }
  return 0;
}

/* Reads an MFT record without requiring the in-use bit. */
static int mft_read_any(const ntfs_vol_t *v, uint64_t recno, uint8_t *buf) {
  if (recno >= (1ULL << 48)) return -ENOENT;
  uint64_t off = recno * v->recsz;
  if (off + v->recsz > v->mft_size) return -ENOENT;
  int rc = rl_read(v, &v->mft, off, buf, v->recsz);
  if (rc) return rc;
  if (memcmp(buf, "FILE", 4) == 0) {
    rc = apply_fixups(buf, v->recsz);
    if (rc) return rc;
  }
  return 0;
}

static int mft_write(const ntfs_vol_t *v, uint64_t recno, const uint8_t *rec) {
  uint64_t off = recno * v->recsz;
  if (off + v->recsz > v->mft_size) return -ENOSPC;
  int rc = mft_check_record(rec, v->recsz);
  if (rc) return rc;
  uint8_t *tmp = malloc(v->recsz);
  if (!tmp) return -ENOMEM;
  memcpy(tmp, rec, v->recsz);
  rc = encode_fixups(tmp, v->recsz);
  if (rc == 0) rc = rl_write(v, &v->mft, off, tmp, v->recsz);
  if (rc == 0 && recno < 4 && v->recsz <= v->clus) {
    uint8_t *r1 = malloc(v->recsz);
    if (r1) {
      stream_t m1;
      if (mft_read(v, 1, r1) == 0 &&
          load_stream(v, r1, 1, ATTR_DATA, NULL, &m1) == 0) {
        if (!m1.resident && off + v->recsz <= m1.data_size)
          (void)rl_write(v, &m1.rl, off, tmp, v->recsz);
        stream_free(&m1);
      }
      free(r1);
    }
  }
  free(tmp);
  return rc;
}

static uint64_t now_ntfs_time(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_REALTIME, &ts) != 0 || ts.tv_sec < 946684800) {
    return 133485408000000000ULL; /* 2024-01-01 fallback */
  }
  return ((uint64_t)ts.tv_sec + 11644473600ULL) * 10000000ULL +
         (uint64_t)(ts.tv_nsec / 100);
}

static unsigned signed_le_bytes(int64_t val) {
  unsigned n = 1;
  while (n < 8) {
    int64_t lo = -(1LL << (n * 8 - 1));
    int64_t hi = (1LL << (n * 8 - 1)) - 1;
    if (val >= lo && val <= hi) break;
    n++;
  }
  return n;
}

static unsigned unsigned_le_bytes(uint64_t val) {
  unsigned n = 1;
  while (n < 8 && (val >> (n * 8)) != 0) n++;
  return n;
}

/* Encodes a gap-free runlist starting at VCN 0 into `out` (capacity `cap`).
 * Returns encoded byte length (including trailing 0x00) or negative errno. */
static int encode_runs(const runlist_t *rl, uint8_t *out, size_t cap) {
  size_t pos = 0;
  int64_t prev_lcn = 0;
  uint64_t expect_vcn = 0;
  for (size_t i = 0; i < rl->n; i++) {
    const run_t *r = &rl->r[i];
    if (r->vcn != expect_vcn || r->len == 0) return -EINVAL;
    expect_vcn += r->len;
    unsigned lsz = unsigned_le_bytes(r->len);
    if (r->lcn == LCN_SPARSE) {
      if (pos + 1 + lsz + 1 > cap) return -ENOSPC;
      out[pos++] = (uint8_t)lsz;
      for (unsigned b = 0; b < lsz; b++)
        out[pos++] = (uint8_t)((r->len >> (8 * b)) & 0xFF);
    } else {
      int64_t delta = (int64_t)r->lcn - prev_lcn;
      unsigned osz = signed_le_bytes(delta);
      if (pos + 1 + lsz + osz + 1 > cap) return -ENOSPC;
      out[pos++] = (uint8_t)(lsz | (osz << 4));
      for (unsigned b = 0; b < lsz; b++)
        out[pos++] = (uint8_t)((r->len >> (8 * b)) & 0xFF);
      uint64_t u = (uint64_t)delta;
      for (unsigned b = 0; b < osz; b++)
        out[pos++] = (uint8_t)((u >> (8 * b)) & 0xFF);
      prev_lcn = (int64_t)r->lcn;
    }
  }
  if (pos + 1 > cap) return -ENOSPC;
  out[pos++] = 0x00;
  return (int)pos;
}

static int rec_find_attr(const uint8_t *rec, uint32_t recsz, uint32_t type,
                         const char *name, uint32_t *off_out, attr_t *a_out) {
  uint32_t off = 0;
  attr_t a;
  int rc;
  while ((rc = attr_next(rec, recsz, &off, &a)) > 0) {
    if (attr_matches(&a, type, name)) {
      if (off_out) *off_out = (uint32_t)(a.p - rec);
      if (a_out) *a_out = a;
      return 0;
    }
  }
  return rc < 0 ? rc : -ENOENT;
}

/* Replaces attribute at `attr_off` (old length `old_len`) with `new_attr`
 * (`new_len`, must be 8-byte aligned). */
static int rec_replace_attr(uint8_t *rec, uint32_t recsz, uint32_t attr_off,
                            uint32_t old_len, const uint8_t *new_attr,
                            uint32_t new_len) {
  if ((new_len & 7) || new_len < 0x18) return -EINVAL;
  uint32_t used = rd32(rec + 0x18);
  if (used > recsz || attr_off + old_len > used) return -NTFS_ERR_CORRUPT;
  int64_t diff = (int64_t)new_len - (int64_t)old_len;
  if ((int64_t)used + diff > (int64_t)recsz) return -ENOSPC;
  uint32_t tail_off = attr_off + old_len;
  uint32_t tail_len = used - tail_off;
  memmove(rec + (int64_t)tail_off + diff, rec + tail_off, tail_len);
  memcpy(rec + attr_off, new_attr, new_len);
  wr32(rec + 0x18, (uint32_t)((int64_t)used + diff));
  return 0;
}

/* Inserts `new_attr` (`new_len`) in ascending attribute-type order. */
static int rec_insert_attr(uint8_t *rec, uint32_t recsz,
                           const uint8_t *new_attr, uint32_t new_len) {
  if ((new_len & 7) || new_len < 0x18) return -EINVAL;
  uint32_t used = rd32(rec + 0x18);
  if (used + new_len > recsz) return -ENOSPC;
  uint32_t want_type = rd32(new_attr);
  uint32_t off = 0, ins_off = 0;
  attr_t a;
  int rc;
  while ((rc = attr_next(rec, recsz, &off, &a)) > 0) {
    if (a.type > want_type) {
      ins_off = (uint32_t)(a.p - rec);
      break;
    }
  }
  if (rc < 0) return rc;
  if (ins_off == 0) ins_off = off ? off : rd16(rec + 0x14);
  if (ins_off + 8 > used) return -NTFS_ERR_CORRUPT;
  uint16_t id = rd16(rec + 0x28);
  memmove(rec + ins_off + new_len, rec + ins_off, used - ins_off);
  memcpy(rec + ins_off, new_attr, new_len);
  wr16(rec + ins_off + 0x0E, id);
  wr16(rec + 0x28, (uint16_t)(id + 1));
  wr32(rec + 0x18, used + new_len);
  return 0;
}

static int rec_remove_attr(uint8_t *rec, uint32_t recsz, uint32_t attr_off,
                           uint32_t old_len) {
  uint32_t used = rd32(rec + 0x18);
  if (used > recsz || attr_off + old_len > used) return -NTFS_ERR_CORRUPT;
  memmove(rec + attr_off, rec + attr_off + old_len, used - (attr_off + old_len));
  wr32(rec + 0x18, used - old_len);
  return 0;
}

static int rec_set_resident_attr(uint8_t *rec, uint32_t recsz, uint32_t type,
                                 const char *name, const void *val,
                                 uint32_t vlen, uint16_t res_flags) {
  size_t nlen = name ? strlen(name) : 0;
  uint32_t voff = (uint32_t)((0x18 + nlen * 2 + 7) & ~7u);
  uint32_t alen = (voff + vlen + 7u) & ~7u;
  uint8_t *abuf = calloc(1, alen);
  if (!abuf) return -ENOMEM;

  uint32_t exist_off = 0;
  attr_t exist;
  int have = rec_find_attr(rec, recsz, type, name, &exist_off, &exist) == 0;
  uint16_t aid = have ? rd16(exist.p + 0x0E) : rd16(rec + 0x28);

  wr32(abuf + 0x00, type);
  wr32(abuf + 0x04, alen);
  abuf[0x08] = 0; /* resident */
  abuf[0x09] = (uint8_t)nlen;
  wr16(abuf + 0x0A, 0x18);
  wr16(abuf + 0x0C, 0);
  wr16(abuf + 0x0E, aid);
  wr32(abuf + 0x10, vlen);
  wr16(abuf + 0x14, (uint16_t)voff);
  wr16(abuf + 0x16, res_flags);
  for (size_t i = 0; i < nlen; i++)
    wr16(abuf + 0x18 + i * 2, (uint8_t)name[i]);
  if (vlen && val) memcpy(abuf + voff, val, vlen);

  int rc;
  if (have) {
    rc = rec_replace_attr(rec, recsz, exist_off, exist.len, abuf, alen);
  } else {
    rc = rec_insert_attr(rec, recsz, abuf, alen);
  }
  free(abuf);
  return rc;
}

static int rec_set_nonres_attr(uint8_t *rec, uint32_t recsz, uint32_t type,
                               const char *name, const runlist_t *rl,
                               uint64_t alloc_sz, uint64_t data_sz,
                               uint64_t init_sz) {
  size_t nlen = name ? strlen(name) : 0;
  uint32_t roff = (uint32_t)((0x40 + nlen * 2 + 7) & ~7u);
  uint8_t rbuf[4096];
  int rlen = encode_runs(rl, rbuf, sizeof(rbuf));
  if (rlen < 0) return rlen;
  uint32_t alen = (roff + (uint32_t)rlen + 7u) & ~7u;
  if (alen > recsz) return -ENOSPC;

  uint8_t *abuf = calloc(1, alen);
  if (!abuf) return -ENOMEM;

  uint32_t exist_off = 0;
  attr_t exist;
  int have = rec_find_attr(rec, recsz, type, name, &exist_off, &exist) == 0;
  uint16_t aid = have ? rd16(exist.p + 0x0E) : rd16(rec + 0x28);

  uint64_t total_clus = 0;
  for (size_t i = 0; i < rl->n; i++) total_clus += rl->r[i].len;
  uint64_t hi_vcn = total_clus ? total_clus - 1 : 0;

  wr32(abuf + 0x00, type);
  wr32(abuf + 0x04, alen);
  abuf[0x08] = 1; /* non-resident */
  abuf[0x09] = (uint8_t)nlen;
  wr16(abuf + 0x0A, 0x40);
  wr16(abuf + 0x0C, 0);
  wr16(abuf + 0x0E, aid);
  wr64(abuf + 0x10, 0);
  wr64(abuf + 0x18, hi_vcn);
  wr16(abuf + 0x20, (uint16_t)roff);
  wr16(abuf + 0x22, 0);
  wr32(abuf + 0x24, 0);
  wr64(abuf + 0x28, alloc_sz);
  wr64(abuf + 0x30, data_sz);
  wr64(abuf + 0x38, init_sz);
  for (size_t i = 0; i < nlen; i++)
    wr16(abuf + 0x40 + i * 2, (uint8_t)name[i]);
  memcpy(abuf + roff, rbuf, (size_t)rlen);

  int rc;
  if (have) {
    rc = rec_replace_attr(rec, recsz, exist_off, exist.len, abuf, alen);
  } else {
    rc = rec_insert_attr(rec, recsz, abuf, alen);
  }
  free(abuf);
  return rc;
}

/* ── $Bitmap cluster allocator ─────────────────────────────────────────── */

/*
 * Load $Bitmap once and keep it cached on the volume.  The previous code
 * re-read the whole map (tens of MiB on large disks) for every append chunk,
 * which dominated transfer time and caused the "slow / unreliable" copies.
 *
 * All helpers below require v->wmtx to be held.
 */
static int vol_bitmap_get(ntfs_vol_t *v) {
  if (v->volbm_loaded) return 0;

  uint8_t *rec6 = malloc(v->recsz);
  if (!rec6) return -ENOMEM;
  stream_t st;
  memset(&st, 0, sizeof(st));
  int rc = mft_read(v, 6, rec6);
  if (rc == 0) rc = load_stream(v, rec6, 6, ATTR_DATA, NULL, &st);
  free(rec6);
  if (rc) return rc;
  if (st.resident) { stream_free(&st); return -ENOTSUP; }

  uint8_t *bm = NULL;
  uint64_t len = 0;
  rc = stream_slurp(v, &st, MAX_BITMAP_SIZE, &bm, &len);
  if (rc) { stream_free(&st); return rc; }

  v->volbm = bm;
  v->volbm_len = len;
  v->volbm_rl = st.rl;              /* take ownership of the run list */
  memset(&st.rl, 0, sizeof(st.rl));
  stream_free(&st);
  v->volbm_loaded = 1;
  v->volbm_dirty_min = 1;
  v->volbm_dirty_max = 0;
  return 0;
}

static inline void vol_bitmap_touch(ntfs_vol_t *v, uint64_t lo, uint64_t hi) {
  if (lo < v->volbm_dirty_min) v->volbm_dirty_min = lo;
  if (hi > v->volbm_dirty_max) v->volbm_dirty_max = hi;
}

/* Write the dirty byte range of the cached bitmap back to disk. */
static int vol_bitmap_flush(ntfs_vol_t *v) {
  if (!v->volbm_loaded || v->volbm_dirty_min > v->volbm_dirty_max) return 0;
  uint64_t lo = v->volbm_dirty_min;
  uint64_t hi = v->volbm_dirty_max;
  v->volbm_dirty_min = 1;
  v->volbm_dirty_max = 0;
  return rl_write(v, &v->volbm_rl, lo, v->volbm + lo,
                  (size_t)(hi - lo + 1));
}

int64_t ntfs_vol_free_bytes(ntfs_vol_t *v) {
  if (!v) return -EINVAL;
  pthread_mutex_lock(&v->wmtx);
  int rc = vol_bitmap_get(v);
  if (rc) {
    pthread_mutex_unlock(&v->wmtx);
    return rc;
  }
  const uint8_t *bm = v->volbm;
  uint64_t bmlen = v->volbm_len;
  uint64_t free_clus = 0;
  uint64_t total = v->total_clus;
  uint64_t full_bytes = total >> 3;
  if (full_bytes > bmlen) full_bytes = bmlen;
  for (uint64_t i = 0; i < full_bytes; i++) {
    uint8_t b = bm[i];
    if (b == 0xFF) continue;
    if (b == 0x00) { free_clus += 8; continue; }
    for (unsigned bit = 0; bit < 8; bit++)
      if (!((b >> bit) & 1)) free_clus++;
  }
  for (uint64_t c = full_bytes << 3; c < total && (c >> 3) < bmlen; c++) {
    if (!((bm[c >> 3] >> (c & 7)) & 1)) free_clus++;
  }
  pthread_mutex_unlock(&v->wmtx);
  return (int64_t)(free_clus * v->clus);
}

/* Allocate `count` clusters and append them to `rl`; leaves the bitmap dirty
 * for the caller to flush.  On failure nothing is added to `rl` and every
 * cluster marked in this call is released again. */
static int alloc_clusters_cached(ntfs_vol_t *v, uint64_t count,
                                 uint64_t hint_lcn, uint64_t start_vcn,
                                 runlist_t *rl) {
  if (count == 0) return 0;
  int rc = vol_bitmap_get(v);
  if (rc) return rc;

  uint8_t *bm = v->volbm;
  uint64_t bmlen = v->volbm_len;
  uint64_t total = v->total_clus;
  if (total > bmlen * 8) total = bmlen * 8;

  runlist_t add = {0};
  int err = 0;
  uint64_t need = count;
  uint64_t vcn = start_vcn;
  uint64_t pos = (hint_lcn > 0 && hint_lcn < total) ? hint_lcn : 32;
  if (pos >= total) pos = 0;
  uint64_t min_byte = bmlen, max_byte = 0;

  for (int pass = 0; pass < 2 && need > 0 && !err; pass++) {
    uint64_t limit = (pass == 0) ? total : ((hint_lcn < total) ? hint_lcn : total);
    uint64_t cur = (pass == 0) ? pos : 0;
    while (cur < limit && need > 0) {
      while (cur < limit && (cur & 7) == 0 && bm[cur >> 3] == 0xFF)
        cur += 8;
      if (cur >= limit) break;
      if ((bm[cur >> 3] >> (cur & 7)) & 1) { cur++; continue; }
      uint64_t run_start = cur;
      uint64_t run_len = 0;
      while (cur < limit && run_len < need &&
             !((bm[cur >> 3] >> (cur & 7)) & 1)) {
        uint64_t bi = cur >> 3;
        bm[bi] |= (uint8_t)(1u << (cur & 7));
        if (bi < min_byte) min_byte = bi;
        if (bi > max_byte) max_byte = bi;
        cur++;
        run_len++;
      }
      if (add.n > 0) {
        run_t *prev = &add.r[add.n - 1];
        if (prev->lcn != LCN_SPARSE && prev->lcn + prev->len == run_start &&
            prev->vcn + prev->len == vcn) {
          prev->len += run_len;
          vcn += run_len;
          need -= run_len;
          continue;
        }
      }
      rc = rl_push(&add, vcn, run_start, run_len);
      if (rc) { err = rc; break; }
      vcn += run_len;
      need -= run_len;
    }
  }

  if (err || need > 0) {
    /* Roll back every bit set above. */
    for (size_t i = 0; i < add.n; i++) {
      const run_t *r = &add.r[i];
      for (uint64_t k = 0; k < r->len; k++) {
        uint64_t lcn = r->lcn + k;
        if ((lcn >> 3) < bmlen)
          bm[lcn >> 3] &= (uint8_t)~(1u << (lcn & 7));
      }
    }
    rl_free(&add);
    return err ? err : -ENOSPC;
  }

  /* Commit: merge with the caller's last run when physically contiguous. */
  for (size_t i = 0; i < add.n; i++) {
    run_t *r = &add.r[i];
    if (rl->n > 0) {
      run_t *prev = &rl->r[rl->n - 1];
      if (prev->lcn != LCN_SPARSE && prev->lcn + prev->len == r->lcn &&
          prev->vcn + prev->len == r->vcn) {
        prev->len += r->len;
        continue;
      }
    }
    rc = rl_push(rl, r->vcn, r->lcn, r->len);
    if (rc) {
      rl_free(&add);
      return rc;
    }
  }
  rl_free(&add);

  if (min_byte <= max_byte) vol_bitmap_touch(v, min_byte, max_byte);
  return 0;
}

static int alloc_clusters(ntfs_vol_t *v, uint64_t count, uint64_t hint_lcn,
                          uint64_t start_vcn, runlist_t *rl) {
  int rc = alloc_clusters_cached(v, count, hint_lcn, start_vcn, rl);
  if (rc) return rc;
  return vol_bitmap_flush(v);
}

static int free_runlist_clusters(ntfs_vol_t *v, const runlist_t *rl) {
  if (rl->n == 0) return 0;
  int rc = vol_bitmap_get(v);
  if (rc) return rc;

  uint8_t *bm = v->volbm;
  uint64_t bmlen = v->volbm_len;
  uint64_t min_byte = bmlen, max_byte = 0;
  for (size_t i = 0; i < rl->n; i++) {
    const run_t *r = &rl->r[i];
    if (r->lcn == LCN_SPARSE) continue;
    for (uint64_t k = 0; k < r->len; k++) {
      uint64_t lcn = r->lcn + k;
      uint64_t bi = lcn >> 3;
      if (bi >= bmlen) continue;
      bm[bi] &= (uint8_t)~(1u << (lcn & 7));
      if (bi < min_byte) min_byte = bi;
      if (bi > max_byte) max_byte = bi;
    }
  }
  if (min_byte <= max_byte) vol_bitmap_touch(v, min_byte, max_byte);
  return vol_bitmap_flush(v);
}

/* Shrink `rl` to `keep_clus` clusters and release the tail clusters. */
static int rl_trim(ntfs_vol_t *v, runlist_t *rl, uint64_t keep_clus) {
  runlist_t tail = {0};
  uint64_t vcn = 0;
  for (size_t i = 0; i < rl->n; i++) {
    run_t *r = &rl->r[i];
    uint64_t len = r->len;
    if (vcn >= keep_clus) {
      int rc = rl_push(&tail, vcn, r->lcn, len);
      if (rc) { rl_free(&tail); return rc; }
    } else if (vcn + len > keep_clus) {
      uint64_t extra = vcn + len - keep_clus;
      int rc = rl_push(&tail, keep_clus, r->lcn + (keep_clus - vcn), extra);
      if (rc) { rl_free(&tail); return rc; }
      r->len = len - extra;
    }
    vcn += len;
  }
  int rc = free_runlist_clusters(v, &tail);
  rl_free(&tail);
  if (rc) return rc;

  size_t n = 0;
  for (size_t i = 0; i < rl->n; i++) {
    if (rl->r[i].len == 0 || rl->r[i].vcn >= keep_clus) continue;
    rl->r[n++] = rl->r[i];
  }
  rl->n = n;
  return 0;
}

/* ── MFT record allocation ($MFT/$BITMAP) ───────────────────────────────── */

static int mft_alloc_record(ntfs_vol_t *v, uint64_t *rec_out,
                            uint16_t *seq_out) {
  uint8_t *rec0 = malloc(v->recsz);
  if (!rec0) return -ENOMEM;
  int rc = mft_read(v, 0, rec0);
  if (rc) { free(rec0); return rc; }

  stream_t bmst;
  rc = load_stream(v, rec0, 0, ATTR_BITMAP, NULL, &bmst);
  if (rc) { free(rec0); return rc; }
  uint8_t *bm = NULL;
  uint64_t bmlen = 0;
  rc = stream_slurp(v, &bmst, MAX_BITMAP_SIZE, &bm, &bmlen);
  if (rc) { stream_free(&bmst); free(rec0); return rc; }

  uint64_t mft_alloc_clus = 0;
  for (size_t i = 0; i < v->mft.n; i++) mft_alloc_clus += v->mft.r[i].len;
  uint64_t mft_alloc_bytes = mft_alloc_clus * v->clus;
  uint64_t max_recs = v->mft_size / v->recsz;
  uint64_t chosen = 0;
  for (uint64_t r = 16; r < max_recs && (r >> 3) < bmlen; r++) {
    if (!((bm[r >> 3] >> (r & 7)) & 1)) {
      if (r >= 24) {
        chosen = r;
        break;
      }
      /* Records 16..23 are reserved system metadata slots; mark them in use. */
      bm[r >> 3] |= (uint8_t)(1u << (r & 7));
    }
  }

  /* If the MFT table has no free slots, extend $MFT by 64 records. */
  if (chosen == 0) {
    uint32_t mft_data_off = 0, mft_bm_off = 0;
    attr_t mft_data_a, mft_bm_a;
    if (rec_find_attr(rec0, v->recsz, ATTR_ATTR_LIST, NULL, NULL, NULL) == 0 ||
        rec_find_attr(rec0, v->recsz, ATTR_DATA, NULL, &mft_data_off,
                      &mft_data_a) != 0 ||
        rec_find_attr(rec0, v->recsz, ATTR_BITMAP, NULL, &mft_bm_off,
                      &mft_bm_a) != 0) {
      free(bm);
      stream_free(&bmst);
      free(rec0);
      return -ENOSPC;
    }
    uint64_t add_bytes = (uint64_t)v->recsz * 64;
    if (add_bytes < v->clus) add_bytes = v->clus;
    uint64_t add_clus = (add_bytes + v->clus - 1) / v->clus;
    add_bytes = add_clus * v->clus;
    uint64_t add_recs = add_bytes / v->recsz;

    uint64_t need_bm_bytes = ((max_recs + add_recs + 7) >> 3);
    need_bm_bytes = (need_bm_bytes + 7) & ~7ULL;
    if (bmst.resident) {
      if (need_bm_bytes > 512) {
        free(bm); stream_free(&bmst); free(rec0); return -ENOSPC;
      }
    } else if (need_bm_bytes > bmst.alloc_size) {
      free(bm); stream_free(&bmst); free(rec0); return -ENOSPC;
    }

    if (v->mft_size + add_bytes > mft_alloc_bytes) {
      uint64_t extra_bytes = (v->mft_size + add_bytes) - mft_alloc_bytes;
      uint64_t extra_clus = (extra_bytes + v->clus - 1) / v->clus;
      uint64_t hint = v->mft.n ? v->mft.r[v->mft.n - 1].lcn +
                                 v->mft.r[v->mft.n - 1].len : 32;
      rc = alloc_clusters(v, extra_clus, hint, mft_alloc_clus, &v->mft);
      if (rc) { free(bm); stream_free(&bmst); free(rec0); return rc; }
      mft_alloc_bytes += extra_clus * v->clus;
    }

    /* Zero the newly exposed MFT records so unallocated slots look clean. */
    uint8_t *z = calloc(1, v->clus);
    if (!z) { free(bm); stream_free(&bmst); free(rec0); return -ENOMEM; }
    for (uint64_t c = 0; c < add_clus; c++) {
      rc = rl_write(v, &v->mft, v->mft_size + c * v->clus, z, v->clus);
      if (rc) break;
    }
    free(z);
    if (rc) { free(bm); stream_free(&bmst); free(rec0); return rc; }

    v->mft_size += add_bytes;
    rc = rec_set_nonres_attr(rec0, v->recsz, ATTR_DATA, NULL, &v->mft,
                             mft_alloc_bytes, v->mft_size, v->mft_size);
    if (rc) { free(bm); stream_free(&bmst); free(rec0); return rc; }

    if (need_bm_bytes > bmlen) {
      uint8_t *nbm = realloc(bm, (size_t)need_bm_bytes);
      if (!nbm) { free(bm); stream_free(&bmst); free(rec0); return -ENOMEM; }
      memset(nbm + bmlen, 0, (size_t)(need_bm_bytes - bmlen));
      bm = nbm;
      bmlen = need_bm_bytes;
      if (!bmst.resident) {
        bmst.data_size = bmst.init_size = bmlen;
        rc = rec_set_nonres_attr(rec0, v->recsz, ATTR_BITMAP, NULL, &bmst.rl,
                                 bmst.alloc_size, bmlen, bmlen);
        if (rc) { free(bm); stream_free(&bmst); free(rec0); return rc; }
      }
    }
    chosen = max_recs >= 24 ? max_recs : 24;
  }

  bm[chosen >> 3] |= (uint8_t)(1u << (chosen & 7));
  if (bmst.resident) {
    rc = rec_set_resident_attr(rec0, v->recsz, ATTR_BITMAP, NULL, bm,
                               (uint32_t)bmlen, 0);
    if (rc == 0) rc = mft_write(v, 0, rec0);
  } else {
    rc = rl_write(v, &bmst.rl, 0, bm, (size_t)bmlen);
    if (rc == 0) rc = mft_write(v, 0, rec0);
  }
  free(bm);
  stream_free(&bmst);
  free(rec0);
  if (rc) return rc;

  uint8_t *old = calloc(1, v->recsz);
  uint16_t seq = 1;
  if (old) {
    if (mft_read_any(v, chosen, old) == 0 && memcmp(old, "FILE", 4) == 0) {
      seq = rd16(old + 0x10);
      if (seq == 0 || seq == 0xFFFF) seq = 1;
    }
    free(old);
  }
  *rec_out = chosen;
  *seq_out = seq;
  return 0;
}

static int mft_free_record(ntfs_vol_t *v, uint64_t recno, uint8_t *rec_buf) {
  if (recno < 24) return -EPERM;
  if (rec_buf) {
    uint16_t seq = (uint16_t)(rd16(rec_buf + 0x10) + 1);
    if (seq == 0 || seq == 0xFFFF) seq = 1;
    wr16(rec_buf + 0x10, seq);
    wr16(rec_buf + 0x16, (uint16_t)(rd16(rec_buf + 0x16) & ~0x0001u));
    (void)mft_write(v, recno, rec_buf);
  }

  uint8_t *rec0 = malloc(v->recsz);
  if (!rec0) return -ENOMEM;
  int rc = mft_read(v, 0, rec0);
  if (rc) { free(rec0); return rc; }
  stream_t bmst;
  rc = load_stream(v, rec0, 0, ATTR_BITMAP, NULL, &bmst);
  if (rc) { free(rec0); return rc; }
  uint8_t *bm = NULL;
  uint64_t bmlen = 0;
  rc = stream_slurp(v, &bmst, MAX_BITMAP_SIZE, &bm, &bmlen);
  if (rc == 0 && (recno >> 3) < bmlen) {
    bm[recno >> 3] &= (uint8_t)~(1u << (recno & 7));
    if (bmst.resident) {
      rc = rec_set_resident_attr(rec0, v->recsz, ATTR_BITMAP, NULL, bm,
                                 (uint32_t)bmlen, 0);
      if (rc == 0) rc = mft_write(v, 0, rec0);
    } else {
      rc = rl_write(v, &bmst.rl, recno >> 3, bm + (recno >> 3), 1);
    }
  }
  free(bm);
  stream_free(&bmst);
  free(rec0);
  return rc;
}

/* ── FILE_NAME / directory index helpers ───────────────────────────────── */

static int cmp_filename_keys(const ntfs_vol_t *v, const uint8_t *k1,
                             const uint8_t *k2) {
  unsigned n1 = k1[0x40], n2 = k2[0x40];
  unsigned mn = n1 < n2 ? n1 : n2;
  for (unsigned i = 0; i < mn; i++) {
    uint16_t c1 = fold(v, rd16(k1 + 0x42 + i * 2));
    uint16_t c2 = fold(v, rd16(k2 + 0x42 + i * 2));
    if (c1 != c2) return c1 < c2 ? -1 : 1;
  }
  if (n1 != n2) return n1 < n2 ? -1 : 1;
  return 0;
}

static int build_filename_key(uint64_t parent_ref, const char *name,
                              uint64_t alloc_sz, uint64_t data_sz,
                              uint64_t nt_time, int is_dir,
                              uint8_t *out, uint32_t *len_out) {
  uint16_t u16[256];
  int n = ntfs_utf8_to_utf16(name, u16, 256);
  if (n <= 0 || n > 255) return -EINVAL;
  uint32_t klen = 0x42u + (uint32_t)n * 2u;
  memset(out, 0, klen);
  wr64(out + 0x00, parent_ref);
  wr64(out + 0x08, nt_time);
  wr64(out + 0x10, nt_time);
  wr64(out + 0x18, nt_time);
  wr64(out + 0x20, nt_time);
  wr64(out + 0x28, is_dir ? 0 : alloc_sz);
  wr64(out + 0x30, is_dir ? 0 : data_sz);
  wr32(out + 0x38, is_dir ? NTFS_ATTR_DIRECTORY : 0x20u /* ARCHIVE */);
  wr32(out + 0x3C, 0);
  out[0x40] = (uint8_t)n;
  out[0x41] = 3; /* Win32 & DOS namespace */
  for (int i = 0; i < n; i++) wr16(out + 0x42 + i * 2, u16[i]);
  *len_out = klen;
  return 0;
}

/* Inserts a leaf index entry into a sequence of entries starting at `base`
 * (current total bytes `*used_io`, buffer capacity `cap`). Fails with
 * -EOPNOTSUPP if any entry has a subnode flag (B-tree branch). */
static int index_buf_insert(const ntfs_vol_t *v, uint8_t *base,
                            uint32_t *used_io, uint32_t cap,
                            uint64_t file_ref, const uint8_t *key,
                            uint32_t klen) {
  uint32_t elen = (0x10u + klen + 7u) & ~7u;
  uint32_t used = *used_io;
  if (used + elen > cap) return -ENOSPC;

  uint32_t off = 0, ins_off = used;
  int saw_end = 0;
  while (off + 0x10 <= used) {
    uint8_t *e = base + off;
    uint16_t cur_elen = rd16(e + 8);
    uint16_t cur_klen = rd16(e + 10);
    uint16_t flags = rd16(e + 12);
    if (cur_elen < 0x10 || (cur_elen & 7) || off + cur_elen > used)
      return -NTFS_ERR_CORRUPT;
    if (flags & 1) return -EOPNOTSUPP; /* B-tree subnode pointer */
    if (flags & 2) {
      ins_off = off;
      saw_end = 1;
      break;
    }
    if (cur_klen >= 0x42 && 0x10u + cur_klen <= cur_elen) {
      int c = cmp_filename_keys(v, key, e + 0x10);
      if (c == 0) return -EEXIST;
      if (c < 0) {
        ins_off = off;
        saw_end = 1;
        break;
      }
    }
    off += cur_elen;
  }
  if (!saw_end) return -NTFS_ERR_CORRUPT;

  memmove(base + ins_off + elen, base + ins_off, used - ins_off);
  memset(base + ins_off, 0, elen);
  wr64(base + ins_off + 0x00, file_ref);
  wr16(base + ins_off + 0x08, (uint16_t)elen);
  wr16(base + ins_off + 0x0A, (uint16_t)klen);
  wr16(base + ins_off + 0x0C, 0);
  memcpy(base + ins_off + 0x10, key, klen);
  *used_io = used + elen;
  return 0;
}

/* Removes the entry matching `name` (or `target_rec` if non-zero) from an
 * index entry sequence. Returns 0 if removed, -ENOENT if not present. */
static int index_buf_remove(const ntfs_vol_t *v, uint8_t *base,
                            uint32_t *used_io, const uint16_t *wname,
                            unsigned wn, uint64_t target_rec) {
  uint32_t used = *used_io;
  uint32_t off = 0;
  while (off + 0x10 <= used) {
    uint8_t *e = base + off;
    uint16_t elen = rd16(e + 8);
    uint16_t klen = rd16(e + 10);
    uint16_t flags = rd16(e + 12);
    if (elen < 0x10 || (elen & 7) || off + elen > used)
      return -NTFS_ERR_CORRUPT;
    if (flags & 1) return -EOPNOTSUPP;
    if (flags & 2) break;
    uint64_t rec = rd64(e) & 0xFFFFFFFFFFFFULL;
    if (klen >= 0x42 && 0x10u + klen <= elen) {
      const uint8_t *key = e + 0x10;
      unsigned nl = key[0x40];
      int match = 0;
      if (wname && names_equal(v, key + 0x42, nl, wname, wn, 0)) match = 1;
      if (target_rec && rec == target_rec) match = 1;
      if (match) {
        memmove(base + off, base + off + elen, used - (off + elen));
        *used_io = used - elen;
        return 0;
      }
    }
    off += elen;
  }
  return -ENOENT;
}

static int index_buf_update_size(uint8_t *base, uint32_t used,
                                 uint64_t target_rec, uint64_t alloc_sz,
                                 uint64_t data_sz, uint64_t nt_time) {
  uint32_t off = 0;
  int found = 0;
  while (off + 0x10 <= used) {
    uint8_t *e = base + off;
    uint16_t elen = rd16(e + 8);
    uint16_t klen = rd16(e + 10);
    uint16_t flags = rd16(e + 12);
    if (elen < 0x10 || (elen & 7) || off + elen > used)
      return -NTFS_ERR_CORRUPT;
    if (flags & 2) break;
    uint64_t rec = rd64(e) & 0xFFFFFFFFFFFFULL;
    if (rec == target_rec && klen >= 0x42 && 0x10u + klen <= elen) {
      uint8_t *key = e + 0x10;
      wr64(key + 0x10, nt_time);
      wr64(key + 0x18, nt_time);
      wr64(key + 0x28, alloc_sz);
      wr64(key + 0x30, data_sz);
      found = 1;
    }
    off += elen;
  }
  return found ? 0 : -ENOENT;
}

static int dir_index_insert(ntfs_vol_t *v, uint64_t dir_rec, uint64_t file_ref,
                            const uint8_t *key, uint32_t klen) {
  uint8_t *rec = malloc(v->recsz);
  if (!rec) return -ENOMEM;
  int rc = mft_read(v, dir_rec, rec);
  if (rc) { free(rec); return rc; }
  if (!(rd16(rec + 0x16) & 0x0002)) { free(rec); return -ENOTDIR; }

  uint32_t ir_attr_off = 0;
  attr_t ir_a;
  rc = rec_find_attr(rec, v->recsz, ATTR_INDEX_ROOT, "$I30", &ir_attr_off, &ir_a);
  if (rc || ir_a.nonres) { free(rec); return rc ? rc : -NTFS_ERR_CORRUPT; }

  const uint8_t *iroot = ir_a.p + rd16(ir_a.p + 0x14);
  uint32_t iroot_len = rd32(ir_a.p + 0x10);
  if (iroot_len < 0x20) { free(rec); return -NTFS_ERR_CORRUPT; }
  uint32_t block_sz = rd32(iroot + 8);
  uint32_t eoff = rd32(iroot + 0x10);
  uint32_t etot = rd32(iroot + 0x14);
  int large = iroot[0x1C] & 1;
  if (eoff < 0x10 || etot < eoff || 0x10u + etot > iroot_len) {
    free(rec);
    return -NTFS_ERR_CORRUPT;
  }

  /* 1) Small directory: try to insert directly into resident $INDEX_ROOT. */
  if (!large) {
    uint32_t seq_used = etot - eoff;
    uint32_t max_seq = v->recsz;
    uint8_t *seq = malloc(max_seq);
    if (!seq) { free(rec); return -ENOMEM; }
    memcpy(seq, iroot + 0x10 + eoff, seq_used);
    rc = index_buf_insert(v, seq, &seq_used, max_seq, file_ref, key, klen);
    if (rc == 0) {
      uint32_t new_ir_len = 0x10u + eoff + seq_used;
      uint8_t *new_ir = malloc(new_ir_len);
      if (!new_ir) { free(seq); free(rec); return -ENOMEM; }
      memcpy(new_ir, iroot, 0x10u + eoff);
      memcpy(new_ir + 0x10u + eoff, seq, seq_used);
      wr32(new_ir + 0x14, eoff + seq_used);
      wr32(new_ir + 0x18, eoff + seq_used);
      int r2 = rec_set_resident_attr(rec, v->recsz, ATTR_INDEX_ROOT, "$I30",
                                     new_ir, new_ir_len, 0);
      free(new_ir);
      if (r2 == 0) {
        free(seq);
        r2 = mft_write(v, dir_rec, rec);
        free(rec);
        return r2;
      }
      if (r2 != -ENOSPC) {
        free(seq);
        free(rec);
        return r2;
      }
      /* Record full: re-read clean record and spill $INDEX_ROOT into INDX 0. */
      if (mft_read(v, dir_rec, rec) != 0 ||
          rec_find_attr(rec, v->recsz, ATTR_INDEX_ROOT, "$I30", &ir_attr_off,
                        &ir_a) != 0) {
        free(seq);
        free(rec);
        return -NTFS_ERR_CORRUPT;
      }
      iroot = ir_a.p + rd16(ir_a.p + 0x14);
      block_sz = rd32(iroot + 8);
      if (block_sz < 512 || block_sz > (1u << 20) || (block_sz & (block_sz - 1)))
        block_sz = 4096;

      uint64_t clus_per_blk = (block_sz + v->clus - 1) / v->clus;
      uint64_t alloc_bytes = clus_per_blk * v->clus;
      runlist_t irl = {0};
      r2 = alloc_clusters(v, clus_per_blk, 32, 0, &irl);
      if (r2) { free(seq); free(rec); return r2; }

      uint8_t *blk = calloc(1, block_sz);
      if (!blk) { rl_free(&irl); free(seq); free(rec); return -ENOMEM; }
      uint16_t usa_cnt = (uint16_t)(block_sz / 512 + 1);
      uint32_t usa_off = 0x28;
      uint32_t blk_eoff = ((usa_off + usa_cnt * 2u + 7u) & ~7u) - 0x18u;
      if (0x18u + blk_eoff + seq_used > block_sz) {
        free(blk); rl_free(&irl); free(seq); free(rec); return -ENOSPC;
      }
      memcpy(blk, "INDX", 4);
      wr16(blk + 4, (uint16_t)usa_off);
      wr16(blk + 6, usa_cnt);
      wr64(blk + 8, 0);
      wr64(blk + 0x10, 0);
      wr32(blk + 0x18, blk_eoff);
      wr32(blk + 0x1C, blk_eoff + seq_used);
      wr32(blk + 0x20, block_sz - 0x18u);
      wr32(blk + 0x24, 0);
      wr16(blk + usa_off, 1);
      memcpy(blk + 0x18u + blk_eoff, seq, seq_used);
      free(seq);

      r2 = encode_fixups(blk, block_sz);
      if (r2 == 0) r2 = rl_write(v, &irl, 0, blk, block_sz);
      free(blk);
      if (r2) { rl_free(&irl); free(rec); return r2; }

      /* Empty $INDEX_ROOT (only the end marker, with the large-index flag). */
      uint8_t empty_ir[0x30];
      memset(empty_ir, 0, sizeof(empty_ir));
      memcpy(empty_ir, iroot, 0x10);
      wr32(empty_ir + 8, block_sz);
      empty_ir[0x0C] = (uint8_t)(block_sz >= v->clus ? block_sz / v->clus : 1);
      wr32(empty_ir + 0x10, 0x10);
      wr32(empty_ir + 0x14, 0x20);
      wr32(empty_ir + 0x18, 0x20);
      empty_ir[0x1C] = 1; /* large index */
      wr16(empty_ir + 0x20 + 0x08, 0x10);
      wr16(empty_ir + 0x20 + 0x0C, 2); /* end marker */

      uint8_t bm_bytes[8] = { 0x01, 0, 0, 0, 0, 0, 0, 0 };
      r2 = rec_set_resident_attr(rec, v->recsz, ATTR_INDEX_ROOT, "$I30",
                                 empty_ir, sizeof(empty_ir), 0);
      if (r2 == 0)
        r2 = rec_set_nonres_attr(rec, v->recsz, ATTR_INDEX_ALLOC, "$I30", &irl,
                                 alloc_bytes, block_sz, block_sz);
      if (r2 == 0)
        r2 = rec_set_resident_attr(rec, v->recsz, ATTR_BITMAP, "$I30",
                                   bm_bytes, sizeof(bm_bytes), 0);
      rl_free(&irl);
      if (r2 == 0) r2 = mft_write(v, dir_rec, rec);
      free(rec);
      return r2;
    }
    free(seq);
    free(rec);
    return rc;
  }

  /* 2) Large directory: check root entries cannot have subnode pointers for
   * flat INDX blocks; if they do, scan active INDX blocks and insert into one
   * with free space (or append a new INDX block if the root has no subnodes). */
  if (block_sz < 512 || block_sz > (1u << 20) || (block_sz & (block_sz - 1))) {
    free(rec);
    return -NTFS_ERR_CORRUPT;
  }
  stream_t alloc, bitmap;
  rc = load_stream(v, rec, dir_rec, ATTR_INDEX_ALLOC, "$I30", &alloc);
  if (rc) { free(rec); return rc; }
  if (alloc.resident) { stream_free(&alloc); free(rec); return -NTFS_ERR_CORRUPT; }
  rc = load_stream(v, rec, dir_rec, ATTR_BITMAP, "$I30", &bitmap);
  if (rc) { stream_free(&alloc); free(rec); return rc; }
  uint8_t *bm = NULL;
  uint64_t bmlen = 0;
  rc = stream_slurp(v, &bitmap, MAX_BITMAP_SIZE, &bm, &bmlen);
  if (rc) { stream_free(&bitmap); stream_free(&alloc); free(rec); return rc; }

  uint64_t nblocks = alloc.data_size / block_sz;
  uint8_t *blk = malloc(block_sz);
  if (!blk) {
    free(bm); stream_free(&bitmap); stream_free(&alloc); free(rec);
    return -ENOMEM;
  }

  int inserted = 0;
  for (uint64_t b = 0; b < nblocks; b++) {
    if (!bit_set(bm, bmlen, b)) continue;
    rc = rl_read(v, &alloc.rl, b * block_sz, blk, block_sz);
    if (rc) break;
    if (memcmp(blk, "INDX", 4) != 0) continue;
    if (apply_fixups(blk, block_sz) != 0) continue;
    uint32_t beoff = rd32(blk + 0x18);
    uint32_t betot = rd32(blk + 0x1C);
    if (beoff < 0x10 || betot < beoff || 0x18u + betot > block_sz) continue;
    uint32_t seq_used = betot - beoff;
    uint32_t cap = block_sz - 0x18u - beoff;
    int r2 = index_buf_insert(v, blk + 0x18 + beoff, &seq_used, cap,
                              file_ref, key, klen);
    if (r2 == -EEXIST) { rc = -EEXIST; break; }
    if (r2 == 0) {
      wr32(blk + 0x1C, beoff + seq_used);
      rc = encode_fixups(blk, block_sz);
      if (rc == 0) rc = rl_write(v, &alloc.rl, b * block_sz, blk, block_sz);
      inserted = 1;
      break;
    }
  }

  /* If all existing INDX blocks are full, allocate and append a new INDX block. */
  if (!inserted && rc == 0 && bitmap.resident &&
      rec_find_attr(rec, v->recsz, ATTR_ATTR_LIST, NULL, NULL, NULL) != 0) {
    uint64_t new_b = nblocks;
    uint64_t new_data_sz = (new_b + 1) * block_sz;
    uint64_t cur_alloc_clus = 0;
    for (size_t i = 0; i < alloc.rl.n; i++) cur_alloc_clus += alloc.rl.r[i].len;
    uint64_t cur_alloc_sz = cur_alloc_clus * v->clus;
    if (new_data_sz > cur_alloc_sz) {
      uint64_t add_clus = (new_data_sz - cur_alloc_sz + v->clus - 1) / v->clus;
      uint64_t hint = alloc.rl.n ? alloc.rl.r[alloc.rl.n - 1].lcn +
                                   alloc.rl.r[alloc.rl.n - 1].len : 32;
      rc = alloc_clusters(v, add_clus, hint, cur_alloc_clus, &alloc.rl);
      if (rc == 0) cur_alloc_sz += add_clus * v->clus;
    }
    if (rc == 0) {
      memset(blk, 0, block_sz);
      uint16_t usa_cnt = (uint16_t)(block_sz / 512 + 1);
      uint32_t usa_off = 0x28;
      uint32_t blk_eoff = ((usa_off + usa_cnt * 2u + 7u) & ~7u) - 0x18u;
      uint32_t seq_used = 0x10;
      uint64_t vcn_val = (new_b * block_sz) /
                         (block_sz >= v->clus ? v->clus : 512);
      memcpy(blk, "INDX", 4);
      wr16(blk + 4, (uint16_t)usa_off);
      wr16(blk + 6, usa_cnt);
      wr64(blk + 8, 0);
      wr64(blk + 0x10, vcn_val);
      wr32(blk + 0x18, blk_eoff);
      wr32(blk + 0x20, block_sz - 0x18u);
      wr16(blk + usa_off, 1);
      wr16(blk + 0x18 + blk_eoff + 0x08, 0x10);
      wr16(blk + 0x18 + blk_eoff + 0x0C, 2); /* end marker */
      rc = index_buf_insert(v, blk + 0x18 + blk_eoff, &seq_used,
                            block_sz - 0x18u - blk_eoff, file_ref, key, klen);
      if (rc == 0) {
        wr32(blk + 0x1C, blk_eoff + seq_used);
        rc = encode_fixups(blk, block_sz);
      }
      if (rc == 0) rc = rl_write(v, &alloc.rl, new_b * block_sz, blk, block_sz);
      if (rc == 0) {
        uint64_t need_bm = ((new_b + 8) >> 3);
        need_bm = (need_bm + 7) & ~7ULL;
        if (need_bm > bmlen) {
          uint8_t *nbm = realloc(bm, (size_t)need_bm);
          if (!nbm) rc = -ENOMEM;
          else {
            memset(nbm + bmlen, 0, (size_t)(need_bm - bmlen));
            bm = nbm;
            bmlen = need_bm;
          }
        }
        if (rc == 0) {
          bm[new_b >> 3] |= (uint8_t)(1u << (new_b & 7));
          rc = rec_set_nonres_attr(rec, v->recsz, ATTR_INDEX_ALLOC, "$I30",
                                   &alloc.rl, cur_alloc_sz, new_data_sz,
                                   new_data_sz);
        }
        if (rc == 0)
          rc = rec_set_resident_attr(rec, v->recsz, ATTR_BITMAP, "$I30",
                                     bm, (uint32_t)bmlen, 0);
        if (rc == 0) rc = mft_write(v, dir_rec, rec);
        if (rc == 0) inserted = 1;
      }
    }
  }

  free(blk);
  free(bm);
  stream_free(&bitmap);
  stream_free(&alloc);
  free(rec);
  if (rc) return rc;
  return inserted ? 0 : -ENOSPC;
}

static int dir_index_remove(ntfs_vol_t *v, uint64_t dir_rec, const char *name,
                            uint64_t target_rec) {
  uint16_t wname[256];
  int wn = 0;
  if (name) {
    wn = ntfs_utf8_to_utf16(name, wname, 256);
    if (wn <= 0 || wn > 255) return -ENOENT;
  }

  uint8_t *rec = malloc(v->recsz);
  if (!rec) return -ENOMEM;
  int rc = mft_read(v, dir_rec, rec);
  if (rc) { free(rec); return rc; }

  uint32_t ir_off = 0;
  attr_t ir_a;
  rc = rec_find_attr(rec, v->recsz, ATTR_INDEX_ROOT, "$I30", &ir_off, &ir_a);
  if (rc || ir_a.nonres) { free(rec); return rc ? rc : -NTFS_ERR_CORRUPT; }
  const uint8_t *iroot = ir_a.p + rd16(ir_a.p + 0x14);
  uint32_t iroot_len = rd32(ir_a.p + 0x10);
  uint32_t block_sz = rd32(iroot + 8);
  uint32_t eoff = rd32(iroot + 0x10);
  uint32_t etot = rd32(iroot + 0x14);
  int large = iroot[0x1C] & 1;
  if (eoff < 0x10 || etot < eoff || 0x10u + etot > iroot_len) {
    free(rec);
    return -NTFS_ERR_CORRUPT;
  }

  uint32_t seq_used = etot - eoff;
  uint8_t *seq = malloc(seq_used + 1);
  if (!seq) { free(rec); return -ENOMEM; }
  memcpy(seq, iroot + 0x10 + eoff, seq_used);
  rc = index_buf_remove(v, seq, &seq_used, name ? wname : NULL, (unsigned)wn,
                        target_rec);
  if (rc == 0) {
    uint32_t new_ir_len = 0x10u + eoff + seq_used;
    uint8_t *new_ir = malloc(new_ir_len);
    if (!new_ir) { free(seq); free(rec); return -ENOMEM; }
    memcpy(new_ir, iroot, 0x10u + eoff);
    memcpy(new_ir + 0x10u + eoff, seq, seq_used);
    wr32(new_ir + 0x14, eoff + seq_used);
    wr32(new_ir + 0x18, eoff + seq_used);
    rc = rec_set_resident_attr(rec, v->recsz, ATTR_INDEX_ROOT, "$I30",
                               new_ir, new_ir_len, 0);
    free(new_ir);
    free(seq);
    if (rc == 0) rc = mft_write(v, dir_rec, rec);
    free(rec);
    return rc;
  }
  free(seq);
  if (!large) { free(rec); return rc; }

  stream_t alloc, bitmap;
  rc = load_stream(v, rec, dir_rec, ATTR_INDEX_ALLOC, "$I30", &alloc);
  if (rc) { free(rec); return rc; }
  uint8_t *bm = NULL;
  uint64_t bmlen = 0;
  if (load_stream(v, rec, dir_rec, ATTR_BITMAP, "$I30", &bitmap) == 0) {
    (void)stream_slurp(v, &bitmap, MAX_BITMAP_SIZE, &bm, &bmlen);
    stream_free(&bitmap);
  }
  free(rec);

  uint64_t nblocks = alloc.data_size / block_sz;
  uint8_t *blk = malloc(block_sz);
  if (!blk) { free(bm); stream_free(&alloc); return -ENOMEM; }
  int removed = 0;
  for (uint64_t b = 0; b < nblocks; b++) {
    if (!bit_set(bm, bmlen, b)) continue;
    if (rl_read(v, &alloc.rl, b * block_sz, blk, block_sz) != 0) continue;
    if (memcmp(blk, "INDX", 4) != 0) continue;
    if (apply_fixups(blk, block_sz) != 0) continue;
    uint32_t beoff = rd32(blk + 0x18);
    uint32_t betot = rd32(blk + 0x1C);
    if (beoff < 0x10 || betot < beoff || 0x18u + betot > block_sz) continue;
    uint32_t bu = betot - beoff;
    int r2 = index_buf_remove(v, blk + 0x18 + beoff, &bu, name ? wname : NULL,
                              (unsigned)wn, target_rec);
    if (r2 == -EOPNOTSUPP) { rc = -EOPNOTSUPP; break; }
    if (r2 == 0) {
      wr32(blk + 0x1C, beoff + bu);
      rc = encode_fixups(blk, block_sz);
      if (rc == 0) rc = rl_write(v, &alloc.rl, b * block_sz, blk, block_sz);
      removed = 1;
      break;
    }
  }
  free(blk);
  free(bm);
  stream_free(&alloc);
  if (removed) return rc;
  return rc < 0 ? rc : -ENOENT;
}

static int dir_index_update_size(ntfs_vol_t *v, uint64_t dir_rec,
                                 uint64_t target_rec, uint64_t alloc_sz,
                                 uint64_t data_sz, uint64_t nt_time) {
  uint8_t *rec = malloc(v->recsz);
  if (!rec) return -ENOMEM;
  int rc = mft_read(v, dir_rec, rec);
  if (rc) { free(rec); return rc; }

  uint32_t ir_off = 0;
  attr_t ir_a;
  rc = rec_find_attr(rec, v->recsz, ATTR_INDEX_ROOT, "$I30", &ir_off, &ir_a);
  if (rc || ir_a.nonres) { free(rec); return rc ? rc : -NTFS_ERR_CORRUPT; }
  uint8_t *iroot = (uint8_t *)(ir_a.p + rd16(ir_a.p + 0x14));
  uint32_t block_sz = rd32(iroot + 8);
  uint32_t eoff = rd32(iroot + 0x10);
  uint32_t etot = rd32(iroot + 0x14);
  int large = iroot[0x1C] & 1;

  if (index_buf_update_size(iroot + 0x10 + eoff, etot - eoff, target_rec,
                            alloc_sz, data_sz, nt_time) == 0) {
    rc = mft_write(v, dir_rec, rec);
    free(rec);
    return rc;
  }
  if (!large) { free(rec); return 0; }

  stream_t alloc, bitmap;
  rc = load_stream(v, rec, dir_rec, ATTR_INDEX_ALLOC, "$I30", &alloc);
  if (rc) { free(rec); return rc; }
  uint8_t *bm = NULL;
  uint64_t bmlen = 0;
  if (load_stream(v, rec, dir_rec, ATTR_BITMAP, "$I30", &bitmap) == 0) {
    (void)stream_slurp(v, &bitmap, MAX_BITMAP_SIZE, &bm, &bmlen);
    stream_free(&bitmap);
  }
  free(rec);

  uint64_t nblocks = alloc.data_size / block_sz;
  uint8_t *blk = malloc(block_sz);
  if (!blk) { free(bm); stream_free(&alloc); return -ENOMEM; }
  for (uint64_t b = 0; b < nblocks; b++) {
    if (!bit_set(bm, bmlen, b)) continue;
    if (rl_read(v, &alloc.rl, b * block_sz, blk, block_sz) != 0) continue;
    if (memcmp(blk, "INDX", 4) != 0) continue;
    if (apply_fixups(blk, block_sz) != 0) continue;
    uint32_t beoff = rd32(blk + 0x18);
    uint32_t betot = rd32(blk + 0x1C);
    if (beoff < 0x10 || betot < beoff || 0x18u + betot > block_sz) continue;
    if (index_buf_update_size(blk + 0x18 + beoff, betot - beoff, target_rec,
                              alloc_sz, data_sz, nt_time) == 0) {
      if (encode_fixups(blk, block_sz) == 0)
        (void)rl_write(v, &alloc.rl, b * block_sz, blk, block_sz);
      break;
    }
  }
  free(blk);
  free(bm);
  stream_free(&alloc);
  return 0;
}

/* ── public write APIs ─────────────────────────────────────────────────── */

int ntfs_create_entry(ntfs_vol_t *v, uint64_t dir_rec, const char *name,
                      int is_dir, uint64_t *rec_out) {
  if (!v || !name || !name[0] || !strcmp(name, ".") || !strcmp(name, "..") ||
      strchr(name, '/'))
    return -EINVAL;
  if (v->dirty) return -EROFS;

  pthread_mutex_lock(&v->wmtx);
  ntfs_dirent_t existing;
  int lrc = ntfs_dir_lookup(v, dir_rec, name, &existing);
  if (lrc == 0) {
    pthread_mutex_unlock(&v->wmtx);
    return -EEXIST;
  }
  if (lrc != -ENOENT) {
    pthread_mutex_unlock(&v->wmtx);
    return lrc;
  }

  uint8_t *drec = malloc(v->recsz);
  if (!drec) { pthread_mutex_unlock(&v->wmtx); return -ENOMEM; }
  int rc = mft_read(v, dir_rec, drec);
  if (rc || !(rd16(drec + 0x16) & 0x0002)) {
    free(drec);
    pthread_mutex_unlock(&v->wmtx);
    return rc ? rc : -ENOTDIR;
  }
  uint16_t dseq = rd16(drec + 0x10);
  uint64_t parent_ref = (dir_rec & 0xFFFFFFFFFFFFULL) | ((uint64_t)dseq << 48);
  free(drec);

  uint64_t nt_time = now_ntfs_time();
  uint8_t fn_key[600];
  uint32_t fn_len = 0;
  rc = build_filename_key(parent_ref, name, 0, 0, nt_time, is_dir,
                          fn_key, &fn_len);
  if (rc) { pthread_mutex_unlock(&v->wmtx); return rc; }

  uint64_t new_rec = 0;
  uint16_t new_seq = 1;
  rc = mft_alloc_record(v, &new_rec, &new_seq);
  if (rc) { pthread_mutex_unlock(&v->wmtx); return rc; }

  uint8_t *rec = calloc(1, v->recsz);
  if (!rec) {
    (void)mft_free_record(v, new_rec, NULL);
    pthread_mutex_unlock(&v->wmtx);
    return -ENOMEM;
  }
  uint16_t usa_cnt = (uint16_t)(v->recsz / 512 + 1);
  uint16_t usa_off = 0x30;
  uint16_t attr_off = (uint16_t)((usa_off + usa_cnt * 2u + 7u) & ~7u);

  memcpy(rec, "FILE", 4);
  wr16(rec + 0x04, usa_off);
  wr16(rec + 0x06, usa_cnt);
  wr64(rec + 0x08, 0);
  wr16(rec + 0x10, new_seq);
  wr16(rec + 0x12, 1); /* hard-link count */
  wr16(rec + 0x14, attr_off);
  wr16(rec + 0x16, is_dir ? 0x0003 : 0x0001);
  wr32(rec + 0x18, attr_off + 8u);
  wr32(rec + 0x1C, v->recsz);
  wr64(rec + 0x20, 0);
  wr16(rec + 0x28, 0);
  wr16(rec + 0x2A, 0);
  wr32(rec + 0x2C, (uint32_t)new_rec);
  wr16(rec + usa_off, 1);
  wr32(rec + attr_off, ATTR_END);

  uint8_t std_info[0x30];
  memset(std_info, 0, sizeof(std_info));
  wr64(std_info + 0x00, nt_time);
  wr64(std_info + 0x08, nt_time);
  wr64(std_info + 0x10, nt_time);
  wr64(std_info + 0x18, nt_time);
  wr32(std_info + 0x20, is_dir ? 0 : 0x20u);

  rc = rec_set_resident_attr(rec, v->recsz, ATTR_STD_INFO, NULL,
                             std_info, sizeof(std_info), 0);
  if (rc == 0)
    rc = rec_set_resident_attr(rec, v->recsz, ATTR_FILE_NAME, NULL,
                               fn_key, fn_len, 1 /* indexed */);
  if (rc == 0) {
    if (is_dir) {
      uint8_t ir[0x30];
      memset(ir, 0, sizeof(ir));
      wr32(ir + 0x00, ATTR_FILE_NAME);
      wr32(ir + 0x04, 1); /* collation: filename */
      wr32(ir + 0x08, 4096);
      ir[0x0C] = (uint8_t)(4096 >= v->clus ? 4096 / v->clus : 1);
      wr32(ir + 0x10, 0x10);
      wr32(ir + 0x14, 0x20);
      wr32(ir + 0x18, 0x20);
      ir[0x1C] = 0;
      wr16(ir + 0x20 + 0x08, 0x10);
      wr16(ir + 0x20 + 0x0C, 2); /* end marker */
      rc = rec_set_resident_attr(rec, v->recsz, ATTR_INDEX_ROOT, "$I30",
                                 ir, sizeof(ir), 0);
    } else {
      rc = rec_set_resident_attr(rec, v->recsz, ATTR_DATA, NULL, NULL, 0, 0);
    }
  }
  if (rc == 0) rc = mft_write(v, new_rec, rec);
  if (rc == 0) {
    uint64_t new_ref = (new_rec & 0xFFFFFFFFFFFFULL) | ((uint64_t)new_seq << 48);
    rc = dir_index_insert(v, dir_rec, new_ref, fn_key, fn_len);
  }
  if (rc != 0) {
    (void)mft_free_record(v, new_rec, rec);
    free(rec);
    pthread_mutex_unlock(&v->wmtx);
    return rc;
  }
  free(rec);
  if (rec_out) *rec_out = new_rec;
  pthread_mutex_unlock(&v->wmtx);
  return 0;
}

int ntfs_file_append(ntfs_vol_t *v, uint64_t dir_rec, uint64_t recno,
                     const void *buf, size_t len) {
  if (!v || (len && !buf)) return -EINVAL;
  if (v->dirty) return -EROFS;
  if (len == 0) return 0;

  pthread_mutex_lock(&v->wmtx);
  uint8_t *rec = malloc(v->recsz);
  if (!rec) { pthread_mutex_unlock(&v->wmtx); return -ENOMEM; }
  int rc = mft_read(v, recno, rec);
  if (rc) { free(rec); pthread_mutex_unlock(&v->wmtx); return rc; }
  if (rd16(rec + 0x16) & 0x0002) {
    free(rec); pthread_mutex_unlock(&v->wmtx); return -EISDIR;
  }
  if (rec_find_attr(rec, v->recsz, ATTR_ATTR_LIST, NULL, NULL, NULL) == 0) {
    free(rec); pthread_mutex_unlock(&v->wmtx); return -ENOTSUP;
  }

  stream_t st;
  rc = load_stream(v, rec, recno, ATTR_DATA, NULL, &st);
  if (rc) { free(rec); pthread_mutex_unlock(&v->wmtx); return rc; }
  if (st.flags & (0x0001 | 0x4000 | 0x00FF)) {
    stream_free(&st); free(rec); pthread_mutex_unlock(&v->wmtx); return -ENOTSUP;
  }

  uint64_t old_size = st.resident ? st.rlen : st.data_size;
  uint64_t new_size = old_size + len;
  uint64_t new_alloc = new_size;

  if (st.resident && new_size <= 512) {
    uint8_t *comb = malloc((size_t)new_size);
    if (!comb) {
      stream_free(&st); free(rec); pthread_mutex_unlock(&v->wmtx); return -ENOMEM;
    }
    if (old_size) memcpy(comb, st.rdata, (size_t)old_size);
    memcpy(comb + old_size, buf, len);
    rc = rec_set_resident_attr(rec, v->recsz, ATTR_DATA, NULL,
                               comb, (uint32_t)new_size, 0);
    free(comb);
    if (rc == 0) {
      new_alloc = (new_size + 7u) & ~7ULL;
      goto update_meta;
    }
    if (rc != -ENOSPC) {
      stream_free(&st); free(rec); pthread_mutex_unlock(&v->wmtx); return rc;
    }
  }

  /* Non-resident path (or converting resident -> non-resident). */
  runlist_t rl = {0};
  uint64_t cur_alloc = 0;
  if (!st.resident) {
    rl = st.rl;
    memset(&st.rl, 0, sizeof(st.rl));
    for (size_t i = 0; i < rl.n; i++) cur_alloc += rl.r[i].len * v->clus;
  }
  uint64_t want_clus = (new_size + v->clus - 1) / v->clus;
  uint64_t have_clus = cur_alloc / v->clus;
  if (want_clus > have_clus) {
    uint64_t hint = rl.n ? (rl.r[rl.n - 1].lcn + rl.r[rl.n - 1].len) : 32;
    rc = alloc_clusters(v, want_clus - have_clus, hint, have_clus, &rl);
    if (rc) {
      rl_free(&rl); stream_free(&st); free(rec);
      pthread_mutex_unlock(&v->wmtx); return rc;
    }
    cur_alloc = want_clus * v->clus;
  }

  if (st.resident && old_size > 0) {
    rc = rl_write(v, &rl, 0, st.rdata, (size_t)old_size);
    if (rc) {
      rl_free(&rl); stream_free(&st); free(rec);
      pthread_mutex_unlock(&v->wmtx); return rc;
    }
  }
  rc = rl_write(v, &rl, old_size, buf, len);
  if (rc == 0) {
    uint64_t tail = new_size % v->clus;
    if (tail) {
      size_t zlen = (size_t)(v->clus - tail);
      uint8_t *z = calloc(1, zlen);
      if (z) { (void)rl_write(v, &rl, new_size, z, zlen); free(z); }
    }
    rc = rec_set_nonres_attr(rec, v->recsz, ATTR_DATA, NULL, &rl,
                             cur_alloc, new_size, new_size);
  }
  new_alloc = cur_alloc;
  rl_free(&rl);
  if (rc) {
    stream_free(&st); free(rec); pthread_mutex_unlock(&v->wmtx); return rc;
  }

update_meta:
  stream_free(&st);
  uint64_t nt_time = now_ntfs_time();
  uint32_t fn_off = 0;
  attr_t fn_a;
  if (rec_find_attr(rec, v->recsz, ATTR_FILE_NAME, NULL, &fn_off, &fn_a) == 0 &&
      !fn_a.nonres && rd32(fn_a.p + 0x10) >= 0x42) {
    uint8_t *fn_val = (uint8_t *)(fn_a.p + rd16(fn_a.p + 0x14));
    wr64(fn_val + 0x10, nt_time);
    wr64(fn_val + 0x18, nt_time);
    wr64(fn_val + 0x28, new_alloc);
    wr64(fn_val + 0x30, new_size);
  }
  rc = mft_write(v, recno, rec);
  free(rec);
  if (rc == 0 && dir_rec) {
    (void)dir_index_update_size(v, dir_rec, recno, new_alloc, new_size, nt_time);
  }
  pthread_mutex_unlock(&v->wmtx);
  return rc;
}

int ntfs_file_truncate_zero(ntfs_vol_t *v, uint64_t dir_rec, uint64_t recno) {
  if (!v) return -EINVAL;
  if (v->dirty) return -EROFS;

  pthread_mutex_lock(&v->wmtx);
  uint8_t *rec = malloc(v->recsz);
  if (!rec) { pthread_mutex_unlock(&v->wmtx); return -ENOMEM; }
  int rc = mft_read(v, recno, rec);
  if (rc) { free(rec); pthread_mutex_unlock(&v->wmtx); return rc; }
  if (rd16(rec + 0x16) & 0x0002) {
    free(rec); pthread_mutex_unlock(&v->wmtx); return -EISDIR;
  }
  if (rec_find_attr(rec, v->recsz, ATTR_ATTR_LIST, NULL, NULL, NULL) == 0) {
    free(rec); pthread_mutex_unlock(&v->wmtx); return -ENOTSUP;
  }

  stream_t st;
  rc = load_stream(v, rec, recno, ATTR_DATA, NULL, &st);
  if (rc == 0) {
    if (!st.resident && st.rl.n > 0) {
      rc = free_runlist_clusters(v, &st.rl);
    }
    stream_free(&st);
  } else if (rc == -ENOENT) {
    rc = 0;
  }
  if (rc == 0)
    rc = rec_set_resident_attr(rec, v->recsz, ATTR_DATA, NULL, NULL, 0, 0);

  uint64_t nt_time = now_ntfs_time();
  uint32_t fn_off = 0;
  attr_t fn_a;
  if (rc == 0 &&
      rec_find_attr(rec, v->recsz, ATTR_FILE_NAME, NULL, &fn_off, &fn_a) == 0 &&
      !fn_a.nonres && rd32(fn_a.p + 0x10) >= 0x42) {
    uint8_t *fn_val = (uint8_t *)(fn_a.p + rd16(fn_a.p + 0x14));
    wr64(fn_val + 0x10, nt_time);
    wr64(fn_val + 0x18, nt_time);
    wr64(fn_val + 0x28, 0);
    wr64(fn_val + 0x30, 0);
  }
  if (rc == 0) rc = mft_write(v, recno, rec);
  free(rec);
  if (rc == 0 && dir_rec)
    (void)dir_index_update_size(v, dir_rec, recno, 0, 0, nt_time);
  pthread_mutex_unlock(&v->wmtx);
  return rc;
}

/* ── streaming writer ──────────────────────────────────────────────────── */

/* Grow the file's allocation so it can hold `need_clus` clusters.  The exact
 * requirement is allocated first; a read-ahead of up to 25% (bounded by the
 * caller's size hint) is added on a best-effort basis so a multi-GB copy does
 * not allocate on every chunk. */
static int writer_grow(ntfs_writer_t *w, uint64_t need_clus) {
  ntfs_vol_t *v = w->v;
  uint64_t have = w->alloc_size / v->clus;
  if (need_clus <= have) return 0;

  uint64_t hint_lcn = 0;
  if (w->rl.n) {
    const run_t *last = &w->rl.r[w->rl.n - 1];
    if (last->lcn != LCN_SPARSE) hint_lcn = last->lcn + last->len;
  }

  int rc = alloc_clusters_cached(v, need_clus - have, hint_lcn, have, &w->rl);
  if (rc) return rc;
  w->alloc_size = need_clus * v->clus;

  uint64_t ahead = need_clus / 4;
  if (ahead < 64) ahead = 64;                 /* 256 KiB at 4K clusters */
  if (ahead > 16384) ahead = 16384;           /* 64 MiB at 4K clusters */
  uint64_t want = need_clus + ahead;
  if (w->hint_size) {
    uint64_t hint_clus = (w->hint_size + v->clus - 1) / v->clus;
    if (hint_clus >= need_clus && want > hint_clus) want = hint_clus;
  }
  if (want > need_clus) {
    hint_lcn = 0;
    if (w->rl.n) {
      const run_t *last = &w->rl.r[w->rl.n - 1];
      if (last->lcn != LCN_SPARSE) hint_lcn = last->lcn + last->len;
    }
    if (alloc_clusters_cached(v, want - need_clus, hint_lcn, need_clus,
                              &w->rl) == 0)
      w->alloc_size = want * v->clus;
  }
  return 0;
}

int ntfs_writer_open(ntfs_vol_t *v, uint64_t dir_rec, uint64_t recno,
                     uint64_t hint_size, ntfs_writer_t **out) {
  if (!v || !out) return -EINVAL;
  *out = NULL;
  if (v->dirty) return -EROFS;

  ntfs_writer_t *w = calloc(1, sizeof(*w));
  if (!w) return -ENOMEM;
  w->rec = malloc(v->recsz);
  if (!w->rec) { free(w); return -ENOMEM; }
  w->v = v;
  w->recno = recno;
  w->dir_rec = dir_rec;
  w->hint_size = hint_size;

  pthread_mutex_lock(&v->wmtx);
  int rc = mft_read(v, recno, w->rec);
  if (rc) goto fail;
  if (rd16(w->rec + 0x16) & 0x0002) { rc = -EISDIR; goto fail; }
  if (rec_find_attr(w->rec, v->recsz, ATTR_ATTR_LIST, NULL, NULL, NULL) == 0) {
    rc = -ENOTSUP;
    goto fail;
  }

  stream_t st;
  memset(&st, 0, sizeof(st));
  rc = load_stream(v, w->rec, recno, ATTR_DATA, NULL, &st);
  if (rc == -ENOENT) {
    rc = 0;
    memset(&st, 0, sizeof(st));
    st.resident = 1;                /* no $DATA yet: start out resident */
  }
  if (rc) goto fail;
  if (st.flags & (0x0001 | 0x4000 | 0x00FF)) {
    stream_free(&st);
    rc = -ENOTSUP;
    goto fail;
  }

  if (st.resident) {
    /* Keep tiny files resident; anything larger goes through the cluster
     * path on the first write. */
    if (st.rlen > 512) {
      stream_free(&st);
      rc = -ENOTSUP;
      goto fail;
    }
    w->resident = 1;
    w->rlen = st.rlen;
    if (w->rlen) memcpy(w->rbuf, st.rdata, (size_t)w->rlen);
    w->size = w->rlen;
    w->alloc_size = 0;
  } else {
    w->rl = st.rl;
    memset(&st.rl, 0, sizeof(st.rl));
    w->size = st.data_size;
    w->alloc_size = st.alloc_size;
    for (size_t i = 0; i < w->rl.n; i++) w->orig_clus += w->rl.r[i].len;
  }
  stream_free(&st);
  pthread_mutex_unlock(&v->wmtx);
  *out = w;
  return 0;

fail:
  pthread_mutex_unlock(&v->wmtx);
  free(w->rec);
  free(w);
  return rc;
}

int ntfs_writer_write(ntfs_writer_t *w, const void *buf, size_t len) {
  if (!w || (len && !buf)) return -EINVAL;
  if (w->failed) return -EIO;
  if (len == 0) return 0;

  ntfs_vol_t *v = w->v;
  pthread_mutex_lock(&v->wmtx);
  int rc = 0;

  if (w->resident) {
    if (w->rlen + len <= 512) {
      memcpy(w->rbuf + w->rlen, buf, len);
      w->rlen += len;
      w->size = w->rlen;
      pthread_mutex_unlock(&v->wmtx);
      return 0;
    }
    /* Convert the buffered resident stream to a non-resident one. */
    uint64_t total = w->rlen + len;
    uint64_t need_clus = (total + v->clus - 1) / v->clus;
    rc = writer_grow(w, need_clus);
    if (rc == 0 && w->rlen)
      rc = rl_write(v, &w->rl, 0, w->rbuf, (size_t)w->rlen);
    if (rc == 0)
      rc = rl_write(v, &w->rl, w->rlen, buf, len);
    if (rc == 0) {
      w->size = total;
      w->rlen = 0;
      w->resident = 0;
    }
  } else {
    uint64_t end = w->size + len;
    uint64_t need_clus = (end + v->clus - 1) / v->clus;
    rc = writer_grow(w, need_clus);
    if (rc == 0) rc = rl_write(v, &w->rl, w->size, buf, len);
    if (rc == 0) w->size = end;
  }

  if (rc) w->failed = 1;
  pthread_mutex_unlock(&v->wmtx);
  return rc;
}

int ntfs_writer_finish(ntfs_writer_t *w) {
  if (!w) return -EINVAL;
  ntfs_vol_t *v = w->v;
  int rc = w->failed ? -EIO : 0;

  pthread_mutex_lock(&v->wmtx);
  if (rc == 0 && w->resident) {
    rc = rec_set_resident_attr(w->rec, v->recsz, ATTR_DATA, NULL,
                               w->rlen ? w->rbuf : NULL, (uint32_t)w->rlen, 0);
    w->alloc_size = (w->rlen + 7u) & ~7ULL;
    w->size = w->rlen;
  } else if (rc == 0) {
    /* Release the read-ahead clusters past the real end of the file. */
    uint64_t keep = (w->size + v->clus - 1) / v->clus;
    rc = rl_trim(v, &w->rl, keep);
    if (rc == 0) w->alloc_size = keep * v->clus;
    if (rc == 0 && w->size) {
      uint64_t tail = w->size % v->clus;
      if (tail) {
        size_t zlen = (size_t)(v->clus - tail);
        uint8_t *z = calloc(1, zlen);
        if (!z) rc = -ENOMEM;
        else {
          rc = rl_write(v, &w->rl, w->size, z, zlen);
          free(z);
        }
      }
    }
    if (rc == 0)
      rc = rec_set_nonres_attr(w->rec, v->recsz, ATTR_DATA, NULL, &w->rl,
                               w->alloc_size, w->size, w->size);
  }

  if (rc == 0) {
    uint64_t nt_time = now_ntfs_time();
    uint32_t fn_off = 0;
    attr_t fn_a;
    if (rec_find_attr(w->rec, v->recsz, ATTR_FILE_NAME, NULL, &fn_off,
                      &fn_a) == 0 && !fn_a.nonres &&
        rd32(fn_a.p + 0x10) >= 0x42) {
      uint8_t *fn_val = (uint8_t *)(fn_a.p + rd16(fn_a.p + 0x14));
      wr64(fn_val + 0x10, nt_time);
      wr64(fn_val + 0x18, nt_time);
      wr64(fn_val + 0x28, w->alloc_size);
      wr64(fn_val + 0x30, w->size);
    }
    /* Make the cluster allocations durable before the MFT record starts
     * pointing at them. */
    rc = vol_bitmap_flush(v);
    if (rc == 0) rc = mft_write(v, w->recno, w->rec);
    if (rc == 0 && w->dir_rec)
      (void)dir_index_update_size(v, w->dir_rec, w->recno, w->alloc_size,
                                  w->size, nt_time);
  }

  pthread_mutex_unlock(&v->wmtx);
  rl_free(&w->rl);
  free(w->rec);
  free(w);
  return rc;
}

void ntfs_writer_abort(ntfs_writer_t *w) {
  if (!w) return;
  ntfs_vol_t *v = w->v;
  pthread_mutex_lock(&v->wmtx);
  if (!w->resident && w->rl.n) (void)rl_trim(v, &w->rl, w->orig_clus);
  (void)vol_bitmap_flush(v);
  pthread_mutex_unlock(&v->wmtx);
  rl_free(&w->rl);
  free(w->rec);
  free(w);
}

static int count_dir_cb(void *ctx, const ntfs_dirent_t *ent) {
  (void)ent;
  (*(int *)ctx)++;
  return 1;
}

int ntfs_unlink_entry(ntfs_vol_t *v, uint64_t dir_rec, const char *name) {
  if (!v || !name || !name[0] || !strcmp(name, ".") || !strcmp(name, ".."))
    return -EINVAL;
  if (v->dirty) return -EROFS;

  pthread_mutex_lock(&v->wmtx);
  ntfs_dirent_t ent;
  int rc = ntfs_dir_lookup(v, dir_rec, name, &ent);
  if (rc) { pthread_mutex_unlock(&v->wmtx); return rc; }
  if (ent.rec < 24) { pthread_mutex_unlock(&v->wmtx); return -EPERM; }

  if (ent.is_dir) {
    int count = 0;
    rc = ntfs_dir_foreach(v, ent.rec, count_dir_cb, &count);
    if (rc < 0) { pthread_mutex_unlock(&v->wmtx); return rc; }
    if (count > 0) { pthread_mutex_unlock(&v->wmtx); return -ENOTEMPTY; }
  }

  uint8_t *rec = malloc(v->recsz);
  if (!rec) { pthread_mutex_unlock(&v->wmtx); return -ENOMEM; }
  rc = mft_read(v, ent.rec, rec);
  if (rc) { free(rec); pthread_mutex_unlock(&v->wmtx); return rc; }
  if (rec_find_attr(rec, v->recsz, ATTR_ATTR_LIST, NULL, NULL, NULL) == 0) {
    free(rec); pthread_mutex_unlock(&v->wmtx); return -ENOTSUP;
  }

  rc = dir_index_remove(v, dir_rec, ent.name, ent.rec);
  if (rc) { free(rec); pthread_mutex_unlock(&v->wmtx); return rc; }

  /* Free any non-resident $DATA or $INDEX_ALLOCATION clusters. */
  stream_t st;
  if (load_stream(v, rec, ent.rec, ATTR_DATA, NULL, &st) == 0) {
    if (!st.resident) (void)free_runlist_clusters(v, &st.rl);
    stream_free(&st);
  }
  if (load_stream(v, rec, ent.rec, ATTR_INDEX_ALLOC, "$I30", &st) == 0) {
    if (!st.resident) (void)free_runlist_clusters(v, &st.rl);
    stream_free(&st);
  }
  if (load_stream(v, rec, ent.rec, ATTR_BITMAP, "$I30", &st) == 0) {
    if (!st.resident) (void)free_runlist_clusters(v, &st.rl);
    stream_free(&st);
  }

  rc = mft_free_record(v, ent.rec, rec);
  free(rec);
  pthread_mutex_unlock(&v->wmtx);
  return rc;
}

int ntfs_rename_entry(ntfs_vol_t *v, uint64_t old_dir_rec,
                      const char *old_name, uint64_t new_dir_rec,
                      const char *new_name) {
  if (!v || !old_name || !new_name || !old_name[0] || !new_name[0] ||
      !strcmp(new_name, ".") || !strcmp(new_name, "..") ||
      strchr(new_name, '/'))
    return -EINVAL;
  if (v->dirty) return -EROFS;

  pthread_mutex_lock(&v->wmtx);
  ntfs_dirent_t ent;
  int rc = ntfs_dir_lookup(v, old_dir_rec, old_name, &ent);
  if (rc) { pthread_mutex_unlock(&v->wmtx); return rc; }
  if (ent.rec < 24) { pthread_mutex_unlock(&v->wmtx); return -EPERM; }

  ntfs_dirent_t clash;
  int lrc = ntfs_dir_lookup(v, new_dir_rec, new_name, &clash);
  if (lrc == 0 && clash.rec != ent.rec) {
    pthread_mutex_unlock(&v->wmtx);
    return -EEXIST;
  }

  uint8_t *drec = malloc(v->recsz);
  uint8_t *rec = malloc(v->recsz);
  if (!drec || !rec) {
    free(drec); free(rec);
    pthread_mutex_unlock(&v->wmtx);
    return -ENOMEM;
  }
  rc = mft_read(v, new_dir_rec, drec);
  if (rc == 0) rc = mft_read(v, ent.rec, rec);
  if (rc) {
    free(drec); free(rec);
    pthread_mutex_unlock(&v->wmtx);
    return rc;
  }
  uint16_t dseq = rd16(drec + 0x10);
  uint64_t parent_ref = (new_dir_rec & 0xFFFFFFFFFFFFULL) | ((uint64_t)dseq << 48);
  free(drec);

  uint16_t fseq = rd16(rec + 0x10);
  uint64_t file_ref = (ent.rec & 0xFFFFFFFFFFFFULL) | ((uint64_t)fseq << 48);

  uint64_t alloc_sz = ent.size, data_sz = ent.size;
  stream_t dst;
  if (!ent.is_dir && load_stream(v, rec, ent.rec, ATTR_DATA, NULL, &dst) == 0) {
    alloc_sz = dst.alloc_size;
    data_sz = dst.data_size;
    stream_free(&dst);
  }

  uint64_t nt_time = now_ntfs_time();
  uint8_t fn_key[600];
  uint32_t fn_len = 0;
  rc = build_filename_key(parent_ref, new_name, alloc_sz, data_sz, nt_time,
                          ent.is_dir, fn_key, &fn_len);
  if (rc) { free(rec); pthread_mutex_unlock(&v->wmtx); return rc; }

  rc = dir_index_remove(v, old_dir_rec, ent.name, ent.rec);
  if (rc) { free(rec); pthread_mutex_unlock(&v->wmtx); return rc; }

  rc = dir_index_insert(v, new_dir_rec, file_ref, fn_key, fn_len);
  if (rc) {
    /* Roll back old directory entry on failure. */
    uint8_t old_key[600];
    uint32_t old_klen = 0;
    uint64_t old_pref = (old_dir_rec & 0xFFFFFFFFFFFFULL);
    if (build_filename_key(old_pref, ent.name, alloc_sz, data_sz, nt_time,
                           ent.is_dir, old_key, &old_klen) == 0)
      (void)dir_index_insert(v, old_dir_rec, file_ref, old_key, old_klen);
    free(rec);
    pthread_mutex_unlock(&v->wmtx);
    return rc;
  }

  /* Remove any secondary (e.g. DOS 8.3) FILE_NAME attributes and replace with
   * the new Win32&DOS FILE_NAME attribute. */
  for (;;) {
    uint32_t fn_off = 0;
    attr_t fn_a;
    if (rec_find_attr(rec, v->recsz, ATTR_FILE_NAME, NULL, &fn_off, &fn_a) != 0)
      break;
    if (rec_remove_attr(rec, v->recsz, fn_off, fn_a.len) != 0)
      break;
  }
  rc = rec_set_resident_attr(rec, v->recsz, ATTR_FILE_NAME, NULL,
                             fn_key, fn_len, 1);
  if (rc == 0) rc = mft_write(v, ent.rec, rec);
  free(rec);
  pthread_mutex_unlock(&v->wmtx);
  return rc;
}
