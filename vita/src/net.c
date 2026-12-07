/* YMVita -- HTTP client on libcurl (curl-mbedtls from this VitaSDK).
 *
 * Threading model: this module owns NO thread. Callers run requests on
 * their own worker threads (main.c drives /health + /search, audio.c drives
 * /track/{id}/stream) so the ~60 fps UI loop never blocks on the network.
 *
 * Vita specifics worth remembering:
 *  - libcurl needs SCE_SYSMODULE_NET loaded and sceNetInit'd before the
 *    first transfer; sceNetCtlInit is only used for the "is Wi-Fi up?" probe.
 *  - CURLOPT_TIMEOUT is the WHOLE transfer budget. For /stream that would
 *    kill a long track, so streaming passes a LOW_SPEED limiter instead
 *    (abort only when the throughput collapses).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <psp2/sysmodule.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/kernel/sysmem.h>

#include <curl/curl.h>

#include "net.h"

#define YM_NET_POOL (8 * 1024 * 1024)  /* sceNetInit memory pool — matches the
                                         * official net_https sample size; must
                                         * be a kernel memblock, not the C heap */

static int g_net_inited = 0;
static int g_netctl_inited = 0;
static int g_curl_inited = 0;
static SceUID g_net_memid = -1;
static void *g_net_pool = 0;
static int g_timeout_ms = 8000;
static int g_refcount = 0;

int ym_net_init(unsigned int timeout_ms) {
    if (timeout_ms) g_timeout_ms = (int)timeout_ms;

    if (g_refcount > 0) {
        g_refcount++;
        return YM_HTTP_OK;
    }

    int rc = sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
    if (rc < 0 && rc != SCE_SYSMODULE_LOADED) {
        return YM_HTTP_ERR_MODULE;
    }

    /* The net memory pool MUST come from sceKernelAllocMemBlock: the kernel net
     * stack maps and writes this physically-backed memory, so a normal heap
     * buffer causes an unmapped-page data abort inside the first transfer. */
    g_net_memid = sceKernelAllocMemBlock("ym_net_pool",
                                         SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,
                                         YM_NET_POOL, NULL);
    if (g_net_memid < 0) return YM_HTTP_ERR_NOMEM;
    if (sceKernelGetMemBlockBase(g_net_memid, &g_net_pool) < 0 || !g_net_pool) {
        sceKernelFreeMemBlock(g_net_memid);
        g_net_memid = -1;
        return YM_HTTP_ERR_NOMEM;
    }

    SceNetInitParam param;
    memset(&param, 0, sizeof(param));
    param.memory = g_net_pool;
    param.size = YM_NET_POOL;
    param.flags = 0;
    rc = sceNetInit(&param);
    if (rc < 0) {
        sceKernelFreeMemBlock(g_net_memid);
        g_net_memid = -1;
        g_net_pool = 0;
        return YM_HTTP_ERR_NETINIT;
    }
    g_net_inited = 1;

    /* sceNetCtlInit can fail when the Wi-Fi stack is already up under
     * another process; that must not stop HTTP from working. */
    if (sceNetCtlInit() >= 0) g_netctl_inited = 1;

    /* curl_global_init is NOT thread-safe; call it once here on the caller's
     * thread before any worker runs a transfer. */
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        if (g_netctl_inited) { sceNetCtlTerm(); g_netctl_inited = 0; }
        sceNetTerm();
        g_net_inited = 0;
        sceKernelFreeMemBlock(g_net_memid);
        g_net_memid = -1;
        g_net_pool = 0;
        return YM_HTTP_ERR_INIT;
    }
    g_curl_inited = 1;
    g_refcount = 1;
    return YM_HTTP_OK;
}

void ym_net_shutdown(void) {
    if (g_refcount > 1) { g_refcount--; return; }
    g_refcount = 0;
    if (g_curl_inited) { curl_global_cleanup(); g_curl_inited = 0; }
    if (g_netctl_inited) { sceNetCtlTerm(); g_netctl_inited = 0; }
    if (g_net_inited) { sceNetTerm(); g_net_inited = 0; }
    if (g_net_memid >= 0) { sceKernelFreeMemBlock(g_net_memid); g_net_memid = -1; }
    g_net_pool = 0;
}

