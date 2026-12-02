/*
 * ntfs.c - HTTP front end for NTFS USB/HDD support (read/write when the volume is clean) (see ntfs.h).
 *
 * Locking model
 *   g_mtx      volume table (slots, refcounts).  Held only for short,
 *              non-blocking sections - never during device I/O.
 *   g_scan_mtx serialises device scans (they do I/O).
 *   g_job.mtx  copy-job state shared with /api/ntfs/progress.
 * Every request takes a reference on the volume it uses, so a re-scan that
 * drops a vanished device can never close a file descriptor that a download
 * or copy is still reading from.  ntfs_core is lock-free, so listings and
 * downloads run concurrently with a copy job.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>

#include "appinst_direct.h"
#include "ntfs.h"
#include "ntfs_core.h"
#include "paths.h"
#include "pkg_file.h"
#include "websrv.h"

#define NTFS_MAX_VOLS        16
#define NTFS_SCAN_MIN_MS     1500
#define NTFS_COPY_CHUNK      (4u << 20)
#define NTFS_FSYNC_EVERY     (256ull << 20)
#define NTFS_MAX_BODY        65536u
#define NTFS_MAX_DEPTH       64
#define NTFS_PATH_BUF        2048
#define NTFS_TMP_DIR         DOSYAHAN_DATA_DIR "/ntfs_tmp"

/* Host tests point the scanner at a directory of symlinks to image files. */
#ifdef NTFS_TEST_HOOKS
#define DEV_DIR (getenv("NTFS_DEV_DIR") ? getenv("NTFS_DEV_DIR") : "/dev")
#undef NTFS_TMP_DIR
#define NTFS_TMP_DIR (getenv("NTFS_TMP_DIR") ? getenv("NTFS_TMP_DIR") : "/tmp/ntfs_tmp")
#else
#define DEV_DIR "/dev"
#endif

/* ── small utilities ────────────────────────────────────────────────────── */

