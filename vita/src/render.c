#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include <vita2d.h>

#include "render.h"
#include "font_atlas.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static vita2d_texture *g_atlas = NULL;
static vita2d_texture *g_covers[R_COV_COUNT];
static vita2d_texture *g_glow_tex = NULL;
static const AtlasGlyph *g_gl_asc[6][128];
static const AtlasGlyph *g_gl_cyr[6][96];

static vita2d_texture *make_glow_tex(int sz) {
    vita2d_texture *tex = vita2d_create_empty_texture_format(
        (unsigned int)sz, (unsigned int)sz, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
    if (!tex) return NULL;
    vita2d_texture_set_filters(tex, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
    uint32_t *px = (uint32_t *)vita2d_texture_get_datap(tex);
    unsigned int stride = vita2d_texture_get_stride(tex) / 4;
    float half = sz * 0.5f;
    for (int y = 0; y < sz; y++) {
        float dy = ((y + 0.5f) - half) / half;
        for (int x = 0; x < sz; x++) {
            float dx = ((x + 0.5f) - half) / half;
            float r2 = dx * dx + dy * dy;
            float a = 0.0f;
            if (r2 < 1.0f) {
                float s = 1.0f - r2;
                float sm = s * s * (3.0f - 2.0f * s);
                a = expf(-2.6f * r2) * sm;
            }
            px[(size_t)y * stride + x] = RGBA_C(255, 255, 255, (int)(a * 255.0f + 0.5f));
        }
    }
    return tex;
}

static vita2d_texture *make_grad_cover(int w, int h, float rad,
                                       int c0, int c1) {
    vita2d_texture *tex = vita2d_create_empty_texture_format(
        (unsigned int)w, (unsigned int)h, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
    if (!tex) return NULL;
    uint32_t *px = (uint32_t *)vita2d_texture_get_datap(tex);
    unsigned int stride = vita2d_texture_get_stride(tex) / 4;
    float half_w = w * 0.5f, half_h = h * 0.5f;
    float bx = half_w - rad, by = half_h - rad;
    float denom = (float)(w + h - 2);
    if (denom < 1.0f) denom = 1.0f;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float dx = fabsf((x + 0.5f) - half_w) - bx;
            float dy = fabsf((y + 0.5f) - half_h) - by;
            float ox = dx > 0.0f ? dx : 0.0f;
            float oy = dy > 0.0f ? dy : 0.0f;
            float inside = dx > dy ? dx : dy;
            if (inside > 0.0f) inside = 0.0f;
            float dist = sqrtf(ox * ox + oy * oy) + inside - rad;
            float a = 0.5f - dist;
            if (a < 0.0f) a = 0.0f;
            if (a > 1.0f) a = 1.0f;
            float t = (float)(x + y) / denom;
            int g = (int)(c0 + (c1 - c0) * t + 0.5f);
            if (g < 0) g = 0;
            if (g > 255) g = 255;
            px[(size_t)y * stride + x] = RGBA_C(g, g, g, (int)(a * 255.0f + 0.5f));
        }
    }
    return tex;
}

int r_startup(void) {
    vita2d_init();
    vita2d_set_clear_color(COL_BG);
    vita2d_set_vblank_wait(1);

    g_atlas = vita2d_create_empty_texture_format(
        YM_ATLAS_W, YM_ATLAS_H, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
    if (g_atlas) {
        size_t nbytes = (size_t)YM_ATLAS_W * YM_ATLAS_H;
        unsigned char *tmp = (unsigned char *)malloc(nbytes);
        if (tmp) {
            memset(tmp, 0, nbytes);
            SceUID fd = sceIoOpen("app0:assets/font_atlas.bin", SCE_O_RDONLY, 0);
            if (fd >= 0) {
                size_t got = 0;
                while (got < nbytes) {
                    int r = sceIoRead(fd, tmp + got, (SceSize)(nbytes - got));
                    if (r <= 0) break;
                    got += (size_t)r;
                }
                sceIoClose(fd);
            }
            uint32_t *dst = (uint32_t *)vita2d_texture_get_datap(g_atlas);
            unsigned int stride = vita2d_texture_get_stride(g_atlas) / 4;
            for (int y = 0; y < YM_ATLAS_H; y++) {
                uint32_t *row = dst + (size_t)y * stride;
                const unsigned char *src = tmp + (size_t)y * YM_ATLAS_W;
                for (int x = 0; x < YM_ATLAS_W; x++) row[x] = RGBA_C(255, 255, 255, src[x]);
            }
            free(tmp);
        }
    }

    g_covers[R_COV_MINI] = make_grad_cover(56, 56, 8.0f, 0x6A, 0x2A);
    g_covers[R_COV_ROW]  = make_grad_cover(44, 44, 6.0f, 0x6A, 0x2A);
    g_covers[R_COV_LIB0] = make_grad_cover(190, 140, 10.0f, 0xF2, 0x4A);
    g_covers[R_COV_LIB1] = make_grad_cover(190, 140, 10.0f, 0x8A, 0x3A);
    g_covers[R_COV_LIB2] = make_grad_cover(190, 140, 10.0f, 0x6A, 0x2A);
    g_covers[R_COV_LIB3] = make_grad_cover(190, 140, 10.0f, 0x4A, 0x1C);
    if (g_atlas) vita2d_texture_set_filters(g_atlas, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
    g_glow_tex = make_glow_tex(128);
    memset(g_gl_asc, 0, sizeof(g_gl_asc));
    memset(g_gl_cyr, 0, sizeof(g_gl_cyr));
    for (int i = 0; i < g_atlas_glyph_count; i++) {
        int st = g_atlas_glyphs[i].st;
        uint32_t cp = g_atlas_glyphs[i].cp;
        if (st >= 0 && st < 6) {
            if (cp < 128) g_gl_asc[st][cp] = &g_atlas_glyphs[i];
            else if (cp >= 0x0400 && cp < 0x0460) g_gl_cyr[st][cp - 0x0400] = &g_atlas_glyphs[i];
        }
    }
    return 0;
}

void r_shutdown(void) {
    vita2d_wait_rendering_done();
    if (g_glow_tex) { vita2d_free_texture(g_glow_tex); g_glow_tex = NULL; }
    for (int i = 0; i < R_COV_COUNT; i++) {
        if (g_covers[i]) { vita2d_free_texture(g_covers[i]); g_covers[i] = NULL; }
    }
    if (g_atlas) { vita2d_free_texture(g_atlas); g_atlas = NULL; }
    vita2d_fini();
}

void r_frame_begin(void) {
    vita2d_start_drawing();
    vita2d_clear_screen();
}

void r_frame_end_and_present(void) {
    vita2d_end_drawing();
    vita2d_common_dialog_update();
    vita2d_swap_buffers();
}

void r_clip_begin(int x, int y, int w, int h) {
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(x, y, x + w, y + h);
}

void r_clip_end(void) {
    vita2d_disable_clipping();
}

void r_clear(uint32_t color) {
    vita2d_draw_rectangle(0, 0, SCREEN_W, SCREEN_H, color);
}

void r_fill(int x, int y, int w, int h, uint32_t color) {
    if (w > 0 && h > 0) vita2d_draw_rectangle((float)x, (float)y, (float)w, (float)h, color);
}

void r_hline(int x, int y, int w, uint32_t color) { r_fill(x, y, w, 1, color); }
void r_vline(int x, int y, int h, uint32_t color) { r_fill(x, y, 1, h, color); }

void r_frame(int x, int y, int w, int h, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    r_hline(x, y, w, color);
    r_hline(x, y + h - 1, w, color);
    r_vline(x, y, h, color);
    r_vline(x + w - 1, y, h, color);
}

void r_disc(float cx, float cy, float r, uint32_t color) {
    if (r <= 0.5f) return;
    int segs = r > 32.0f ? 64 : 32;
    vita2d_color_vertex *v = (vita2d_color_vertex *)vita2d_pool_memalign(
        (unsigned int)((segs + 2) * sizeof(vita2d_color_vertex)), sizeof(vita2d_color_vertex));
    if (!v) return;
    v[0].x = cx; v[0].y = cy; v[0].z = 0.5f; v[0].color = color;
    for (int i = 0; i <= segs; i++) {
        float a = (float)i * (2.0f * (float)M_PI / (float)segs);
        v[i + 1].x = cx + cosf(a) * r;
        v[i + 1].y = cy + sinf(a) * r;
        v[i + 1].z = 0.5f;
        v[i + 1].color = color;
    }
    vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLE_FAN, v, (size_t)(segs + 2));
}

void r_ring(float cx, float cy, float r, float thickness, uint32_t color) {
    if (r <= 0.5f || thickness <= 0.2f) return;
    int segs = r > 32.0f ? 80 : 36;
    float r0 = r - thickness * 0.5f;
    float r1 = r + thickness * 0.5f;
    if (r0 < 0.0f) r0 = 0.0f;
    vita2d_color_vertex *v = (vita2d_color_vertex *)vita2d_pool_memalign(
        (unsigned int)((segs + 1) * 2 * sizeof(vita2d_color_vertex)), sizeof(vita2d_color_vertex));
    if (!v) return;
    for (int i = 0; i <= segs; i++) {
        float a = (float)i * (2.0f * (float)M_PI / (float)segs);
        float ca = cosf(a), sa = sinf(a);
        v[i * 2].x = cx + ca * r0;     v[i * 2].y = cy + sa * r0;
        v[i * 2].z = 0.5f;             v[i * 2].color = color;
        v[i * 2 + 1].x = cx + ca * r1; v[i * 2 + 1].y = cy + sa * r1;
        v[i * 2 + 1].z = 0.5f;         v[i * 2 + 1].color = color;
    }
    vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, v, (size_t)((segs + 1) * 2));
}

void r_pill(int x, int y, int w, int h, int radius, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    int r = radius;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r <= 1) { r_fill(x, y, w, h, color); return; }
    vita2d_draw_rectangle((float)(x + r), (float)y, (float)(w - 2 * r), (float)h, color);
    vita2d_draw_rectangle((float)x, (float)(y + r), (float)w, (float)(h - 2 * r), color);
    r_disc((float)(x + r),         (float)(y + r),         (float)r, color);
    r_disc((float)(x + w - r),     (float)(y + r),         (float)r, color);
    r_disc((float)(x + r),         (float)(y + h - r),     (float)r, color);
    r_disc((float)(x + w - r),     (float)(y + h - r),     (float)r, color);
}

