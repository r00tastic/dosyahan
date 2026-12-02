/*
 * Dosyahan - indexed filename/path search.
 */

#pragma once

#include "websrv.h"

int dosyahan_search_request(const http_request_t *req, const char *url);
void dosyahan_search_mark_stale(const char *reason);
void dosyahan_search_shutdown(void);
