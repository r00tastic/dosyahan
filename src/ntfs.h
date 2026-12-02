/*
 * ntfs.h - HTTP front end for read-only NTFS USB/HDD support.
 *
 * The parser itself lives in ntfs_core.c; this file only maps devices to
 * volumes, serves the JSON API and runs copy jobs.
 *
 *   GET  /api/ntfs/volumes[?rescan=1]
 *   POST /api/ntfs/eject?vol=N
 *   GET  /api/ntfs/ls?vol=N&path=/dir
 *   GET  /api/ntfs/dl?vol=N&path=/file[&name=filename]
 *   GET  /api/ntfs/progress
 *   GET  /api/ntfs/debug
 *   POST /api/ntfs/cancel
 *   POST /api/ntfs/install   {"vol":N,"path":"/file.pkg"}
 *   POST /api/ntfs/copyto    {"vol":N,"src":"/path","dst":"/ps5/dir","overwrite":0|1}
 */
#pragma once

#include <stddef.h>
#include "pkg_file.h"
#include "websrv.h"

int ntfs_volumes_request(const http_request_t *req);
int ntfs_eject_request(const http_request_t *req);
int ntfs_ls_request(const http_request_t *req);
int ntfs_dl_request(const http_request_t *req);
int ntfs_debug_request(const http_request_t *req);
int ntfs_progress_request(const http_request_t *req);
int ntfs_cancel_request(const http_request_t *req);

int ntfs_validate_pkg_file(int vol, const char *path,
                           dosyahan_pkg_file_info_t *info,
                           char *error, size_t error_size);
int ntfs_build_dl_url(int vol, const char *path,
                      char *url_out, size_t url_size);

/* body/body_len = bytes already read with the headers; content_size = the
 * request's Content-Length (the handlers read the remainder themselves). */
int ntfs_install_request(const http_request_t *req, const char *body,
                         size_t body_len, size_t content_size);
int ntfs_copyto_request(const http_request_t *req, const char *body,
                        size_t body_len, size_t content_size);
int ntfs_copyfrom_request(const http_request_t *req, const char *body,
                          size_t body_len, size_t content_size);
int ntfs_mkdir_request(const http_request_t *req, const char *body,
                       size_t body_len, size_t content_size);
int ntfs_delete_request(const http_request_t *req, const char *body,
                        size_t body_len, size_t content_size);
int ntfs_rename_request(const http_request_t *req, const char *body,
                        size_t body_len, size_t content_size);
int ntfs_upload_request(const http_request_t *req, const char *body,
                        size_t body_len, size_t content_size);
