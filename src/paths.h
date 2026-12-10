/*
 * Canonical on-console data layout for Dosyahan.
 * Single root: /data/Dosyahan — do not introduce alternate casings or
 * sibling trees with alternate casing.
 */

#pragma once

#define DOSYAHAN_DATA_ROOT          "/data"
#define DOSYAHAN_DATA_DIR           "/data/Dosyahan"
#define DOSYAHAN_HOMEBREW_DIR       "/data/homebrew"

#define DOSYAHAN_LOG_PATH           DOSYAHAN_DATA_DIR "/log.txt"
#define DOSYAHAN_CRASH_LOG_PATH     DOSYAHAN_DATA_DIR "/crash.log"
#define DOSYAHAN_BOOT_LOG_PATH      DOSYAHAN_DATA_DIR "/boot.log"
#define DOSYAHAN_SHORTCUTS_PATH     DOSYAHAN_DATA_DIR "/shortcuts.txt"
#define DOSYAHAN_SHORTCUTS_TMP      DOSYAHAN_DATA_DIR "/shortcuts.tmp"
#define DOSYAHAN_SEARCH_IDX         DOSYAHAN_DATA_DIR "/search.idx"
#define DOSYAHAN_SEARCH_IDX_TMP     DOSYAHAN_DATA_DIR "/search.idx.tmp"
#define DOSYAHAN_SEARCH_CRAWL_LOG   DOSYAHAN_DATA_DIR "/search_crawl.log"
#define DOSYAHAN_PKG_STATUS_PATH    DOSYAHAN_DATA_DIR "/pkg-install-status.json"
#define DOSYAHAN_PKG_STATUS_TMP     DOSYAHAN_DATA_DIR "/pkg-install-status.tmp"
#define DOSYAHAN_PKG_LOG_PATH       DOSYAHAN_DATA_DIR "/pkg-installer.log"
/* Integrated archive jobs live under the same data root. */
#define DOSYAHAN_ARCHIVE_INTEGRATED_DIR DOSYAHAN_DATA_DIR "/archive-integrated"
#define DOSYAHAN_ARCHIVE_STANDALONE_DIR DOSYAHAN_DATA_DIR "/archive"

/* PS5 home Media tile (param.json applicationCategoryType 65536). */
#define DOSYAHAN_APP_TITLE_ID "DOSY00001"
#define DOSYAHAN_APP_ROOT     "/user/app"
#define DOSYAHAN_APP_PARENT   DOSYAHAN_APP_ROOT "/"
#define DOSYAHAN_DEEPLINK_URI "http://127.0.0.1:6006/"