void r_pill_outline(int x, int y, int w, int h, int radius, uint32_t bg, uint32_t border) {
    r_pill(x, y, w, h, radius, border);
    r_pill(x + 1, y + 1, w - 2, h - 2, radius > 1 ? radius - 1 : 0, bg);
}

void r_cover(int slot, int x, int y) {
    if (slot >= 0 && slot < R_COV_COUNT && g_covers[slot]) {
        vita2d_draw_texture(g_covers[slot], (float)x, (float)y);
    }
}

static uint32_t utf8_decode(const char **p) {
    const unsigned char *s = (const unsigned char *)*p;
    uint32_t cp;
    if (s[0] < 0x80) { cp = s[0]; *p += 1; }
    else if ((s[0] & 0xE0) == 0xC0 && s[1]) {
        cp = ((uint32_t)(s[0] & 0x1F) << 6) | (s[1] & 0x3F); *p += 2;
    } else if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
        cp = ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        *p += 3;
    } else if ((s[0] & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        cp = '?'; *p += 4;
    } else { cp = '?'; *p += 1; }
    return cp;
}

static int pick_style(int size, int bold) {
    if (size >= 36) return 5;           /* 48px Bold */
    if (size >= 20) return 4;           /* 20px SemiBold */
    if (size >= 17) return bold ? 3 : 2;/* 18px SemiBold / Regular */
    if (size >= 15) return 1;           /* 16px SemiBold */
    return 0;                           /* 14px Regular */
}