/* Plain ASCII classification: avoids the libc locale (thread-local) tables. */
static inline int is_digit(int c) { return c >= '0' && c <= '9'; }
static inline int is_alnum(int c) {
  return is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static int64_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Largest length <= max that does not cut a UTF-8 sequence in half. */
static size_t utf8_cut(const char *s, size_t max) {
  size_t n = strlen(s);
  if (n <= max) return n;
  while (max > 0 && ((unsigned char)s[max] & 0xC0) == 0x80) max--;
  return max;
}

/* The destination filesystem limits names to 255 bytes, NTFS allows 255
 * UTF-16 units (up to 765 UTF-8 bytes).  Shorten while keeping the extension
 * and make the result unique with a hash of the full name. */
static void fit_name(const char *name, char *out, size_t outsz) {
  size_t n = strlen(name);
  if (n <= 255 && n < outsz) {
    memcpy(out, name, n + 1);
    return;
  }
  uint32_t h = 2166136261u;
  for (const char *p = name; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
  const char *dot = strrchr(name, '.');
  size_t ext = (dot && dot != name && strlen(dot) <= 16) ? strlen(dot) : 0;
  char tag[16];
  int tl = snprintf(tag, sizeof(tag), "~%06x", h & 0xFFFFFFu);
  size_t room = 255 - ext - (size_t)tl;
  size_t keep = utf8_cut(name, room);
  memcpy(out, name, keep);
  memcpy(out + keep, tag, (size_t)tl);
  if (ext) memcpy(out + keep + tl, dot, ext);
  out[keep + tl + ext] = '\0';
}

static int safe_component(const char *n) {
  return n[0] && strcmp(n, ".") != 0 && strcmp(n, "..") != 0 && !strchr(n, '/');
}

/* Absolute path, no ".." components. */
static int dst_path_ok(const char *p) {
  if (p[0] != '/') return 0;
  const char *s = p;
  while (*s) {
    while (*s == '/') s++;
    const char *e = s;
    while (*e && *e != '/') e++;
    if (e - s == 2 && s[0] == '.' && s[1] == '.') return 0;
    s = e;
  }
  return 1;
}

static const char *errno_text(int e) {
  switch (e) {
    case ENOENT:       return "not found";
    case ENOTDIR:      return "not a directory";
    case EISDIR:       return "is a directory";
    case ENOTSUP:      return "compressed or encrypted file not supported";
    case EIO:          return "read error (damaged or removed disk)";
    case ENOSPC:       return "no space left on destination";
    case ENAMETOOLONG: return "name too long";
    case EINVAL:       return "invalid request";
    case ENODEV:       return "disk changed or removed";
    default:           return strerror(e);
  }
}

static int status_for(int neg_errno) {
  switch (-neg_errno) {
    case ENOENT: case ENOTDIR: return 404;
    case EINVAL: case ENAMETOOLONG: case EISDIR: return 400;
    case ENOTSUP: return 415;
    default: return 500;
  }
}

static int send_err(int fd, int status, const char *msg) {
  return websrv_send_error_json(fd, status, msg);
}

static int send_errno(int fd, int neg_errno) {
  return send_err(fd, status_for(neg_errno), errno_text(-neg_errno));
}

/* ── growable JSON buffer ───────────────────────────────────────────────── */

typedef struct {
  char  *data;
  size_t len, cap;
  int    oom;
} jbuf_t;

static void jb_grow(jbuf_t *b, size_t add) {
  if (b->oom) return;
  if (b->len + add + 1 <= b->cap) return;
  size_t nc = b->cap ? b->cap : 4096;
  while (nc < b->len + add + 1) nc *= 2;
  char *p = realloc(b->data, nc);
  if (!p) { b->oom = 1; return; }
  b->data = p;
  b->cap = nc;
}

static void jb_cat(jbuf_t *b, const char *s) {
  size_t n = strlen(s);
  jb_grow(b, n);
  if (b->oom) return;
  memcpy(b->data + b->len, s, n + 1);
  b->len += n;
}

static void jb_fmt(jbuf_t *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void jb_fmt(jbuf_t *b, const char *fmt, ...) {
  char tmp[256];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
  va_end(ap);
  if (n < 0) return;
  if ((size_t)n < sizeof(tmp)) { jb_cat(b, tmp); return; }
  char *big = malloc((size_t)n + 1);
  if (!big) { b->oom = 1; return; }
  va_start(ap, fmt);
  vsnprintf(big, (size_t)n + 1, fmt, ap);
  va_end(ap);
  jb_cat(b, big);
  free(big);
}

/* JSON string literal; bytes >= 0x80 pass through (UTF-8). */
static void jb_str(jbuf_t *b, const char *s) {
  jb_cat(b, "\"");
  char run[256];
  size_t rn = 0;
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    if (c == '"' || c == '\\') {
      if (rn + 2 >= sizeof(run)) { run[rn] = 0; jb_cat(b, run); rn = 0; }
      run[rn++] = '\\';
      run[rn++] = (char)c;
    } else if (c < 0x20) {
      char esc[8];
      snprintf(esc, sizeof(esc), "\\u%04x", c);
      run[rn] = 0; jb_cat(b, run); rn = 0;
      jb_cat(b, esc);
    } else {
      if (rn + 1 >= sizeof(run)) { run[rn] = 0; jb_cat(b, run); rn = 0; }
      run[rn++] = (char)c;
    }
  }
  run[rn] = 0;
  jb_cat(b, run);
  jb_cat(b, "\"");
}

static int send_json(int fd, int status, jbuf_t *b) {
  int rc;
  if (b->oom || !b->data) rc = send_err(fd, 500, "out of memory");
  else rc = websrv_send(fd, status, "application/json", b->data, b->len);
  free(b->data);
  memset(b, 0, sizeof(*b));
  return rc;
}

/* ── minimal JSON object reader (flat objects) ──────────────────────────── */

typedef struct { const char *s; size_t n, i; } jr_t;

static void jr_ws(jr_t *r) {
  while (r->i < r->n && (r->s[r->i] == ' ' || r->s[r->i] == '\t' ||
                         r->s[r->i] == '\n' || r->s[r->i] == '\r'))
    r->i++;
}

static void put_utf8(uint32_t c, char *out, size_t cap, size_t *o) {
  char t[4];
  size_t n;
  if (c < 0x80) { t[0] = (char)c; n = 1; }
  else if (c < 0x800) { t[0] = (char)(0xC0 | (c >> 6)); t[1] = (char)(0x80 | (c & 63)); n = 2; }
  else if (c < 0x10000) {
    t[0] = (char)(0xE0 | (c >> 12)); t[1] = (char)(0x80 | ((c >> 6) & 63));
    t[2] = (char)(0x80 | (c & 63)); n = 3;
  } else {
    t[0] = (char)(0xF0 | (c >> 18)); t[1] = (char)(0x80 | ((c >> 12) & 63));
    t[2] = (char)(0x80 | ((c >> 6) & 63)); t[3] = (char)(0x80 | (c & 63)); n = 4;
  }
  if (*o + n < cap) { memcpy(out + *o, t, n); *o += n; }
  else *o = cap;                                   /* mark overflow */
}

static int hex4(const char *p, uint32_t *v) {
  uint32_t x = 0;
  for (int i = 0; i < 4; i++) {
    char c = p[i];
    x <<= 4;
    if (c >= '0' && c <= '9') x |= (uint32_t)(c - '0');
    else if (c >= 'a' && c <= 'f') x |= (uint32_t)(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F') x |= (uint32_t)(c - 'A' + 10);
    else return -1;
  }
  *v = x;
  return 0;
}

/* Parses a string at r->i (which must be '"').  out may be NULL to skip. */
static int jr_string(jr_t *r, char *out, size_t cap) {
  size_t o = 0;
  if (r->i >= r->n || r->s[r->i] != '"') return -1;
  r->i++;
  while (r->i < r->n) {
    unsigned char c = (unsigned char)r->s[r->i++];
    if (c == '"') {
      if (out) { if (o >= cap) return -1; out[o] = '\0'; }
      return 0;
    }
    if (c == '\\') {
      if (r->i >= r->n) return -1;
      char e = r->s[r->i++];
      uint32_t cp;
      switch (e) {
        case '"': cp = '"'; break;
        case '\\': cp = '\\'; break;
        case '/': cp = '/'; break;
        case 'b': cp = 8; break;
        case 'f': cp = 12; break;
        case 'n': cp = 10; break;
        case 'r': cp = 13; break;
        case 't': cp = 9; break;
        case 'u':
          if (r->i + 4 > r->n || hex4(r->s + r->i, &cp)) return -1;
          r->i += 4;
          if (cp >= 0xD800 && cp <= 0xDBFF && r->i + 6 <= r->n &&
              r->s[r->i] == '\\' && r->s[r->i + 1] == 'u') {
            uint32_t lo;
            if (hex4(r->s + r->i + 2, &lo) == 0 && lo >= 0xDC00 && lo <= 0xDFFF) {
              cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
              r->i += 6;
            }
          }
          break;
        default: return -1;
      }
      if (out) { put_utf8(cp, out, cap, &o); if (o >= cap) return -1; }
    } else if (out) {
      if (o + 1 >= cap) return -1;
      out[o++] = (char)c;
    }
  }
  return -1;
}

static int jr_skip_value(jr_t *r, int depth) {
  jr_ws(r);
  if (r->i >= r->n || depth > 8) return -1;
  char c = r->s[r->i];
  if (c == '"') return jr_string(r, NULL, 0);
  if (c == '{' || c == '[') {
    char close = c == '{' ? '}' : ']';
    r->i++;
    jr_ws(r);
    if (r->i < r->n && r->s[r->i] == close) { r->i++; return 0; }
    for (;;) {
      jr_ws(r);
      if (c == '{') {
        if (jr_string(r, NULL, 0)) return -1;
        jr_ws(r);
        if (r->i >= r->n || r->s[r->i++] != ':') return -1;
      }
      if (jr_skip_value(r, depth + 1)) return -1;
      jr_ws(r);
      if (r->i >= r->n) return -1;
      if (r->s[r->i] == ',') { r->i++; continue; }
      if (r->s[r->i] == close) { r->i++; return 0; }
      return -1;
    }
  }
  while (r->i < r->n && r->s[r->i] != ',' && r->s[r->i] != '}' &&
         r->s[r->i] != ']' && r->s[r->i] != ' ' && r->s[r->i] != '\n' &&
         r->s[r->i] != '\r' && r->s[r->i] != '\t')
    r->i++;
  return 0;
}

/* Looks up `key` in the top-level object.  Returns 1 if found (value stored
 * in val as text: decoded for strings, raw token for numbers/booleans),
 * 0 if absent, -1 on malformed JSON or an over-long value. */
static int json_get(const char *s, size_t n, const char *key, char *val,
                    size_t cap) {
  jr_t r = { s, n, 0 };
  char k[64];
  jr_ws(&r);
  if (r.i >= r.n || r.s[r.i++] != '{') return -1;
  jr_ws(&r);
  if (r.i < r.n && r.s[r.i] == '}') return 0;
  for (;;) {
    jr_ws(&r);
    if (jr_string(&r, k, sizeof(k))) return -1;
    jr_ws(&r);
    if (r.i >= r.n || r.s[r.i++] != ':') return -1;
    jr_ws(&r);
    if (!strcmp(k, key)) {
      if (r.i < r.n && r.s[r.i] == '"') {
        if (jr_string(&r, val, cap)) return -1;
      } else {
        size_t st = r.i;
        if (jr_skip_value(&r, 0)) return -1;
        size_t len = r.i - st;
        if (len >= cap) return -1;
        memcpy(val, r.s + st, len);
        val[len] = '\0';
      }
      return 1;
    }
    if (jr_skip_value(&r, 0)) return -1;
    jr_ws(&r);
    if (r.i >= r.n) return -1;
    if (r.s[r.i] == ',') { r.i++; continue; }
    return 0;
  }
}

static int json_get_int(const char *s, size_t n, const char *key, int *out) {
  char v[32];
  int rc = json_get(s, n, key, v, sizeof(v));
  if (rc <= 0) return rc;
  if (!strcmp(v, "true")) { *out = 1; return 1; }
  if (!strcmp(v, "false") || !strcmp(v, "null")) { *out = 0; return 1; }
  char *end;
  long x = strtol(v, &end, 10);
  if (end == v) return -1;
  *out = (int)x;
  return 1;
}

/* Reads the rest of a request body the HTTP loop has not consumed yet. */
static int read_body(const http_request_t *req, const char *init, size_t init_n,
                     size_t content_size, char **out, size_t *outn) {
  *out = NULL;
  *outn = 0;
  if (content_size > NTFS_MAX_BODY) {
    websrv_conn_set_keep_alive(0);
    send_err(req->fd, 413, "request body too large");
    return -1;
  }
  char *b = malloc(content_size + 1);
  if (!b) { send_err(req->fd, 500, "out of memory"); return -1; }
  size_t got = init_n < content_size ? init_n : content_size;
  if (got) memcpy(b, init, got);
  while (got < content_size) {
    ssize_t n = recv(req->fd, b + got, content_size - got, 0);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) {
      free(b);
      websrv_conn_set_keep_alive(0);
      send_err(req->fd, 400, "incomplete request body");
      return -1;
    }
    got += (size_t)n;
  }
  b[content_size] = '\0';
  *out = b;
  *outn = content_size;
  return 0;
}

/* ── volume table ───────────────────────────────────────────────────────── */

typedef struct {
  ntfs_vol_t *vol;
  int         refs;
  int         dead;
  uint64_t    serial;
  char        dev[96];       /* "/dev/da0" or "/dev/da0@1048576" */
  char        src[96];       /* "/dev/da0" (device node it was found on) */
  uint64_t    part_off;
  int         writable;
  int         open_rw;
  ntfs_vol_info_t info;
} slot_t;

static slot_t          g_slot[NTFS_MAX_VOLS];
static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_scan_mtx = PTHREAD_MUTEX_INITIALIZER;
static int64_t         g_last_scan_ms = -1000000;

static void slot_reap_locked(slot_t *s) {
  if (s->vol && s->dead && s->refs == 0) {
    ntfs_vol_close(s->vol);
    memset(s, 0, sizeof(*s));
  }
}

static ntfs_vol_t *vol_acquire(int idx) {
  ntfs_vol_t *v = NULL;
  pthread_mutex_lock(&g_mtx);
  if (idx >= 0 && idx < NTFS_MAX_VOLS && g_slot[idx].vol && !g_slot[idx].dead) {
    g_slot[idx].refs++;
    v = g_slot[idx].vol;
  }
  pthread_mutex_unlock(&g_mtx);
  return v;
}

static void vol_release(int idx) {
  pthread_mutex_lock(&g_mtx);
  if (idx >= 0 && idx < NTFS_MAX_VOLS && g_slot[idx].refs > 0) {
    g_slot[idx].refs--;
    slot_reap_locked(&g_slot[idx]);
  }
  pthread_mutex_unlock(&g_mtx);
}

/* 1 = write blocked; 0 = writable.  `why` explains the actual cause instead of
 * the old catch-all "read-only or dirty" message. */
static int vol_write_blocked(int idx, char *why, size_t why_size) {
  int blocked = 1;
  pthread_mutex_lock(&g_mtx);
  if (idx >= 0 && idx < NTFS_MAX_VOLS && g_slot[idx].vol && !g_slot[idx].dead) {
    if (g_slot[idx].writable) blocked = 0;
    else if (g_slot[idx].info.dirty)
      snprintf(why, why_size, "NTFS dirty flag is set. Run chkdsk /f on Windows (or disable Fast Startup), then reconnect the drive.");
    else
      snprintf(why, why_size, "NTFS volume was opened read-only. Close other users of the drive, check the USB adapter/write-protect switch, then rescan.");
  } else {
    snprintf(why, why_size, "NTFS volume not found");
  }
  pthread_mutex_unlock(&g_mtx);
  return blocked;
}

/* Device node names we are willing to probe: daN, daNsM, daNpM (also ada,
 * nda, nvd, sd).  *part is set when the name carries a slice/partition. */
static int disk_name(const char *n, int *part, char *base, size_t basesz) {
  static const char *const pfx[] = { "da", "ada", "nda", "nvd", "sd" };
  for (size_t k = 0; k < sizeof(pfx) / sizeof(pfx[0]); k++) {
    size_t pl = strlen(pfx[k]);
    if (strncmp(n, pfx[k], pl) != 0) continue;
    const char *p = n + pl;
    if (!is_digit((unsigned char)*p)) continue;
    while (is_digit((unsigned char)*p)) p++;
    size_t bl = (size_t)(p - n);
    if (bl >= basesz) return 0;
    memcpy(base, n, bl);
    base[bl] = '\0';
    *part = 0;
    if (*p == 's' || *p == 'p') {
      p++;
      if (!is_digit((unsigned char)*p)) return 0;
      while (is_digit((unsigned char)*p)) p++;
      *part = 1;
      if (*p >= 'a' && *p <= 'z' && p[1] == '\0') return 0;   /* BSD sub-label */
    }
    return *p == '\0';
  }
  return 0;
}

static int name_cmp(const void *a, const void *b) {
  return strcmp((const char *)a, (const char *)b);
}

typedef char devname_t[64];

/* Devices the user explicitly ejected.  They are not re-probed until the
 * node disappears (unplug) or the user asks for an explicit rescan. */
static char g_ejected[NTFS_MAX_VOLS][96];
static int  g_ejected_n;

static int is_ejected(const char *src) {
  for (int i = 0; i < g_ejected_n; i++) {
    size_t n = strlen(g_ejected[i]);
    if (n && !strncmp(src, g_ejected[i], n)) {
      char c = src[n];
      if (c == '\0' || c == 's' || c == 'p') return 1;
    }
  }
  return 0;
}

static void ejected_prune(void) {
  for (int i = 0; i < g_ejected_n; ) {
    if (access(g_ejected[i], F_OK) != 0) {
      memmove(g_ejected[i], g_ejected[i + 1], (size_t)(g_ejected_n - i - 1) * sizeof(g_ejected[0]));
      g_ejected_n--;
    } else {
      i++;
    }
  }
}

static void ejected_add(const char *src) {
  if (is_ejected(src)) return;
  if (g_ejected_n < NTFS_MAX_VOLS) snprintf(g_ejected[g_ejected_n++], sizeof(g_ejected[0]), "%s", src);
}

static int already_have(const char *src, uint64_t off) {
  int have = 0;
  pthread_mutex_lock(&g_mtx);
  for (int i = 0; i < NTFS_MAX_VOLS; i++)
    if (g_slot[i].vol && !g_slot[i].dead && g_slot[i].part_off == off &&
        !strcmp(g_slot[i].src, src))
      have = 1;
  pthread_mutex_unlock(&g_mtx);
  return have;
}

/* Insert an opened volume; closes it when it is a duplicate or table is full. */
static int slot_add(ntfs_vol_t *v, const char *src, uint64_t off, int rw) {
  ntfs_vol_info_t info;
  ntfs_vol_info(v, &info);
  int idx = -1;
  pthread_mutex_lock(&g_mtx);
  for (int i = 0; i < NTFS_MAX_VOLS; i++)
    if (g_slot[i].vol && !g_slot[i].dead && g_slot[i].serial == info.serial &&
        g_slot[i].info.total_bytes == info.total_bytes)
      idx = -2;                                       /* same volume twice */
  if (idx == -1)
    for (int i = 0; i < NTFS_MAX_VOLS; i++)
      if (!g_slot[i].vol) { idx = i; break; }
  if (idx >= 0) {
    slot_t *s = &g_slot[idx];
    memset(s, 0, sizeof(*s));
    s->vol = v;
    s->serial = info.serial;
    s->info = info;
    s->part_off = off;
    s->writable = rw && !info.dirty;
    s->open_rw = rw;
    snprintf(s->src, sizeof(s->src), "%s", src);
    if (off) snprintf(s->dev, sizeof(s->dev), "%s@%llu", src, (unsigned long long)off);
    else snprintf(s->dev, sizeof(s->dev), "%s", src);
  }
  pthread_mutex_unlock(&g_mtx);
  if (idx < 0) { ntfs_vol_close(v); return -1; }
  return idx;
}

static void scan_devices(int force) {
  pthread_mutex_lock(&g_scan_mtx);
  int64_t t = now_ms();
  if (!force && t - g_last_scan_ms < NTFS_SCAN_MIN_MS) {
    pthread_mutex_unlock(&g_scan_mtx);
    return;
  }
  if (force) g_ejected_n = 0;
  else ejected_prune();

  /* 1) drop volumes whose device went away or changed */
  for (int i = 0; i < NTFS_MAX_VOLS; i++) {
    ntfs_vol_t *v = vol_acquire(i);
    if (!v) continue;
    int alive = ntfs_vol_probe(v) == 0;
    pthread_mutex_lock(&g_mtx);
    if (!alive) g_slot[i].dead = 1;
    if (g_slot[i].refs > 0) g_slot[i].refs--;
    slot_reap_locked(&g_slot[i]);
    pthread_mutex_unlock(&g_mtx);
  }

  /* 2) enumerate candidate device nodes */
  devname_t *names = calloc(256, sizeof(devname_t));
  int nn = 0;
  if (names) {
    DIR *d = opendir(DEV_DIR);
    if (d) {
      struct dirent *de;
      while ((de = readdir(d)) != NULL && nn < 256) {
        int part;
        char base[32];
        if (disk_name(de->d_name, &part, base, sizeof(base)) &&
            strlen(de->d_name) < sizeof(devname_t))
          strcpy(names[nn++], de->d_name);
      }
      closedir(d);
    } else {
      /* /dev not listable: fall back to the classic fixed names */
      for (int dsk = 0; dsk < 8 && nn < 250; dsk++) {
        snprintf(names[nn++], sizeof(devname_t), "da%d", dsk);
        for (int p = 1; p <= 4; p++)
          snprintf(names[nn++], sizeof(devname_t), "da%ds%d", dsk, p);
        for (int p = 1; p <= 8; p++)
          snprintf(names[nn++], sizeof(devname_t), "da%dp%d", dsk, p);
      }
    }
    qsort(names, (size_t)nn, sizeof(devname_t), name_cmp);
  }

  for (int k = 0; k < nn; k++) {
    int part;
    char base[32];
    disk_name(names[k], &part, base, sizeof(base));
    char path[96], src[96];
    snprintf(path, sizeof(path), "%s/%s", DEV_DIR, names[k]);
    snprintf(src, sizeof(src), "%s", path);
    if (is_ejected(src)) continue;
    if (already_have(src, 0)) continue;

    int rw = 1;
    int fd = open(path, O_RDWR);
    if (fd < 0) { rw = 0; fd = open(path, O_RDONLY); }
    if (fd < 0) continue;
    ntfs_vol_t *v = NULL;
    int rc = ntfs_vol_open_fd(fd, 1, 0, 0, &v);
    if (rc == 0) {
      slot_add(v, src, 0, rw);
      continue;
    }
    /* Not NTFS at sector 0.  For a whole disk without partition nodes of its
     * own, read the MBR/GPT ourselves and open each NTFS partition. */
    if (!part) {
      int has_nodes = 0;
      size_t bl = strlen(base);
      for (int j = 0; j < nn; j++)
        if (strncmp(names[j], base, bl) == 0 && names[j][bl] != '\0')
          has_nodes = 1;
      if (!has_nodes) {
        ntfs_part_t parts[16];
        uint32_t ss = ntfs_detect_sector_size(fd);
        int np = ntfs_list_partitions(fd, ss, parts, 16);
        for (int j = 0; j < np; j++) {
          if (already_have(src, parts[j].start)) continue;
          int fd2 = dup(fd);
          if (fd2 < 0) break;
          ntfs_vol_t *pv = NULL;
          if (ntfs_vol_open_fd(fd2, 1, parts[j].start, parts[j].length, &pv) == 0)
            slot_add(pv, src, parts[j].start, rw);
          else
            close(fd2);
        }
      }
    }
    close(fd);
  }
  free(names);
  g_last_scan_ms = now_ms();
  pthread_mutex_unlock(&g_scan_mtx);
}

/* ── /api/ntfs/volumes ──────────────────────────────────────────────────── */

int ntfs_volumes_request(const http_request_t *req) {
  char rescan[8] = {0};
  websrv_get_query_arg(req, "rescan", rescan, sizeof(rescan));
  scan_devices(rescan[0] == '1');

  jbuf_t b = {0};
  jb_cat(&b, "{\"volumes\":[");
  int first = 1;
  pthread_mutex_lock(&g_mtx);
  for (int i = 0; i < NTFS_MAX_VOLS; i++) {
    const slot_t *s = &g_slot[i];
    if (!s->vol || s->dead) continue;
    if (!first) jb_cat(&b, ",");
    first = 0;
    jb_fmt(&b, "{\"vol\":%d,\"dev\":", i);
    jb_str(&b, s->dev);
    jb_cat(&b, ",\"label\":");
    jb_str(&b, s->info.label[0] ? s->info.label : s->dev);
    int64_t fb = ntfs_vol_free_bytes(s->vol);
    uint64_t free_bytes = fb > 0 ? (uint64_t)fb : 0;
    jb_fmt(&b, ",\"totalBytes\":%llu,\"freeBytes\":%llu,\"clusterSize\":%u,"
               "\"dirty\":%s,\"writable\":%s,\"openRw\":%s,\"reason\":\"%s\"}",
           (unsigned long long)s->info.total_bytes,
           (unsigned long long)free_bytes, s->info.cluster_size,
           s->info.dirty ? "true" : "false",
           s->writable ? "true" : "false",
           s->open_rw ? "true" : "false",
           s->info.dirty ? "dirty" : s->writable ? "ok" : "read-only-open");
  }
  pthread_mutex_unlock(&g_mtx);
  jb_cat(&b, "]}");
  return send_json(req->fd, 200, &b);
}

/* ── /api/ntfs/eject ────────────────────────────────────────────────────── */

int ntfs_eject_request(const http_request_t *req) {
  char vbuf[16] = {0};
  websrv_get_query_arg(req, "vol", vbuf, sizeof(vbuf));
  int idx = atoi(vbuf);
  if (idx < 0 || idx >= NTFS_MAX_VOLS) return send_err(req->fd, 400, "invalid volume");

  pthread_mutex_lock(&g_scan_mtx);
  pthread_mutex_lock(&g_mtx);
  slot_t *s = &g_slot[idx];
  if (!s->vol || s->dead) {
    pthread_mutex_unlock(&g_mtx);
    pthread_mutex_unlock(&g_scan_mtx);
    return send_err(req->fd, 404, "volume not found");
  }
  if (s->refs > 0) {
    pthread_mutex_unlock(&g_mtx);
    pthread_mutex_unlock(&g_scan_mtx);
    return send_err(req->fd, 409, "volume busy: finish or cancel active operations first");
  }
  ntfs_vol_t *v = s->vol;
  char src[96], dev[96], label[256];
  snprintf(src, sizeof(src), "%s", s->src);
  snprintf(dev, sizeof(dev), "%s", s->dev);
  snprintf(label, sizeof(label), "%s", s->info.label[0] ? s->info.label : s->dev);
  ejected_add(src);
  memset(s, 0, sizeof(*s));
  pthread_mutex_unlock(&g_mtx);
  pthread_mutex_unlock(&g_scan_mtx);

  /* Flushes the cached $Bitmap and fsyncs/closes the raw device. */
  ntfs_vol_close(v);

  jbuf_t b = {0};
  jb_cat(&b, "{\"ejected\":true,\"vol\":");
  jb_fmt(&b, "%d,\"dev\":", idx);
  jb_str(&b, dev);
  jb_cat(&b, ",\"label\":");
  jb_str(&b, label);
  jb_cat(&b, ",\"safe\":true}");
  return send_json(req->fd, 200, &b);
}

/* ── /api/ntfs/ls ───────────────────────────────────────────────────────── */

typedef struct {
  char    *name;
  uint64_t size;
  int64_t  mtime;
  uint32_t attrs;
  int      is_dir;
  uint64_t rec;
} item_t;

typedef struct {
  item_t *v;
  size_t  n, cap;
  int     oom;
} items_t;

static int items_add(void *ctx, const ntfs_dirent_t *e) {
  items_t *l = ctx;
  if (l->n == l->cap) {
    size_t nc = l->cap ? l->cap * 2 : 256;
    item_t *nv = realloc(l->v, nc * sizeof(item_t));
    if (!nv) { l->oom = 1; return 1; }
    l->v = nv;
    l->cap = nc;
  }
  char *nm = strdup(e->name);
  if (!nm) { l->oom = 1; return 1; }
  item_t *it = &l->v[l->n++];
  it->name = nm;
  it->size = e->size;
  it->mtime = e->mtime;
  it->attrs = e->attrs;
  it->is_dir = e->is_dir;
  it->rec = e->rec;
  return 0;
}

static void items_free(items_t *l) {
  for (size_t i = 0; i < l->n; i++) free(l->v[i].name);
  free(l->v);
  memset(l, 0, sizeof(*l));
}

static int ascii_casecmp(const char *a, const char *b) {
  for (;; a++, b++) {
    int x = (unsigned char)*a, y = (unsigned char)*b;
    if (x >= 'A' && x <= 'Z') x += 32;
    if (y >= 'A' && y <= 'Z') y += 32;
    if (x != y) return x - y;
    if (!x) return 0;
  }
}

static int item_cmp(const void *a, const void *b) {
  const item_t *x = a, *y = b;
  if (x->is_dir != y->is_dir) return y->is_dir - x->is_dir;
  int c = ascii_casecmp(x->name, y->name);
  return c ? c : strcmp(x->name, y->name);
}

int ntfs_ls_request(const http_request_t *req) {
  char svol[16] = {0}, path[1024] = {0};
  websrv_get_query_arg(req, "vol", svol, sizeof(svol));
  websrv_get_query_arg(req, "path", path, sizeof(path));
  int vol = svol[0] ? atoi(svol) : -1;

  scan_devices(0);
  ntfs_vol_t *v = vol_acquire(vol);
  if (!v) return send_err(req->fd, 404, "volume not found");

  ntfs_dirent_t *dir = malloc(sizeof(*dir));
  if (!dir) { vol_release(vol); return send_err(req->fd, 500, "out of memory"); }
  items_t l = {0};
  int rc = ntfs_resolve(v, path[0] ? path : "/", dir);
  if (rc == 0 && !dir->is_dir) rc = -ENOTDIR;
  if (rc == 0) rc = ntfs_dir_foreach(v, dir->rec, items_add, &l);
  free(dir);
  if (rc < 0 || l.oom) {
    items_free(&l);
    vol_release(vol);
    return rc < 0 ? send_errno(req->fd, rc) : send_err(req->fd, 500, "out of memory");
  }
  qsort(l.v, l.n, sizeof(item_t), item_cmp);

  jbuf_t b = {0};
  jb_fmt(&b, "{\"vol\":%d,\"path\":", vol);
  jb_str(&b, path[0] ? path : "/");
  jb_cat(&b, ",\"dev\":");
  pthread_mutex_lock(&g_mtx);
  jb_str(&b, g_slot[vol].dev);
  pthread_mutex_unlock(&g_mtx);
  jb_cat(&b, ",\"entries\":[");
  for (size_t i = 0; i < l.n; i++) {
    if (i) jb_cat(&b, ",");
    jb_cat(&b, "{\"name\":");
    jb_str(&b, l.v[i].name);
    jb_fmt(&b, ",\"size\":%llu,\"dir\":%s,\"mtime\":%lld}",
           (unsigned long long)l.v[i].size, l.v[i].is_dir ? "true" : "false",
           (long long)l.v[i].mtime);
  }
  jb_cat(&b, "]}");
  items_free(&l);
  vol_release(vol);
  return send_json(req->fd, 200, &b);
}

/* ── /api/ntfs/dl ───────────────────────────────────────────────────────── */

static void content_disposition(const char *name, char *out, size_t outsz) {
  char shortn[160];
  size_t keep = utf8_cut(name, 120);
  memcpy(shortn, name, keep);
  shortn[keep] = '\0';
  char ascii[160], pct[512];
  size_t ai = 0, pi = 0;
  for (const unsigned char *p = (const unsigned char *)shortn; *p; p++) {
    ascii[ai++] = (*p < 0x20 || *p >= 0x7F || *p == '"' || *p == '\\') ? '_' : (char)*p;
    if (is_alnum(*p) || *p == '-' || *p == '.' || *p == '_' || *p == '~')
      pct[pi++] = (char)*p;
    else
      pi += (size_t)snprintf(pct + pi, sizeof(pct) - pi, "%%%02X", *p);
  }
  ascii[ai] = '\0';
  pct[pi] = '\0';
  snprintf(out, outsz,
           "Content-Disposition: attachment; filename=\"%s\"; filename*=UTF-8''%s\r\n",
           ascii, pct);
}

int ntfs_dl_request(const http_request_t *req) {
  char svol[16] = {0}, path[1024] = {0}, name[NTFS_NAME_MAX_UTF8] = {0};
  websrv_get_query_arg(req, "vol", svol, sizeof(svol));
  websrv_get_query_arg(req, "path", path, sizeof(path));
  websrv_get_query_arg(req, "name", name, sizeof(name));
  int vol = svol[0] ? atoi(svol) : -1;

  scan_devices(0);
  ntfs_vol_t *v = vol_acquire(vol);
  if (!v) return send_err(req->fd, 404, "volume not found");

  ntfs_dirent_t *ent = malloc(sizeof(*ent));
  if (!ent) { vol_release(vol); return send_err(req->fd, 500, "out of memory"); }
  ntfs_file_t *f = NULL;
  int rc = ntfs_resolve(v, path, ent);
  if (rc == 0 && ent->is_dir) rc = -EISDIR;
  if (rc == 0) rc = ntfs_file_open(v, ent->rec, &f);
  if (rc) {
    free(ent);
    vol_release(vol);
    return rc == -EISDIR ? send_err(req->fd, 404, "file not found")
                         : send_errno(req->fd, rc);
  }
  if (!name[0] || !safe_component(name)) snprintf(name, sizeof(name), "%s", ent->name);
  free(ent);

  uint64_t size = ntfs_file_size(f);
  char disp[900];
  content_disposition(name, disp, sizeof(disp));
  int head = !strcmp(req->method, "HEAD");

  uint64_t start = 0;
  uint64_t end = size > 0 ? size - 1 : 0;
  uint64_t content_length = size;
  int status_code = 200;
  char extra_headers[1000];

  if (req->range[0] && !strncmp(req->range, "bytes=", 6)) {
    const char *spec = req->range + 6;
    const char *dash = strchr(spec, '-');
    if (dash) {
      int bad_range = (size == 0);
      if (!bad_range) {
        if (dash == spec) {
          /* suffix-byte-range-spec: bytes=-N */
          char *endp = NULL;
          unsigned long long suffix = strtoull(dash + 1, &endp, 10);
          if (endp == dash + 1 || suffix == 0) bad_range = 1;
          else if (suffix >= size) { start = 0; end = size - 1; }
          else { start = size - suffix; end = size - 1; }
        } else {
          char *endp = NULL;
          start = (uint64_t)strtoull(spec, &endp, 10);
          if (endp != dash) bad_range = 1;
          if (!bad_range && dash[1] != '\0' && dash[1] != ',') {
            char *endp2 = NULL;
            end = (uint64_t)strtoull(dash + 1, &endp2, 10);
            if (endp2 == dash + 1) bad_range = 1;
          }
          if (!bad_range) {
            if (start >= size || start > end) bad_range = 1;
            else if (end >= size) end = size - 1;
          }
        }
      }
      if (bad_range) {
        char cr[128];
        snprintf(cr, sizeof(cr),
                 "Accept-Ranges: bytes\r\nContent-Range: bytes */%llu\r\n",
                 (unsigned long long)size);
        (void)websrv_send_headers(req->fd, 416, "text/plain", 0, cr);
        ntfs_file_close(f);
        vol_release(vol);
        return 0;
      }
      content_length = end - start + 1;
      status_code = 206;
    }
  }

  if (status_code == 206) {
    snprintf(extra_headers, sizeof(extra_headers),
             "Accept-Ranges: bytes\r\n"
             "Content-Range: bytes %llu-%llu/%llu\r\n"
             "%s",
             (unsigned long long)start, (unsigned long long)end,
             (unsigned long long)size, disp);
  } else {
    snprintf(extra_headers, sizeof(extra_headers),
             "Accept-Ranges: bytes\r\n%s", disp);
  }

  int out = 0;
  if (websrv_send_headers(req->fd, status_code, "application/octet-stream",
                          (size_t)content_length, extra_headers) != 0)
    out = -1;

  unsigned char *buf = (out == 0 && !head && content_length)
      ? malloc(NTFS_COPY_CHUNK) : NULL;
  if (out == 0 && !head && content_length && !buf) out = -1;
  uint64_t off = start;
  uint64_t limit = start + content_length;
  while (out == 0 && !head && off < limit) {
    size_t want = (limit - off) < NTFS_COPY_CHUNK
        ? (size_t)(limit - off) : NTFS_COPY_CHUNK;
    int64_t n = ntfs_file_read(f, off, buf, want);
    if (n <= 0) { out = -1; break; }               /* short body: drop the link */
    if (websrv_write_all(req->fd, buf, (size_t)n) != 0) { out = -1; break; }
    off += (uint64_t)n;
  }
  free(buf);
  ntfs_file_close(f);
  vol_release(vol);
  return out;
}

/* ── copy job ───────────────────────────────────────────────────────────── */

typedef struct {
  pthread_mutex_t mtx;
  int      active;
  int      scanning;
  int      cancel;
  uint64_t file_done, file_total;
  uint64_t total_done, total_all;
  int      files_done, files_all, failed, skipped;
  char     name[NTFS_NAME_MAX_UTF8];
  char     error[256];
  /* parameters of the running job */
  int      vol_idx;
  uint64_t rec;
  int      is_dir;
  uint64_t fsize;
  int      overwrite;
  char     dst_root[NTFS_PATH_BUF];
  char     src_root[NTFS_PATH_BUF];
  int      dst_vol_idx;
  uint64_t dst_dir_rec;
  unsigned seq;
} job_t;

static job_t g_job = { .mtx = PTHREAD_MUTEX_INITIALIZER };

#define JOB_LOCK()   pthread_mutex_lock(&g_job.mtx)
#define JOB_UNLOCK() pthread_mutex_unlock(&g_job.mtx)

static int job_canceled(void) {
  JOB_LOCK();
  int c = g_job.cancel;
  JOB_UNLOCK();
  return c;
}

static void job_error(const char *what, const char *why) {
  JOB_LOCK();
  if (!g_job.error[0]) snprintf(g_job.error, sizeof(g_job.error), "%.150s: %.90s", what, why);
  JOB_UNLOCK();
}

static void job_set_name(const char *n) {
  JOB_LOCK();
  snprintf(g_job.name, sizeof(g_job.name), "%s", n);
  JOB_UNLOCK();
}

static int write_all(int fd, const unsigned char *p, size_t n) {
  while (n) {
    ssize_t w = write(fd, p, n);
    if (w < 0) {
      if (errno == EINTR) continue;
      return -errno;
    }
    p += w;
    n -= (size_t)w;
  }
  return 0;
}

/* Copy one NTFS file to dst_dir/dst_name.  Returns 0 copied, 1 skipped,
 * negative errno on failure.  Data goes to a hidden temp file first so an
 * aborted copy never leaves a half-written file under the real name. */
static int copy_one(ntfs_vol_t *v, const ntfs_dirent_t *e, const char *dst_dir,
                    const char *dst_name, int overwrite, unsigned char *buf) {
  char final[NTFS_PATH_BUF], tmp[NTFS_PATH_BUF];
  if (snprintf(final, sizeof(final), "%s/%s", dst_dir, dst_name) >= (int)sizeof(final))
    return -ENAMETOOLONG;
  struct stat st;
  if (lstat(final, &st) == 0) {
    if (S_ISDIR(st.st_mode)) return -EISDIR;
    if (!overwrite) {
      JOB_LOCK();
      g_job.skipped++;
      g_job.total_done += e->size;
      JOB_UNLOCK();
      return 1;
    }
  }
  ntfs_file_t *f = NULL;
  int rc = ntfs_file_open(v, e->rec, &f);
  if (rc) return rc;

  JOB_LOCK();
  unsigned seq = ++g_job.seq;
  uint64_t size = ntfs_file_size(f);
  g_job.file_done = 0;
  g_job.file_total = size;
  if (g_job.total_all && size != e->size)            /* index size was stale */
    g_job.total_all = g_job.total_all - e->size + size;
  JOB_UNLOCK();

  snprintf(tmp, sizeof(tmp), "%s/.bfpart_%u_%u", dst_dir, (unsigned)getpid(), seq);
  int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0777);
  if (fd < 0) { rc = -errno; ntfs_file_close(f); return rc; }

  uint64_t off = 0, since_sync = 0;
  rc = 0;
  while (off < size) {
    if (job_canceled()) { rc = -ECANCELED; break; }
    int64_t n = ntfs_file_read(f, off, buf, NTFS_COPY_CHUNK);
    if (n < 0) { rc = (int)n; break; }
    if (n == 0) { rc = -EIO; break; }
    rc = write_all(fd, buf, (size_t)n);
    if (rc) break;
    off += (uint64_t)n;
    since_sync += (uint64_t)n;
    JOB_LOCK();
    g_job.file_done = off;
    JOB_UNLOCK();
    if (since_sync >= NTFS_FSYNC_EVERY) { fsync(fd); since_sync = 0; }
  }
  if (rc == 0 && close(fd) != 0) rc = -errno;
  else close(fd);
  ntfs_file_close(f);
  if (rc == 0 && rename(tmp, final) != 0) rc = -errno;
  if (rc != 0) { unlink(tmp); return rc; }

  JOB_LOCK();
  g_job.total_done += size;
  g_job.file_done = 0;
  g_job.files_done++;
  JOB_UNLOCK();
  return 0;
}

static int list_dir(ntfs_vol_t *v, uint64_t rec, items_t *l) {
  int rc = ntfs_dir_foreach(v, rec, items_add, l);
  if (rc == 0 && l->oom) rc = -ENOMEM;
  return rc;
}

/* Count bytes/files below a directory for the progress bar. */
static void size_tree(ntfs_vol_t *v, uint64_t rec, int depth) {
  if (depth > NTFS_MAX_DEPTH || job_canceled()) return;
  items_t l = {0};
  if (list_dir(v, rec, &l) != 0) { items_free(&l); return; }
  for (size_t i = 0; i < l.n && !job_canceled(); i++) {
    if (l.v[i].is_dir) {
      if (!(l.v[i].attrs & NTFS_ATTR_REPARSE)) size_tree(v, l.v[i].rec, depth + 1);
    } else {
      JOB_LOCK();
      g_job.total_all += l.v[i].size;
      g_job.files_all++;
      JOB_UNLOCK();
    }
  }
  items_free(&l);
}

static void copy_tree(ntfs_vol_t *v, uint64_t rec, const char *dst, int depth,
                      int overwrite, unsigned char *buf) {
  if (depth > NTFS_MAX_DEPTH) {
    JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
    job_error(dst, "directory nesting too deep");
    return;
  }
  struct stat st;
  if (mkdir(dst, 0777) != 0 && !(errno == EEXIST && stat(dst, &st) == 0 &&
                                  S_ISDIR(st.st_mode))) {
    JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
    job_error(dst, errno_text(errno));
    return;
  }
  items_t l = {0};
  int rc = list_dir(v, rec, &l);
  if (rc) {
    JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
    job_error(dst, errno_text(-rc));
    items_free(&l);
    return;
  }
  for (size_t i = 0; i < l.n && !job_canceled(); i++) {
    const item_t *it = &l.v[i];
    if (!safe_component(it->name)) continue;
    char fitted[NTFS_NAME_MAX_UTF8];
    fit_name(it->name, fitted, sizeof(fitted));
    if (it->is_dir) {
      if (it->attrs & NTFS_ATTR_REPARSE) continue;    /* junctions: no loops */
      char *sub = malloc(NTFS_PATH_BUF);
      if (!sub) continue;
      if (snprintf(sub, NTFS_PATH_BUF, "%s/%s", dst, fitted) < NTFS_PATH_BUF)
        copy_tree(v, it->rec, sub, depth + 1, overwrite, buf);
      else {
        JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
        job_error(it->name, "path too long");
      }
      free(sub);
      continue;
    }
    job_set_name(it->name);
    ntfs_dirent_t e;
    memset(&e, 0, sizeof(e));
    snprintf(e.name, sizeof(e.name), "%s", it->name);
    e.rec = it->rec;
    e.size = it->size;
    int r2 = copy_one(v, &e, dst, fitted, overwrite, buf);
    if (r2 < 0 && r2 != -ECANCELED) {
      JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
      job_error(it->name, errno_text(-r2));
    }
  }
  items_free(&l);
}

static int parse_ntfs_dst_virt(const char *dst, int *vol_out, char *sub_out,
                               size_t sub_sz) {
  if (!dst || strncmp(dst, "/__ntfs/", 8) != 0) return -1;
  const char *p = dst + 8;
  if (*p < '0' || *p > '9') return -1;
  int v = 0;
  while (*p >= '0' && *p <= '9') {
    v = v * 10 + (*p - '0');
    p++;
  }
  if (*p == '\0') {
    snprintf(sub_out, sub_sz, "/");
  } else if (*p == '/') {
    snprintf(sub_out, sub_sz, "%s", p);
  } else {
    return -1;
  }
  *vol_out = v;
  return 0;
}

static int copy_ntfs_one_to_ntfs(ntfs_vol_t *sv, const ntfs_dirent_t *e,
                                 ntfs_vol_t *dv, uint64_t dst_dir_rec,
                                 const char *dst_name, int overwrite,
                                 unsigned char *buf) {
  ntfs_dirent_t exist;
  uint64_t target_rec = 0;
  int lrc = ntfs_dir_lookup(dv, dst_dir_rec, dst_name, &exist);
  if (lrc == 0) {
    if (exist.is_dir) return -EISDIR;
    if (!overwrite) {
      JOB_LOCK();
      g_job.skipped++;
      g_job.total_done += e->size;
      JOB_UNLOCK();
      return 1;
    }
    int trc = ntfs_file_truncate_zero(dv, dst_dir_rec, exist.rec);
    if (trc) return trc;
    target_rec = exist.rec;
  } else if (lrc == -ENOENT) {
    int crc = ntfs_create_entry(dv, dst_dir_rec, dst_name, 0, &target_rec);
    if (crc) return crc;
  } else {
    return lrc;
  }

  ntfs_file_t *f = NULL;
  int rc = ntfs_file_open(sv, e->rec, &f);
  if (rc) {
    (void)ntfs_unlink_entry(dv, dst_dir_rec, dst_name);
    return rc;
  }

  uint64_t size = ntfs_file_size(f);
  JOB_LOCK();
  g_job.file_done = 0;
  g_job.file_total = size;
  if (g_job.total_all && size != e->size)
    g_job.total_all = g_job.total_all - e->size + size;
  JOB_UNLOCK();

  uint64_t off = 0;
  ntfs_writer_t *w = NULL;
  rc = ntfs_writer_open(dv, dst_dir_rec, target_rec, size, &w);
  while (rc == 0 && off < size) {
    if (job_canceled()) { rc = -ECANCELED; break; }
    int64_t n = ntfs_file_read(f, off, buf, NTFS_COPY_CHUNK);
    if (n < 0) { rc = (int)n; break; }
    if (n == 0) { rc = -EIO; break; }
    rc = ntfs_writer_write(w, buf, (size_t)n);
    if (rc) break;
    off += (uint64_t)n;
    JOB_LOCK();
    g_job.file_done = off;
    JOB_UNLOCK();
  }
  ntfs_file_close(f);
  if (rc == 0) rc = ntfs_writer_finish(w);
  else ntfs_writer_abort(w);
  if (rc != 0) {
    (void)ntfs_unlink_entry(dv, dst_dir_rec, dst_name);
    return rc;
  }
  JOB_LOCK();
  g_job.total_done += size;
  g_job.file_done = 0;
  g_job.files_done++;
  JOB_UNLOCK();
  return 0;
}

static void copy_ntfs_tree_to_ntfs(ntfs_vol_t *sv, uint64_t src_rec,
                                   ntfs_vol_t *dv, uint64_t dst_dir_rec,
                                   int depth, int overwrite,
                                   unsigned char *buf) {
  if (depth > NTFS_MAX_DEPTH) {
    JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
    job_error("ntfs", "directory nesting too deep");
    return;
  }
  items_t l = {0};
  int rc = list_dir(sv, src_rec, &l);
  if (rc) {
    JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
    job_error("ntfs", errno_text(-rc));
    items_free(&l);
    return;
  }
  for (size_t i = 0; i < l.n && !job_canceled(); i++) {
    const item_t *it = &l.v[i];
    if (!safe_component(it->name)) continue;
    if (it->is_dir) {
      if (it->attrs & NTFS_ATTR_REPARSE) continue;
      ntfs_dirent_t sub;
      uint64_t sub_rec = 0;
      int lrc = ntfs_dir_lookup(dv, dst_dir_rec, it->name, &sub);
      if (lrc == 0) {
        if (!sub.is_dir) {
          JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
          job_error(it->name, "destination exists and is not a folder");
          continue;
        }
        sub_rec = sub.rec;
      } else if (lrc == -ENOENT) {
        int crc = ntfs_create_entry(dv, dst_dir_rec, it->name, 1, &sub_rec);
        if (crc) {
          JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
          job_error(it->name, errno_text(-crc));
          continue;
        }
      } else {
        JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
        job_error(it->name, errno_text(-lrc));
        continue;
      }
      copy_ntfs_tree_to_ntfs(sv, it->rec, dv, sub_rec, depth + 1, overwrite,
                             buf);
      continue;
    }
    job_set_name(it->name);
    ntfs_dirent_t e;
    memset(&e, 0, sizeof(e));
    snprintf(e.name, sizeof(e.name), "%s", it->name);
    e.rec = it->rec;
    e.size = it->size;
    int r2 = copy_ntfs_one_to_ntfs(sv, &e, dv, dst_dir_rec, it->name,
                                   overwrite, buf);
    if (r2 < 0 && r2 != -ECANCELED) {
      JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
      job_error(it->name, errno_text(-r2));
    }
  }
  items_free(&l);
}

static void *copy_thread(void *arg) {
  (void)arg;
  JOB_LOCK();
  int vol = g_job.vol_idx;
  int dst_vol = g_job.dst_vol_idx;
  uint64_t dst_dir_rec = g_job.dst_dir_rec;
  uint64_t rec = g_job.rec;
  int is_dir = g_job.is_dir;
  uint64_t fsize = g_job.fsize;
  int overwrite = g_job.overwrite;
  char dst_root[NTFS_PATH_BUF];
  snprintf(dst_root, sizeof(dst_root), "%s", g_job.dst_root);
  JOB_UNLOCK();

  ntfs_vol_t *v = vol_acquire(vol);     /* second ref, held for the whole job */
  ntfs_vol_t *dv = dst_vol >= 0 ? vol_acquire(dst_vol) : NULL;
  unsigned char *buf = malloc(NTFS_COPY_CHUNK);
  if (!v || (dst_vol >= 0 && !dv) || !buf) {
    job_error("copy", (!v || (dst_vol >= 0 && !dv)) ? "volume removed" : "out of memory");
    JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
    goto finish;
  }

  if (is_dir) {
    size_tree(v, rec, 0);
  } else {
    JOB_LOCK();
    g_job.total_all = fsize;
    g_job.files_all = 1;
    JOB_UNLOCK();
  }

  /* free space on the destination */
  if (dst_vol >= 0) {
    JOB_LOCK();
    uint64_t need = g_job.total_all;
    JOB_UNLOCK();
    int64_t fb = ntfs_vol_free_bytes(dv);
    if (need && fb >= 0 && (uint64_t)fb < need + (1u << 20)) {
      char msg[128];
      snprintf(msg, sizeof(msg), "need %llu MiB, only %llu MiB free",
               (unsigned long long)(need >> 20),
               (unsigned long long)((uint64_t)fb >> 20));
      job_error("destination", msg);
      JOB_LOCK(); g_job.failed++; g_job.cancel = 1; JOB_UNLOCK();
    }
  } else {
    char parent[NTFS_PATH_BUF];
    snprintf(parent, sizeof(parent), "%s", dst_root);
    char *slash = strrchr(parent, '/');
    if (slash && slash != parent) *slash = '\0';
    struct statvfs sv;
    JOB_LOCK();
    uint64_t need = g_job.total_all;
    JOB_UNLOCK();
    if (need && statvfs(parent, &sv) == 0) {
      uint64_t avail = (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize;
      if (avail < need + (1u << 20)) {
        char msg[128];
        snprintf(msg, sizeof(msg), "need %llu MiB, only %llu MiB free",
                 (unsigned long long)(need >> 20), (unsigned long long)(avail >> 20));
        job_error("destination", msg);
        JOB_LOCK(); g_job.failed++; g_job.cancel = 1; JOB_UNLOCK();
      }
    }
  }
  JOB_LOCK();
  g_job.scanning = 0;
  JOB_UNLOCK();

  if (!job_canceled()) {
    if (dst_vol >= 0) {
      if (is_dir) {
        ntfs_dirent_t sub;
        uint64_t sub_rec = 0;
        int lrc = ntfs_dir_lookup(dv, dst_dir_rec, dst_root, &sub);
        if (lrc == 0) {
          if (!sub.is_dir) {
            JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
            job_error(dst_root, "destination exists and is not a folder");
            goto finish;
          }
          sub_rec = sub.rec;
        } else if (lrc == -ENOENT) {
          int crc = ntfs_create_entry(dv, dst_dir_rec, dst_root, 1, &sub_rec);
          if (crc) {
            JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
            job_error(dst_root, errno_text(-crc));
            goto finish;
          }
        } else {
          JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
          job_error(dst_root, errno_text(-lrc));
          goto finish;
        }
        copy_ntfs_tree_to_ntfs(v, rec, dv, sub_rec, 0, overwrite, buf);
      } else {
        ntfs_dirent_t e;
        memset(&e, 0, sizeof(e));
        e.rec = rec;
        e.size = fsize;
        int r2 = copy_ntfs_one_to_ntfs(v, &e, dv, dst_dir_rec, dst_root,
                                       overwrite, buf);
        if (r2 < 0 && r2 != -ECANCELED) {
          JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
          job_error(dst_root, errno_text(-r2));
        }
      }
    } else if (is_dir) {
      copy_tree(v, rec, dst_root, 0, overwrite, buf);
    } else {
      char dir[NTFS_PATH_BUF], leaf[NTFS_PATH_BUF];
      snprintf(dir, sizeof(dir), "%s", dst_root);
      char *slash = strrchr(dir, '/');
      snprintf(leaf, sizeof(leaf), "%s", slash ? slash + 1 : dir);
      if (slash) *slash = '\0';
      if (!dir[0]) strcpy(dir, "/");
      ntfs_dirent_t e;
      memset(&e, 0, sizeof(e));
      e.rec = rec;
      e.size = fsize;
      int r2 = copy_one(v, &e, dir, leaf, overwrite, buf);
      if (r2 < 0 && r2 != -ECANCELED) {
        JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
        job_error(leaf, errno_text(-r2));
      }
    }
  }

finish:
  free(buf);
  if (dv) { vol_release(dst_vol); vol_release(dst_vol); }
  if (v) vol_release(vol);
  vol_release(vol);                     /* the reference taken by the handler */
  JOB_LOCK();
  if (g_job.cancel && !g_job.error[0]) snprintf(g_job.error, sizeof(g_job.error), "canceled");
  g_job.scanning = 0;
  g_job.active = 0;
  JOB_UNLOCK();
  return NULL;
}

/* ── /api/ntfs/copyto ───────────────────────────────────────────────────── */

int ntfs_copyto_request(const http_request_t *req, const char *body0,
                        size_t body0_len, size_t content_size) {
  char *body;
  size_t blen;
  if (read_body(req, body0, body0_len, content_size, &body, &blen)) return -1;

  int vol = -1, overwrite = 0;
  char src[1024] = {0}, dst[1024] = {0};
  int ok = json_get_int(body, blen, "vol", &vol) == 1 &&
           json_get(body, blen, "src", src, sizeof(src)) == 1 &&
           json_get(body, blen, "dst", dst, sizeof(dst)) == 1;
  (void)json_get_int(body, blen, "overwrite", &overwrite);
  free(body);
  if (!ok || !dst_path_ok(dst)) return send_err(req->fd, 400, "missing or invalid vol/src/dst");
  size_t dl = strlen(dst);
  while (dl > 1 && dst[dl - 1] == '/') dst[--dl] = '\0';

  scan_devices(0);
  ntfs_vol_t *v = vol_acquire(vol);          /* reference owned by the job */
  if (!v) return send_err(req->fd, 404, "volume not found");

  ntfs_dirent_t *e = malloc(sizeof(*e));
  if (!e) { vol_release(vol); return send_err(req->fd, 500, "out of memory"); }
  int rc = ntfs_resolve(v, src, e);
  if (rc) {
    free(e);
    vol_release(vol);
    return send_errno(req->fd, rc);
  }

  char leaf[NTFS_NAME_MAX_UTF8];
  if (e->rec == NTFS_ROOT_REC) {
    ntfs_vol_info_t vi;
    ntfs_vol_info(v, &vi);
    snprintf(leaf, sizeof(leaf), "%s", vi.label[0] ? vi.label : "NTFS");
    for (char *p = leaf; *p; p++) if (*p == '/') *p = '_';
  } else {
    fit_name(e->name, leaf, sizeof(leaf));
  }
  if (!safe_component(leaf)) strcpy(leaf, "NTFS");

  char dst_root[NTFS_PATH_BUF];
  int dst_vol = -1;
  uint64_t dst_dir_rec = 0;
  char dst_sub[1024] = {0};

  if (parse_ntfs_dst_virt(dst, &dst_vol, dst_sub, sizeof(dst_sub)) == 0) {
    char why[220];
    if (vol_write_blocked(dst_vol, why, sizeof(why))) {
      free(e);
      vol_release(vol);
      return send_err(req->fd, 403, why);
    }
    ntfs_vol_t *dv = vol_acquire(dst_vol);
    if (!dv) {
      free(e);
      vol_release(vol);
      return send_err(req->fd, 404, "destination volume not found");
    }
    ntfs_dirent_t ddir;
    int drc = ntfs_resolve(dv, dst_sub, &ddir);
    if (drc == 0 && !ddir.is_dir) drc = -ENOTDIR;
    if (drc) {
      vol_release(dst_vol);
      free(e);
      vol_release(vol);
      return send_errno(req->fd, drc);
    }
    dst_dir_rec = ddir.rec;
    ntfs_dirent_t dexist;
    int lrc = ntfs_dir_lookup(dv, dst_dir_rec, leaf, &dexist);
    if (lrc == 0) {
      if (vol == dst_vol && dexist.rec == e->rec) {
        vol_release(dst_vol);
        free(e);
        vol_release(vol);
        return send_err(req->fd, 400, "source and destination are the same");
      }
      if (!overwrite && (!e->is_dir || !dexist.is_dir)) {
        vol_release(dst_vol);
        free(e);
        vol_release(vol);
        return send_err(req->fd, 409, "destination already exists");
      }
      if (e->is_dir != dexist.is_dir) {
        vol_release(dst_vol);
        free(e);
        vol_release(vol);
        return send_err(req->fd, 409, "destination exists and is not a folder");
      }
    }
    snprintf(dst_root, sizeof(dst_root), "%s", leaf);
  } else {
    if (snprintf(dst_root, sizeof(dst_root), "%s/%s", dl == 1 ? "" : dst, leaf) >=
        (int)sizeof(dst_root)) {
      free(e);
      vol_release(vol);
      return send_err(req->fd, 400, "destination path too long");
    }

    struct stat st;
    int exists = lstat(dst_root, &st) == 0;
    if (exists && !overwrite && (!e->is_dir || !S_ISDIR(st.st_mode))) {
      free(e);
      vol_release(vol);
      return send_err(req->fd, 409, "destination already exists");
    }
    if (exists && e->is_dir && !S_ISDIR(st.st_mode)) {
      free(e);
      vol_release(vol);
      return send_err(req->fd, 409, "destination exists and is not a folder");
    }
  }

  JOB_LOCK();
  if (g_job.active) {
    JOB_UNLOCK();
    if (dst_vol >= 0) vol_release(dst_vol);
    free(e);
    vol_release(vol);
    return send_err(req->fd, 503, "copy in progress");
  }
  g_job.active = 1;
  g_job.scanning = 1;
  g_job.cancel = 0;
  g_job.file_done = g_job.file_total = 0;
  g_job.total_done = g_job.total_all = 0;
  g_job.files_done = g_job.files_all = g_job.failed = g_job.skipped = 0;
  g_job.error[0] = '\0';
  snprintf(g_job.name, sizeof(g_job.name), "%s", e->name);
  g_job.vol_idx = vol;
  g_job.dst_vol_idx = dst_vol;
  g_job.dst_dir_rec = dst_dir_rec;
  g_job.rec = e->rec;
  g_job.is_dir = e->is_dir;
  g_job.fsize = e->size;
  g_job.overwrite = overwrite;
  snprintf(g_job.dst_root, sizeof(g_job.dst_root), "%s", dst_root);
  JOB_UNLOCK();
  free(e);

  pthread_t thr;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  pthread_attr_setstacksize(&attr, 1u << 20);
  int terr = pthread_create(&thr, &attr, copy_thread, NULL);
  pthread_attr_destroy(&attr);
  if (terr != 0) {
    JOB_LOCK(); g_job.active = 0; JOB_UNLOCK();
    if (dst_vol >= 0) vol_release(dst_vol);
    vol_release(vol);
    return send_err(req->fd, 500, "cannot start copy thread");
  }
  return websrv_send_text(req->fd, 200, "application/json", "{\"started\":true}");
}

/* ── /api/ntfs/copyfrom (PS5 -> NTFS), /mkdir, /delete, /rename, /upload ── */

/* Splits "/a/b/c" into parent "/a/b" and leaf "c". */
static int split_parent_leaf(const char *path, char *parent, size_t psz,
                             char *leaf, size_t lsz) {
  if (!path || path[0] != '/') return -EINVAL;
  char clean[NTFS_PATH_BUF];
  size_t len = strlen(path);
  if (len >= sizeof(clean)) return -ENAMETOOLONG;
  memcpy(clean, path, len + 1);
  while (len > 1 && clean[len - 1] == '/') clean[--len] = '\0';
  if (len <= 1) return -EINVAL;
  char *slash = strrchr(clean, '/');
  if (!slash || !slash[1]) return -EINVAL;
  if (!safe_component(slash + 1) || strlen(slash + 1) >= lsz) return -EINVAL;
  strcpy(leaf, slash + 1);
  if (slash == clean) {
    if (psz < 2) return -ENAMETOOLONG;
    strcpy(parent, "/");
  } else {
    *slash = '\0';
    if (strlen(clean) >= psz) return -ENAMETOOLONG;
    strcpy(parent, clean);
  }
  return 0;
}

static void size_posix_tree(const char *path, dev_t root_dev, int depth) {
  if (depth > NTFS_MAX_DEPTH || job_canceled()) return;
  struct stat st;
  if (lstat(path, &st) != 0) return;
  if (st.st_dev != root_dev && depth > 0 && strcmp(path, "/mnt") == 0) return;
  if (S_ISREG(st.st_mode)) {
    JOB_LOCK();
    g_job.total_all += (uint64_t)(st.st_size > 0 ? st.st_size : 0);
    g_job.files_all++;
    JOB_UNLOCK();
    return;
  }
  if (!S_ISDIR(st.st_mode)) return;
  DIR *d = opendir(path);
  if (!d) return;
  struct dirent *de;
  while ((de = readdir(d)) != NULL && !job_canceled()) {
    if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
    char child[NTFS_PATH_BUF];
    if (snprintf(child, sizeof(child), "%s/%s",
                 !strcmp(path, "/") ? "" : path, de->d_name) < (int)sizeof(child))
      size_posix_tree(child, root_dev, depth + 1);
  }
  closedir(d);
}

static int copy_one_to_ntfs(ntfs_vol_t *v, const char *src_path,
                            uint64_t dst_dir_rec, const char *dst_name,
                            int overwrite, unsigned char *buf) {
  struct stat st;
  if (lstat(src_path, &st) != 0) return -errno;
  if (!S_ISREG(st.st_mode)) return -EINVAL;
  uint64_t size = st.st_size > 0 ? (uint64_t)st.st_size : 0;

  ntfs_dirent_t exist;
  uint64_t target_rec = 0;
  int lrc = ntfs_dir_lookup(v, dst_dir_rec, dst_name, &exist);
  if (lrc == 0) {
    if (exist.is_dir) return -EISDIR;
    if (!overwrite) {
      JOB_LOCK();
      g_job.skipped++;
      g_job.total_done += size;
      JOB_UNLOCK();
      return 1;
    }
    int trc = ntfs_file_truncate_zero(v, dst_dir_rec, exist.rec);
    if (trc) return trc;
    target_rec = exist.rec;
  } else if (lrc == -ENOENT) {
    int crc = ntfs_create_entry(v, dst_dir_rec, dst_name, 0, &target_rec);
    if (crc) return crc;
  } else {
    return lrc;
  }

  int fd = open(src_path, O_RDONLY);
  if (fd < 0) return -errno;

  JOB_LOCK();
  g_job.file_done = 0;
  g_job.file_total = size;
  JOB_UNLOCK();

  uint64_t off = 0;
  int rc = 0;
  ntfs_writer_t *w = NULL;
  rc = ntfs_writer_open(v, dst_dir_rec, target_rec, size, &w);
  while (rc == 0 && off < size) {
    if (job_canceled()) { rc = -ECANCELED; break; }
    ssize_t n = read(fd, buf, NTFS_COPY_CHUNK);
    if (n < 0) {
      if (errno == EINTR) continue;
      rc = -errno;
      break;
    }
    if (n == 0) break;
    rc = ntfs_writer_write(w, buf, (size_t)n);
    if (rc) break;
    off += (uint64_t)n;
    JOB_LOCK();
    g_job.file_done = off;
    JOB_UNLOCK();
  }
  close(fd);
  if (rc == 0) rc = ntfs_writer_finish(w);
  else ntfs_writer_abort(w);
  if (rc != 0) {
    (void)ntfs_unlink_entry(v, dst_dir_rec, dst_name);
    return rc;
  }
  JOB_LOCK();
  g_job.total_done += off;
  g_job.file_done = 0;
  g_job.files_done++;
  JOB_UNLOCK();
  return 0;
}

static void copy_posix_tree_to_ntfs(ntfs_vol_t *v, const char *src_dir,
                                    dev_t root_dev, uint64_t dst_dir_rec,
                                    int depth, int overwrite,
                                    unsigned char *buf) {
  if (depth > NTFS_MAX_DEPTH) {
    JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
    job_error(src_dir, "directory nesting too deep");
    return;
  }
  DIR *d = opendir(src_dir);
  if (!d) {
    JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
    job_error(src_dir, errno_text(errno));
    return;
  }
  struct dirent *de;
  while ((de = readdir(d)) != NULL && !job_canceled()) {
    if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
    if (!safe_component(de->d_name)) continue;
    char child[NTFS_PATH_BUF];
    if (snprintf(child, sizeof(child), "%s/%s",
                 !strcmp(src_dir, "/") ? "" : src_dir, de->d_name) >=
        (int)sizeof(child)) {
      JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
      job_error(de->d_name, "path too long");
      continue;
    }
    struct stat st;
    if (lstat(child, &st) != 0) continue;
    if (st.st_dev != root_dev && depth > 0 && strcmp(child, "/mnt") == 0)
      continue;
    if (S_ISDIR(st.st_mode)) {
      ntfs_dirent_t sub;
      uint64_t sub_rec = 0;
      int lrc = ntfs_dir_lookup(v, dst_dir_rec, de->d_name, &sub);
      if (lrc == 0) {
        if (!sub.is_dir) {
          JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
          job_error(de->d_name, "destination exists and is not a folder");
          continue;
        }
        sub_rec = sub.rec;
      } else if (lrc == -ENOENT) {
        int crc = ntfs_create_entry(v, dst_dir_rec, de->d_name, 1, &sub_rec);
        if (crc) {
          JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
          job_error(de->d_name, errno_text(-crc));
          continue;
        }
      } else {
        JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
        job_error(de->d_name, errno_text(-lrc));
        continue;
      }
      copy_posix_tree_to_ntfs(v, child, root_dev, sub_rec, depth + 1,
                              overwrite, buf);
    } else if (S_ISREG(st.st_mode)) {
      job_set_name(de->d_name);
      int r2 = copy_one_to_ntfs(v, child, dst_dir_rec, de->d_name,
                                overwrite, buf);
      if (r2 < 0 && r2 != -ECANCELED) {
        JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
        job_error(de->d_name, errno_text(-r2));
      }
    }
  }
  closedir(d);
}

static void *copyfrom_thread(void *arg) {
  (void)arg;
  JOB_LOCK();
  int vol = g_job.vol_idx;
  uint64_t dst_dir_rec = g_job.rec;
  int is_dir = g_job.is_dir;
  int overwrite = g_job.overwrite;
  char src_root[NTFS_PATH_BUF];
  char dst_leaf[NTFS_PATH_BUF];
  snprintf(src_root, sizeof(src_root), "%s", g_job.src_root);
  snprintf(dst_leaf, sizeof(dst_leaf), "%s", g_job.dst_root);
  JOB_UNLOCK();

  ntfs_vol_t *v = vol_acquire(vol);
  unsigned char *buf = malloc(NTFS_COPY_CHUNK);
  struct stat root_st;
  if (!v || !buf || lstat(src_root, &root_st) != 0) {
    job_error("copy", !v ? "volume removed" : "source not found");
    JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
    goto finish;
  }

  size_posix_tree(src_root, root_st.st_dev, 0);

  {
    JOB_LOCK();
    uint64_t need = g_job.total_all;
    JOB_UNLOCK();
    int64_t fb = ntfs_vol_free_bytes(v);
    if (need && fb >= 0 && (uint64_t)fb < need + (1u << 20)) {
      char msg[128];
      snprintf(msg, sizeof(msg), "need %llu MiB, only %llu MiB free",
               (unsigned long long)(need >> 20),
               (unsigned long long)((uint64_t)fb >> 20));
      job_error("destination", msg);
      JOB_LOCK(); g_job.failed++; g_job.cancel = 1; JOB_UNLOCK();
    }
  }

  JOB_LOCK();
  g_job.scanning = 0;
  JOB_UNLOCK();

  if (!job_canceled()) {
    if (is_dir) {
      ntfs_dirent_t sub;
      uint64_t sub_rec = 0;
      int lrc = ntfs_dir_lookup(v, dst_dir_rec, dst_leaf, &sub);
      if (lrc == 0) {
        if (!sub.is_dir) {
          JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
          job_error(dst_leaf, "destination exists and is not a folder");
          goto finish;
        }
        sub_rec = sub.rec;
      } else if (lrc == -ENOENT) {
        int crc = ntfs_create_entry(v, dst_dir_rec, dst_leaf, 1, &sub_rec);
        if (crc) {
          JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
          job_error(dst_leaf, errno_text(-crc));
          goto finish;
        }
      } else {
        JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
        job_error(dst_leaf, errno_text(-lrc));
        goto finish;
      }
      copy_posix_tree_to_ntfs(v, src_root, root_st.st_dev, sub_rec, 0,
                              overwrite, buf);
    } else {
      int r2 = copy_one_to_ntfs(v, src_root, dst_dir_rec, dst_leaf,
                                overwrite, buf);
      if (r2 < 0 && r2 != -ECANCELED) {
        JOB_LOCK(); g_job.failed++; JOB_UNLOCK();
        job_error(dst_leaf, errno_text(-r2));
      }
    }
  }

finish:
  free(buf);
  if (v) vol_release(vol);
  vol_release(vol);
  JOB_LOCK();
  if (g_job.cancel && !g_job.error[0])
    snprintf(g_job.error, sizeof(g_job.error), "canceled");
  g_job.scanning = 0;
  g_job.active = 0;
  JOB_UNLOCK();
  return NULL;
}

int ntfs_copyfrom_request(const http_request_t *req, const char *body0,
                          size_t body0_len, size_t content_size) {
  char *body;
  size_t blen;
  if (read_body(req, body0, body0_len, content_size, &body, &blen)) return -1;

  int vol = -1, overwrite = 0;
  char src[1024] = {0}, dst[1024] = {0};
  int ok = json_get_int(body, blen, "vol", &vol) == 1 &&
           json_get(body, blen, "src", src, sizeof(src)) == 1 &&
           json_get(body, blen, "dst", dst, sizeof(dst)) == 1;
  (void)json_get_int(body, blen, "overwrite", &overwrite);
  free(body);
  if (!ok || !dst_path_ok(src) || !dst_path_ok(dst))
    return send_err(req->fd, 400, "missing or invalid vol/src/dst");

  size_t sl = strlen(src);
  while (sl > 1 && src[sl - 1] == '/') src[--sl] = '\0';
  if (sl <= 1) return send_err(req->fd, 400, "refusing to copy root");

  struct stat src_st;
  if (lstat(src, &src_st) != 0)
    return send_err(req->fd, 404, "source not found");
  if (!S_ISREG(src_st.st_mode) && !S_ISDIR(src_st.st_mode))
    return send_err(req->fd, 400, "unsupported source type");

  const char *slash = strrchr(src, '/');
  const char *leaf = slash && slash[1] ? slash + 1 : src;
  if (!safe_component(leaf)) return send_err(req->fd, 400, "invalid source name");

  scan_devices(0);
  ntfs_vol_t *v = vol_acquire(vol);
  if (!v) return send_err(req->fd, 404, "volume not found");
  char why[220];
  if (vol_write_blocked(vol, why, sizeof(why))) {
    vol_release(vol);
    return send_err(req->fd, 403, why);
  }

  ntfs_dirent_t *dst_dir = malloc(sizeof(*dst_dir));
  if (!dst_dir) { vol_release(vol); return send_err(req->fd, 500, "out of memory"); }
  int rc = ntfs_resolve(v, dst, dst_dir);
  if (rc == 0 && !dst_dir->is_dir) rc = -ENOTDIR;
  if (rc) {
    free(dst_dir);
    vol_release(vol);
    return send_errno(req->fd, rc);
  }

  ntfs_dirent_t exist;
  int lrc = ntfs_dir_lookup(v, dst_dir->rec, leaf, &exist);
  if (lrc == 0) {
    int src_is_dir = S_ISDIR(src_st.st_mode);
    if (!overwrite && (!src_is_dir || !exist.is_dir)) {
      free(dst_dir);
      vol_release(vol);
      return send_err(req->fd, 409, "destination already exists");
    }
    if (src_is_dir != exist.is_dir) {
      free(dst_dir);
      vol_release(vol);
      return send_err(req->fd, 409, "source and destination types conflict");
    }
  }

  JOB_LOCK();
  if (g_job.active) {
    JOB_UNLOCK();
    free(dst_dir);
    vol_release(vol);
    return send_err(req->fd, 503, "copy in progress");
  }
  g_job.active = 1;
  g_job.scanning = 1;
  g_job.cancel = 0;
  g_job.file_done = g_job.file_total = 0;
  g_job.total_done = g_job.total_all = 0;
  g_job.files_done = g_job.files_all = g_job.failed = g_job.skipped = 0;
  g_job.error[0] = '\0';
  snprintf(g_job.name, sizeof(g_job.name), "%s", leaf);
  g_job.vol_idx = vol;
  g_job.rec = dst_dir->rec;
  g_job.is_dir = S_ISDIR(src_st.st_mode);
  g_job.fsize = src_st.st_size > 0 ? (uint64_t)src_st.st_size : 0;
  g_job.overwrite = overwrite;
  snprintf(g_job.src_root, sizeof(g_job.src_root), "%s", src);
  snprintf(g_job.dst_root, sizeof(g_job.dst_root), "%s", leaf);
  JOB_UNLOCK();
  free(dst_dir);

  pthread_t thr;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  pthread_attr_setstacksize(&attr, 1u << 20);
  int terr = pthread_create(&thr, &attr, copyfrom_thread, NULL);
  pthread_attr_destroy(&attr);
  if (terr != 0) {
    JOB_LOCK(); g_job.active = 0; JOB_UNLOCK();
    vol_release(vol);
    return send_err(req->fd, 500, "cannot start copy thread");
  }
  return websrv_send_text(req->fd, 200, "application/json",
                          "{\"ok\":true,\"started\":true}");
}

int ntfs_mkdir_request(const http_request_t *req, const char *body0,
                       size_t body0_len, size_t content_size) {
  char *body;
  size_t blen;
  if (read_body(req, body0, body0_len, content_size, &body, &blen)) return -1;
  int vol = -1;
  char path[1024] = {0};
  int ok = json_get_int(body, blen, "vol", &vol) == 1 &&
           json_get(body, blen, "path", path, sizeof(path)) == 1;
  free(body);
  char parent[1024], leaf[NTFS_NAME_MAX_UTF8];
  if (!ok || !dst_path_ok(path) ||
      split_parent_leaf(path, parent, sizeof(parent), leaf, sizeof(leaf)) != 0)
    return send_err(req->fd, 400, "invalid path");

  scan_devices(0);
  ntfs_vol_t *v = vol_acquire(vol);
  if (!v) return send_err(req->fd, 404, "volume not found");
  char why[220];
  if (vol_write_blocked(vol, why, sizeof(why))) {
    vol_release(vol);
    return send_err(req->fd, 403, why);
  }
  ntfs_dirent_t pdir;
  int rc = ntfs_resolve(v, parent, &pdir);
  if (rc == 0 && !pdir.is_dir) rc = -ENOTDIR;
  if (rc == 0) rc = ntfs_create_entry(v, pdir.rec, leaf, 1, NULL);
  vol_release(vol);
  if (rc == -EEXIST) return send_err(req->fd, 409, "folder already exists");
  if (rc) return send_errno(req->fd, rc);
  return websrv_send_text(req->fd, 200, "application/json", "{\"ok\":true}");
}

static int delete_ntfs_tree(ntfs_vol_t *v, uint64_t parent_rec,
                            const ntfs_dirent_t *ent, int depth) {
  if (depth > NTFS_MAX_DEPTH) return -ELOOP;
  if (ent->is_dir && !(ent->attrs & NTFS_ATTR_REPARSE)) {
    items_t l = {0};
    int rc = list_dir(v, ent->rec, &l);
    if (rc) { items_free(&l); return rc; }
    for (size_t i = 0; i < l.n; i++) {
      ntfs_dirent_t child;
      memset(&child, 0, sizeof(child));
      snprintf(child.name, sizeof(child.name), "%s", l.v[i].name);
      child.rec = l.v[i].rec;
      child.is_dir = l.v[i].is_dir;
      child.attrs = l.v[i].attrs;
      rc = delete_ntfs_tree(v, ent->rec, &child, depth + 1);
      if (rc) { items_free(&l); return rc; }
    }
    items_free(&l);
  }
  return ntfs_unlink_entry(v, parent_rec, ent->name);
}

int ntfs_delete_request(const http_request_t *req, const char *body0,
                        size_t body0_len, size_t content_size) {
  char *body;
  size_t blen;
  if (read_body(req, body0, body0_len, content_size, &body, &blen)) return -1;
  int vol = -1;
  char path[1024] = {0};
  int ok = json_get_int(body, blen, "vol", &vol) == 1 &&
           json_get(body, blen, "path", path, sizeof(path)) == 1;
  free(body);
  char parent[1024], leaf[NTFS_NAME_MAX_UTF8];
  if (!ok || !dst_path_ok(path) ||
      split_parent_leaf(path, parent, sizeof(parent), leaf, sizeof(leaf)) != 0)
    return send_err(req->fd, 400, "invalid path");

  scan_devices(0);
  ntfs_vol_t *v = vol_acquire(vol);
  if (!v) return send_err(req->fd, 404, "volume not found");
  char why[220];
  if (vol_write_blocked(vol, why, sizeof(why))) {
    vol_release(vol);
    return send_err(req->fd, 403, why);
  }
  ntfs_dirent_t pdir, target;
  int rc = ntfs_resolve(v, parent, &pdir);
  if (rc == 0 && !pdir.is_dir) rc = -ENOTDIR;
  if (rc == 0) rc = ntfs_dir_lookup(v, pdir.rec, leaf, &target);
  if (rc == 0) rc = delete_ntfs_tree(v, pdir.rec, &target, 0);
  vol_release(vol);
  if (rc) return send_errno(req->fd, rc);
  return websrv_send_text(req->fd, 200, "application/json", "{\"ok\":true}");
}

int ntfs_rename_request(const http_request_t *req, const char *body0,
                        size_t body0_len, size_t content_size) {
  char *body;
  size_t blen;
  if (read_body(req, body0, body0_len, content_size, &body, &blen)) return -1;
  int vol = -1;
  char src[1024] = {0}, dst[1024] = {0};
  int ok = json_get_int(body, blen, "vol", &vol) == 1 &&
           json_get(body, blen, "src", src, sizeof(src)) == 1 &&
           json_get(body, blen, "dst", dst, sizeof(dst)) == 1;
  free(body);
  char sp[1024], sl[NTFS_NAME_MAX_UTF8], dp[1024], dl[NTFS_NAME_MAX_UTF8];
  if (!ok || !dst_path_ok(src) || !dst_path_ok(dst) ||
      split_parent_leaf(src, sp, sizeof(sp), sl, sizeof(sl)) != 0 ||
      split_parent_leaf(dst, dp, sizeof(dp), dl, sizeof(dl)) != 0)
    return send_err(req->fd, 400, "invalid src or dst");

  scan_devices(0);
  ntfs_vol_t *v = vol_acquire(vol);
  if (!v) return send_err(req->fd, 404, "volume not found");
  char why[220];
  if (vol_write_blocked(vol, why, sizeof(why))) {
    vol_release(vol);
    return send_err(req->fd, 403, why);
  }
  ntfs_dirent_t sdir, ddir;
  int rc = ntfs_resolve(v, sp, &sdir);
  if (rc == 0 && !sdir.is_dir) rc = -ENOTDIR;
  if (rc == 0) rc = ntfs_resolve(v, dp, &ddir);
  if (rc == 0 && !ddir.is_dir) rc = -ENOTDIR;
  if (rc == 0) rc = ntfs_rename_entry(v, sdir.rec, sl, ddir.rec, dl);
  vol_release(vol);
  if (rc == -EEXIST) return send_err(req->fd, 409, "destination already exists");
  if (rc) return send_errno(req->fd, rc);
  return websrv_send_text(req->fd, 200, "application/json", "{\"ok\":true}");
}

static int ensure_ntfs_rel_dirs(ntfs_vol_t *v, uint64_t base_rec,
                                const char *rel, uint64_t *out_rec) {
  uint64_t cur = base_rec;
  const char *p = rel;
  char seg[NTFS_NAME_MAX_UTF8];
  while (p && *p) {
    while (*p == '/') p++;
    if (!*p) break;
    size_t n = 0;
    while (p[n] && p[n] != '/') n++;
    if (n >= sizeof(seg)) return -ENAMETOOLONG;
    memcpy(seg, p, n);
    seg[n] = '\0';
    p += n;
    if (!safe_component(seg)) return -EINVAL;
    ntfs_dirent_t ent;
    int rc = ntfs_dir_lookup(v, cur, seg, &ent);
    if (rc == 0) {
      if (!ent.is_dir) return -ENOTDIR;
      cur = ent.rec;
    } else if (rc == -ENOENT) {
      rc = ntfs_create_entry(v, cur, seg, 1, &cur);
      if (rc) return rc;
    } else {
      return rc;
    }
  }
  *out_rec = cur;
  return 0;
}

int ntfs_upload_request(const http_request_t *req, const char *body0,
                        size_t body0_len, size_t content_size) {
  char svol[16] = {0}, path[1024] = {0}, fname[NTFS_NAME_MAX_UTF8] = {0},
       rel[1024] = {0};
  websrv_get_query_arg(req, "vol", svol, sizeof(svol));
  websrv_get_query_arg(req, "path", path, sizeof(path));
  websrv_get_query_arg(req, "filename", fname, sizeof(fname));
  websrv_get_query_arg(req, "relpath", rel, sizeof(rel));
  int vol = svol[0] ? atoi(svol) : -1;
  if (vol < 0 || !dst_path_ok(path[0] ? path : "/") || !safe_component(fname)) {
    websrv_conn_set_keep_alive(0);
    return send_err(req->fd, 400, "invalid upload parameters");
  }

  scan_devices(0);
  ntfs_vol_t *v = vol_acquire(vol);
  if (!v) {
    websrv_conn_set_keep_alive(0);
    return send_err(req->fd, 404, "volume not found");
  }
  char why[220];
  if (vol_write_blocked(vol, why, sizeof(why))) {
    vol_release(vol);
    websrv_conn_set_keep_alive(0);
    return send_err(req->fd, 403, why);
  }

  ntfs_dirent_t bdir;
  int rc = ntfs_resolve(v, path[0] ? path : "/", &bdir);
  if (rc == 0 && !bdir.is_dir) rc = -ENOTDIR;
  uint64_t dir_rec = bdir.rec;
  if (rc == 0 && rel[0]) rc = ensure_ntfs_rel_dirs(v, bdir.rec, rel, &dir_rec);
  if (rc != 0) {
    vol_release(vol);
    websrv_conn_set_keep_alive(0);
    return send_errno(req->fd, rc);
  }

  uint64_t target_rec = 0;
  ntfs_dirent_t exist;
  int lrc = ntfs_dir_lookup(v, dir_rec, fname, &exist);
  if (lrc == 0) {
    if (exist.is_dir) {
      vol_release(vol);
      websrv_conn_set_keep_alive(0);
      return send_err(req->fd, 409, "destination is a directory");
    }
    rc = ntfs_file_truncate_zero(v, dir_rec, exist.rec);
    target_rec = exist.rec;
  } else if (lrc == -ENOENT) {
    rc = ntfs_create_entry(v, dir_rec, fname, 0, &target_rec);
  } else {
    rc = lrc;
  }
  if (rc != 0) {
    vol_release(vol);
    websrv_conn_set_keep_alive(0);
    return send_errno(req->fd, rc);
  }

  ntfs_writer_t *w = NULL;
  rc = ntfs_writer_open(v, dir_rec, target_rec, content_size, &w);
  size_t done = 0;
  if (rc == 0 && body0_len > 0) {
    size_t take = body0_len < content_size ? body0_len : content_size;
    rc = ntfs_writer_write(w, body0, take);
    done += take;
  }
  unsigned char *buf = NULL;
  if (rc == 0 && done < content_size) {
    buf = malloc(NTFS_COPY_CHUNK);
    if (!buf) rc = -ENOMEM;
  }
  while (rc == 0 && done < content_size) {
    size_t want = content_size - done;
    if (want > NTFS_COPY_CHUNK) want = NTFS_COPY_CHUNK;
    ssize_t n = recv(req->fd, buf, want, 0);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) { rc = -EIO; break; }
    rc = ntfs_writer_write(w, buf, (size_t)n);
    done += (size_t)n;
  }
  free(buf);
  if (rc == 0) rc = ntfs_writer_finish(w);
  else ntfs_writer_abort(w);
  if (rc != 0) {
    (void)ntfs_unlink_entry(v, dir_rec, fname);
    vol_release(vol);
    websrv_conn_set_keep_alive(0);
    return send_errno(req->fd, rc);
  }
  vol_release(vol);
  return websrv_send_text(req->fd, 200, "application/json", "{\"ok\":true}");
}

/* ── /api/ntfs/progress, /api/ntfs/cancel ───────────────────────────────── */

int ntfs_progress_request(const http_request_t *req) {
  jbuf_t b = {0};
  JOB_LOCK();
  jb_fmt(&b, "{\"active\":%d,\"scanning\":%d,\"file_done\":%llu,\"file_total\":%llu,"
             "\"total_done\":%llu,\"total_all\":%llu,\"files\":%d,\"total_files\":%d,",
         g_job.active, g_job.scanning, (unsigned long long)g_job.file_done,
         (unsigned long long)g_job.file_total, (unsigned long long)g_job.total_done,
         (unsigned long long)g_job.total_all, g_job.files_done, g_job.files_all);
  jb_cat(&b, "\"name\":");
  jb_str(&b, g_job.name);
  jb_fmt(&b, ",\"result_failed\":%d,\"result_copied\":%d,\"skipped\":%d,\"canceled\":%d,"
             "\"error\":",
         g_job.failed, g_job.files_done, g_job.skipped, g_job.cancel);
  jb_str(&b, g_job.error);
  jb_cat(&b, "}");
  JOB_UNLOCK();
  return send_json(req->fd, 200, &b);
}

int ntfs_cancel_request(const http_request_t *req) {
  JOB_LOCK();
  int was = g_job.active;
  if (was) g_job.cancel = 1;
  JOB_UNLOCK();
  return websrv_send_text(req->fd, 200, "application/json",
                          was ? "{\"ok\":true,\"canceling\":true}"
                              : "{\"ok\":true,\"canceling\":false}");
}

int ntfs_validate_pkg_file(int vol, const char *path,
                           dosyahan_pkg_file_info_t *info,
                           char *error, size_t error_size) {
  if (error && error_size) error[0] = 0;
  if (!path || !path[0] || !info) {
    if (error && error_size) snprintf(error, error_size, "invalid NTFS PKG path");
    return -EINVAL;
  }

  scan_devices(0);
  ntfs_vol_t *v = vol_acquire(vol);
  if (!v) {
    if (error && error_size) snprintf(error, error_size, "NTFS volume %d not found", vol);
    return -ENOENT;
  }

  ntfs_dirent_t *ent = malloc(sizeof(*ent));
  if (!ent) {
    vol_release(vol);
    if (error && error_size) snprintf(error, error_size, "out of memory");
    return -ENOMEM;
  }

  int rc = ntfs_resolve(v, path, ent);
  if (rc == 0 && ent->is_dir) rc = -EISDIR;
  ntfs_file_t *f = NULL;
  if (rc == 0) rc = ntfs_file_open(v, ent->rec, &f);
  if (rc != 0) {
    free(ent);
    vol_release(vol);
    if (error && error_size) snprintf(error, error_size, "NTFS PKG %s: %s", path, errno_text(-rc));
    return rc;
  }

  uint64_t fsize = ntfs_file_size(f);
  unsigned char header[0x440];
  int64_t got = fsize >= sizeof(header) ? ntfs_file_read(f, 0, header, sizeof(header)) : -EINVAL;
  ntfs_file_close(f);
  free(ent);
  vol_release(vol);

  if (got < (int64_t)sizeof(header)) {
    int err = got < 0 ? (int)(-got) : EINVAL;
    if (error && error_size) snprintf(error, error_size, "invalid NTFS PKG %s: %s", path, errno_text(err));
    return -err;
  }

  int hrc = dosyahan_pkg_header_validate(header, sizeof(header), fsize, info);
  if (hrc != 0) {
    if (error && error_size) snprintf(error, error_size, "invalid NTFS PKG %s: bad header or size", path);
    return hrc;
  }
  return 0;
}

static void url_encode_query_val(const char *s, char *out, size_t cap) {
  static const char hex[] = "0123456789ABCDEF";
  size_t o = 0;
  for (const unsigned char *p = (const unsigned char *)s; *p && o + 4 < cap; p++) {
    unsigned char c = *p;
    if (is_alnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
      out[o++] = (char)c;
    } else {
      out[o++] = '%';
      out[o++] = hex[c >> 4];
      out[o++] = hex[c & 15];
    }
  }
  out[o] = '\0';
}

int ntfs_build_dl_url(int vol, const char *path, char *url_out, size_t url_size) {
  if (!path || !path[0] || !url_out || url_size == 0) return -EINVAL;
  char enc[1600];
  url_encode_query_val(path, enc, sizeof(enc));
  unsigned short port = websrv_get_runtime_port();
  if (port == 0) port = 6006;
  int n = snprintf(url_out, url_size,
                   "http://127.0.0.1:%u/api/ntfs/dl?vol=%d&path=%s&ext=.pkg",
                   (unsigned)port, vol, enc);
  return (n < 0 || (size_t)n >= url_size) ? -ENAMETOOLONG : 0;
}

/* ── /api/ntfs/install ──────────────────────────────────────────────────── */

static void purge_tmp_dir(void) {
  DIR *d = opendir(NTFS_TMP_DIR);
  if (!d) return;
  struct dirent *de;
  while ((de = readdir(d)) != NULL) {
    /* regular files and stale temp files of an interrupted copy */
    if (de->d_name[0] == '.' && strncmp(de->d_name, ".bfpart_", 8) != 0) continue;
    char p[NTFS_PATH_BUF];
    if (snprintf(p, sizeof(p), "%s/%s", NTFS_TMP_DIR, de->d_name) < (int)sizeof(p))
      unlink(p);
  }
  closedir(d);
}

int ntfs_install_request(const http_request_t *req, const char *body0,
                         size_t body0_len, size_t content_size) {
  char *body;
  size_t blen;
  if (read_body(req, body0, body0_len, content_size, &body, &blen)) return -1;
  int vol = -1, direct = 0;
  char path[1024] = {0};
  int ok = json_get_int(body, blen, "vol", &vol) == 1 &&
           json_get(body, blen, "path", path, sizeof(path)) == 1 && path[0];
  (void)json_get_int(body, blen, "direct", &direct);
  free(body);
  if (!ok) return send_err(req->fd, 400, "missing vol or path");
  if (dosyahan_appinst_busy())
    return send_err(req->fd, 409, "another PKG installation is running");

  scan_devices(0);
  ntfs_vol_t *v = vol_acquire(vol);
  if (!v) return send_err(req->fd, 404, "volume not found");

  if (direct) {
    ntfs_dirent_t *e = malloc(sizeof(*e));
    if (!e) { vol_release(vol); return send_err(req->fd, 500, "out of memory"); }
    int rc = ntfs_resolve(v, path, e);
    if (rc == 0 && e->is_dir) rc = -EISDIR;
    if (rc) {
      free(e);
      vol_release(vol);
      return send_err(req->fd, status_for(rc), errno_text(-rc));
    }
    if (e->size == 0) {
      free(e);
      vol_release(vol);
      return send_err(req->fd, 404, "pkg not found");
    }
    char pkg_name[NTFS_NAME_MAX_UTF8];
    snprintf(pkg_name, sizeof(pkg_name), "%s", e->name);
    free(e);
    vol_release(vol);

    dosyahan_pkg_file_info_t info;
    char val_err[256] = {0};
    int vrc = ntfs_validate_pkg_file(vol, path, &info, val_err, sizeof(val_err));
    if (vrc != 0) {
      return send_err(req->fd, 400, val_err[0] ? val_err : "invalid PKG file");
    }
    if (dosyahan_pkg_file_is_system(&info)) {
      return send_err(req->fd, 400, "NPXS system packages are not supported");
    }

    char dl_url[2048];
    if (ntfs_build_dl_url(vol, path, dl_url, sizeof(dl_url)) != 0) {
      return send_err(req->fd, 400, "NTFS path too long");
    }
    dosyahan_appinst_result_t res;
    memset(&res, 0, sizeof(res));
    int ir = dosyahan_appinst_install_url(dl_url, pkg_name, &res);
    int installed = (ir == 0);
    jbuf_t b = {0};
    jb_fmt(&b, "{\"ok\":%s,\"msg\":", installed ? "true" : "false");
    jb_str(&b, installed ? "Direct install started" : "Direct install failed");
    jb_fmt(&b, ",\"result\":%d,\"contentId\":", res.result);
    jb_str(&b, res.content_id[0] ? res.content_id : info.content_id);
    jb_cat(&b, "}");
    return send_json(req->fd, 200, &b);
  }

  JOB_LOCK();
  if (g_job.active) {
    JOB_UNLOCK();
    vol_release(vol);
    return send_err(req->fd, 503, "copy in progress");
  }
  g_job.active = 1;
  g_job.scanning = 0;
  g_job.cancel = 0;
  g_job.file_done = g_job.file_total = g_job.total_done = g_job.total_all = 0;
  g_job.files_done = g_job.files_all = g_job.failed = g_job.skipped = 0;
  g_job.error[0] = '\0';
  JOB_UNLOCK();

  int status = 500;
  char msg[160] = "install failed";
  int result = 0;
  int installed = 0;
  ntfs_dirent_t *e = malloc(sizeof(*e));
  unsigned char *buf = malloc(NTFS_COPY_CHUNK);
  if (!e || !buf) { snprintf(msg, sizeof(msg), "out of memory"); goto out; }

  int rc = ntfs_resolve(v, path, e);
  if (rc == 0 && e->is_dir) rc = -EISDIR;
  if (rc) { status = status_for(rc); snprintf(msg, sizeof(msg), "%s", errno_text(-rc)); goto out; }
  if (e->size == 0) { status = 404; snprintf(msg, sizeof(msg), "pkg not found"); goto out; }

  mkdir(NTFS_TMP_DIR, 0777);
  purge_tmp_dir();                       /* only keeps the newest package */

  struct statvfs sv;
  if (statvfs(NTFS_TMP_DIR, &sv) == 0 &&
      (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize < e->size + (16u << 20)) {
    status = 507;
    snprintf(msg, sizeof(msg), "not enough free space in /data for the package");
    goto out;
  }

  char fitted[NTFS_NAME_MAX_UTF8];
  fit_name(e->name, fitted, sizeof(fitted));
  if (!safe_component(fitted)) strcpy(fitted, "package.pkg");
  job_set_name(e->name);
  JOB_LOCK();
  g_job.total_all = e->size;
  g_job.files_all = 1;
  JOB_UNLOCK();

  int cr = copy_one(v, e, NTFS_TMP_DIR, fitted, 1, buf);
  if (cr < 0) {
    status = cr == -ENOSPC ? 507 : 500;
    snprintf(msg, sizeof(msg), "copy failed: %s", errno_text(-cr));
    goto out;
  }

  char dst_path[NTFS_PATH_BUF];
  snprintf(dst_path, sizeof(dst_path), "%s/%s", NTFS_TMP_DIR, fitted);
  dosyahan_appinst_result_t res;
  memset(&res, 0, sizeof(res));
  int ir = dosyahan_appinst_install_pkg(dst_path, e->name, &res);
  result = res.result;
  installed = ir == 0;
  status = 200;
  snprintf(msg, sizeof(msg), "%s", installed ? "Install submitted" : "Install failed");

out:
  free(e);
  free(buf);
  vol_release(vol);
  JOB_LOCK();
  g_job.active = 0;
  JOB_UNLOCK();
  jbuf_t b = {0};
  if (status == 200) {
    jb_fmt(&b, "{\"ok\":%s,\"msg\":", installed ? "true" : "false");
    jb_str(&b, msg);
    jb_fmt(&b, ",\"result\":%d}", result);
    return send_json(req->fd, 200, &b);
  }
  return send_err(req->fd, status, msg);
}

/* ── /api/ntfs/debug ────────────────────────────────────────────────────── */

int ntfs_debug_request(const http_request_t *req) {
  scan_devices(1);
  jbuf_t b = {0};
  jb_cat(&b, "{\"volumes\":[");
  int first = 1;
  pthread_mutex_lock(&g_mtx);
  for (int i = 0; i < NTFS_MAX_VOLS; i++) {
    const slot_t *s = &g_slot[i];
    if (!s->vol) continue;
    if (!first) jb_cat(&b, ",");
    first = 0;
    jb_fmt(&b, "{\"vol\":%d,\"dev\":", i);
    jb_str(&b, s->dev);
    jb_fmt(&b, ",\"dead\":%d,\"refs\":%d,\"clus\":%u,\"rec\":%u,\"sector\":%u,"
               "\"dirty\":%d,\"totalBytes\":%llu}",
           s->dead, s->refs, s->info.cluster_size, s->info.record_size,
           s->info.sector_size, s->info.dirty,
           (unsigned long long)s->info.total_bytes);
  }
  pthread_mutex_unlock(&g_mtx);
  jb_cat(&b, "],\"devnodes\":[");

  /* what does /dev hold?  (helps when a disk is not detected) */
  DIR *d = opendir(DEV_DIR);
  int n = 0;
  if (d) {
    struct dirent *de;
    while ((de = readdir(d)) != NULL && n < 200) {
      const char *nm = de->d_name;
      if (nm[0] == '.') continue;
      if (strncmp(nm, "da", 2) && strncmp(nm, "ada", 3) && strncmp(nm, "nda", 3) &&
          strncmp(nm, "nvd", 3) && strncmp(nm, "sd", 2) && strncmp(nm, "usb", 3) &&
          strncmp(nm, "cd", 2) && strncmp(nm, "mmc", 3) && strncmp(nm, "nvme", 4))
        continue;
      char path[280];
      snprintf(path, sizeof(path), "%s/%s", DEV_DIR, nm);
      int part;
      char base[32];
      /* only real disk nodes are opened; everything else is just listed */
      int probe = disk_name(nm, &part, base, sizeof(base));
      int fd = probe ? open(path, O_RDONLY) : -1;
      int err = 0;
      unsigned char sec[4096];
      ssize_t got = -1;
      if (probe && fd < 0) err = errno;
      else if (fd >= 0) {
        got = pread(fd, sec, 512, 0);
        if (got < 0) {
          err = errno;
          if (err == EINVAL) {
            got = pread(fd, sec, 4096, 0);
            err = got < 0 ? errno : 0;
          }
        }
        close(fd);
      }
      if (n++) jb_cat(&b, ",");
      jb_cat(&b, "{\"dev\":");
      jb_str(&b, path);
      jb_fmt(&b, ",\"probed\":%s,\"read\":%d,\"errno\":%d,\"ntfs\":%s}",
             probe ? "true" : "false", (int)got, err,
             (got >= 512 && ntfs_boot_serial(sec, (size_t)got) != 0) ? "true" : "false");
    }
    closedir(d);
  }
  jb_cat(&b, "]}");
  return send_json(req->fd, 200, &b);
}
