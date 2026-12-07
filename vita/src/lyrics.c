#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/kernel/threadmgr.h>

#include "lyrics.h"
#include "render.h"
#include "cover.h"
#include "ym_api.h"

#define LY_LINE_H   44.0f
#define LY_CENTER_Y 216.0f
#define LY_MANUAL_T 300       /* 5 seconds @ 60 fps */

static char g_ly_body[24 * 1024];

static int parse_lrc_ts(const char *s, int *out_ms, const char **out_txt) {
    if (s[0] != '[') return 0;
    const char *cl = strchr(s, ']');
    if (!cl || cl - s < 5) return 0;
    int mm = 0, ss = 0, frac = 0;
    const char *p = s + 1;
    while (p < cl && *p >= '0' && *p <= '9') { mm = mm * 10 + (*p - '0'); p++; }
    if (*p != ':') return 0;
    p++;
    while (p < cl && *p >= '0' && *p <= '9') { ss = ss * 10 + (*p - '0'); p++; }
    if (*p == '.') {
        p++;
        int mult = 100;
        while (p < cl && *p >= '0' && *p <= '9' && mult > 0) {
            frac += (*p - '0') * mult; mult /= 10; p++;
        }
    }
    if (p != cl) return 0;
    *out_ms = (mm * 60 + ss) * 1000 + frac;
    const char *t = cl + 1;
    while (*t == ' ') t++;
    *out_txt = t;
    return 1;
}

static void push_wrapped_line(YmLyrics *ly, int *n, int ms, const char *txt, int max_w) {
    while (txt && *txt && *n < YM_LYRICS_MAX) {
        while (*txt == ' ') txt++;
        if (!*txt) break;
        if (r_text_w(20, 1, txt) <= max_w && strlen(txt) < sizeof(ly->lines[0].text)) {
            ly->lines[*n].ms = ms;
            strncpy(ly->lines[*n].text, txt, sizeof(ly->lines[*n].text) - 1);
            ly->lines[*n].text[sizeof(ly->lines[*n].text) - 1] = '\0';
            (*n)++;
            break;
        }
        /* Find longest prefix that fits within max_w, preferring a space break */
        char probe[128];
        size_t len = strlen(txt), best_fit = 0, best_sp = 0, pos = 0;
        while (pos < len && pos < sizeof(probe) - 4) {
            unsigned char c = (unsigned char)txt[pos];
            size_t step = (c < 0x80) ? 1 : ((c & 0xE0) == 0xC0 ? 2 : ((c & 0xF0) == 0xE0 ? 3 : 4));
            if (pos + step > len || pos + step >= sizeof(probe) - 1) break;
            memcpy(probe, txt, pos + step);
            probe[pos + step] = '\0';
            if (r_text_w(20, 1, probe) > max_w) break;
            pos += step;
            best_fit = pos;
            if (c == ' ') best_sp = pos;
        }
        size_t cut = (best_sp > 0) ? best_sp : (best_fit > 0 ? best_fit : 1);
        size_t out_l = cut;
        while (out_l > 0 && txt[out_l - 1] == ' ') out_l--;
        if (out_l > 0) {
            ly->lines[*n].ms = ms;
            memcpy(ly->lines[*n].text, txt, out_l);
            ly->lines[*n].text[out_l] = '\0';
            (*n)++;
        }
        txt += cut;
    }
}

static int lyrics_th(unsigned int args, void *arg) {
    (void)args;
    YmLyrics *ly = *(YmLyrics **)arg;
    int is_lrc = 0;
    if (ym_api_lyrics(ly->track_id, g_ly_body, sizeof(g_ly_body), &is_lrc) != 0) {
        ly->count = 0;
        ly->state = YM_LS_EMPTY;
        sceKernelExitDeleteThread(0);
        return 0;
    }

    int n = 0, any_sync = 0;
    char *p = g_ly_body;
    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
    while (p && *p && n < YM_LYRICS_MAX) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = '\0';
        size_t sl = strlen(p);
        while (sl > 0 && (p[sl - 1] == '\r' || p[sl - 1] == ' ')) p[--sl] = '\0';
        if (sl > 0) {
            int ms = -1;
            const char *txt = p;
            if (is_lrc && parse_lrc_ts(p, &ms, &txt)) {
                any_sync = 1;
            } else if (is_lrc && p[0] == '[') {
                txt = ""; /* skip LRC metadata tags like [ar:...] */
            }
            if (*txt) {
                push_wrapped_line(ly, &n, ms, txt, SCREEN_W - 348 - 44);
            }
        }
        p = nl ? (nl + 1) : NULL;
    }
    ly->synced = any_sync;
    ly->count = n;
    ly->cur_idx = 0;
    ly->sel_idx = 0;
    ly->manual_frames = 0;
    ly->scroll_y = 0.0f;
    ly->target_y = 0.0f;
    ly->state = n ? YM_LS_OK : YM_LS_EMPTY;
    sceKernelExitDeleteThread(0);
    return 0;
}