static const AtlasGlyph *find_atlas_glyph(int st, uint32_t cp) {
    if (st >= 0 && st < 6) {
        if (cp < 128) return g_gl_asc[st][cp];
        if (cp >= 0x0400 && cp < 0x0460) return g_gl_cyr[st][cp - 0x0400];
    }
    for (int i = 0; i < g_atlas_glyph_count; i++) {
        if (g_atlas_glyphs[i].st == st && g_atlas_glyphs[i].cp == cp)
            return &g_atlas_glyphs[i];
    }
    return NULL;
}

int r_text_w(int size, int bold, const char *s) {
    if (!s || !s[0]) return 0;
    int st = pick_style(size, bold);
    int w = 0; const char *p = s;
    while (*p) {
        const AtlasGlyph *g = find_atlas_glyph(st, utf8_decode(&p));
        w += g ? g->adv : (size / 2);
    }
    return w;
}

void r_text_px(int x, int y, int size, int bold, uint32_t color, const char *s) {
    if (!s || !s[0] || !g_atlas) return;
    int st = pick_style(size, bold);
    int px = x;
    const char *p = s;
    while (*p) {
        const AtlasGlyph *g = find_atlas_glyph(st, utf8_decode(&p));
        if (!g) { px += size / 2; continue; }
        if (g->w > 0 && g->h > 0) {
            vita2d_draw_texture_tint_part(g_atlas,
                (float)(px + g->xo), (float)(y + g->yo),
                (float)g->u, (float)g->v, (float)g->w, (float)g->h, color);
        }
        px += g->adv;
    }
}

