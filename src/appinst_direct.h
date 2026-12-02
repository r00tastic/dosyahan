/* AppInst operations shipped inside the single Dosyahan ELF. */

#pragma once

#include <stdint.h>

#define DOSYAHAN_APPINST_CONTENT_ID_CAPACITY 48U

typedef struct dosyahan_appinst_result {
  int32_t result;
  int32_t firmware_major;
  int32_t authid_result;
  int32_t init_result;
  int32_t primary_result;
  int32_t fallback_result;
  int32_t restore_authid_result;
  int32_t user_app_writable;
  int32_t title_dir_resolved;
  int32_t install_all_resolved;
  int32_t skipped_unchanged;
  int32_t used_embedded_worker;
  char content_id[DOSYAHAN_APPINST_CONTENT_ID_CAPACITY];
} dosyahan_appinst_result_t;

typedef struct dosyahan_appinst_status {
  char status[16];
  uint64_t downloaded_size;
  uint64_t total_size;
  int32_t error_code;
} dosyahan_appinst_status_t;

int dosyahan_appinst_install_tile(dosyahan_appinst_result_t *result);
int dosyahan_appinst_install_pkg(const char *path, const char *content_name,
                                dosyahan_appinst_result_t *result);
int dosyahan_appinst_install_url(const char *url, const char *content_name,
                                dosyahan_appinst_result_t *result);
int dosyahan_appinst_get_status(const char *content_id,
                               dosyahan_appinst_status_t *status);
int dosyahan_appinst_busy(void);
int dosyahan_appinst_firmware_major(void);
int dosyahan_pkg_worker_stop(void);