void ym_lyrics_init(YmLyrics *ly) {
    memset(ly, 0, sizeof(*ly));
}

void ym_lyrics_load(YmLyrics *ly, const char *base_url, const char *track_id) {
    if (!track_id || !track_id[0] || !strcmp(track_id, "demo") || !strncmp(track_id, "track", 5)) {
        ly->track_id[0] = '\0';
        ly->count = 0;
        ly->state = YM_LS_EMPTY;
        return;
    }
    if (!strcmp(ly->track_id, track_id) && ly->state != YM_LS_IDLE) return;
    strncpy(ly->base, base_url ? base_url : "", sizeof(ly->base) - 1);
    ly->base[sizeof(ly->base) - 1] = '\0';
    strncpy(ly->track_id, track_id, sizeof(ly->track_id) - 1);
    ly->track_id[sizeof(ly->track_id) - 1] = '\0';
    ly->count = 0;
    ly->state = YM_LS_LOADING;
    SceUID t = sceKernelCreateThread("ym_lyr", lyrics_th, 0x10000100, 0x40000, 0, 0, NULL);
    if (t >= 0) sceKernelStartThread(t, sizeof(YmLyrics *), &ly);
    else ly->state = YM_LS_EMPTY;
}

void ym_lyrics_tick(YmLyrics *ly, int pos_ms) {
    if (ly->state != YM_LS_OK || ly->count <= 0) return;

    if (ly->synced) {
        int cur = 0;
        for (int i = 0; i < ly->count; i++) {
            if (ly->lines[i].ms >= 0 && ly->lines[i].ms <= pos_ms) {
                if (i == 0 || ly->lines[i].ms != ly->lines[i - 1].ms) cur = i;
            } else if (ly->lines[i].ms > pos_ms) break;
        }
        ly->cur_idx = cur;
    }

    if (ly->manual_frames > 0) {
        ly->manual_frames--;
    } else if (ly->synced) {
        ly->target_y = (float)ly->cur_idx * LY_LINE_H;
        ly->sel_idx = ly->cur_idx;
    }

    float max_y = (ly->count > 1) ? (float)(ly->count - 1) * LY_LINE_H : 0.0f;
    if (ly->target_y < 0.0f) ly->target_y = 0.0f;
    if (ly->target_y > max_y) ly->target_y = max_y;

    ly->scroll_y += (ly->target_y - ly->scroll_y) * 0.16f;
}

void ym_lyrics_scroll_px(YmLyrics *ly, float dy) {
    if (ly->state != YM_LS_OK || ly->count <= 0) return;
    ly->manual_frames = LY_MANUAL_T;
    ly->target_y -= dy;
    ly->scroll_y = ly->target_y;
    float max_y = (ly->count > 1) ? (float)(ly->count - 1) * LY_LINE_H : 0.0f;
    if (ly->target_y < 0.0f) { ly->target_y = 0.0f; ly->scroll_y = 0.0f; }
    if (ly->target_y > max_y) { ly->target_y = max_y; ly->scroll_y = max_y; }
    int idx = (int)(ly->target_y / LY_LINE_H + 0.5f);
    if (idx < 0) idx = 0;
    if (idx >= ly->count) idx = ly->count - 1;
    ly->sel_idx = idx;
}

void ym_lyrics_step(YmLyrics *ly, int delta) {
    if (ly->state != YM_LS_OK || ly->count <= 0) return;
    ly->manual_frames = LY_MANUAL_T;
    ly->sel_idx += delta;
    if (ly->sel_idx < 0) ly->sel_idx = 0;
    if (ly->sel_idx >= ly->count) ly->sel_idx = ly->count - 1;
    ly->target_y = (float)ly->sel_idx * LY_LINE_H;
}

int ym_lyrics_tap(YmLyrics *ly, int x, int y, int *out_seek_ms) {
    if (ly->state != YM_LS_OK || ly->count <= 0) return 0;
    if (x < 330 || y < 24 || y >= MINIPLAYER_Y) return 0;
    float rel = ((float)y - LY_CENTER_Y + ly->scroll_y) / LY_LINE_H;
    int idx = (int)(rel + (rel >= 0.0f ? 0.5f : -0.5f));
    if (idx < 0 || idx >= ly->count) return 0;
    if (ly->lines[idx].ms >= 0) {
        if (out_seek_ms) *out_seek_ms = ly->lines[idx].ms;
        ly->cur_idx = idx;
        ly->sel_idx = idx;
        ly->manual_frames = 0;
        return 1;
    }
    return 0;
}

int ym_lyrics_seek_selected(YmLyrics *ly, int *out_seek_ms) {
    if (ly->state != YM_LS_OK || ly->sel_idx < 0 || ly->sel_idx >= ly->count) return 0;
    if (ly->lines[ly->sel_idx].ms >= 0) {
        if (out_seek_ms) *out_seek_ms = ly->lines[ly->sel_idx].ms;
        ly->cur_idx = ly->sel_idx;
        ly->manual_frames = 0;
        return 1;
    }
    return 0;
}