void r_text_px_center(int cx, int y, int size, int bold, uint32_t color, const char *s) {
    r_text_px(cx - r_text_w(size, bold, s) / 2, y, size, bold, color, s);
}

void r_text_px_center_scale(int cx, int y, int size, int bold, float scale, uint32_t color, const char *s) {
    if (!s || !s[0] || !g_atlas) return;
    int st = pick_style(size, bold);
    float tw = (float)r_text_w(size, bold, s) * scale;
    float px = (float)cx - tw * 0.5f;
    const char *p = s;
    while (*p) {
        const AtlasGlyph *g = find_atlas_glyph(st, utf8_decode(&p));
        if (!g) { px += (float)(size / 2) * scale; continue; }
        if (g->w > 0 && g->h > 0) {
            vita2d_draw_texture_tint_part_scale(g_atlas,
                px + (float)g->xo * scale, (float)y + (float)g->yo * scale,
                (float)g->u, (float)g->v, (float)g->w, (float)g->h, scale, scale, color);
        }
        px += (float)g->adv * scale;
    }
}

void r_text_px_right(int rx, int y, int size, int bold, uint32_t color, const char *s) {
    r_text_px(rx - r_text_w(size, bold, s), y, size, bold, color, s);
}

static size_t utf8_step(const char *s) {
    unsigned char c = (unsigned char)s[0];
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0 && s[1]) return 2;
    if ((c & 0xF0) == 0xE0 && s[1] && s[2]) return 3;
    if ((c & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) return 4;
    return 1;
}

void r_text_fit(const char *s, int max_w, int size, int bold, char *out, int out_size) {
    if (!out || out_size < 4) return;
    if (!s || !s[0]) { out[0] = '\0'; return; }
    int st = pick_style(size, bold);
    int total = 0;
    const char *p = s;
    while (*p) {
        const AtlasGlyph *g = find_atlas_glyph(st, utf8_decode(&p));
        total += g ? g->adv : (size / 2);
    }
    if (total <= max_w) {
        strncpy(out, s, (size_t)out_size - 1);
        out[out_size - 1] = '\0';
        return;
    }
    int ell_w = r_text_w(size, bold, "...");
    int limit = max_w - ell_w;
    int acc = 0, n = 0;
    p = s;
    while (*p && n < out_size - 4) {
        const char *next = p;
        const AtlasGlyph *g = find_atlas_glyph(st, utf8_decode(&next));
        int gw = g ? g->adv : (size / 2);
        int step = (int)(next - p);
        if (acc + gw > limit || n + step >= out_size - 4) break;
        acc += gw;
        n += step;
        p = next;
    }
    memcpy(out, s, (size_t)n);
    memcpy(out + n, "...", 4);
}

