/*
 * test_ntfs_write_host.c - verifies NTFS write operations in ntfs_core.c
 * against real mkntfs images and ntfs-3g / ntfsfix.
 */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/ntfs_core.h"

static void fill_pattern(uint8_t *buf, size_t n, uint32_t seed) {
  uint32_t x = seed ? seed : 1;
  for (size_t i = 0; i < n; i++) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    buf[i] = (uint8_t)(x & 0xFF);
  }
}

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: %s <ntfs.img>\n", argv[0]);
    return 2;
  }
  int fd = open(argv[1], O_RDWR);
  assert(fd >= 0);

  ntfs_vol_t *v = NULL;
  assert(ntfs_vol_open_fd(fd, 1, 0, 0, &v) == 0);
  int64_t fb0 = ntfs_vol_free_bytes(v);
  assert(fb0 > 10 * 1024 * 1024);

  /* 1) Create a directory "/FromPS5" and nested "/FromPS5/SubDir". */
  uint64_t dir1 = 0, dir2 = 0;
  int rc1 = ntfs_create_entry(v, NTFS_ROOT_REC, "FromPS5", 1, &dir1);
  if (rc1 != 0) {
    fprintf(stderr, "ntfs_create_entry FromPS5 failed: %d (%s)\n", rc1, strerror(-rc1));
    return 1;
  }
  assert(dir1 >= 24);
  assert(ntfs_create_entry(v, NTFS_ROOT_REC, "FromPS5", 1, NULL) == -EEXIST);
  assert(ntfs_create_entry(v, dir1, "SubDir", 1, &dir2) == 0);

  /* 2) Create a small resident file and verify readback. */
  uint64_t frec_small = 0;
  const char *hello = "Merhaba PS5 -> NTFS write test!\n";
  assert(ntfs_create_entry(v, dir1, "merhaba.txt", 0, &frec_small) == 0);
  assert(ntfs_file_append(v, dir1, frec_small, hello, strlen(hello)) == 0);

  ntfs_dirent_t dent;
  assert(ntfs_resolve(v, "/FromPS5/merhaba.txt", &dent) == 0);
  assert(dent.size == strlen(hello));
  ntfs_file_t *rf = NULL;
  assert(ntfs_file_open(v, dent.rec, &rf) == 0);
  char rbuf[128] = {0};
  assert(ntfs_file_read(rf, 0, rbuf, sizeof(rbuf)) == (int64_t)strlen(hello));
  assert(memcmp(rbuf, hello, strlen(hello)) == 0);
  ntfs_file_close(rf);

  /* 3) Create a large non-resident file (3.5 MiB in chunks) and verify. */
  uint64_t frec_big = 0;
  size_t big_sz = 3500000;
  uint8_t *big = malloc(big_sz);
  assert(big != NULL);
  fill_pattern(big, big_sz, 0xC0FFEEu);
  assert(ntfs_create_entry(v, dir2, "big_game.pkg", 0, &frec_big) == 0);
  size_t pos = 0;
  while (pos < big_sz) {
    size_t chunk = big_sz - pos;
    if (chunk > 524288) chunk = 524288;
    assert(ntfs_file_append(v, dir2, frec_big, big + pos, chunk) == 0);
    pos += chunk;
  }

  assert(ntfs_resolve(v, "/FromPS5/SubDir/big_game.pkg", &dent) == 0);
  assert(dent.size == big_sz);
  assert(ntfs_file_open(v, dent.rec, &rf) == 0);
  uint8_t *verify = malloc(big_sz);
  assert(verify != NULL);
  assert(ntfs_file_read(rf, 0, verify, big_sz) == (int64_t)big_sz);
  assert(memcmp(big, verify, big_sz) == 0);
  ntfs_file_close(rf);
  free(verify);
  free(big);

  /* 3b) Streaming writer: large file in 4 MiB chunks. */
  uint64_t wrec = 0;
  size_t wsz = 48u * 1024 * 1024 + 12345;
  if (argc >= 3) wsz = (size_t)strtoull(argv[2], NULL, 0);
  uint8_t *wdata = malloc(wsz);
  assert(wdata != NULL);
  fill_pattern(wdata, wsz, 0xABCDEF01u);
  assert(ntfs_create_entry(v, dir2, "writer_big.bin", 0, &wrec) == 0);
  int64_t fb_before = ntfs_vol_free_bytes(v);
  ntfs_writer_t *wr = NULL;
  assert(ntfs_writer_open(v, dir2, wrec, wsz, &wr) == 0);
  for (size_t p = 0; p < wsz; ) {
    size_t chunk = wsz - p;
    if (chunk > (4u << 20)) chunk = 4u << 20;
    assert(ntfs_writer_write(wr, wdata + p, chunk) == 0);
    p += chunk;
  }
  assert(ntfs_writer_finish(wr) == 0);
  int64_t fb_after = ntfs_vol_free_bytes(v);
  int64_t used = fb_before - fb_after;
  if (used < (int64_t)wsz || used > (int64_t)wsz + 4 * 1024 * 1024) {
    fprintf(stderr, "writer space accounting off: used=%lld size=%zu\n",
            (long long)used, wsz);
    return 1;
  }
  assert(ntfs_resolve(v, "/FromPS5/SubDir/writer_big.bin", &dent) == 0);
  assert(dent.size == wsz);
  assert(ntfs_file_open(v, dent.rec, &rf) == 0);
  uint8_t *wv = malloc(wsz);
  assert(wv != NULL);
  assert(ntfs_file_read(rf, 0, wv, wsz) == (int64_t)wsz);
  assert(memcmp(wdata, wv, wsz) == 0);
  ntfs_file_close(rf);
  free(wv);

  /* 3c) Aborted writer must release every cluster it allocated. */
  uint64_t arec = 0;
  assert(ntfs_create_entry(v, dir2, "aborted.bin", 0, &arec) == 0);
  int64_t fb2 = ntfs_vol_free_bytes(v);
  ntfs_writer_t *ar = NULL;
  assert(ntfs_writer_open(v, dir2, arec, 8u << 20, &ar) == 0);
  assert(ntfs_writer_write(ar, wdata, 4u << 20) == 0);
  ntfs_writer_abort(ar);
  int64_t fb3 = ntfs_vol_free_bytes(v);
  if (fb2 != fb3) {
    fprintf(stderr, "aborted writer leaked %lld bytes\n",
            (long long)(fb2 - fb3));
    return 1;
  }
  assert(ntfs_resolve(v, "/FromPS5/SubDir/aborted.bin", &dent) == 0);
  assert(dent.size == 0);

  /* 3d) Writer on a tiny file must stay resident. */
  uint64_t srec = 0;
  assert(ntfs_create_entry(v, dir1, "writer_small.txt", 0, &srec) == 0);
  ntfs_writer_t *sr = NULL;
  assert(ntfs_writer_open(v, dir1, srec, 0, &sr) == 0);
  assert(ntfs_writer_write(sr, hello, strlen(hello)) == 0);
  assert(ntfs_writer_finish(sr) == 0);
  assert(ntfs_resolve(v, "/FromPS5/writer_small.txt", &dent) == 0);
  assert(dent.size == strlen(hello));
  free(wdata);

  /* 4) Create 60 files in a folder to trigger $INDEX_ROOT -> INDX spill. */
  uint64_t dir_many = 0;
  assert(ntfs_create_entry(v, dir1, "ManyFiles", 1, &dir_many) == 0);
  for (int i = 0; i < 60; i++) {
    char nm[64];
    snprintf(nm, sizeof(nm), "file_%03d_long_name_for_index_spill.txt", i);
    uint64_t r = 0;
    int crc = ntfs_create_entry(v, dir_many, nm, 0, &r);
    if (crc != 0) {
      fprintf(stderr, "create %d (%s) failed: %d (%s)\n", i, nm, crc, strerror(-crc));
      return 1;
    }
    assert(ntfs_file_append(v, dir_many, r, nm, strlen(nm)) == 0);
  }
  for (int i = 0; i < 60; i++) {
    char p[128], nm[64];
    snprintf(nm, sizeof(nm), "file_%03d_long_name_for_index_spill.txt", i);
    snprintf(p, sizeof(p), "/FromPS5/ManyFiles/%s", nm);
    assert(ntfs_resolve(v, p, &dent) == 0);
    assert(dent.size == strlen(nm));
  }

  /* 5) Rename and unlink test. */
  assert(ntfs_rename_entry(v, dir1, "merhaba.txt", dir1, "renamed_merhaba.txt") == 0);
  assert(ntfs_resolve(v, "/FromPS5/merhaba.txt", &dent) == -ENOENT);
  assert(ntfs_resolve(v, "/FromPS5/renamed_merhaba.txt", &dent) == 0);

  uint64_t temp_rec = 0;
  assert(ntfs_create_entry(v, dir1, "to_delete.bin", 0, &temp_rec) == 0);
  assert(ntfs_file_append(v, dir1, temp_rec, "1234567890", 10) == 0);
  assert(ntfs_unlink_entry(v, dir1, "to_delete.bin") == 0);
  assert(ntfs_resolve(v, "/FromPS5/to_delete.bin", &dent) == -ENOENT);

  ntfs_vol_close(v);
  printf("NTFS write host test OK\n");
  return 0;
}
