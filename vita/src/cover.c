#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/kernel/threadmgr.h>
#include <vita2d.h>

#include <zlib.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include "stb_image.h"

#include "cover.h"
#include "render.h"
#include "net.h"

#define COV_SLOTS 24
#define COV_MAX_B (300 * 300 * 4)
#define URI_MAP_N 160

enum { CS_FREE = 0, CS_QUEUED, CS_LOADING, CS_READY, CS_FAIL };

typedef struct CovSlot {
    char id[40];
    int  size;
    int  state;
    unsigned int age;
    unsigned char acc_r, acc_g, acc_b, has_acc;
    vita2d_texture *tex;
} CovSlot;

typedef struct UriEntry {
    char id[40];
    char uri[128];
} UriEntry;

static CovSlot g_slots[COV_SLOTS];
static UriEntry g_uris[URI_MAP_N];
static int g_uri_wr = 0;
static unsigned int g_age = 1;

static volatile int g_stop = 0;
static volatile int g_busy = 0;
static volatile int g_done_idx = -1;
static volatile int g_done_ok = 0;
static int g_req_idx = -1;
static unsigned char g_jpg_buf[256 * 1024];
static unsigned char g_rgba_buf[COV_MAX_B];

void ym_cover_register(const char *id, const char *cover_uri) {
    if (!id || !id[0] || !cover_uri || !cover_uri[0]) return;
    for (int i = 0; i < URI_MAP_N; i++) {
        if (!strcmp(g_uris[i].id, id)) {
            strncpy(g_uris[i].uri, cover_uri, sizeof(g_uris[i].uri) - 1);
            g_uris[i].uri[sizeof(g_uris[i].uri) - 1] = '\0';
            return;
        }
    }
    int idx = g_uri_wr++ % URI_MAP_N;
    strncpy(g_uris[idx].id, id, sizeof(g_uris[idx].id) - 1);
    g_uris[idx].id[sizeof(g_uris[idx].id) - 1] = '\0';
    strncpy(g_uris[idx].uri, cover_uri, sizeof(g_uris[idx].uri) - 1);
    g_uris[idx].uri[sizeof(g_uris[idx].uri) - 1] = '\0';
}

static const char *lookup_uri(const char *id) {
    for (int i = 0; i < URI_MAP_N; i++) {
        if (!strcmp(g_uris[i].id, id)) return g_uris[i].uri;
    }
    return NULL;
}

static void build_cdn_url(const char *uri, int size, char *out, size_t cap) {
    const char *sz = (size > 150) ? "400x400" : "200x200";
    char tmp[160];
    const char *pct = strstr(uri, "%%");
    if (pct) {
        size_t pre = (size_t)(pct - uri);
        if (pre > 130) pre = 130;
        memcpy(tmp, uri, pre);
        snprintf(tmp + pre, sizeof(tmp) - pre, "%s%s", sz, pct + 2);
    } else {
        strncpy(tmp, uri, sizeof(tmp) - 1);
        tmp[sizeof(tmp) - 1] = '\0';
    }
    if (!strncmp(tmp, "http", 4)) snprintf(out, cap, "%s", tmp);
    else snprintf(out, cap, "https://%s", tmp);
}