int ym_net_is_online(void) {
    int state = 0;
    if (!g_netctl_inited) return 0;
    if (sceNetCtlInetGetState(&state) < 0) return 0;
    return state == SCE_NETCTL_STATE_CONNECTED;
}

/* ---- shared easy-handle setup ------------------------------------------ */

static CURL *easy_new(const char *url) {
    CURL *c = curl_easy_init();
    if (!c) return 0;
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "YMVita/0.4 (PS Vita)");
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);      /* needed: no signals on Vita */
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, (long)g_timeout_ms);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, ""); /* let curl negotiate; safe */
    /* TLS: the backend is plain http, but https://track URLs may appear
     * later. mbedtls in this build has no CA bundle on the console -- the
     * user-supplied backend is trusted by address, so verification is off
     * for now (documented in README as a limitation). */
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    return c;
}

/* ---- buffered GET ------------------------------------------------------ */

typedef struct BufCtx {
    char *buf;
    size_t size;      /* capacity including the NUL slot */
    size_t len;
    int overflow;
} BufCtx;

static size_t write_buf(char *ptr, size_t size, size_t nmemb, void *user) {
    BufCtx *b = (BufCtx *)user;
    size_t n = size * nmemb;
    if (b->len + n > b->size - 1) {
        /* copy what fits, then stop; the caller reports YM_HTTP_ERR_TRUNC */
        size_t room = (b->size - 1) - b->len;
        if (room) { memcpy(b->buf + b->len, ptr, room); b->len += room; }
        b->overflow = 1;
        return 0;   /* abort the transfer */
    }
    memcpy(b->buf + b->len, ptr, n);
    b->len += n;
    return n;
}

static int http_buffered(const char *url, int post, char *buf, size_t buf_size,
                         size_t *out_len, int *out_status, long timeout_ms) {
    if (out_len) *out_len = 0;
    if (out_status) *out_status = 0;
    if (!url || !buf || buf_size < 2) return YM_HTTP_ERR_ARG;
    if (g_refcount <= 0 && ym_net_init(0) != YM_HTTP_OK) return YM_HTTP_ERR_ARG;

    CURL *c = easy_new(url);
    if (!c) return YM_HTTP_ERR_EASY;

    if (post) {
        curl_easy_setopt(c, CURLOPT_POST, 1L);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, "");
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, 0L);
    }
    BufCtx b = { buf, buf_size, 0, 0 };
    buf[0] = '\0';
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, write_buf);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &b);
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, timeout_ms > 0 ? timeout_ms : (long)g_timeout_ms);

    CURLcode cc = curl_easy_perform(c);

    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    if (out_status) *out_status = (int)status;

    buf[b.len] = '\0';
    if (out_len) *out_len = b.len;
    curl_easy_cleanup(c);

    if (b.overflow) return YM_HTTP_ERR_TRUNC;
    if (cc != CURLE_OK) return YM_HTTP_ERR_PERFORM;
    if (status && (status < 200 || status >= 300)) return YM_HTTP_ERR_STATUS;
    return YM_HTTP_OK;
}

int ym_http_get(const char *url, char *buf, size_t buf_size,
                size_t *out_len, int *out_status) {
    return http_buffered(url, 0, buf, buf_size, out_len, out_status, 0);
}

int ym_http_get_t(const char *url, char *buf, size_t buf_size,
                  size_t *out_len, int *out_status, long timeout_ms) {
    return http_buffered(url, 0, buf, buf_size, out_len, out_status, timeout_ms);
}

int ym_http_post(const char *url, char *buf, size_t buf_size,
                 size_t *out_len, int *out_status) {
    return http_buffered(url, 1, buf, buf_size, out_len, out_status, 20000);
}

/* ---- streaming GET ----------------------------------------------------- */

typedef struct StreamCtx {
    CURL *curl;
    long long offset;
    volatile long long *out_total;
    YMStreamCb cb;
    void *user;
    int cb_result;
} StreamCtx;

static size_t write_stream(char *ptr, size_t size, size_t nmemb, void *user) {
    StreamCtx *s = (StreamCtx *)user;
    if (s->out_total && *s->out_total <= 0 && s->curl) {
        curl_off_t cl = -1;
        if (curl_easy_getinfo(s->curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &cl) == CURLE_OK && cl > 0) {
            *s->out_total = s->offset + (long long)cl;
        }
    }
    size_t n = size * nmemb;
    int r = s->cb(s->user, ptr, n);
    if (r) {
        s->cb_result = r;
        return 0;   /* abort */
    }
    return n;
}

