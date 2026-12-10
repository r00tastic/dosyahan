/*
 * ntfs_http_host.c - drives the HTTP handlers of src/ntfs.c on the host with
 * stubbed websrv/appinst functions.  Each invocation is one request; the HTTP
 * response (status line fields + body) is captured in a temp file.
 *
 *   ntfs_http_host volumes [rescan]
 *   ntfs_http_host ls   <vol> <path>
 *   ntfs_http_host dl   <vol> <path> <outfile> [GET|HEAD]
 *   ntfs_http_host copy <vol> <src> <dst> <overwrite> [cancel_after_ms]
 *   ntfs_http_host install <vol> <path>
 *   ntfs_http_host debug
 *   ntfs_http_host badpost <path> <rawbody>        (malformed bodies)
 *
 * Env: NTFS_DEV_DIR (dir with symlinks "da0"), NTFS_TMP_DIR.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../src/appinst_direct.h"
#include "../src/ntfs.h"
#include "../src/websrv.h"

/* ── stubs for the real HTTP server ─────────────────────────────────────── */

static int g_keep = 1;
static char g_last_installed[2048];

void websrv_conn_set_keep_alive(int on) { g_keep = on; }
int  websrv_conn_get_keep_alive(void) { return g_keep; }
unsigned short websrv_get_runtime_port(void) { return 6006; }

int websrv_write_all(int fd, const void *data, size_t size) {
  const char *p = data;
  while (size) {
    ssize_t w = write(fd, p, size);
    if (w < 0) { if (errno == EINTR) continue; return -1; }
    p += w;
    size -= (size_t)w;
  }
  return 0;
}

int websrv_send_headers(int fd, int status, const char *mime, size_t size,
                        const char *extra) {
  char h[2048];
  int n = snprintf(h, sizeof(h),
                   "HTTP/1.1 %d X\r\nContent-Type: %s\r\nContent-Length: %zu\r\n%s\r\n",
                   status, mime ? mime : "", size, extra ? extra : "");
  /* the real server uses a 1024-byte header buffer: enforce that limit */
  if (n < 0 || n >= 1024) return -1;
  return websrv_write_all(fd, h, (size_t)n);
}

int websrv_send(int fd, int status, const char *mime, const void *data,
                size_t size) {
  if (websrv_send_headers(fd, status, mime, size, NULL) != 0) return -1;
  return websrv_write_all(fd, data, size);
}

int websrv_send_text(int fd, int status, const char *mime, const char *body) {
  return websrv_send(fd, status, mime, body, strlen(body));
}

int websrv_send_error_json(int fd, int status, const char *message) {
  char b[640];
  snprintf(b, sizeof(b), "{\"ok\":false,\"error\":\"%s\"}", message);
  return websrv_send_text(fd, status, "application/json", b);
}

void websrv_url_decode(char *out, size_t out_size, const char *in) {
  size_t o = 0;
  for (; *in && o + 1 < out_size; in++) {
    if (*in == '%' && in[1] && in[2]) {
      char hx[3] = { in[1], in[2], 0 };
      out[o++] = (char)strtol(hx, NULL, 16);
      in += 2;
    } else if (*in == '+') {
      out[o++] = ' ';
    } else {
      out[o++] = *in;
    }
  }
  out[o] = 0;
}

int websrv_get_query_arg(const http_request_t *req, const char *name, char *out,
                         size_t out_size) {
  const char *p = req->query;
  size_t nl = strlen(name);
  if (out_size) out[0] = 0;
  while (p && *p) {
    const char *amp = strchr(p, '&');
    size_t len = amp ? (size_t)(amp - p) : strlen(p);
    if (len > nl && !strncmp(p, name, nl) && p[nl] == '=') {
      char val[2048];
      size_t vl = len - nl - 1;
      if (vl >= sizeof(val)) vl = sizeof(val) - 1;
      memcpy(val, p + nl + 1, vl);
      val[vl] = 0;
      websrv_url_decode(out, out_size, val);
      return 1;
    }
    if (!amp) break;
    p = amp + 1;
  }
  return 0;
}