void ym_lyrics_draw(const YmLyrics *ly, const char *track_id,
                    const char *title, const char *artist) {
    ym_lyrics_draw_anim(ly, track_id, title, artist, 1.0f, 24.0f, (float)(MINIPLAYER_Y + 16), 56.0f);
}

void ym_lyrics_draw_anim(const YmLyrics *ly, const char *track_id,
                         const char *title, const char *artist,
                         float t, float x0, float y0, float s0) {
    if (t <= 0.001f) return;
    if (t > 1.0f) t = 1.0f;
    float e = t * t * (3.0f - 2.0f * t); /* smoothstep */
    int bg_a = (int)(e * 255.0f + 0.5f);
    int txt_a = (int)(e * 255.0f + 0.5f);
    int slide = (int)((1.0f - e) * 26.0f);

    /* Animated dark backdrop + subtle right lyrics card panel */
    r_fill(0, 0, SCREEN_W, MINIPLAYER_Y, RGBA_C(0x0E, 0x0E, 0x0E, bg_a));
    r_pill(322, 16 + slide, SCREEN_W - 344, MINIPLAYER_Y - 28, 16, RGBA_C(0x16, 0x16, 0x16, (int)(e * 235.0f)));
    r_text_px_right(SCREEN_W - 36, 26 + slide, 14, 0, RGBA_C(0xA8, 0xA8, 0xA8, txt_a), "O  закрыть");

    /* Left column: cover morphs smoothly from (x0, y0, s0) -> (56, 72, 220) */
    const float lx = 56.0f, ly0 = 72.0f, lsz = 220.0f;
    float cx = x0 + (lx - x0) * e;
    float cy = y0 + (ly0 - y0) * e;
    float cs = s0 + (lsz - s0) * e;
    ym_cover_draw_scaled(track_id, cx, cy, cs, 220, 1.0f);

    char tcut[128], acut[128];
    r_text_fit(title && title[0] ? title : "Нет трека", 256, 20, 1, tcut, sizeof(tcut));
    r_text_fit(artist ? artist : "", 256, 16, 0, acut, sizeof(acut));
    r_text_px(56, 72 + 240 + slide, 20, 1, RGBA_C(0xF2, 0xF2, 0xF2, txt_a), tcut);
    r_text_px(56, 72 + 270 + slide, 16, 0, RGBA_C(0xA8, 0xA8, 0xA8, txt_a), acut);

    /* Right column: synchronized or manual-scroll lyrics */
    const int rx = 348, rw = SCREEN_W - rx - 40;
    if (ly->state == YM_LS_LOADING) {
        r_text_px(rx, 210 + slide, 18, 0, RGBA_C(0xA8, 0xA8, 0xA8, txt_a), "Загрузка текста песни...");
        return;
    }
    if (ly->state != YM_LS_OK || ly->count <= 0) {
        r_text_px(rx, 210 + slide, 18, 0, RGBA_C(0xA8, 0xA8, 0xA8, txt_a), "Текст песни недоступен");
        return;
    }

    int manual = (ly->manual_frames > 0) || !ly->synced;
    r_clip_begin(rx - 14, 24, rw + 28, MINIPLAYER_Y - 36);
    for (int i = 0; i < ly->count; i++) {
        int py = (int)(LY_CENTER_Y + (float)i * LY_LINE_H - ly->scroll_y) + slide;
        if (py < -20 || py > MINIPLAYER_Y + 20) continue;

        char lcut[160];
        if (manual) {
            if (i == ly->sel_idx) r_pill(rx - 12, py - 8, rw + 16, 38, 10, RGBA_C(0x22, 0x22, 0x22, txt_a));
            r_text_px(rx, py, 18, 0, RGBA_C(0xE8, 0xE8, 0xE8, txt_a), ly->lines[i].text);
        } else {
            int cur_ms = (ly->cur_idx >= 0 && ly->cur_idx < ly->count) ? ly->lines[ly->cur_idx].ms : -1;
            int is_cur = (i == ly->cur_idx) || (cur_ms >= 0 && ly->lines[i].ms == cur_ms);
            if (is_cur) {
                r_text_px(rx, py - 2, 20, 1, RGBA_C(0xF2, 0xF2, 0xF2, txt_a), ly->lines[i].text);
            } else {
                int d = abs(i - ly->cur_idx);
                int a = (d == 1) ? 175 : (d == 2) ? 115 : (d == 3) ? 72 : 42;
                a = (int)((float)a * e);
                r_text_px(rx, py + 2, 16, 0, RGBA_C(0xF2, 0xF2, 0xF2, a), ly->lines[i].text);
            }
        }
    }
    r_clip_end();
}