static unsigned int rd_be32(const unsigned char *p) {
    return ((unsigned int)p[0] << 24) | ((unsigned int)p[1] << 16) | ((unsigned int)p[2] << 8) | p[3];
}
static int paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
}
static unsigned char *decode_png_mem(const unsigned char *buf, size_t len, int *ow, int *oh) {
    if (len < 33 || memcmp(buf, "\x89PNG\r\n\x1a\n", 8) != 0) return NULL;
    unsigned int w = 0, h = 0; int bd = 0, ct = 0, il = 0;
    unsigned char *idat = (unsigned char *)malloc(len);
    if (!idat) return NULL;
    size_t idat_len = 0, pos = 8;
    while (pos + 12 <= len) {
        unsigned int clen = rd_be32(buf + pos);
        const unsigned char *tag = buf + pos + 4;
        if (pos + 12 + clen > len) break;
        const unsigned char *cd = buf + pos + 8;
        if (!memcmp(tag, "IHDR", 4) && clen >= 13) {
            w = rd_be32(cd); h = rd_be32(cd + 4);
            bd = cd[8]; ct = cd[9]; il = cd[12];
        } else if (!memcmp(tag, "IDAT", 4)) {
            memcpy(idat + idat_len, cd, clen); idat_len += clen;
        } else if (!memcmp(tag, "IEND", 4)) break;
        pos += 12 + clen;
    }
    int bpp = (ct == 6) ? 4 : (ct == 2) ? 3 : (ct == 4) ? 2 : (ct == 0) ? 1 : 0;
    if (!w || !h || w > 1024 || h > 1024 || bd != 8 || il != 0 || !bpp || !idat_len) {
        free(idat); return NULL;
    }
    size_t stride = (size_t)w * (size_t)bpp;
    uLongf raw_cap = (uLongf)((stride + 1) * (size_t)h);
    unsigned char *raw = (unsigned char *)malloc(raw_cap);
    if (!raw) { free(idat); return NULL; }
    int zrc = uncompress(raw, &raw_cap, idat, (uLong)idat_len);
    free(idat);
    if (zrc != Z_OK || raw_cap < (stride + 1) * (size_t)h) { free(raw); return NULL; }
    unsigned char *out = (unsigned char *)malloc((size_t)w * (size_t)h * 4u);
    if (!out) { free(raw); return NULL; }
    for (unsigned int y = 0; y < h; y++) {
        unsigned char *row = raw + (size_t)y * (stride + 1);
        unsigned char *prev = (y > 0) ? (raw + (size_t)(y - 1) * (stride + 1) + 1) : NULL;
        int f = row[0];
        unsigned char *r = row + 1;
        for (size_t i = 0; i < stride; i++) {
            int a = (i >= (size_t)bpp) ? r[i - bpp] : 0;
            int b = prev ? prev[i] : 0;
            int c = (prev && i >= (size_t)bpp) ? prev[i - bpp] : 0;
            if (f == 1)      r[i] = (unsigned char)(r[i] + a);
            else if (f == 2) r[i] = (unsigned char)(r[i] + b);
            else if (f == 3) r[i] = (unsigned char)(r[i] + ((a + b) >> 1));
            else if (f == 4) r[i] = (unsigned char)(r[i] + paeth(a, b, c));
        }
        unsigned char *d = out + (size_t)y * (size_t)w * 4u;
        for (unsigned int x = 0; x < w; x++) {
            const unsigned char *s = r + (size_t)x * (size_t)bpp;
            if (bpp == 4)      { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3]; }
            else if (bpp == 3) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255;  }
            else if (bpp == 2) { d[0] = s[0]; d[1] = s[0]; d[2] = s[0]; d[3] = s[1]; }
            else               { d[0] = s[0]; d[1] = s[0]; d[2] = s[0]; d[3] = 255;  }
            d += 4;
        }
    }
    free(raw);
    *ow = (int)w; *oh = (int)h;
    return out;
}

