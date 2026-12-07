#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <psp2/kernel/threadmgr.h>
#include <mbedtls/md5.h>
#include <mbedtls/md.h>
#include <mbedtls/base64.h>

#include "ym_api.h"
#include "net.h"
#include "json.h"
#include "cover.h"

#define YM_API_BASE    "https://api.music.yandex.net"
#define YM_OAUTH_DEV   "https://oauth.yandex.ru/device/code"
#define YM_OAUTH_TOK   "https://oauth.yandex.ru/token"
#define YM_CLIENT_ID   "23cabbbdc6cd418abb4b39c32c41195d"
#define YM_CLIENT_SEC  "53bc75238f0c4d08a118e51fe9203300"
#define YM_LYRICS_KEY  "p93jhgh689SBReK6ghtw62"
#define YM_MP3_SALT    "XGRlBW9FXlekgbPrRHuSiA"
#define API_BUF_SZ     (512 * 1024)

static char g_token[512];
static char g_uid[32];
static char *g_buf = NULL;
static char g_scr[2048];
static SceUID g_mtx = -1;

static void alock(void)   { if (g_mtx >= 0) sceKernelLockMutex(g_mtx, 1, NULL); }
static void aunlock(void) { if (g_mtx >= 0) sceKernelUnlockMutex(g_mtx, 1); }

static void cpy(char *d, size_t n, const char *s) {
    if (!n) return;
    strncpy(d, s ? s : "", n - 1);
    d[n - 1] = '\0';
}

static void uenc(const char *in, char *out, size_t cap) {
    static const char H[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; in && *in && o + 4 < cap; in++) {
        unsigned char c = (unsigned char)*in;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') || c == '-' || c == '_' || c == '.' || c == '~') {
            out[o++] = (char)c;
        } else {
            out[o++] = '%'; out[o++] = H[c >> 4]; out[o++] = H[c & 15];
        }
    }
    out[o] = '\0';
}

void ym_api_init(const char *token) {
    if (!g_buf) g_buf = (char *)malloc(API_BUF_SZ);
    if (g_mtx < 0) g_mtx = sceKernelCreateMutex("ym_api", 0, 0, NULL);
    ym_api_set_token(token);
}

void ym_api_fini(void) {
    if (g_mtx >= 0) { sceKernelDeleteMutex(g_mtx); g_mtx = -1; }
    free(g_buf); g_buf = NULL;
}

void ym_api_set_token(const char *token) {
    alock();
    cpy(g_token, sizeof(g_token), token);
    g_uid[0] = '\0';
    aunlock();
}

int ym_api_has_token(void) { return g_token[0] != '\0'; }

static int parse_hex_rgb(const char *s, unsigned char out[3]) {
    if (!s) return 0;
    if (*s == '#') s++;
    unsigned int v = 0;
    if (sscanf(s, "%6x", &v) != 1) return 0;
    out[0] = (unsigned char)((v >> 16) & 0xFF);
    out[1] = (unsigned char)((v >> 8) & 0xFF);
    out[2] = (unsigned char)(v & 0xFF);
    return 1;
}