int  r_text_width(const char *s, RFont font)  { return r_text_w((int)font, 0, s); }
int  r_text_height(RFont font)                { return (int)font; }
void r_text(int x, int y, const char *s, uint32_t c, RFont f)       { r_text_px(x, y, (int)f, 0, c, s); }
void r_text_center(int cx, int y, const char *s, uint32_t c, RFont f){ r_text_px_center(cx, y, (int)f, 0, c, s); }
void r_text_right(int rx, int y, const char *s, uint32_t c, RFont f) { r_text_px_right(rx, y, (int)f, 0, c, s); }
void r_text_ellipsize(const char *s, int max_w, RFont f, char *out, int out_size) {
    r_text_fit(s, max_w, (int)f, 0, out, out_size);
}

/* ---- vector icon helpers ------------------------------------------------ */

static void r_seg(float x0, float y0, float x1, float y1, float w, uint32_t col) {
    float dx = x1 - x0, dy = y1 - y0;
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 0.01f) { r_disc(x0, y0, w * 0.5f, col); return; }
    float nx = (-dy / len) * (w * 0.5f);
    float ny = ( dx / len) * (w * 0.5f);
    vita2d_color_vertex *v = (vita2d_color_vertex *)vita2d_pool_memalign(
        4 * sizeof(vita2d_color_vertex), sizeof(vita2d_color_vertex));
    if (!v) return;
    v[0] = (vita2d_color_vertex){ x0 + nx, y0 + ny, 0.5f, col };
    v[1] = (vita2d_color_vertex){ x0 - nx, y0 - ny, 0.5f, col };
    v[2] = (vita2d_color_vertex){ x1 + nx, y1 + ny, 0.5f, col };
    v[3] = (vita2d_color_vertex){ x1 - nx, y1 - ny, 0.5f, col };
    vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, v, 4);
    if (w >= 2.0f) {
        r_disc(x0, y0, w * 0.5f, col);
        r_disc(x1, y1, w * 0.5f, col);
    }
}

static void r_tri(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t col) {
    vita2d_color_vertex *v = (vita2d_color_vertex *)vita2d_pool_memalign(
        3 * sizeof(vita2d_color_vertex), sizeof(vita2d_color_vertex));
    if (!v) return;
    v[0] = (vita2d_color_vertex){ x0, y0, 0.5f, col };
    v[1] = (vita2d_color_vertex){ x1, y1, 0.5f, col };
    v[2] = (vita2d_color_vertex){ x2, y2, 0.5f, col };
    vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLES, v, 3);
}

void r_icon_search(float x, float y, float size, uint32_t col) {
    float s = size / 24.0f, sw = 2.0f * s;
    r_ring(x + 11.0f * s, y + 11.0f * s, 7.0f * s, sw, col);
    r_seg(x + 16.0f * s, y + 16.0f * s, x + 20.0f * s, y + 20.0f * s, sw, col);
}