static int cover_worker(unsigned int args, void *arg) {
    (void)args; (void)arg;
    int idx = g_req_idx;
    if (idx < 0 || idx >= COV_SLOTS || g_stop) { g_busy = 0; sceKernelExitDeleteThread(0); return 0; }

    const char *uri = lookup_uri(g_slots[idx].id);
    if (!uri) { g_done_ok = 0; g_done_idx = idx; g_busy = 0; sceKernelExitDeleteThread(0); return 0; }

    int sz = g_slots[idx].size;
    char url[256];
    build_cdn_url(uri, sz, url, sizeof(url));

    size_t got = 0; int st = 0, cc = 0;
    int rc = ym_http_req(url, NULL, NULL, (char *)g_jpg_buf, sizeof(g_jpg_buf), &got, &st, &cc, 10000);
    int ok = 0;
    if (rc == YM_HTTP_OK && got > 128) {
        int iw = 0, ih = 0, ic = 0, from_png = 0;
        unsigned char *img = NULL;
        if (g_jpg_buf[0] == 0x89 && g_jpg_buf[1] == 'P' && g_jpg_buf[2] == 'N' && g_jpg_buf[3] == 'G') {
            img = decode_png_mem(g_jpg_buf, got, &iw, &ih);
            from_png = 1;
        } else {
            img = stbi_load_from_memory(g_jpg_buf, (int)got, &iw, &ih, &ic, 4);
        }
        if (img && iw > 0 && ih > 0) {
            int is_art = (!strncmp(g_slots[idx].id, "art_", 4));
            float rad = is_art ? 0.0f : ((sz >= 160) ? 14.0f : (sz >= 52 ? 8.0f : 6.0f));
            float half = sz * 0.5f, b = half - rad;
            int dw = sz, dh = sz, ox0 = 0, oy0 = 0;
            if (is_art && iw != ih) {
                if (iw > ih) { dh = (sz * ih) / iw; oy0 = sz - dh; }
                else         { dw = (sz * iw) / ih; ox0 = (sz - dw) / 2; }
            }
            /* Extract vibrant accent color from source image */
            float sum_r = 0, sum_g = 0, sum_b = 0, sum_w = 0;
            for (int sy = 0; sy < ih; sy += 6) {
                for (int sx = 0; sx < iw; sx += 6) {
                    const unsigned char *p = img + ((size_t)sy * (size_t)iw + (size_t)sx) * 4u;
                    if (p[3] < 180) continue;
                    int mx = p[0] > p[1] ? (p[0] > p[2] ? p[0] : p[2]) : (p[1] > p[2] ? p[1] : p[2]);
                    int mn = p[0] < p[1] ? (p[0] < p[2] ? p[0] : p[2]) : (p[1] < p[2] ? p[1] : p[2]);
                    if (mx < 45) continue;
                    float sat = (float)(mx - mn) / (float)(mx + 1);
                    float w = 0.1f + sat * sat * 6.0f;
                    sum_r += p[0] * w; sum_g += p[1] * w; sum_b += p[2] * w; sum_w += w;
                }
            }
            if (sum_w > 0.5f) {
                float ar = sum_r / sum_w, ag = sum_g / sum_w, ab = sum_b / sum_w;
                float mx = ar > ag ? (ar > ab ? ar : ab) : (ag > ab ? ag : ab);
                if (mx > 1.0f && mx < 210.0f) { float k = 210.0f / mx; ar *= k; ag *= k; ab *= k; }
                g_slots[idx].acc_r = (unsigned char)(ar > 255 ? 255 : ar);
                g_slots[idx].acc_g = (unsigned char)(ag > 255 ? 255 : ag);
                g_slots[idx].acc_b = (unsigned char)(ab > 255 ? 255 : ab);
                g_slots[idx].has_acc = 1;
            }
            memset(g_rgba_buf, 0, (size_t)sz * (size_t)sz * 4u);
            for (int y = 0; y < dh; y++) {
                float fy = ((y + 0.5f) * (float)ih / (float)dh) - 0.5f;
                if (fy < 0.0f) fy = 0.0f;
                int y0 = (int)fy, y1 = y0 + 1;
                if (y1 >= ih) y1 = ih - 1;
                float wy = fy - (float)y0;
                int dy_dst = y + oy0;
                float bot_fade = 1.0f;
                if (is_art) {
                    float ny = (float)y / (float)dh;
                    if (ny > 0.72f) {
                        float t = (ny - 0.72f) / 0.28f;
                        if (t > 1.0f) t = 1.0f;
                        bot_fade = 1.0f - (t * t * (3.0f - 2.0f * t));
                    }
                }
                for (int x = 0; x < dw; x++) {
                    float fx = ((x + 0.5f) * (float)iw / (float)dw) - 0.5f;
                    if (fx < 0.0f) fx = 0.0f;
                    int x0 = (int)fx, x1 = x0 + 1;
                    if (x1 >= iw) x1 = iw - 1;
                    float wx = fx - (float)x0;
                    const unsigned char *p00 = img + ((size_t)y0 * (size_t)iw + (size_t)x0) * 4u;
                    const unsigned char *p10 = img + ((size_t)y0 * (size_t)iw + (size_t)x1) * 4u;
                    const unsigned char *p01 = img + ((size_t)y1 * (size_t)iw + (size_t)x0) * 4u;
                    const unsigned char *p11 = img + ((size_t)y1 * (size_t)iw + (size_t)x1) * 4u;
                    float w00 = (1.0f - wx) * (1.0f - wy), w10 = wx * (1.0f - wy);
                    float w01 = (1.0f - wx) * wy,          w11 = wx * wy;
                    int dx_dst = x + ox0;
                    float a = bot_fade;
                    if (rad > 0.0f) {
                        float dx = fabsf((dx_dst + 0.5f) - half) - b;
                        float dy = fabsf((dy_dst + 0.5f) - half) - b;
                        float ox = dx > 0.0f ? dx : 0.0f, oy = dy > 0.0f ? dy : 0.0f;
                        float in = dx > dy ? dx : dy; if (in > 0.0f) in = 0.0f;
                        a = 0.5f - (sqrtf(ox * ox + oy * oy) + in - rad);
                        if (a < 0.0f) a = 0.0f; else if (a > 1.0f) a = 1.0f;
                    }
                    unsigned char *d = g_rgba_buf + ((size_t)dy_dst * (size_t)sz + (size_t)dx_dst) * 4u;
                    d[0] = (unsigned char)(p00[0]*w00 + p10[0]*w10 + p01[0]*w01 + p11[0]*w11 + 0.5f);
                    d[1] = (unsigned char)(p00[1]*w00 + p10[1]*w10 + p01[1]*w01 + p11[1]*w11 + 0.5f);
                    d[2] = (unsigned char)(p00[2]*w00 + p10[2]*w10 + p01[2]*w01 + p11[2]*w11 + 0.5f);
                    float pa = p00[3]*w00 + p10[3]*w10 + p01[3]*w01 + p11[3]*w11;
                    d[3] = (unsigned char)(a * pa + 0.5f);
                }
            }
            if (from_png) free(img); else stbi_image_free(img);
            ok = 1;
        }
    }
    g_done_ok = ok;
    g_done_idx = idx;
    g_busy = 0;
    sceKernelExitDeleteThread(0);
    return 0;
}