/* Parses one raw Yandex Music track JSON object into YmTrack. */
static int parse_ym_track(const JsVal *el, YmTrack *t) {
    if (!el || el->type != JS_OBJECT) return 0;
    memset(t, 0, sizeof(*t));
    t->avail = 1;
    JsVal v, arr, sub;
    if (js_object_get(el, "id", &v, g_scr, sizeof(g_scr))) {
        if (v.type == JS_STRING) cpy(t->id, sizeof(t->id), v.str);
        else if (v.type == JS_NUMBER) snprintf(t->id, sizeof(t->id), "%.0f", v.num);
    }
    if (!t->id[0]) return 0;
    if (js_object_get(el, "title", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING)
        cpy(t->title, sizeof(t->title), v.str);
    if (js_object_get(el, "durationMs", &v, g_scr, sizeof(g_scr)) && v.type == JS_NUMBER)
        t->dur_ms = (int)v.num;
    if (js_object_get(el, "available", &v, g_scr, sizeof(g_scr)) && v.type == JS_BOOL)
        t->avail = v.boolean;
    if (js_object_get(el, "coverUri", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING)
        ym_cover_register(t->id, v.str);
    if (js_object_get(el, "derivedColors", &sub, g_scr, sizeof(g_scr)) && sub.type == JS_OBJECT) {
        int ok1 = 0, ok2 = 0;
        if (js_object_get(&sub, "accent", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING)
            ok1 = parse_hex_rgb(v.str, t->dc_accent);
        if (js_object_get(&sub, "miniPlayer", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING)
            ok2 = parse_hex_rgb(v.str, t->dc_avg);
        else if (js_object_get(&sub, "average", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING)
            ok2 = parse_hex_rgb(v.str, t->dc_avg);
        if (ok1 && !ok2) memcpy(t->dc_avg, t->dc_accent, 3);
        if (ok2 && !ok1) memcpy(t->dc_accent, t->dc_avg, 3);
        if (ok1 || ok2) t->has_dc = 1;
    }
    if (js_object_get(el, "artists", &arr, g_scr, sizeof(g_scr)) && arr.type == JS_ARRAY) {
        const char *c = arr.start;
        int first_art = 1;
        while (js_array_next(&c, &arr, &sub, g_scr, sizeof(g_scr))) {
            if (sub.type == JS_OBJECT) {
                if (first_art) {
                    JsVal cov;
                    if (js_object_get(&sub, "cutoutCover", &cov, g_scr, sizeof(g_scr)) && cov.type == JS_OBJECT &&
                        js_object_get(&cov, "uri", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) {
                        char aid[40]; snprintf(aid, sizeof(aid), "art_%s", t->id);
                        ym_cover_register(aid, v.str);
                    }
                    first_art = 0;
                }
                if (js_object_get(&sub, "name", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) {
                    if (t->artist[0]) strncat(t->artist, ", ", sizeof(t->artist) - strlen(t->artist) - 1);
                    strncat(t->artist, v.str, sizeof(t->artist) - strlen(t->artist) - 1);
                }
            }
        }
    }
    if (js_object_get(el, "albums", &arr, g_scr, sizeof(g_scr)) && arr.type == JS_ARRAY) {
        const char *c = arr.start;
        if (js_array_next(&c, &arr, &sub, g_scr, sizeof(g_scr)) && sub.type == JS_OBJECT) {
            if (js_object_get(&sub, "title", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING)
                cpy(t->album, sizeof(t->album), v.str);
            if (js_object_get(&sub, "genre", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING)
                cpy(t->genre, sizeof(t->genre), v.str);
        }
    }
    return 1;
}

static int api_call(const char *path, const char *post_body, int *out_st) {
    if (!g_buf) return YM_HTTP_ERR_NOMEM;
    char url[512];
    if (!strncmp(path, "http", 4)) cpy(url, sizeof(url), path);
    else snprintf(url, sizeof(url), "%s%s", YM_API_BASE, path);
    size_t len = 0; int st = 0, cc = 0;
    int rc = ym_http_req(url, g_token[0] ? g_token : NULL, post_body,
                         g_buf, API_BUF_SZ, &len, &st, &cc, 20000);
    if (out_st) *out_st = st;
    if (rc != YM_HTTP_OK) ym_logf("ym_api: %s -> rc=%d http=%d curl=%d", path, rc, st, cc);
    return rc;
}

int ym_api_me(char *login_out, size_t login_cap, int *plus_out) {
    if (login_out && login_cap) login_out[0] = '\0';
    if (plus_out) *plus_out = 0;
    if (!g_token[0]) return YM_HTTP_ERR_STATUS;

    alock();
    int st = 0;
    int rc = api_call("/account/status", NULL, &st);
    if (rc != YM_HTTP_OK) { aunlock(); return (st == 401) ? YM_HTTP_ERR_STATUS : rc; }

    const char *p = g_buf; JsVal root, res, acc, pl, v;
    if (js_parse(&p, &root, g_scr, sizeof(g_scr)) == 0 && root.type == JS_OBJECT &&
        js_object_get(&root, "result", &res, g_scr, sizeof(g_scr)) && res.type == JS_OBJECT) {
        if (js_object_get(&res, "account", &acc, g_scr, sizeof(g_scr)) && acc.type == JS_OBJECT) {
            if (js_object_get(&acc, "uid", &v, g_scr, sizeof(g_scr))) {
                if (v.type == JS_NUMBER) snprintf(g_uid, sizeof(g_uid), "%.0f", v.num);
                else if (v.type == JS_STRING) cpy(g_uid, sizeof(g_uid), v.str);
            }
            if (login_out && js_object_get(&acc, "login", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING)
                cpy(login_out, login_cap, v.str);
        }
        if (plus_out && js_object_get(&res, "plus", &pl, g_scr, sizeof(g_scr)) && pl.type == JS_OBJECT) {
            if (js_object_get(&pl, "hasPlus", &v, g_scr, sizeof(g_scr)) && v.type == JS_BOOL)
                *plus_out = v.boolean;
        }
    }
    aunlock();
    return g_uid[0] ? YM_HTTP_OK : YM_HTTP_ERR_STATUS;
}

static int ensure_uid(void) {
    if (g_uid[0]) return 0;
    return (ym_api_me(NULL, 0, NULL) == YM_HTTP_OK && g_uid[0]) ? 0 : -1;
}

int ym_api_device_start(char *dev_code, size_t dc_cap, char *user_code, size_t uc_cap,
                        char *ver_url, size_t vu_cap, int *interval, int *expires_in) {
    alock();
    char post[128];
    snprintf(post, sizeof(post), "client_id=%s", YM_CLIENT_ID);
    size_t len = 0; int st = 0, cc = 0;
    int rc = ym_http_req(YM_OAUTH_DEV, NULL, post, g_buf, API_BUF_SZ, &len, &st, &cc, 20000);
    if (rc != YM_HTTP_OK) { aunlock(); return -1; }
    int ok = js_find_string(g_buf, "device_code", dev_code, dc_cap) &&
             js_find_string(g_buf, "user_code", user_code, uc_cap);
    if (ver_url && !js_find_string(g_buf, "verification_url", ver_url, vu_cap))
        cpy(ver_url, vu_cap, "https://ya.ru/device");
    double d = 0;
    if (interval)   *interval   = js_find_double(g_buf, "interval", &d) ? (int)d : 5;
    if (expires_in) *expires_in = js_find_double(g_buf, "expires_in", &d) ? (int)d : 300;
    aunlock();
    return ok ? 0 : -1;
}

int ym_api_device_poll(const char *dev_code, char *token_out, size_t tok_cap) {
    alock();
    char post[512], err[64];
    snprintf(post, sizeof(post), "grant_type=device_code&code=%s&client_id=%s&client_secret=%s",
             dev_code, YM_CLIENT_ID, YM_CLIENT_SEC);
    size_t len = 0; int st = 0, cc = 0;
    int rc = ym_http_req(YM_OAUTH_TOK, NULL, post, g_buf, API_BUF_SZ, &len, &st, &cc, 20000);
    if (rc == YM_HTTP_OK && js_find_string(g_buf, "access_token", token_out, tok_cap)) {
        aunlock();
        return 1;
    }
    if (js_find_string(g_buf, "error", err, sizeof(err))) {
        if (!strcmp(err, "authorization_pending") || !strcmp(err, "slow_down")) {
            aunlock(); return 0;
        }
        aunlock(); return -1;
    }
    aunlock();
    return 0; /* transient network hiccup: keep polling */
}

static int xml_tag(const char *xml, const char *tag, char *out, size_t cap) {
    char open[32], close[32];
    snprintf(open, sizeof(open), "<%s>", tag);
    snprintf(close, sizeof(close), "</%s>", tag);
    const char *a = strstr(xml, open);
    if (!a) return 0;
    a += strlen(open);
    const char *b = strstr(a, close);
    if (!b || b <= a) return 0;
    size_t n = (size_t)(b - a);
    if (n >= cap) n = cap - 1;
    memcpy(out, a, n);
    out[n] = '\0';
    return 1;
}

int ym_api_resolve_stream(const char *track_id, int quality, char *url_out, size_t url_cap) {
    if (!track_id || !track_id[0] || !url_out || !g_token[0]) return -1;
    int want_br = (quality == 0) ? 64 : (quality == 1 ? 192 : 320);

    alock();
    char path[128];
    snprintf(path, sizeof(path), "/tracks/%s/download-info", track_id);
    if (api_call(path, NULL, NULL) != YM_HTTP_OK) { aunlock(); return -1; }

    static char best_url[2048], durl[2048];
    best_url[0] = '\0';
    int best_score = -1;
    const char *p = g_buf; JsVal root, arr, el, v;
    if (js_parse(&p, &root, g_scr, sizeof(g_scr)) == 0 && root.type == JS_OBJECT &&
        js_object_get(&root, "result", &arr, g_scr, sizeof(g_scr)) && arr.type == JS_ARRAY) {
        const char *c = arr.start;
        while (js_array_next(&c, &arr, &el, g_scr, sizeof(g_scr))) {
            if (el.type != JS_OBJECT) continue;
            char codec[16] = {0}; int br = 0; durl[0] = '\0';
            if (js_object_get(&el, "codec", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) cpy(codec, sizeof(codec), v.str);
            if (strcmp(codec, "mp3")) continue;
            if (js_object_get(&el, "bitrateInKbps", &v, g_scr, sizeof(g_scr)) && v.type == JS_NUMBER) br = (int)v.num;
            if (js_object_get(&el, "downloadInfoUrl", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) cpy(durl, sizeof(durl), v.str);
            if (!durl[0]) continue;
            int score = (br == want_br) ? 10000 : (br <= want_br ? 1000 + br : 500 - (br - want_br));
            if (score > best_score) { best_score = score; cpy(best_url, sizeof(best_url), durl); }
        }
    }
    if (!best_url[0]) { ym_logf("resolve: no mp3 url for %s", track_id); aunlock(); return -1; }

    /* Fetch XML download-info (no OAuth header needed, plain GET) */
    size_t len = 0; int st = 0, cc = 0;
    if (ym_http_req(best_url, NULL, NULL, g_buf, API_BUF_SZ, &len, &st, &cc, 15000) != YM_HTTP_OK) {
        ym_logf("resolve: xml fetch err st=%d cc=%d url_len=%u", st, cc, (unsigned)strlen(best_url));
        aunlock(); return -1;
    }
    static char host[128], mpath[1536], ts[64], s[128], to_hash[2048];
    if (!xml_tag(g_buf, "host", host, sizeof(host)) ||
        !xml_tag(g_buf, "path", mpath, sizeof(mpath)) ||
        !xml_tag(g_buf, "ts", ts, sizeof(ts)) ||
        !xml_tag(g_buf, "s", s, sizeof(s))) {
        ym_logf("resolve: xml parse err len=%u", (unsigned)len);
        aunlock(); return -1;
    }

    snprintf(to_hash, sizeof(to_hash), "%s%s%s", YM_MP3_SALT, mpath[0] == '/' ? mpath + 1 : mpath, s);
    unsigned char dig[16];
    mbedtls_md5((const unsigned char *)to_hash, strlen(to_hash), dig);
    char hex[33];
    for (int i = 0; i < 16; i++) snprintf(hex + i * 2, 3, "%02x", dig[i]);
    snprintf(url_out, url_cap, "https://%s/get-mp3/%s/%s%s", host, hex, ts, mpath);
    aunlock();
    return 0;
}

int ym_api_like_track(const char *track_id) {
    if (!track_id || !track_id[0] || ensure_uid() != 0) return -1;
    alock();
    char path[128], post[64];
    snprintf(path, sizeof(path), "/users/%s/likes/tracks/add-multiple", g_uid);
    snprintf(post, sizeof(post), "track-ids=%s", track_id);
    int rc = api_call(path, post, NULL);
    aunlock();
    return rc == YM_HTTP_OK ? 0 : -1;
}

int ym_api_search_tracks(const char *query, YmTrack *out, int max_n) {
    if (!query || !query[0] || !g_token[0]) return -1;
    alock();
    char enc[256], path[384];
    uenc(query, enc, sizeof(enc));
    snprintf(path, sizeof(path), "/search?text=%s&type=track&page=0&nocorrect=false", enc);
    if (api_call(path, NULL, NULL) != YM_HTTP_OK) { aunlock(); return -1; }

    int n = 0; const char *p = g_buf; JsVal root, res, trs, arr, el;
    if (js_parse(&p, &root, g_scr, sizeof(g_scr)) == 0 && root.type == JS_OBJECT &&
        js_object_get(&root, "result", &res, g_scr, sizeof(g_scr)) && res.type == JS_OBJECT &&
        js_object_get(&res, "tracks", &trs, g_scr, sizeof(g_scr)) && trs.type == JS_OBJECT &&
        js_object_get(&trs, "results", &arr, g_scr, sizeof(g_scr)) && arr.type == JS_ARRAY) {
        const char *c = arr.start;
        while (n < max_n && js_array_next(&c, &arr, &el, g_scr, sizeof(g_scr))) {
            if (parse_ym_track(&el, &out[n])) n++;
        }
    }
    aunlock();
    return n;
}

int ym_api_search_items(const char *query, const char *type, YmSearchItem *out, int max_n) {
    if (!query || !query[0] || !type || !g_token[0]) return -1;
    alock();
    char enc[256], path[384];
    uenc(query, enc, sizeof(enc));
    snprintf(path, sizeof(path), "/search?text=%s&type=%s&page=0&nocorrect=false", enc, type);
    if (api_call(path, NULL, NULL) != YM_HTTP_OK) { aunlock(); return -1; }

    const char *plural = !strcmp(type, "album") ? "albums" : (!strcmp(type, "artist") ? "artists" : "playlists");
    int n = 0; const char *p = g_buf; JsVal root, res, grp, arr, el, v, sub, sub2;
    if (js_parse(&p, &root, g_scr, sizeof(g_scr)) == 0 && root.type == JS_OBJECT &&
        js_object_get(&root, "result", &res, g_scr, sizeof(g_scr)) && res.type == JS_OBJECT &&
        js_object_get(&res, plural, &grp, g_scr, sizeof(g_scr)) && grp.type == JS_OBJECT &&
        js_object_get(&grp, "results", &arr, g_scr, sizeof(g_scr)) && arr.type == JS_ARRAY) {
        const char *c = arr.start;
        while (n < max_n && js_array_next(&c, &arr, &el, g_scr, sizeof(g_scr))) {
            if (el.type != JS_OBJECT) continue;
            YmSearchItem *it = &out[n]; memset(it, 0, sizeof(*it));
            if (!strcmp(type, "playlist")) {
                if (js_object_get(&el, "uid", &v, g_scr, sizeof(g_scr))) {
                    if (v.type == JS_NUMBER) snprintf(it->uid, sizeof(it->uid), "%.0f", v.num);
                    else if (v.type == JS_STRING) cpy(it->uid, sizeof(it->uid), v.str);
                }
                if (js_object_get(&el, "kind", &v, g_scr, sizeof(g_scr))) {
                    if (v.type == JS_NUMBER) snprintf(it->kind, sizeof(it->kind), "%.0f", v.num);
                    else if (v.type == JS_STRING) cpy(it->kind, sizeof(it->kind), v.str);
                }
                if (!it->uid[0] || !it->kind[0]) continue;
                snprintf(it->id, sizeof(it->id), "pl_%s_%s", it->uid, it->kind);
                if (js_object_get(&el, "title", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) cpy(it->title, sizeof(it->title), v.str);
                cpy(it->artist, sizeof(it->artist), "Плейлист");
                if (js_object_get(&el, "owner", &sub, g_scr, sizeof(g_scr)) && sub.type == JS_OBJECT &&
                    js_object_get(&sub, "name", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) cpy(it->artist, sizeof(it->artist), v.str);
                if (js_object_get(&el, "trackCount", &v, g_scr, sizeof(g_scr)) && v.type == JS_NUMBER) it->track_count = (int)v.num;
                if (js_object_get(&el, "cover", &sub, g_scr, sizeof(g_scr)) && sub.type == JS_OBJECT &&
                    js_object_get(&sub, "uri", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) ym_cover_register(it->id, v.str);
                else if (js_object_get(&el, "ogImage", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) ym_cover_register(it->id, v.str);
            } else {
                if (js_object_get(&el, "id", &v, g_scr, sizeof(g_scr))) {
                    if (v.type == JS_NUMBER) snprintf(it->id, sizeof(it->id), "%.0f", v.num);
                    else if (v.type == JS_STRING) cpy(it->id, sizeof(it->id), v.str);
                }
                if (!it->id[0]) continue;
                if (!strcmp(type, "artist")) {
                    if (js_object_get(&el, "name", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) cpy(it->title, sizeof(it->title), v.str);
                    cpy(it->artist, sizeof(it->artist), "Исполнитель");
                    if (js_object_get(&el, "counts", &sub, g_scr, sizeof(g_scr)) && sub.type == JS_OBJECT &&
                        js_object_get(&sub, "tracks", &v, g_scr, sizeof(g_scr)) && v.type == JS_NUMBER) it->track_count = (int)v.num;
                    if (js_object_get(&el, "cover", &sub, g_scr, sizeof(g_scr)) && sub.type == JS_OBJECT &&
                        js_object_get(&sub, "uri", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) ym_cover_register(it->id, v.str);
                } else { /* album */
                    if (js_object_get(&el, "title", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) cpy(it->title, sizeof(it->title), v.str);
                    if (js_object_get(&el, "trackCount", &v, g_scr, sizeof(g_scr)) && v.type == JS_NUMBER) it->track_count = (int)v.num;
                    if (js_object_get(&el, "coverUri", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) ym_cover_register(it->id, v.str);
                    if (js_object_get(&el, "artists", &sub, g_scr, sizeof(g_scr)) && sub.type == JS_ARRAY) {
                        const char *ac = sub.start;
                        if (js_array_next(&ac, &sub, &sub2, g_scr, sizeof(g_scr)) && sub2.type == JS_OBJECT &&
                            js_object_get(&sub2, "name", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) cpy(it->artist, sizeof(it->artist), v.str);
                    }
                    if (!it->artist[0]) cpy(it->artist, sizeof(it->artist), "Альбом");
                }
            }
            n++;
        }
    }
    aunlock();
    return n;
}

int ym_api_artist_tracks(const char *artist_id, YmTrack *out, int max_n) {
    if (!artist_id || !artist_id[0] || !g_token[0]) return -1;
    alock();
    char path[128];
    snprintf(path, sizeof(path), "/artists/%s/tracks?page=0&page-size=%d", artist_id, max_n);
    if (api_call(path, NULL, NULL) != YM_HTTP_OK) { aunlock(); return -1; }
    int n = 0; const char *p = g_buf; JsVal root, res, arr, el;
    if (js_parse(&p, &root, g_scr, sizeof(g_scr)) == 0 && root.type == JS_OBJECT &&
        js_object_get(&root, "result", &res, g_scr, sizeof(g_scr)) && res.type == JS_OBJECT &&
        js_object_get(&res, "tracks", &arr, g_scr, sizeof(g_scr)) && arr.type == JS_ARRAY) {
        const char *c = arr.start;
        while (n < max_n && js_array_next(&c, &arr, &el, g_scr, sizeof(g_scr))) {
            if (parse_ym_track(&el, &out[n]) && out[n].avail) n++;
        }
    }
    aunlock();
    return n;
}

#define WAVE_SEEN_MAX 64
static char g_wave_sid[64];
static char g_wave_batch[64];
static char g_wave_seen[WAVE_SEEN_MAX][32];
static int  g_wave_seen_wr = 0;

static int wave_is_seen(const char *id) {
    if (!id || !id[0]) return 1;
    for (int i = 0; i < WAVE_SEEN_MAX; i++) {
        if (g_wave_seen[i][0] && !strcmp(g_wave_seen[i], id)) return 1;
    }
    return 0;
}

static void wave_mark_seen(const char *id) {
    if (!id || !id[0]) return;
    cpy(g_wave_seen[g_wave_seen_wr++ % WAVE_SEEN_MAX], 32, id);
}

static void iso_now(char *out, size_t cap) {
    time_t now = time(NULL);
    struct tm *tm = gmtime(&now);
    if (tm) snprintf(out, cap, "%04d-%02d-%02dT%02d:%02d:%02d.000Z",
                     tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
                     tm->tm_hour, tm->tm_min, tm->tm_sec);
    else cpy(out, cap, "2026-01-01T00:00:00.000Z");
}

static int parse_wave_seq(YmTrack *out, int max_n, int dedup) {
    int n = 0; const char *p = g_buf; JsVal root, res, arr, el, tr, v;
    if (js_parse(&p, &root, g_scr, sizeof(g_scr)) == 0 && root.type == JS_OBJECT &&
        js_object_get(&root, "result", &res, g_scr, sizeof(g_scr)) && res.type == JS_OBJECT) {
        if (js_object_get(&res, "radioSessionId", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING)
            cpy(g_wave_sid, sizeof(g_wave_sid), v.str);
        if (js_object_get(&res, "batchId", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING)
            cpy(g_wave_batch, sizeof(g_wave_batch), v.str);
        if (js_object_get(&res, "sequence", &arr, g_scr, sizeof(g_scr)) && arr.type == JS_ARRAY) {
            const char *c = arr.start;
            while (n < max_n && js_array_next(&c, &arr, &el, g_scr, sizeof(g_scr))) {
                if (el.type == JS_OBJECT && js_object_get(&el, "track", &tr, g_scr, sizeof(g_scr))) {
                    YmTrack tmp;
                    if (parse_ym_track(&tr, &tmp) && tmp.avail) {
                        if (dedup && wave_is_seen(tmp.id)) continue;
                        wave_mark_seen(tmp.id);
                        out[n++] = tmp;
                    }
                }
            }
        }
    }
    return n;
}

void ym_api_wave_feedback(const char *type, const char *track_id, int played_sec) {
    if (!g_token[0] || !g_wave_sid[0] || !type || !type[0]) return;
    alock();
    char ts[32], path[128], body[320];
    iso_now(ts, sizeof(ts));
    snprintf(path, sizeof(path), "/rotor/session/%s/feedback", g_wave_sid);
    if (!strcmp(type, "radioStarted")) {
        snprintf(body, sizeof(body),
                 "{\"event\":{\"type\":\"radioStarted\",\"timestamp\":\"%s\",\"from\":\"ymvita\"},\"batchId\":\"%s\"}",
                 ts, g_wave_batch);
    } else if (track_id && track_id[0] && played_sec >= 0) {
        snprintf(body, sizeof(body),
                 "{\"event\":{\"type\":\"%s\",\"timestamp\":\"%s\",\"trackId\":\"%s\",\"totalPlayedSeconds\":%d},\"batchId\":\"%s\"}",
                 type, ts, track_id, played_sec, g_wave_batch);
    } else if (track_id && track_id[0]) {
        snprintf(body, sizeof(body),
                 "{\"event\":{\"type\":\"%s\",\"timestamp\":\"%s\",\"trackId\":\"%s\"},\"batchId\":\"%s\"}",
                 type, ts, track_id, g_wave_batch);
    } else {
        aunlock(); return;
    }
    api_call(path, body, NULL);
    aunlock();
}

int ym_api_wave_start(int div, int mood, YmTrack *out, int max_n) {
    if (!g_token[0]) return -1;
    static const char *DIVS[4]  = { "default", "favorite", "discover", "popular" };
    static const char *MOODS[5] = { "all", "active", "fun", "calm", "sad" };
    alock();
    g_wave_sid[0] = '\0'; g_wave_batch[0] = '\0';
    memset(g_wave_seen, 0, sizeof(g_wave_seen)); g_wave_seen_wr = 0;

    char set_body[160];
    snprintf(set_body, sizeof(set_body), "{\"moodEnergy\":\"%s\",\"diversity\":\"%s\",\"language\":\"any\"}",
             MOODS[mood % 5], DIVS[div & 3]);
    api_call("/rotor/station/user:onyourwave/settings2", set_body, NULL);

    const char *new_body = "{\"seeds\":[\"user:onyourwave\"],\"includeTracksInResponse\":true,\"includeWaveModel\":false,\"interactive\":true}";
    if (api_call("/rotor/session/new", new_body, NULL) != YM_HTTP_OK) { aunlock(); return -1; }
    int n = parse_wave_seq(out, max_n, 1);
    aunlock();
    if (n > 0 && g_wave_sid[0]) ym_api_wave_feedback("radioStarted", NULL, -1);
    return n;
}

int ym_api_wave_next(const char *last_id, YmTrack *out, int max_n) {
    if (!g_token[0]) return -1;
    if (!g_wave_sid[0]) return ym_api_wave_start(0, 0, out, max_n);
    alock();
    char path[128], body[128];
    snprintf(path, sizeof(path), "/rotor/session/%s/tracks", g_wave_sid);
    if (last_id && last_id[0]) snprintf(body, sizeof(body), "{\"queue\":[\"%s\"]}", last_id);
    else strcpy(body, "{\"queue\":[]}");
    if (api_call(path, body, NULL) != YM_HTTP_OK) { aunlock(); return -1; }
    int n = parse_wave_seq(out, max_n, 1);
    aunlock();
    return n;
}

int ym_api_likes(YmTrack *out, int max_n) {
    if (ensure_uid() != 0) return -1;
    alock();
    char path[128]; snprintf(path, sizeof(path), "/users/%s/likes/tracks", g_uid);
    if (api_call(path, NULL, NULL) != YM_HTTP_OK) { aunlock(); return -1; }

    /* Collect up to max_n track IDs, then POST /tracks to fetch full metadata */
    char ids[1024]; strcpy(ids, "track-ids=");
    int cnt = 0; const char *p = g_buf; JsVal root, res, lib, arr, el, v;
    if (js_parse(&p, &root, g_scr, sizeof(g_scr)) == 0 && root.type == JS_OBJECT &&
        js_object_get(&root, "result", &res, g_scr, sizeof(g_scr)) && res.type == JS_OBJECT &&
        js_object_get(&res, "library", &lib, g_scr, sizeof(g_scr)) && lib.type == JS_OBJECT &&
        js_object_get(&lib, "tracks", &arr, g_scr, sizeof(g_scr)) && arr.type == JS_ARRAY) {
        const char *c = arr.start;
        while (cnt < max_n && js_array_next(&c, &arr, &el, g_scr, sizeof(g_scr))) {
            char tid[32] = {0};
            if (el.type == JS_OBJECT && js_object_get(&el, "id", &v, g_scr, sizeof(g_scr))) {
                if (v.type == JS_STRING) cpy(tid, sizeof(tid), v.str);
                else if (v.type == JS_NUMBER) snprintf(tid, sizeof(tid), "%.0f", v.num);
            }
            if (tid[0] && strlen(ids) + strlen(tid) + 2 < sizeof(ids)) {
                if (cnt > 0) strcat(ids, ",");
                strcat(ids, tid); cnt++;
            }
        }
    }
    if (!cnt) { aunlock(); return 0; }
    if (api_call("/tracks", ids, NULL) != YM_HTTP_OK) { aunlock(); return -1; }

    int n = 0; p = g_buf;
    if (js_parse(&p, &root, g_scr, sizeof(g_scr)) == 0 && root.type == JS_OBJECT &&
        js_object_get(&root, "result", &arr, g_scr, sizeof(g_scr)) && arr.type == JS_ARRAY) {
        const char *c = arr.start;
        while (n < max_n && js_array_next(&c, &arr, &el, g_scr, sizeof(g_scr))) {
            if (parse_ym_track(&el, &out[n]) && out[n].avail) n++;
        }
    }
    aunlock();
    return n;
}

static void parse_pl_obj(const JsVal *el, int liked, YmPlaylist *out, int *n, int max_n) {
    if (*n >= max_n || !el || el->type != JS_OBJECT) return;
    YmPlaylist pl; memset(&pl, 0, sizeof(pl)); pl.liked = liked;
    JsVal v, sub;
    if (js_object_get(el, "uid", &v, g_scr, sizeof(g_scr))) {
        if (v.type == JS_NUMBER) snprintf(pl.uid, sizeof(pl.uid), "%.0f", v.num);
        else if (v.type == JS_STRING) cpy(pl.uid, sizeof(pl.uid), v.str);
    }
    if (js_object_get(el, "kind", &v, g_scr, sizeof(g_scr))) {
        if (v.type == JS_NUMBER) snprintf(pl.kind, sizeof(pl.kind), "%.0f", v.num);
        else if (v.type == JS_STRING) cpy(pl.kind, sizeof(pl.kind), v.str);
    }
    if (!pl.uid[0] || !pl.kind[0]) return;
    snprintf(pl.id, sizeof(pl.id), "pl_%s_%s", pl.uid, pl.kind);
    if (js_object_get(el, "title", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) cpy(pl.title, sizeof(pl.title), v.str);
    if (js_object_get(el, "trackCount", &v, g_scr, sizeof(g_scr)) && v.type == JS_NUMBER) pl.track_count = (int)v.num;
    if (js_object_get(el, "cover", &sub, g_scr, sizeof(g_scr)) && sub.type == JS_OBJECT &&
        js_object_get(&sub, "uri", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) ym_cover_register(pl.id, v.str);
    else if (js_object_get(el, "ogImage", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) ym_cover_register(pl.id, v.str);
    out[(*n)++] = pl;
}

int ym_api_playlists(YmPlaylist *out, int max_n) {
    if (ensure_uid() != 0) return -1;
    alock();
    int n = 0; char path[128];
    snprintf(path, sizeof(path), "/users/%s/playlists/list", g_uid);
    if (api_call(path, NULL, NULL) == YM_HTTP_OK) {
        const char *p = g_buf; JsVal root, arr, el;
        if (js_parse(&p, &root, g_scr, sizeof(g_scr)) == 0 && root.type == JS_OBJECT &&
            js_object_get(&root, "result", &arr, g_scr, sizeof(g_scr)) && arr.type == JS_ARRAY) {
            const char *c = arr.start;
            while (n < max_n && js_array_next(&c, &arr, &el, g_scr, sizeof(g_scr))) parse_pl_obj(&el, 0, out, &n, max_n);
        }
    }
    snprintf(path, sizeof(path), "/users/%s/likes/playlists", g_uid);
    if (api_call(path, NULL, NULL) == YM_HTTP_OK) {
        const char *p = g_buf; JsVal root, arr, el, sub;
        if (js_parse(&p, &root, g_scr, sizeof(g_scr)) == 0 && root.type == JS_OBJECT &&
            js_object_get(&root, "result", &arr, g_scr, sizeof(g_scr)) && arr.type == JS_ARRAY) {
            const char *c = arr.start;
            while (n < max_n && js_array_next(&c, &arr, &el, g_scr, sizeof(g_scr))) {
                if (el.type == JS_OBJECT && js_object_get(&el, "playlist", &sub, g_scr, sizeof(g_scr)))
                    parse_pl_obj(&sub, 1, out, &n, max_n);
            }
        }
    }
    aunlock();
    return n;
}

int ym_api_playlist_tracks(const char *uid, const char *kind, YmTrack *out, int max_n) {
    if (!uid || !kind || !g_token[0]) return -1;
    alock();
    char path[128]; snprintf(path, sizeof(path), "/users/%s/playlists/%s", uid, kind);
    if (api_call(path, NULL, NULL) != YM_HTTP_OK) { aunlock(); return -1; }
    int n = 0; const char *p = g_buf; JsVal root, res, arr, el, tr;
    if (js_parse(&p, &root, g_scr, sizeof(g_scr)) == 0 && root.type == JS_OBJECT &&
        js_object_get(&root, "result", &res, g_scr, sizeof(g_scr)) && res.type == JS_OBJECT &&
        js_object_get(&res, "tracks", &arr, g_scr, sizeof(g_scr)) && arr.type == JS_ARRAY) {
        const char *c = arr.start;
        while (n < max_n && js_array_next(&c, &arr, &el, g_scr, sizeof(g_scr))) {
            if (el.type == JS_OBJECT && js_object_get(&el, "track", &tr, g_scr, sizeof(g_scr))) {
                if (parse_ym_track(&tr, &out[n]) && out[n].avail) n++;
            }
        }
    }
    aunlock();
    return n;
}

int ym_api_liked_albums(YmAlbum *out, int max_n) {
    if (ensure_uid() != 0) return -1;
    alock();
    char path[128]; snprintf(path, sizeof(path), "/users/%s/likes/albums?rich=true", g_uid);
    if (api_call(path, NULL, NULL) != YM_HTTP_OK) { aunlock(); return -1; }
    int n = 0; const char *p = g_buf; JsVal root, arr, el, al, v, sub, sub2;
    if (js_parse(&p, &root, g_scr, sizeof(g_scr)) == 0 && root.type == JS_OBJECT &&
        js_object_get(&root, "result", &arr, g_scr, sizeof(g_scr)) && arr.type == JS_ARRAY) {
        const char *c = arr.start;
        while (n < max_n && js_array_next(&c, &arr, &el, g_scr, sizeof(g_scr))) {
            if (el.type != JS_OBJECT) continue;
            JsVal *src = js_object_get(&el, "album", &al, g_scr, sizeof(g_scr)) ? &al : &el;
            if (src->type != JS_OBJECT) continue;
            YmAlbum *a = &out[n]; memset(a, 0, sizeof(*a));
            if (js_object_get(src, "id", &v, g_scr, sizeof(g_scr))) {
                if (v.type == JS_NUMBER) snprintf(a->id, sizeof(a->id), "%.0f", v.num);
                else if (v.type == JS_STRING) cpy(a->id, sizeof(a->id), v.str);
            }
            if (!a->id[0]) continue;
            if (js_object_get(src, "title", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) cpy(a->title, sizeof(a->title), v.str);
            if (js_object_get(src, "trackCount", &v, g_scr, sizeof(g_scr)) && v.type == JS_NUMBER) a->track_count = (int)v.num;
            if (js_object_get(src, "coverUri", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) ym_cover_register(a->id, v.str);
            if (js_object_get(src, "artists", &sub, g_scr, sizeof(g_scr)) && sub.type == JS_ARRAY) {
                const char *ac = sub.start;
                if (js_array_next(&ac, &sub, &sub2, g_scr, sizeof(g_scr)) && sub2.type == JS_OBJECT &&
                    js_object_get(&sub2, "name", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) cpy(a->artist, sizeof(a->artist), v.str);
            }
            n++;
        }
    }
    aunlock();
    return n;
}

int ym_api_album_tracks(const char *album_id, YmTrack *out, int max_n) {
    if (!album_id || !album_id[0] || !g_token[0]) return -1;
    alock();
    char path[128]; snprintf(path, sizeof(path), "/albums/%s/with-tracks", album_id);
    if (api_call(path, NULL, NULL) != YM_HTTP_OK) { aunlock(); return -1; }
    int n = 0; const char *p = g_buf; JsVal root, res, vols, vol, tr;
    if (js_parse(&p, &root, g_scr, sizeof(g_scr)) == 0 && root.type == JS_OBJECT &&
        js_object_get(&root, "result", &res, g_scr, sizeof(g_scr)) && res.type == JS_OBJECT &&
        js_object_get(&res, "volumes", &vols, g_scr, sizeof(g_scr)) && vols.type == JS_ARRAY) {
        const char *vc = vols.start;
        while (n < max_n && js_array_next(&vc, &vols, &vol, g_scr, sizeof(g_scr))) {
            if (vol.type != JS_ARRAY) continue;
            const char *tc = vol.start;
            while (n < max_n && js_array_next(&tc, &vol, &tr, g_scr, sizeof(g_scr))) {
                if (parse_ym_track(&tr, &out[n]) && out[n].avail) n++;
            }
        }
    }
    aunlock();
    return n;
}

int ym_api_lyrics(const char *track_id, char *out_buf, size_t out_cap, int *is_lrc) {
    if (!track_id || !track_id[0] || !out_buf || !g_token[0]) return -1;
    long long ts = (long long)time(NULL);
    char msg[64]; snprintf(msg, sizeof(msg), "%s%lld", track_id, ts);
    unsigned char mac[32];
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    mbedtls_md_hmac(info, (const unsigned char *)YM_LYRICS_KEY, strlen(YM_LYRICS_KEY),
                    (const unsigned char *)msg, strlen(msg), mac);
    unsigned char b64[64]; size_t b64_len = 0;
    mbedtls_base64_encode(b64, sizeof(b64), &b64_len, mac, 32);
    b64[b64_len] = '\0';
    char enc_sig[128]; uenc((const char *)b64, enc_sig, sizeof(enc_sig));

    static const char *FMTS[2] = { "LRC", "TEXT" };
    alock();
    for (int f = 0; f < 2; f++) {
        char path[256];
        snprintf(path, sizeof(path), "/tracks/%s/lyrics?format=%s&timeStamp=%lld&sign=%s",
                 track_id, FMTS[f], ts, enc_sig);
        if (api_call(path, NULL, NULL) != YM_HTTP_OK) continue;
        static char durl[2048]; durl[0] = '\0';
        const char *p = g_buf; JsVal root, res, v;
        if (js_parse(&p, &root, g_scr, sizeof(g_scr)) == 0 && root.type == JS_OBJECT &&
            js_object_get(&root, "result", &res, g_scr, sizeof(g_scr)) && res.type == JS_OBJECT &&
            js_object_get(&res, "downloadUrl", &v, g_scr, sizeof(g_scr)) && v.type == JS_STRING) {
            cpy(durl, sizeof(durl), v.str);
        }
        if (!durl[0]) continue;
        size_t len = 0; int st = 0, cc = 0;
        if (ym_http_req(durl, NULL, NULL, out_buf, out_cap, &len, &st, &cc, 15000) == YM_HTTP_OK && len > 0) {
            if (is_lrc) *is_lrc = (f == 0) ? 1 : 0;
            aunlock();
            return 0;
        }
    }
    aunlock();
    return -1;
}