void r_icon_tab(int tab_idx, float x, float y, float size, uint32_t col) {
    float s = size / 24.0f, sw = 2.0f * s;
    if (tab_idx == 0) { /* home */
        r_seg(x + 3*s, y + 11*s, x + 12*s, y + 3*s, sw, col);
        r_seg(x + 12*s, y + 3*s, x + 21*s, y + 11*s, sw, col);
        r_seg(x + 5*s, y + 10*s, x + 5*s, y + 20*s, sw, col);
        r_seg(x + 5*s, y + 20*s, x + 19*s, y + 20*s, sw, col);
        r_seg(x + 19*s, y + 20*s, x + 19*s, y + 10*s, sw, col);
    } else if (tab_idx == 1) { /* search */
        r_icon_search(x, y, size, col);
    } else if (tab_idx == 2) { /* library */
        r_seg(x + 4*s, y + 5*s, x + 4*s, y + 19*s, sw, col);
        r_seg(x + 9*s, y + 5*s, x + 9*s, y + 19*s, sw, col);
        r_seg(x + 14*s, y + 5*s, x + 20*s, y + 5*s, sw, col);
        r_seg(x + 20*s, y + 5*s, x + 20*s, y + 19*s, sw, col);
        r_seg(x + 20*s, y + 19*s, x + 14*s, y + 19*s, sw, col);
        r_seg(x + 14*s, y + 19*s, x + 14*s, y + 5*s, sw, col);
    } else { /* settings */
        r_ring(x + 12*s, y + 12*s, 3.5f*s, sw, col);
        for (int i = 0; i < 8; i++) {
            float a = (float)i * ((float)M_PI * 0.25f);
            r_seg(x + (12 + cosf(a) * 6.5f) * s, y + (12 + sinf(a) * 6.5f) * s,
                  x + (12 + cosf(a) * 9.5f) * s, y + (12 + sinf(a) * 9.5f) * s, sw, col);
        }
    }
}

void r_icon_play(float cx, float cy, float size, uint32_t col) {
    float s = size / 24.0f, x = cx - size * 0.5f, y = cy - size * 0.5f;
    r_tri(x + 6*s, y + 3.5f*s, x + 6*s, y + 20.5f*s, x + 21*s, y + 12*s, col);
}

void r_icon_pause(float cx, float cy, float size, uint32_t col) {
    float s = size / 24.0f, x = cx - size * 0.5f, y = cy - size * 0.5f;
    vita2d_draw_rectangle(x + 6*s, y + 4*s, 4*s, 16*s, col);
    vita2d_draw_rectangle(x + 14*s, y + 4*s, 4*s, 16*s, col);
}

void r_icon_prev(float cx, float cy, float size, uint32_t col) {
    float s = size / 24.0f, x = cx - size * 0.5f, y = cy - size * 0.5f;
    vita2d_draw_rectangle(x + 6*s, y + 5*s, 2.2f*s, 14*s, col);
    r_tri(x + 20*s, y + 5*s, x + 20*s, y + 19*s, x + 9*s, y + 12*s, col);
}

void r_icon_next(float cx, float cy, float size, uint32_t col) {
    float s = size / 24.0f, x = cx - size * 0.5f, y = cy - size * 0.5f;
    vita2d_draw_rectangle(x + 16*s, y + 5*s, 2.2f*s, 14*s, col);
    r_tri(x + 4*s, y + 5*s, x + 4*s, y + 19*s, x + 15*s, y + 12*s, col);
}

void r_icon_heart(float cx, float cy, float size, int filled, uint32_t col) {
    /* Parametric heart matching the 24x24 SVG proportions */
    float s = size / 24.0f, sw = 2.0f * s;
    const int N = 40;
    float px[41], py[41];
    for (int i = 0; i <= N; i++) {
        float t = (float)i * (2.0f * (float)M_PI / (float)N);
        float hx = 16.0f * sinf(t) * sinf(t) * sinf(t);
        float hy = -(13.0f * cosf(t) - 5.0f * cosf(2*t) - 2.0f * cosf(3*t) - cosf(4*t));
        px[i] = cx + hx * (0.50f * s);
        py[i] = cy + hy * (0.50f * s) + 0.5f * s;
    }
    if (filled) {
        vita2d_color_vertex *v = (vita2d_color_vertex *)vita2d_pool_memalign(
            (unsigned int)((N + 2) * sizeof(vita2d_color_vertex)), sizeof(vita2d_color_vertex));
        if (!v) return;
        v[0] = (vita2d_color_vertex){ cx, cy + 1.0f * s, 0.5f, col };
        for (int i = 0; i <= N; i++) {
            v[i + 1] = (vita2d_color_vertex){ px[i], py[i], 0.5f, col };
        }
        vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLE_FAN, v, (size_t)(N + 2));
    } else {
        for (int i = 0; i < N; i++) {
            r_seg(px[i], py[i], px[i + 1], py[i + 1], sw, col);
        }
    }
}