void ym_cover_init(const char *base_url) {
    (void)base_url;
    memset(g_slots, 0, sizeof(g_slots));
    memset(g_uris, 0, sizeof(g_uris));
    g_age = 1; g_stop = 0; g_busy = 0; g_done_idx = -1;
}

void ym_cover_set_base(const char *base_url) { (void)base_url; }

void ym_cover_fini(void) {
    g_stop = 1;
    for (int i = 0; i < 40 && g_busy; i++) sceKernelDelayThread(25000);
    for (int i = 0; i < COV_SLOTS; i++) {
        if (g_slots[i].tex) { vita2d_free_texture(g_slots[i].tex); g_slots[i].tex = NULL; }
        g_slots[i].state = CS_FREE;
    }
}

void ym_cover_tick(void) {
    if (g_done_idx >= 0) {
        int idx = g_done_idx, ok = g_done_ok; g_done_idx = -1;
        CovSlot *sl = &g_slots[idx];
        if (ok) {
            if (sl->tex) { vita2d_free_texture(sl->tex); sl->tex = NULL; }
            int sz = sl->size;
            sl->tex = vita2d_create_empty_texture_format(
                (unsigned int)sz, (unsigned int)sz, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
            if (sl->tex) {
                vita2d_texture_set_filters(sl->tex, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
                uint32_t *dst = (uint32_t *)vita2d_texture_get_datap(sl->tex);
                unsigned int stride = vita2d_texture_get_stride(sl->tex) / 4;
                for (int y = 0; y < sz; y++)
                    memcpy(dst + (size_t)y * stride, g_rgba_buf + (size_t)y * (size_t)sz * 4u, (size_t)sz * 4u);
                sl->state = CS_READY;
            } else sl->state = CS_FAIL;
        } else sl->state = CS_FAIL;
    }
    if (g_busy) return;
    for (int i = 0; i < COV_SLOTS; i++) {
        if (g_slots[i].state == CS_QUEUED) {
            g_slots[i].state = CS_LOADING; g_req_idx = i; g_busy = 1;
            SceUID th = sceKernelCreateThread("ym_cov", cover_worker, 0x10000100, 0x40000, 0, 0, NULL);
            if (th >= 0) sceKernelStartThread(th, 0, NULL);
            else { g_busy = 0; g_slots[i].state = CS_FAIL; }
            break;
        }
    }
}

static void draw_fb(int x, int y, int size) {
    if (size >= 160) r_pill(x, y, size, size, 14, COL_PANEL);
    else r_cover((size >= 52) ? R_COV_MINI : R_COV_ROW, x, y);
}

void ym_cover_draw(const char *track_id, int x, int y, int size) {
    ym_cover_draw_scaled(track_id, (float)x, (float)y, (float)size, size, 1.0f);
}

int ym_cover_has(const char *id) {
    if (!id || !id[0] || !lookup_uri(id)) return 0;
    for (int i = 0; i < COV_SLOTS; i++) {
        if (g_slots[i].state == CS_FAIL && !strcmp(g_slots[i].id, id)) return 0;
    }
    return 1;
}

int ym_cover_get_accent(const char *id, unsigned char *r, unsigned char *g, unsigned char *b) {
    if (!id || !id[0]) return 0;
    for (int i = 0; i < COV_SLOTS; i++) {
        if (g_slots[i].state == CS_READY && g_slots[i].has_acc && !strcmp(g_slots[i].id, id)) {
            if (r) *r = g_slots[i].acc_r;
            if (g) *g = g_slots[i].acc_g;
            if (b) *b = g_slots[i].acc_b;
            return 1;
        }
    }
    return 0;
}

void ym_cover_draw_scaled(const char *id, float x, float y, float disp_size, int req_size, float alpha) {
    if (alpha <= 0.01f) return;
    if (req_size > 300) req_size = 300;
    int a8 = (int)(alpha * 255.0f + 0.5f);
    if (a8 < 0) a8 = 0; else if (a8 > 255) a8 = 255;
    uint32_t tint = RGBA_C(255, 255, 255, a8);

    if (!id || !id[0] || !lookup_uri(id)) {
        r_pill((int)x, (int)y, (int)disp_size, (int)disp_size, disp_size >= 140 ? 14 : 8, RGBA_C(0x1A, 0x1A, 0x1A, a8));
        return;
    }

    int exact = -1, any_ready = -1, free_i = -1, oldest_i = -1;
    unsigned int oldest_age = 0xFFFFFFFFu;
    for (int i = 0; i < COV_SLOTS; i++) {
        if (g_slots[i].state != CS_FREE && !strcmp(g_slots[i].id, id)) {
            if (g_slots[i].size == req_size) exact = i;
            if (g_slots[i].state == CS_READY && g_slots[i].tex) any_ready = i;
        }
        if (g_slots[i].state == CS_FREE && free_i < 0) free_i = i;
        if (g_slots[i].state != CS_LOADING && g_slots[i].age < oldest_age) { oldest_age = g_slots[i].age; oldest_i = i; }
    }

    if (exact >= 0) {
        g_slots[exact].age = g_age++;
        if (g_slots[exact].state == CS_READY && g_slots[exact].tex) {
            float sc = disp_size / (float)g_slots[exact].size;
            vita2d_draw_texture_tint_scale(g_slots[exact].tex, x, y, sc, sc, tint);
            return;
        }
    } else {
        int idx = free_i >= 0 ? free_i : oldest_i;
        if (idx >= 0) {
            if (g_slots[idx].tex) { vita2d_free_texture(g_slots[idx].tex); g_slots[idx].tex = NULL; }
            strncpy(g_slots[idx].id, id, sizeof(g_slots[idx].id) - 1);
            g_slots[idx].id[sizeof(g_slots[idx].id) - 1] = '\0';
            g_slots[idx].size = req_size; g_slots[idx].state = CS_QUEUED; g_slots[idx].age = g_age++;
        }
    }

    if (any_ready >= 0) {
        float sc = disp_size / (float)g_slots[any_ready].size;
        vita2d_draw_texture_tint_scale(g_slots[any_ready].tex, x, y, sc, sc, tint);
    } else {
        r_pill((int)x, (int)y, (int)disp_size, (int)disp_size, disp_size >= 140 ? 14 : 8, RGBA_C(0x1A, 0x1A, 0x1A, a8));
    }
}