int dosyahan_appinst_busy(void) { return 0; }
int dosyahan_appinst_install_pkg(const char *path, const char *content_name,
                                dosyahan_appinst_result_t *result) {
  (void)content_name;
  snprintf(g_last_installed, sizeof(g_last_installed), "%s", path);
  memset(result, 0, sizeof(*result));
  result->result = 0;
  return 0;
}
int dosyahan_appinst_install_url(const char *url, const char *content_name,
                                dosyahan_appinst_result_t *result) {
  (void)content_name;
  snprintf(g_last_installed, sizeof(g_last_installed), "%s", url);
  memset(result, 0, sizeof(*result));
  result->result = 0;
  return 0;
}

/* ── helpers ────────────────────────────────────────────────────────────── */

static void urlenc(const char *s, char *out, size_t cap) {
  size_t o = 0;
  for (; *s && o + 4 < cap; s++) {
    unsigned char c = (unsigned char)*s;
    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        c == '-' || c == '_' || c == '.' || c == '/' || c == '~')
      out[o++] = (char)c;
    else
      o += (size_t)snprintf(out + o, cap - o, "%%%02X", c);
  }
  out[o] = 0;
}

static int g_out_fd;

static void begin(http_request_t *req, const char *method, const char *query) {
  char tmpl[] = "/tmp/ntfs_http_XXXXXX";
  g_out_fd = mkstemp(tmpl);
  unlink(tmpl);
  memset(req, 0, sizeof(*req));
  req->fd = g_out_fd;
  snprintf(req->method, sizeof(req->method), "%s", method);
  snprintf(req->query, sizeof(req->query), "%s", query);
}

/* Dump the captured response: first line "STATUS n", then the body. */
static int finish(int rc, const char *body_file) {
  off_t end = lseek(g_out_fd, 0, SEEK_END);
  char *buf = malloc((size_t)end + 1);
  lseek(g_out_fd, 0, SEEK_SET);
  size_t got = 0;
  while (got < (size_t)end) {
    ssize_t r = read(g_out_fd, buf + got, (size_t)end - got);
    if (r <= 0) break;
    got += (size_t)r;
  }
  buf[got] = 0;
  int status = 0;
  sscanf(buf, "HTTP/1.1 %d", &status);
  char *hdr_end = strstr(buf, "\r\n\r\n");
  size_t hl = hdr_end ? (size_t)(hdr_end - buf) + 4 : got;
  size_t clen = 0;
  const char *cl = strstr(buf, "Content-Length: ");
  if (cl) clen = (size_t)strtoull(cl + 16, NULL, 10);
  fprintf(stderr, "STATUS %d RC %d BODY %zu CLEN %zu KEEP %d\n", status, rc,
          got - hl, clen, g_keep);
  if (hdr_end) {
    const char *cd = strstr(buf, "Content-Disposition: ");
    if (cd) {
      const char *e = strstr(cd, "\r\n");
      fprintf(stderr, "%.*s\n", (int)(e - cd), cd);
    }
  }
  if (body_file) {
    FILE *f = fopen(body_file, "wb");
    fwrite(buf + hl, 1, got - hl, f);
    fclose(f);
  } else {
    fwrite(buf + hl, 1, got - hl, stdout);
  }
  free(buf);
  close(g_out_fd);
  return status;
}

static void progress_loop(int cancel_after_ms) {
  int waited = 0;
  for (;;) {
    http_request_t req;
    begin(&req, "GET", "");
    ntfs_progress_request(&req);
    off_t end = lseek(g_out_fd, 0, SEEK_END);
    char *buf = malloc((size_t)end + 1);
    lseek(g_out_fd, 0, SEEK_SET);
    ssize_t r = read(g_out_fd, buf, (size_t)end);
    buf[r > 0 ? r : 0] = 0;
    close(g_out_fd);
    char *body = strstr(buf, "\r\n\r\n");
    body = body ? body + 4 : buf;
    int active = strstr(body, "\"active\":1") != NULL;
    if (!active) {
      printf("%s\n", body);
      free(buf);
      return;
    }
    free(buf);
    usleep(20000);
    waited += 20;
    if (cancel_after_ms > 0 && waited >= cancel_after_ms) {
      http_request_t c;
      begin(&c, "POST", "");
      ntfs_cancel_request(&c);
      close(g_out_fd);
      cancel_after_ms = 0;
    }
  }
}

