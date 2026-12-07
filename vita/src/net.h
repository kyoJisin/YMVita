/* YMVita -- HTTP client on libcurl.
 *
 * Replaces the earlier SceHttp draft: this SDK snapshot ships
 * curl-mbedtls, and the backend is plain http://, so libcurl gives us
 * timeouts, redirects and streaming reads for free. All requests run on
 * worker threads; the UI thread never calls curl.
 *
 * init():   curl_global_init + the SceNet/SceNetCtl sysmodules libcurl's
 *           Vita port needs for DNS/routing.
 * get():    buffered GET for JSON replies (bounded by buf_size).
 * stream(): unbounded GET into a YMStreamCb -- the audio module decodes
 *           chunks as they arrive instead of buffering a whole track.
 *
 * Byte counts: /search replies are a few KB; a 320 kbps MP3 streams at
 * ~40 KB/s, so there is no bandwidth pressure on the net path.
 */
#ifndef YM_NET_H
#define YM_NET_H

#include <stddef.h>

#define YM_HTTP_OK            0
#define YM_HTTP_ERR_ARG      -1   /* bad argument / not initialised        */
#define YM_HTTP_ERR_NOMEM    -2
#define YM_HTTP_ERR_MODULE   -3   /* sysmodule load failed                 */
#define YM_HTTP_ERR_NETINIT  -4   /* sceNetInit / sceNetCtlInit            */
#define YM_HTTP_ERR_INIT     -5   /* curl_global_init                      */
#define YM_HTTP_ERR_EASY     -6   /* curl_easy_init / setopt failed        */
#define YM_HTTP_ERR_PERFORM  -7   /* transfer failed (timeout, refused...) */
#define YM_HTTP_ERR_STATUS   -10  /* non-2xx                               */
#define YM_HTTP_ERR_TRUNC    -12  /* response larger than the buffer       */

/* Loads SceNet + SceNetCtl, then curl_global_init. Idempotent (refcounted);
 * timeout_ms is the connect + overall transfer budget in milliseconds. */
int  ym_net_init(unsigned int timeout_ms);
void ym_net_shutdown(void);
int  ym_net_is_online(void);

/* GET <url> into buf (NUL-terminated, bounded). *out_status receives the
 * HTTP code even when the body was truncated / the status is non-2xx. */
int ym_http_get(const char *url, char *buf, size_t buf_size,
                size_t *out_len, int *out_status);

/* Same as ym_http_get with an explicit total timeout (slow endpoints that
 * call Yandex upstream, e.g. /me, /auth/device/poll). */
int ym_http_get_t(const char *url, char *buf, size_t buf_size,
                  size_t *out_len, int *out_status, long timeout_ms);

/* POST with an empty body (backend endpoints that take no payload). */
int ym_http_post(const char *url, char *buf, size_t buf_size,
                 size_t *out_len, int *out_status);

/* Streaming GET: cb(user, data, len) for every received chunk. A non-zero
 * return from cb aborts the transfer; that value is what the function
 * returns (useful to distinguish "user cancelled" from a network error). */
typedef int (*YMStreamCb)(void *user, const char *data, size_t len);
int ym_http_get_stream(const char *url, YMStreamCb cb, void *user,
                       int *out_status);
int ym_http_get_stream_range(const char *url, long long offset,
                             YMStreamCb cb, void *user,
                             int *out_status, volatile long long *out_total);

/* Direct HTTPS/HTTP request with optional OAuth token and form POST body.
 * Returns YM_HTTP_OK on 2xx; if out_curl_rc is non-NULL, stores raw CURLcode. */
int ym_http_req(const char *url, const char *auth_token, const char *post_body,
                char *buf, size_t buf_size, size_t *out_len,
                int *out_status, int *out_curl_rc, long timeout_ms);

/* Convenience: GET <base>/health. */
int ym_http_get_health(const char *base_url, char *body, size_t body_size,
                       size_t *body_len, int *out_status);

#endif /* YM_NET_H */