void r_icon_more(float cx, float cy, uint32_t col) {
    r_disc(cx - 7.0f, cy, 2.0f, col);
    r_disc(cx,        cy, 2.0f, col);
    r_disc(cx + 7.0f, cy, 2.0f, col);
}

void r_icon_lyrics(float cx, float cy, uint32_t col) {
    /* 3 crisp horizontal text lines (bottom line shorter) */
    r_seg(cx - 8.0f, cy - 5.5f, cx + 8.0f, cy - 5.5f, 2.0f, col);
    r_seg(cx - 8.0f, cy,        cx + 8.0f, cy,        2.0f, col);
    r_seg(cx - 8.0f, cy + 5.5f, cx + 3.0f, cy + 5.5f, 2.0f, col);
}

void r_icon_chevron(float cx, float cy, float size, uint32_t col) {
    float s = size / 24.0f, sw = 2.0f * s;
    float x = cx - size * 0.5f, y = cy - size * 0.5f;
    r_seg(x + 9*s, y + 5*s, x + 16*s, y + 12*s, sw, col);
    r_seg(x + 16*s, y + 12*s, x + 9*s, y + 19*s, sw, col);
}

void r_toggle_switch(int x, int y, int on) {
    r_pill(x, y, 52, 30, 15, on ? COL_TEXT : COL_CHIP_BORDER);
    r_disc((float)(on ? x + 37 : x + 15), (float)(y + 15), 11.0f,
           on ? COL_BG : COL_TEXT_DIM);
}

void r_wave_art(float cx, float cy, float phase) {
    float p = sinf(phase) * 3.0f;
    r_ring(cx, cy, 136.0f + p * 0.6f, 2.0f, COL_BORDER);
    r_ring(cx, cy, 104.0f + p * 0.4f, 2.0f, COL_RING_MID);
    r_ring(cx, cy,  72.0f + p * 0.2f, 2.0f, COL_RING_INNER);
    r_disc(cx, cy, 40.0f, COL_TEXT);
    /* Sine wave inside center disc: x from cx-20 to cx+20, amp 13px, 5px stroke */
    const int N = 24;
    float lx = cx - 20.0f, ly = cy;
    for (int i = 1; i <= N; i++) {
        float t = (float)i / (float)N;
        float nx = cx - 20.0f + 40.0f * t;
        float ny = cy - sinf(t * 2.0f * (float)M_PI) * 13.0f;
        r_seg(lx, ly, nx, ny, 5.0f, COL_BG);
        lx = nx; ly = ny;
    }
}

static void draw_glow_blob(float cx, float cy, float rad, uint32_t rgb, float a) {
    if (!g_glow_tex || a <= 0.005f || rad <= 1.0f) return;
    int a8 = (int)(a * 255.0f + 0.5f);
    if (a8 < 0) a8 = 0; else if (a8 > 255) a8 = 255;
    uint32_t col = (rgb & 0x00FFFFFFu) | ((uint32_t)a8 << 24);
    float sc = (rad * 2.0f) / 128.0f;
    vita2d_draw_texture_tint_scale(g_glow_tex, cx - rad, cy - rad, sc, sc, col);
}

static uint32_t lighten_rgb(uint32_t rgb, float k, int a8) {
    int r = (int)(rgb & 0xFFu);
    int g = (int)((rgb >> 8) & 0xFFu);
    int b = (int)((rgb >> 16) & 0xFFu);
    r += (int)((255 - r) * k);
    g += (int)((255 - g) * k);
    b += (int)((255 - b) * k);
    if (a8 < 0) a8 = 0; else if (a8 > 255) a8 = 255;
    return RGBA_C(r, g, b, a8);
}