static void json_escape_path(const char *s, char *out, size_t cap) {
  size_t o = 0;
  for (; *s && o + 7 < cap; s++) {
    if (*s == '"' || *s == '\\') out[o++] = '\\';
    out[o++] = *s;
  }
  out[o] = 0;
}

int main(int argc, char **argv) {
  if (argc < 2) return 2;
  http_request_t req;
  char q[4096], pe[2048], e1[2048], e2[2048];
  const char *cmd = argv[1];

  if (!strcmp(cmd, "volumes")) {
    begin(&req, "GET", argc > 2 ? "rescan=1" : "");
    int rc = ntfs_volumes_request(&req);
    return finish(rc, NULL) == 200 ? 0 : 1;
  }
  if (!strcmp(cmd, "debug")) {
    begin(&req, "GET", "");
    int rc = ntfs_debug_request(&req);
    return finish(rc, NULL) == 200 ? 0 : 1;
  }
  if (!strcmp(cmd, "ls") && argc >= 4) {
    urlenc(argv[3], pe, sizeof(pe));
    snprintf(q, sizeof(q), "vol=%s&path=%s", argv[2], pe);
    begin(&req, "GET", q);
    int rc = ntfs_ls_request(&req);
    return finish(rc, NULL) == 200 ? 0 : 1;
  }
  if (!strcmp(cmd, "dl") && argc >= 5) {
    urlenc(argv[3], pe, sizeof(pe));
    snprintf(q, sizeof(q), "vol=%s&path=%s", argv[2], pe);
    begin(&req, argc > 5 ? argv[5] : "GET", q);
    if (argc > 6) snprintf(req.range, sizeof(req.range), "%s", argv[6]);
    int rc = ntfs_dl_request(&req);
    int st = finish(rc, argv[4]);
    return (st == 200 || st == 206) ? 0 : 1;
  }
  if (!strcmp(cmd, "copy") && argc >= 6) {
    json_escape_path(argv[3], e1, sizeof(e1));
    json_escape_path(argv[4], e2, sizeof(e2));
    char body[4096];
    int n = snprintf(body, sizeof(body),
                     "{\"vol\":%s,\"src\":\"%s\",\"dst\":\"%s\",\"overwrite\":%s}",
                     argv[2], e1, e2, argv[5]);
    begin(&req, "POST", "");
    int rc = ntfs_copyto_request(&req, body, (size_t)n, (size_t)n);
    int st = finish(rc, "/dev/null");
    if (st != 200) return 1;
    progress_loop(argc > 6 ? atoi(argv[6]) : 0);
    return 0;
  }
  if (!strcmp(cmd, "install") && argc >= 4) {
    json_escape_path(argv[3], e1, sizeof(e1));
    char body[4096];
    int n = argc > 4
        ? snprintf(body, sizeof(body), "{\"vol\":%s,\"path\":\"%s\",\"direct\":%s}", argv[2], e1, argv[4])
        : snprintf(body, sizeof(body), "{\"vol\":%s,\"path\":\"%s\"}", argv[2], e1);
    begin(&req, "POST", "");
    int rc = ntfs_install_request(&req, body, (size_t)n, (size_t)n);
    int st = finish(rc, NULL);
    printf("\ninstalled_path=%s\n", g_last_installed);
    return st == 200 ? 0 : 1;
  }
  if (!strcmp(cmd, "badpost") && argc >= 4) {
    begin(&req, "POST", "");
    size_t n = strlen(argv[3]);
    int rc = !strcmp(argv[2], "copyto") ? ntfs_copyto_request(&req, argv[3], n, n)
                                        : ntfs_install_request(&req, argv[3], n, n);
    return finish(rc, NULL) == 200 ? 0 : 1;
  }
  return 2;
}
