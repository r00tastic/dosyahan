/*
 * ntfs_host_tool.c - host-side test driver for src/ntfs_core.c
 *
 *   ntfs_host_tool info    <image> [offset]
 *   ntfs_host_tool extract <image> <destdir> [offset]   copy the whole tree
 *   ntfs_host_tool cat     <image> <path> [offset]      write file to stdout
 *   ntfs_host_tool ls      <image> <path> [offset]      "d|f<TAB>size<TAB>name"
 *   ntfs_host_tool parts   <image> [sector_size]        list MBR/GPT partitions
 *
 * Build and run through scripts/test_ntfs_core_host.py.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/ntfs_core.h"

#ifdef NTFS_TEST_STRICT_ALIGN
extern void ntfs_test_set_sector(uint32_t s);
#endif

static ntfs_vol_t *g_vol;
static unsigned long g_files, g_dirs, g_fail;

static int mkdir_p(const char *path) {
  if (mkdir(path, 0755) != 0 && errno != EEXIST) return -1;
  return 0;
}

static int copy_file(const ntfs_dirent_t *e, const char *dst) {
  ntfs_file_t *f = NULL;
  int rc = ntfs_file_open(g_vol, e->rec, &f);
  if (rc) {
    fprintf(stderr, "open %s: %s\n", e->name, strerror(-rc));
    return rc;
  }
  int fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) { ntfs_file_close(f); return -errno; }
  size_t bs = 777 * 1000 + 13;   /* odd size to exercise unaligned reads */
  unsigned char *buf = malloc(bs);
  uint64_t off = 0, size = ntfs_file_size(f);
  while (off < size) {
    int64_t n = ntfs_file_read(f, off, buf, bs);
    if (n <= 0) { rc = n < 0 ? (int)n : -EIO; break; }
    if (write(fd, buf, (size_t)n) != n) { rc = -EIO; break; }
    off += (uint64_t)n;
  }
  free(buf);
  close(fd);
  ntfs_file_close(f);
  return rc;
}

typedef struct { const char *dir; int depth; } walk_t;
static int walk(const char *ntfs_dir_path, uint64_t rec, const char *dst, int d);

typedef struct {
  ntfs_dirent_t *items;
  size_t n, cap;
} list_t;

static int collect(void *ctx, const ntfs_dirent_t *e) {
  list_t *l = ctx;
  if (l->n == l->cap) {
    l->cap = l->cap ? l->cap * 2 : 64;
    l->items = realloc(l->items, l->cap * sizeof(*l->items));
  }
  l->items[l->n++] = *e;
  return 0;
}

static int walk(const char *ntfs_dir_path, uint64_t rec, const char *dst,
                int d) {
  if (d > 64) return -ELOOP;
  if (mkdir_p(dst)) return -errno;
  list_t l = {0};
  int rc = ntfs_dir_foreach(g_vol, rec, collect, &l);
  if (rc) {
    fprintf(stderr, "list %s: %s\n", ntfs_dir_path, strerror(-rc));
    g_fail++;
    free(l.items);
    return rc;
  }
  for (size_t i = 0; i < l.n; i++) {
    ntfs_dirent_t *e = &l.items[i];
    char child[8192], nchild[8192];
    snprintf(child, sizeof(child), "%s/%s", dst, e->name);
    snprintf(nchild, sizeof(nchild), "%s/%s", ntfs_dir_path, e->name);
    if (e->attrs & NTFS_ATTR_REPARSE) continue;
    if (e->is_dir) {
      g_dirs++;
      walk(nchild, e->rec, child, d + 1);
    } else {
      g_files++;
      int r2 = copy_file(e, child);
      if (r2) { g_fail++; fprintf(stderr, "FAIL %s: %s\n", nchild, strerror(-r2)); }
    }
  }
  free(l.items);
  return 0;
}

static int cmp_ent(const void *a, const void *b) {
  return strcmp(((const ntfs_dirent_t *)a)->name, ((const ntfs_dirent_t *)b)->name);
}

int main(int argc, char **argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: %s info|extract|cat|ls|parts <image> ...\n", argv[0]);
    return 2;
  }
  const char *cmd = argv[1];
#ifdef NTFS_TEST_STRICT_ALIGN
  if (getenv("NTFS_STRICT_SECTOR"))
    ntfs_test_set_sector((uint32_t)atoi(getenv("NTFS_STRICT_SECTOR")));
