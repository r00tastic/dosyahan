/* Validated metadata from a local PS4/PS5 PKG container. */

#pragma once

#include <stddef.h>
#include <stdint.h>

#define DOSYAHAN_PKG_FORMAT_UNKNOWN 0U
#define DOSYAHAN_PKG_FORMAT_CNT 1U
#define DOSYAHAN_PKG_FORMAT_FIH 2U

typedef struct dosyahan_pkg_file_info {
  uint64_t size;
  uint32_t content_type;
  uint32_t content_flags;
  uint32_t format;
  char content_id[49];
  char title_id[16];
} dosyahan_pkg_file_info_t;

/* Pure header parser used by the file validator and host regression tests. */
int dosyahan_pkg_header_validate(const unsigned char *header,
                                size_t header_size, uint64_t file_size,
                                dosyahan_pkg_file_info_t *info);

/* Sony's InstallByPackage path is not safe for NPXS system packages. */
int dosyahan_pkg_file_is_system(const dosyahan_pkg_file_info_t *info);

/*
 * Validates a known CNT or FIH package header and regular-file identity.
 * CNT additionally validates its declared size and printable content ID;
 * FIH metadata is opaque and is returned by Sony after submission.
 */
int dosyahan_pkg_file_validate(const char *path,
                              dosyahan_pkg_file_info_t *info,
                              char *error, size_t error_size);