static void draw_freq_ring(float cx, float cy, float base_r, float phase,
                           const float bands[8], float amp, float width, uint32_t col) {
    const int N = 72;
    float px0 = 0.0f, py0 = 0.0f, lx = 0.0f, ly = 0.0f;
    for (int i = 0; i <= N; i++) {
        float ang = (float)i * (2.0f * (float)M_PI / (float)N);
        /* Smoothly sample 8 symmetric frequency bands around the circle */
        float u = fabsf(sinf(ang * 2.0f)) * 7.0f;
        int b0 = (int)u; if (b0 > 6) b0 = 6;
        float frac = u - (float)b0;
        float bv = bands ? (bands[b0] * (1.0f - frac) + bands[b0 + 1] * frac) : 0.0f;
        float wave = sinf(ang * 3.0f + phase * 1.1f) * (6.0f + bv * amp * 0.55f)
                   + cosf(ang * 5.0f - phase * 0.8f) * (3.0f + bv * amp * 0.45f)
                   + bv * amp * 0.45f;
        float r = base_r + wave;
        float x = cx + cosf(ang) * r;
        float y = cy + sinf(ang) * r;
        if (i == 0) { px0 = x; py0 = y; }
        else        { r_seg(lx, ly, x, y, width, col); }
        lx = x; ly = y;
    }
    (void)px0; (void)py0;
}

void r_wave_glow(float cx, float cy, float phase, float bass, const float bands[8],
                 uint32_t c1, uint32_t c2, uint32_t c3, float alpha) {
    if (!g_glow_tex || alpha <= 0.01f) return;
    /* Dark #0B0B0D base halo */
    draw_glow_blob(cx, cy, 245.0f, RGB(0x0B, 0x0B, 0x0D), alpha * 0.92f);

    float p = phase;
    float br = alpha * (0.58f + bass * 0.40f);

    /* 1. One large central metaball pulsing to bass */
    draw_glow_blob(cx + sinf(p * 0.25f) * 8.0f, cy + cosf(p * 0.20f) * 6.0f,
                   215.0f * (1.0f + bass * 0.30f), c1, br * 0.82f);

    /* 2. Three smaller satellite metaballs orbiting slowly around the center */
    float orb = 86.0f + bass * 18.0f;
    draw_glow_blob(cx + cosf(p * 0.24f) * orb, cy + sinf(p * 0.24f) * (orb * 0.82f),
                   145.0f * (1.0f + bass * 0.22f), c2, br * 0.64f);
    draw_glow_blob(cx + cosf(p * 0.19f + 2.15f) * (orb * 1.05f), cy + sinf(p * 0.19f + 2.15f) * (orb * 0.86f),
                   132.0f * (1.0f + bass * 0.26f), c3, br * 0.58f);
    draw_glow_blob(cx + cosf(-p * 0.16f + 4.30f) * (orb * 0.92f), cy + sinf(-p * 0.16f + 4.30f) * (orb * 0.78f),
                   125.0f * (1.0f + bass * 0.20f), c1, br * 0.52f);

    /* 3. Frequency-reactive luminous curves slightly lighter than the metaball color */
    uint32_t lc1 = lighten_rgb(c1, 0.42f, (int)(alpha * (95.0f + bass * 110.0f)));
    uint32_t lc2 = lighten_rgb(c2, 0.38f, (int)(alpha * (70.0f + bass * 90.0f)));
    draw_freq_ring(cx, cy, 128.0f + bass * 16.0f,  p * 0.85f, bands, 34.0f, 2.2f, lc1);
    draw_freq_ring(cx, cy, 148.0f + bass * 12.0f, -p * 0.65f, bands, 26.0f, 1.6f, lc2);
}