#endif
  int fd = open(argv[2], O_RDONLY);
  if (fd < 0) { perror("open"); return 2; }

  if (!strcmp(cmd, "parts")) {
    uint32_t ss = argc > 3 ? (uint32_t)atoi(argv[3]) : 512;
    ntfs_part_t p[16];
    int n = ntfs_list_partitions(fd, ss, p, 16);
    if (n < 0) { fprintf(stderr, "parts: %s\n", strerror(-n)); return 1; }
    for (int i = 0; i < n; i++)
      printf("%llu %llu\n", (unsigned long long)p[i].start,
             (unsigned long long)p[i].length);
    return 0;
  }

  int offarg = !strcmp(cmd, "extract") ? 4 : (!strcmp(cmd, "info") ? 3 : 4);
  uint64_t off = argc > offarg ? strtoull(argv[offarg], NULL, 0) : 0;
  int rc = ntfs_vol_open_fd(fd, 1, off, 0, &g_vol);
  if (rc) { fprintf(stderr, "open volume: %s\n", strerror(-rc)); return 1; }

  if (!strcmp(cmd, "info")) {
    ntfs_vol_info_t vi;
    ntfs_vol_info(g_vol, &vi);
    printf("label=%s total=%llu clus=%u rec=%u sector=%u dirty=%d serial=%llx\n",
           vi.label, (unsigned long long)vi.total_bytes, vi.cluster_size,
           vi.record_size, vi.sector_size, vi.dirty,
           (unsigned long long)vi.serial);
  } else if (!strcmp(cmd, "extract") && argc >= 4) {
    walk("", NTFS_ROOT_REC, argv[3], 0);
    printf("files=%lu dirs=%lu failures=%lu\n", g_files, g_dirs, g_fail);
    ntfs_vol_close(g_vol);
    return g_fail ? 1 : 0;
  } else if (!strcmp(cmd, "cat") && argc >= 4) {
    ntfs_dirent_t e;
    rc = ntfs_resolve(g_vol, argv[3], &e);
    if (rc) { fprintf(stderr, "resolve: %s\n", strerror(-rc)); return 1; }
    ntfs_file_t *f;
    rc = ntfs_file_open(g_vol, e.rec, &f);
    if (rc) { fprintf(stderr, "open: %s\n", strerror(-rc)); return 1; }
    unsigned char buf[65536];
    uint64_t o = 0;
    for (;;) {
      int64_t n = ntfs_file_read(f, o, buf, sizeof(buf));
      if (n <= 0) break;
      fwrite(buf, 1, (size_t)n, stdout);
      o += (uint64_t)n;
    }
    ntfs_file_close(f);
  } else if (!strcmp(cmd, "stat") && argc >= 4) {
    ntfs_dirent_t e;
    rc = ntfs_resolve(g_vol, argv[3], &e);
    if (rc) { fprintf(stderr, "resolve: %s\n", strerror(-rc)); return 1; }
    ntfs_file_t *f;
    rc = ntfs_file_open(g_vol, e.rec, &f);
    if (rc) { fprintf(stderr, "open: %s\n", strerror(-rc)); return 1; }
    printf("rec=%llu size=%llu runs=%zu\n", (unsigned long long)e.rec,
           (unsigned long long)ntfs_file_size(f), ntfs_file_run_count(f));
    ntfs_file_close(f);
  } else if (!strcmp(cmd, "ls") && argc >= 4) {
    ntfs_dirent_t e;
    rc = ntfs_resolve(g_vol, argv[3], &e);
    if (rc) { fprintf(stderr, "resolve: %s\n", strerror(-rc)); return 1; }
    list_t l = {0};
    rc = ntfs_dir_foreach(g_vol, e.rec, collect, &l);
    if (rc) { fprintf(stderr, "ls: %s\n", strerror(-rc)); return 1; }
    qsort(l.items, l.n, sizeof(*l.items), cmp_ent);
    for (size_t i = 0; i < l.n; i++)
      printf("%c\t%llu\t%s\n", l.items[i].is_dir ? 'd' : 'f',
             (unsigned long long)l.items[i].size, l.items[i].name);
    free(l.items);
  }
  ntfs_vol_close(g_vol);
  return 0;
}
