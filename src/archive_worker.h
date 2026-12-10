/*
 * Dosyahan - archive extraction entry points.
 */

#pragma once

/* Shared runtime/API contract. Four was fastest in sustained PS5 RAR tests;
   manual tuning remains available up to eight. ZIP itself is serial. */
#define DOSYAHAN_ARCHIVE_MAX_THREADS 8U
#define DOSYAHAN_ARCHIVE_AUTO_MAX_THREADS 4U
#define DOSYAHAN_ARCHIVE_RAR_MAX_THREADS 8U

#ifdef __cplusplus
extern "C" {
#endif

int dosyahan_archive_run_prepared_job(void);
int dosyahan_archive_start_daemon(void);
void dosyahan_archive_stop_daemon(void);

#ifdef __cplusplus
}
#endif