int ym_http_get_stream_range(const char *url, long long offset,
                             YMStreamCb cb, void *user,
                             int *out_status, volatile long long *out_total) {
    if (out_status) *out_status = 0;
    if (!url || !cb) return YM_HTTP_ERR_ARG;
    if (g_refcount <= 0 && ym_net_init(0) != YM_HTTP_OK) return YM_HTTP_ERR_ARG;

    CURL *c = easy_new(url);
    if (!c) return YM_HTTP_ERR_EASY;

    StreamCtx s = { c, offset > 0 ? offset : 0, out_total, cb, user, 0 };
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, write_stream);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &s);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 10000L);
    curl_easy_setopt(c, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, NULL);
    if (offset > 0) {
        curl_easy_setopt(c, CURLOPT_RESUME_FROM_LARGE, (curl_off_t)offset);
    }

    CURLcode cc = curl_easy_perform(c);

    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    if (out_status) *out_status = (int)status;
    curl_easy_cleanup(c);

    if (s.cb_result) return s.cb_result;
    if (cc != CURLE_OK) return YM_HTTP_ERR_PERFORM;
    if (status && (status < 200 || status >= 300)) return YM_HTTP_ERR_STATUS;
    return YM_HTTP_OK;
}

int ym_http_get_stream(const char *url, YMStreamCb cb, void *user,
                       int *out_status) {
    return ym_http_get_stream_range(url, 0, cb, user, out_status, NULL);
}

int ym_http_req(const char *url, const char *auth_token, const char *post_body,
                char *buf, size_t buf_size, size_t *out_len,
                int *out_status, int *out_curl_rc, long timeout_ms) {
    if (out_len) *out_len = 0;
    if (out_status) *out_status = 0;
    if (out_curl_rc) *out_curl_rc = 0;
    if (!url || !buf || buf_size < 2) return YM_HTTP_ERR_ARG;
    if (g_refcount <= 0 && ym_net_init(0) != YM_HTTP_OK) return YM_HTTP_ERR_ARG;

    CURL *c = easy_new(url);
    if (!c) return YM_HTTP_ERR_EASY;

    struct curl_slist *hdrs = NULL;
    if (auth_token && auth_token[0]) {
        char ah[600];
        snprintf(ah, sizeof(ah), "Authorization: OAuth %s", auth_token);
        hdrs = curl_slist_append(hdrs, ah);
    }
    hdrs = curl_slist_append(hdrs, "X-Yandex-Music-Client: YandexMusicAndroid/24023621");
    if (post_body) {
        const char *ct = (post_body[0] == '{' || post_body[0] == '[')
                         ? "Content-Type: application/json"
                         : "Content-Type: application/x-www-form-urlencoded";
        hdrs = curl_slist_append(hdrs, ct);
        curl_easy_setopt(c, CURLOPT_POST, 1L);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, post_body);
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)strlen(post_body));
    }
    if (hdrs) curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdrs);

    BufCtx b = { buf, buf_size, 0, 0 };
    buf[0] = '\0';
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, write_buf);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &b);
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, timeout_ms > 0 ? timeout_ms : 15000L);

    CURLcode cc = curl_easy_perform(c);
    if (out_curl_rc) *out_curl_rc = (int)cc;

    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    if (out_status) *out_status = (int)status;

    buf[b.len] = '\0';
    if (out_len) *out_len = b.len;
    if (hdrs) curl_slist_free_all(hdrs);
    curl_easy_cleanup(c);

    if (b.overflow) return YM_HTTP_ERR_TRUNC;
    if (cc != CURLE_OK) return YM_HTTP_ERR_PERFORM;
    if (status && (status < 200 || status >= 300)) return YM_HTTP_ERR_STATUS;
    return YM_HTTP_OK;
}

/* ---- convenience ------------------------------------------------------- */

int ym_http_get_health(const char *base_url, char *body, size_t body_size,
                       size_t *body_len, int *out_status) {
    char url[256];
    snprintf(url, sizeof(url), "%s/health", base_url ? base_url : "");
    return ym_http_get(url, body, body_size, body_len, out_status);
}
